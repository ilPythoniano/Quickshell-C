// Renderer tests. Display list, diff and paths; the diff is checked against a naive reference renderer.
#include "../src/render_int.h"
#include <math.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); puts(""); } } while (0)
#define RECT(X, Y, W, H) ((RectF) {X, Y, W, H})
#define IS(R, X, Y, W, H) do { RectI r_ = R; CHECK(r_.x == (X) && r_.y == (Y) && r_.w == (W) && r_.h == (H), "got %d,%d %dx%d", r_.x, r_.y, r_.w, r_.h); } while (0)

static void solid(DList* l, float x, float y, float w, float h, uint32_t c) { dl_rrect(l, RECT(x, y, w, h), NULL, c, NULL, 0, 0); }

// ---- reference renderer: per pixel, floats, no shortcuts --------------------
enum { N = 128, OFF = 32, VIEW = 64 }; // the margin holds off-screen content that blurs into view
typedef struct { float v[4]; } Px;
typedef struct { Px p[N][N]; } Img;

static void over(Px* d, Px s, float k) {
	for (int i = 0; i < 4; i++) d->v[i] = s.v[i] * k + d->v[i] * (1 - s.v[3] * k);
}
static Px pm(uint32_t c) {
	float a = (float) (c >> 24) / 255;
	return (Px) {{(float) (c >> 16 & 255) / 255 * a, (float) (c >> 8 & 255) / 255 * a, (float) (c & 255) / 255 * a, a}};
}
static float clip_cov(const Clips* c, int x, int y) {
	if (x < c->hard.x || y < c->hard.y || x >= c->hard.x + c->hard.w || y >= c->hard.y + c->hard.h) return 0;
	float k = 1;
	for (int i = c->top; i >= 0; i = c->s.d[i].up) k *= rr_cov(&c->s.d[i].rr, (float) x + .5f, (float) y + .5f);
	return k;
}
static void box(Img* a, int r, bool vert) {
	if (!r) return;
	Img* t = xmalloc(sizeof(*t));
	for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
		Px s = {0};
		for (int k = -r; k <= r; k++) {
			int xx = vert ? x : x + k, yy = vert ? y + k : y;
			if (xx >= 0 && yy >= 0 && xx < N && yy < N) for (int i = 0; i < 4; i++) s.v[i] += a->p[yy][xx].v[i];
		}
		for (int i = 0; i < 4; i++) t->p[y][x].v[i] = s.v[i] / (float) (2 * r + 1);
	}
	*a = *t;
	free(t);
}
static void ref_run(const DList* l, int i, int end, float scale, Clips* cl, Img* out) {
	for (; i < end; i++) {
		const Cmd* c = &l->c.d[i];
		Mat dev = mat_dev(scale, c->m);
		if (c->op == C_CLIP) clips_push(cl, c, scale);
		else if (c->op == C_POP_CLIP) clips_pop(cl);
		else if (c->op == C_LAYER) {
			LayerInfo li = layer_info(l, i, scale);
			int stop = c->link ? c->link : end;
			Img *in = xcalloc(1, sizeof(*in)), *sh = NULL;
			clips_push_target(cl, ri_and(li.b, (RectI) {-OFF, -OFF, N, N}));
			ref_run(l, i + 1, stop, scale, cl, in);
			clips_pop(cl);
			if (li.fx.shadow) {
				sh = xmalloc(sizeof(*sh));
				*sh = *in;
				for (int k = 0; k < 3; k++) box(sh, li.fx.sr[k], false), box(sh, li.fx.sr[k], true);
			}
			for (int k = 0; k < 3; k++) box(in, li.fx.r[k], false), box(in, li.fx.r[k], true);
			for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
				Px p = in->p[y][x];
				int sx = x - li.fx.dx, sy = y - li.fx.dy;
				if (sh && sx >= 0 && sy >= 0 && sx < N && sy < N) {
					float a = sh->p[sy][sx].v[3] * (1 - p.v[3]);
					Px s = pm(l->fx.d[c->x].shadow_color);
					for (int k = 0; k < 4; k++) p.v[k] += s.v[k] * a;
				}
				over(&out->p[y][x], p, li.opacity * clip_cov(cl, x - OFF, y - OFF));
			}
			free(in);
			free(sh);
			i = stop;
		} else if (c->op == C_RRECT) {
			RR o, in;
			RectI b = ri_and(cmd_bounds(c, dev), (RectI) {-OFF, -OFF, N, N});
			if (!rr_make(&o, dev, c->r, c->u, c->rounded)) continue;
			in = rr_inset(&o, c->f * mat_scale(dev));
			for (int y = b.y; y < b.y + b.h; y++) for (int x = b.x; x < b.x + b.w; x++) {
				float co = rr_cov(&o, (float) x + .5f, (float) y + .5f), ci = c->f > 0 ? MIN(co, rr_cov(&in, (float) x + .5f, (float) y + .5f)) : co;
				Px f = pm(c->color), e = pm(c->color2);
				for (int k = 0; k < 4; k++) f.v[k] = f.v[k] * ci + e.v[k] * (co - ci);
				over(&out->p[y + OFF][x + OFF], f, clip_cov(cl, x, y));
			}
		}
	}
}
static Img* ref_render(const DList* l, float scale) {
	Clips cl = {0};
	Img* o = xcalloc(1, sizeof(*o));
	clips_reset(&cl, (RectI) {-OFF, -OFF, N, N});
	ref_run(l, 0, l->c.n, scale, &cl, o);
	vec_free(&cl.s);
	vec_free(&cl.save);
	return o;
}

// ---- random lists --------------------------------------------------------------
static uint32_t seed = 12345;
static int rnd(int n) { seed = seed * 1664525u + 1013904223u; return (int) ((seed >> 8) % (uint32_t) n); }
typedef struct { int op; float x, y, w, h, rad, bw, rot; uint32_t c; float op_a, blur; bool shadow; int what; } Op;
static Op op_rand(void) {
	static const int kinds[] = {0, 0, 0, 0, 1, 2, 3, 3};
	return (Op) {kinds[rnd(8)], (float) rnd(280) / 4 - 4, (float) rnd(280) / 4 - 4, 2 + (float) rnd(140) / 4, 2 + (float) rnd(140) / 4,
		rnd(2) ? (float) rnd(12) : 0, rnd(3) ? 0 : 1 + (float) rnd(3), rnd(5) ? 0 : (float) rnd(90),
		(uint32_t) rnd(0xffffff) | (uint32_t) (rnd(2) ? 255 : 64 + rnd(190)) << 24, rnd(3) ? 1 : .5f, rnd(2) ? 0 : (float) rnd(5) / 2, rnd(3) == 0, 0};
}
static struct { Tex *disc, *pic, *big; GlyphRun* text; Path* star; Grad* g[3]; } art;
static void art_init(void) {
	art.disc = tex_new(16, 16, TEX_A8), art.pic = tex_new(16, 16, TEX_ARGB), art.big = tex_new(40, 30, TEX_ARGB);
	for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
		float d = 8.5f - hypotf((float) x - 7.5f, (float) y - 7.5f);
		art.disc->px[y * art.disc->stride + x] = (uint8_t) (CLAMP(d, 0, 1) * 255);
		((uint32_t*) (void*) art.pic->px)[y * 16 + x] = premul((uint32_t) (x * 17) << 24 | (uint32_t) (y * 17) << 16 | ((x ^ y) & 1 ? 0xffu : 0u));
	}
	for (int y = 0; y < 30; y++) for (int x = 0; x < 40; x++) ((uint32_t*) (void*) art.big->px)[y * 40 + x] = 0xff000000 | (uint32_t) (x * 6) << 16 | (uint32_t) (y * 8) << 8 | ((x / 5 + y / 5) & 1 ? 200u : 40u);
	art.big->opaque = true;
	art.text = run_new(4);
	for (int i = 0; i < 4; i++) art.text->g[i] = (GlyphPos) {tex_ref(i == 2 ? art.pic : art.disc), (float) i * 14, (float) (i & 1) * 2 - 12};
	art.star = path_new();
	for (int i = 0; i < 5; i++) (i ? path_line : path_move)(art.star, 20 + 18 * sinf((float) i * 4 * (float) M_PI / 5), 20 - 18 * cosf((float) i * 4 * (float) M_PI / 5));
	path_close(art.star);
	for (int i = 0; i < 3; i++) {
		Grad* g = art.g[i] = grad_new((GradKind) (GRAD_LINEAR + i), 3);
		g->x0 = 0, g->y0 = 0, g->x1 = 40, g->y1 = 20;
		if (i) g->x0 = g->x1 = 20, g->y0 = g->y1 = 20, g->r0 = i == 1 ? 25 : 90;
		g->s[0] = (GradStop) {0, 0xffff4060}, g->s[1] = (GradStop) {.5f, 0x80ffe040}, g->s[2] = (GradStop) {1, 0xff3060ff};
	}
}
static void art_free(void) {
	tex_unref(art.disc), tex_unref(art.pic), tex_unref(art.big), run_unref(art.text), path_unref(art.star);
	for (int i = 0; i < 3; i++) grad_unref(art.g[i]);
}
static void content(DList* l, const Op* o, RectF q, const float r[4]) {
	switch (o->what) {
	case 1: dl_rrect(l, q, r, 0, art.g[o->c % 3], o->bw, 0xffffffff); break;
	case 2: dl_image(l, art.big, RECT(2, 2, 30, 20), q, o->op_a, o->c & 1 ? FILTER_LINEAR : FILTER_NEAREST); break;
	case 3: dl_image(l, art.pic, RECT(0, 0, 16, 16), RECT(q.x, q.y, 16, 16), o->op_a, FILTER_LINEAR); break;
	case 4: dl_mask(l, art.disc, q, o->c); break;
	case 5: dl_glyphs(l, art.text, q.x, q.y + 10, o->c); break;
	case 6: dl_path(l, art.star, o->c, NULL, &(StrokeOpts) {.width = o->bw, .join = JOIN_ROUND, .cap = CAP_ROUND, .evenodd = o->c & 1, .dash = (float[]) {6, 4}, .ndash = o->c & 2 ? 2 : 0}); break;
	default: dl_path(l, art.star, 0, art.g[o->c % 3], NULL);
	}
}
static DList* build(const Op* o, int n) {
	DList* l = dl_new();
	int st[64], d = 0;
	for (int i = 0; i < n; i++) {
		float a = o[i].rot * (float) M_PI / 180, r[4] = {o[i].rad, o[i].rad / 2, o[i].rad, 0};
		Mat m = {cosf(a), sinf(a), -sinf(a), cosf(a), 0, 0};
		if (a != 0) m = mat_mul((Mat) {1, 0, 0, 1, 32, 32}, mat_mul(m, (Mat) {1, 0, 0, 1, -32, -32}));
		dl_set_matrix(l, m);
		RectF q = {o[i].x, o[i].y, o[i].w, o[i].h};
		if (o[i].op == 0 && o[i].what) content(l, &o[i], q, r);
		else if (o[i].op == 0) dl_rrect(l, q, r, o[i].c, NULL, o[i].bw, 0xff20c040);
		else if (o[i].op == 1 && d < 64) dl_push_clip(l, q, r), st[d++] = 1;
		else if (o[i].op == 2 && d < 64) {
			LayerFx fx = {.blur = o[i].blur, .shadow = o[i].shadow, .shadow_x = 3, .shadow_y = -2, .shadow_blur = 1.5f, .shadow_opacity = 1, .shadow_color = 0xc0000000};
			if (o[i].what & 1) fx.saturation = -.5f, fx.brightness = .1f, fx.contrast = .2f;
			if (o[i].what & 2) fx.mask = art.disc, fx.mask_inverted = o[i].what & 4;
			if (o[i].what & 4) fx.shadow_scale = o[i].what & 1 ? .7f : 1.4f;
			dl_push_layer(l, q, o[i].op_a, &fx);
			st[d++] = 2;
		} else if (d) st[--d] == 1 ? dl_pop_clip(l) : dl_pop_layer(l);
	}
	while (d) st[--d] == 1 ? dl_pop_clip(l) : dl_pop_layer(l);
	return l;
}

static bool same_px(const Tex* a, const Tex* b) { return !memcmp(a->px, b->px, (size_t) a->stride * (size_t) a->h); }
// Redrawing only the damage, or any random part, gives exactly what a full redraw gives.
static void fuzz_partial(int rounds) {
	int bad = 0, bad2 = 0;
	for (int t = 0; t < rounds; t++) {
		Op a[24], b[24];
		int n = 8 + rnd(16), at = rnd(n);
		for (int i = 0; i < n; i++) a[i] = op_rand(), a[i].what = rnd(8);
		memcpy(b, a, sizeof(a));
		b[at] = op_rand(), b[at].what = rnd(8);
		float scale = (float[]) {1, 1, 1.25f, 2}[rnd(4)];
		DList *la = build(a, n), *lb = build(b, n);
		Tex *x = cpu_render_tex(la, VIEW, VIEW, scale), *y = cpu_render_tex(lb, VIEW, VIEW, scale);
		cpu_render(lb, (uint32_t*) (void*) x->px, VIEW, VIEW, VIEW, scale, dl_damage(la, lb, scale, VIEW, VIEW), 0);
		bad2 += !same_px(x, y);
		tex_unref(x), x = cpu_render_tex(lb, VIEW, VIEW, scale);
		cpu_render(lb, (uint32_t*) (void*) x->px, VIEW, VIEW, VIEW, scale, (RectI) {rnd(60), rnd(60), 1 + rnd(40), 1 + rnd(40)}, 0);
		if (!same_px(x, y) && !bad++) printf("first at round %d\n", t);
		tex_unref(x), tex_unref(y), dl_free(la), dl_free(lb);
	}
	CHECK(!bad2, "damage redraw differs in %d of %d", bad2, rounds);
	CHECK(!bad, "partial redraw differs in %d of %d", bad, rounds);
	printf("fuzz: %d damage-limited redraws compared byte for byte\n", rounds);
}

static void fuzz(int rounds) {
	long area = 0, need = 0;
	int bad = 0, changed = 0;
	for (int t = 0; t < rounds; t++) {
		Op a[24], b[25];
		int n = 6 + rnd(18), m = n;
		for (int i = 0; i < n; i++) a[i] = op_rand();
		memcpy(b, a, sizeof(a));
		int at = rnd(n);
		switch (rnd(5)) {
		case 0: b[at].x += (float) (1 + rnd(12)) / 4; break;
		case 1: b[at].c ^= 0x00ff00; b[at].op_a = b[at].op_a < 1 ? 1 : .5f; break;
		case 2: memmove(b + at + 1, a + at, (size_t) (n - at) * sizeof(Op)); b[at] = op_rand(); m++; break;
		case 3: memmove(b + at, a + at + 1, (size_t) (n - at - 1) * sizeof(Op)); m--; break;
		case 4: { int q = rnd(n); Op x = b[at]; b[at] = b[q]; b[q] = x; break; }
		}
		float scale = (float[]) {1, 1, 1.25f, 1.5f}[rnd(4)];
		DList *la = build(a, n), *lb = build(b, m);
		RectI d = dl_damage(la, lb, scale, VIEW, VIEW), diff = {0};
		Img *ia = ref_render(la, scale), *ib = ref_render(lb, scale);
		bool ok = true;
		for (int y = 0; y < VIEW; y++) for (int x = 0; x < VIEW; x++) {
			if (!memcmp(&ia->p[y + OFF][x + OFF], &ib->p[y + OFF][x + OFF], sizeof(Px))) continue;
			diff = ri_or(diff, (RectI) {x, y, 1, 1});
			if (x < d.x || y < d.y || x >= d.x + d.w || y >= d.y + d.h) ok = false;
		}
		bad += !ok;
		changed += !ri_empty(diff);
		area += (long) d.w * d.h, need += (long) diff.w * diff.h;
		free(ia), free(ib), dl_free(la), dl_free(lb);
	}
	CHECK(!bad, "%d of %d list pairs changed pixels outside the damage", bad, rounds);
	CHECK(changed > rounds / 5, "only %d pairs differed", changed);
	printf("fuzz: %d pairs, %d visibly different, damage area / changed bounding box = %.2f\n", rounds, changed, (double) area / (double) MAX(need, 1));
}

// ---- explicit damage expectations --------------------------------------------
enum { BASE, MOVED, COLOUR, INSERTED, REMOVED };
static DList* bar(int what) {
	DList* l = dl_new();
	solid(l, 0, 0, 400, 24, 0xff202020);
	for (int i = 0; i < 20; i++) {
		if (what == INSERTED && i == 9) solid(l, 300, 2, 7, 5, 0xffff0000);
		if (what == REMOVED && i == 9) continue;
		solid(l, (float) (i * 20) + (what == MOVED && i == 5 ? 3 : 0), 4, 10, 16, what == COLOUR && i == 7 ? 0xff00ff00 : 0xffffffff);
	}
	return l;
}
static RectI damage_of(DList* a, DList* b, float scale) {
	RectI d = dl_damage(a, b, scale, 400, 100);
	CHECK(!dl_equal(a, b) || ri_empty(d), "equal lists with damage"); // unequal without damage: the change is invisible
	dl_free(a), dl_free(b);
	return d;
}
static DList* fx_list(LayerFx fx, float x, bool split) {
	DList* l = dl_new();
	dl_push_layer(l, RECT(20, 20, 60, 60), .5f, &fx);
	solid(l, 40, 40, 10, 10, 0xffffffff);
	if (split) dl_pop_layer(l), dl_push_layer(l, RECT(20, 20, 60, 60), .5f, &fx);
	solid(l, x, 60, 4, 4, 0xffff0000);
	dl_pop_layer(l);
	return l;
}
static DList* clipped(float w, float x) {
	DList* l = dl_new();
	dl_push_clip(l, RECT(0, 0, w, 50), (float[]) {8, 8, 8, 8});
	solid(l, 20, 20, 10, 10, 0xffffffff);
	solid(l, x, 10, 50, 10, 0xffff0000);
	dl_pop_clip(l);
	return l;
}

static void test_damage(void) {
	IS(damage_of(bar(BASE), bar(BASE), 1), 0, 0, 0, 0);
	IS(damage_of(bar(BASE), bar(MOVED), 1), 100, 4, 13, 16);
	IS(damage_of(bar(BASE), bar(COLOUR), 1), 140, 4, 10, 16);
	IS(damage_of(bar(BASE), bar(INSERTED), 1), 300, 2, 7, 5);
	IS(damage_of(bar(BASE), bar(REMOVED), 1), 180, 4, 10, 16);
	IS(damage_of(bar(BASE), bar(COLOUR), 2), 280, 8, 20, 32);
	// a 60..64 square moved by 2, through a blur of 3 boxes with radius sum s
	int r[3];
	blur_boxes(3, r);
	int s = r[0] + r[1] + r[2];
	IS(damage_of(fx_list((LayerFx) {.blur = 3}, 60, false), fx_list((LayerFx) {.blur = 3}, 62, false), 1), 60 - s, 60 - s, 6 + 2 * s, 4 + 2 * s);
	LayerFx sh = {.shadow = true, .shadow_x = 10, .shadow_y = 5, .shadow_opacity = 1, .shadow_color = 0xff000000};
	IS(damage_of(fx_list(sh, 60, false), fx_list(sh, 62, false), 1), 60, 60, 16, 9);
	IS(damage_of(fx_list((LayerFx) {0}, 60, false), fx_list((LayerFx) {0}, 60, true), 1), 20, 20, 60, 60); // regrouped
	IS(damage_of(clipped(100, 120), clipped(100, 200), 1), 0, 0, 0, 0); // both clipped away
	IS(damage_of(clipped(100, 60), clipped(90, 60), 1), 60, 10, 40, 10); // the untouched square is not damaged
	DList* l = bar(BASE);
	IS(dl_damage(NULL, l, 1, 400, 24), 0, 0, 400, 24);
	dl_free(l);

	// content mutated in place while both lists refer to it
	Tex* t = tex_new(8, 8, TEX_ARGB);
	Path* p = path_new();
	path_rrect(p, RECT(50, 50, 10, 10), NULL);
	DList *a = dl_new(), *b = dl_new();
	dl_image(a, t, RECT(0, 0, 8, 8), RECT(10, 10, 8, 8), 1, FILTER_LINEAR);
	dl_path(a, p, 0xffffffff, NULL, NULL);
	t->gen++;
	path_line(p, 80, 50), path_close(p), path_touch(p);
	dl_image(b, t, RECT(0, 0, 8, 8), RECT(10, 10, 8, 8), 1, FILTER_LINEAR);
	dl_path(b, p, 0xffffffff, NULL, NULL);
	RectI d = dl_damage(a, b, 1, 100, 100);
	IS(d, 10, 10, 70, 50);
	CHECK(t->refs == 3 && p->refs == 3, "refs %d %d", t->refs, p->refs);
	dl_free(a), dl_free(b);
	CHECK(t->refs == 1 && p->refs == 1, "refs %d %d", t->refs, p->refs);
	tex_unref(t), path_unref(p);

	// same text laid out again: other run, same glyphs
	Tex* g = tex_new(6, 9, TEX_A8);
	a = dl_new(), b = dl_new();
	for (int i = 0; i < 2; i++) {
		GlyphRun* run = run_new(2);
		run->g[0] = (GlyphPos) {tex_ref(g), 0, -9};
		run->g[1] = (GlyphPos) {tex_ref(g), 7, -9};
		dl_glyphs(i ? b : a, run, 10.3f, 20, 0xffffffff);
		run_unref(run);
	}
	CHECK(dl_equal(a, b), "identical runs differ");
	dl_free(a), dl_free(b);
	CHECK(g->refs == 1, "glyph refs %d", g->refs);
	tex_unref(g);

	// hostile numbers
	l = dl_new();
	dl_push_clip(l, RECT(NAN, 0, INFINITY, 5), (float[]) {NAN, -1, INFINITY, 3});
	solid(l, NAN, 1e30f, INFINITY, 1e30f, 0xffffffff);
	dl_set_matrix(l, (Mat) {0});
	solid(l, 0, 0, 5, 5, 0xffffffff);
	dl_pop_layer(l), dl_pop_clip(l), dl_pop_clip(l);
	a = dl_new();
	dl_damage(a, l, 1, 50, 50);
	dl_free(a), dl_free(l);
	CHECK(!tex_new(0, 5, TEX_A8) && !tex_new(20000, 1, TEX_A8) && !tex_new(16384, 16384, TEX_ARGB), "size limits");
}

// ---- exact pixels ----------------------------------------------------------------
static uint32_t px(const Tex* t, int x, int y) { return ((const uint32_t*) (const void*) t->px)[y * t->w + x]; }
#define PX(t, x, y, v) CHECK(px(t, x, y) == (v), "(%d,%d) = %08x, want %08x", x, y, px(t, x, y), (uint32_t) (v))
static void test_pixels(void) {
	DList* l = dl_new();
	dl_rrect(l, RECT(2, 2, 10, 10), NULL, 0xff102030, NULL, 1, 0xffffffff);
	solid(l, 20, 2, 5, 5, 0x80ff0000);
	solid(l, 30, 2, 5.4f, .6f, 0xffffffff);
	dl_rrect(l, RECT(40, 0, 20, 20), (float[]) {10, 10, 10, 10}, 0xffffffff, NULL, 0, 0);
	dl_image(l, art.big, RECT(0, 0, 40, 30), RECT(0, 30, 40, 30), 1, FILTER_LINEAR);
	dl_push_clip(l, RECT(50, 30, 10, 10), NULL);
	solid(l, 0, 0, 100, 100, 0xff00ff00);
	dl_pop_clip(l);
	dl_push_layer(l, RECT(50, 45, 12, 12), .5f, NULL);
	solid(l, 50, 45, 8, 8, 0xffffffff), solid(l, 54, 49, 8, 8, 0xffffffff);
	dl_pop_layer(l);
	Path* p = path_new();
	path_rrect(p, RECT(66, 10, 8, 8), NULL), path_rrect(p, RECT(68, 12, 4, 4), NULL);
	dl_path(l, p, 0xffffffff, NULL, &(StrokeOpts) {.evenodd = true});
	path_unref(p);
	p = path_new();
	path_move(p, 66, 30), path_line(p, 76, 30), path_line(p, 76, 40);
	dl_path(l, p, 0xffffffff, NULL, &(StrokeOpts) {.width = 2, .join = JOIN_MITER, .miter = 4});
	path_unref(p);
	p = path_new();
	path_move(p, 64, 60), path_line(p, 80, 60);
	dl_path(l, p, 0xffffffff, NULL, &(StrokeOpts) {.width = 2, .dash = (float[]) {3, 2}, .ndash = 2});
	path_unref(p);
	Tex* t = cpu_render_tex(l, 80, 64, 1);
	for (int x = 64; x < 80; x++) PX(t, x, 60, (x - 64) % 5 < 3 ? 0xffffffff : 0);
	PX(t, 1, 5, 0); PX(t, 2, 5, 0xffffffff); PX(t, 3, 5, 0xff102030); PX(t, 10, 5, 0xff102030); PX(t, 11, 5, 0xffffffff); PX(t, 12, 5, 0);
	PX(t, 22, 4, 0x80800000); PX(t, 32, 2, 0xffffffff); PX(t, 32, 3, 0); PX(t, 34, 2, 0xffffffff); PX(t, 35, 2, 0);
	PX(t, 40, 0, 0); PX(t, 50, 0, 0xfcfcfcfc); /* the arc is .013 px below the top edge */ PX(t, 50, 10, 0xffffffff); PX(t, 59, 19, 0);
	PX(t, 7, 37, px(art.big, 7, 7)); PX(t, 49, 35, 0); PX(t, 50, 30, 0xff00ff00); PX(t, 59, 39, 0xff00ff00); PX(t, 60, 39, 0);
	PX(t, 52, 47, 0x80808080); PX(t, 55, 50, 0x80808080); PX(t, 60, 55, 0x80808080);
	PX(t, 67, 11, 0xffffffff); PX(t, 69, 13, 0); PX(t, 73, 17, 0xffffffff);
	PX(t, 70, 29, 0xffffffff); PX(t, 76, 29, 0xffffffff); PX(t, 77, 29, 0); PX(t, 75, 38, 0xffffffff); PX(t, 74, 38, 0);
	tex_unref(t), dl_free(l);
}

// ---- pictures and timing -----------------------------------------------------------
static DList* sheet(void) {
	DList* l = dl_new();
	float r[4] = {12, 12, 12, 12}, odd[4] = {20, 0, 10, 4};
	solid(l, 0, 0, 480, 360, 0xffe8e8f0);
	dl_rrect(l, RECT(10, 10, 100, 40), r, 0xff3050a0, NULL, 0, 0);
	dl_rrect(l, RECT(120, 10, 100, 40), odd, 0xffffffff, NULL, 3, 0xffd03030);
	dl_rrect(l, RECT(230, 10, 100, 40), r, 0x8030a050, NULL, 1, 0xff104020);
	for (int i = 0; i < 3; i++) dl_set_matrix(l, (Mat) {1, 0, 0, 1, 340 + (float) i * 45, 10}), dl_rrect(l, RECT(0, 0, 40, 40), r, 0, art.g[i], 0, 0);
	dl_set_matrix(l, (Mat) {.9f, .4f, -.4f, .9f, 40, 65});
	dl_rrect(l, RECT(0, 0, 80, 40), r, 0xffffc040, NULL, 2, 0xff000000);
	dl_image(l, art.big, RECT(0, 0, 40, 30), RECT(100, -40, 60, 45), 1, FILTER_LINEAR);
	dl_set_matrix(l, mat_id());
	dl_glyphs(l, art.text, 230, 80, 0xff202020);
	dl_set_matrix(l, (Mat) {2, 0, 0, 2, 0, 0});
	dl_path(l, art.star, 0xffa020a0, NULL, NULL);
	dl_set_matrix(l, mat_id());
	for (int i = 0; i < 4; i++) {
		dl_set_matrix(l, (Mat) {2, 0, 0, 2, 10 + (float) i * 90, 160});
		dl_path(l, art.star, 0xff206080, NULL, &(StrokeOpts) {.width = i == 3 ? 2 : 4, .join = (JoinStyle) (i % 3), .cap = CAP_ROUND, .miter = 10, .dash = (float[]) {5, 4}, .ndash = i == 3 ? 2 : 0});
	}
	dl_set_matrix(l, mat_id());
	LayerFx card = {.shadow = true, .shadow_y = 4, .shadow_blur = 6, .shadow_opacity = .5f, .shadow_color = 0xff000000};
	dl_push_layer(l, RECT(20, 270, 120, 70), 1, &card), dl_rrect(l, RECT(20, 270, 120, 70), r, 0xffffffff, NULL, 0, 0), dl_pop_layer(l);
	dl_push_layer(l, RECT(170, 270, 80, 60), 1, &(LayerFx) {.blur = 4}), dl_image(l, art.big, RECT(0, 0, 40, 30), RECT(170, 270, 80, 60), 1, FILTER_LINEAR), dl_pop_layer(l);
	dl_push_layer(l, RECT(280, 270, 60, 60), 1, &(LayerFx) {.mask = art.disc, .saturation = -1}), dl_image(l, art.big, RECT(0, 0, 40, 30), RECT(280, 270, 60, 60), 1, FILTER_LINEAR), dl_pop_layer(l);
	dl_push_clip(l, RECT(370, 270, 90, 70), (float[]) {30, 30, 30, 30}), dl_push_clip(l, RECT(380, 260, 90, 60), (float[]) {20, 20, 20, 20});
	solid(l, 360, 250, 120, 100, 0xff308030), dl_pop_clip(l), dl_pop_clip(l);
	return l;
}
static DList* panel(int n, float w, float h) {
	DList* l = dl_new();
	float r[4] = {6, 6, 6, 6};
	solid(l, 0, 0, w, h, 0xff1e1e2e);
	int cols = w > h ? n / 2 : 4;
	for (int i = 0; i < n / 2; i++) {
		float x = (float) (i % cols) * w / (float) cols + 2, y = (float) (i / cols) * 18 + 2;
		dl_rrect(l, RECT(x, y, w / (float) cols - 4, 16), r, 0xff313244, NULL, i % 4 ? 0 : 1, 0xff89b4fa);
		dl_glyphs(l, art.text, x + 4, y + 13, 0xffcdd6f4);
	}
	return l;
}
static void bench(const char* name, const DList* l, int w, int h) {
	Tex* t = tex_new(w, h, TEX_ARGB);
	double best = 1e9;
	for (int i = 0; i < 50; i++) {
		double t0 = now_ms();
		cpu_render(l, (uint32_t*) (void*) t->px, w, h, w, 1, (RectI) {0, 0, w, h}, 0);
		best = MIN(best, now_ms() - t0);
	}
	printf("bench: %s, %d commands, full redraw: cpu %.3f ms\n", name, l->c.n, best);
	tex_unref(t);
}

static void near(RectF r, float x, float y, float w, float h, const char* what) {
	CHECK(fabsf(r.x - x) < .02f && fabsf(r.y - y) < .02f && fabsf(r.w - w) < .02f && fabsf(r.h - h) < .02f, "%s: %g,%g %gx%g", what, r.x, r.y, r.w, r.h);
}
static void svg(const char* d, bool ok, float x, float y, float w, float h) {
	Path* p = path_new();
	CHECK(path_parse_svg(p, d) == ok, "%s", d);
	if (ok) near(path_bounds(p), x, y, w, h, d);
	path_unref(p);
}
static void test_paths(void) {
	svg("M10 10h20v5H10z", true, 10, 10, 20, 5);
	svg("m1,1 2-2.5.5.5l1 1", true, 1, -1.5f, 3.5f, 2.5f);
	svg("M0 0C0 40 40 40 40 0S80-40 80 0", true, 0, -30, 80, 60);
	svg("M0 0Q10 20 20 0T40 0", true, 0, -10, 40, 20);
	svg("M10 0A10 10 0 1 1 -10 0A10 10 0 0110 0z", true, -10, -10, 20, 20);
	svg("M0 0a5 5 0 0110 0", true, 0, -5, 10, 5);
	svg("M0 0zl5 5", true, 0, 0, 5, 5);
	svg("L5 5", false, 0, 0, 0, 0);
	svg("M0 0 L5", false, 0, 0, 0, 0);
	svg("M0 0 X", false, 0, 0, 0, 0);
	Path* p = path_new();
	path_arc(p, 50, 50, 20, 10, 0, 90, false);
	near(path_bounds(p), 50, 50, 20, 10, "arc");
	path_unref(p);
	Mat m = {2, 1, -1, 3, 5, 6}, i;
	CHECK(mat_invert(m, &i), "invert");
	m = mat_mul(m, i);
	CHECK(fabsf(m.a - 1) + fabsf(m.b) + fabsf(m.c) + fabsf(m.d - 1) + fabsf(m.tx) + fabsf(m.ty) < 1e-5f, "m * inverse");
}

int main(void) {
	test_paths();
	test_damage();
	art_init();
	test_pixels();
	fuzz(1200);
	fuzz_partial(3000);
	DList* l = sheet();
	const char* out = getenv("RENDER_OUT"); // directory for pictures
	if (out) {
		char* p = path_join(out, "sheet-cpu.png");
		Tex* t = cpu_render_tex(l, 960, 720, 2);
		CHECK(tex_write_png(t, p), "%s", p);
		tex_unref(t), free(p);
	}
	dl_free(l);
	bench("bar 1920x24", l = panel(60, 1920, 24), 1920, 24), dl_free(l);
	bench("panel 400x900", l = panel(400, 400, 900), 400, 900), dl_free(l);
	path_cache_trim(0);
	art_free();
	printf("test_render: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
