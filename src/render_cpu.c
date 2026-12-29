// render_cpu: software backend, path rasteriser (shared with Vulkan) and PNG output.
// Everything is computed from absolute pixel coordinates, so redrawing a part gives the same bytes as
// redrawing the whole. Static scratch buffers: main thread only.
#pragma GCC optimize("O3") // -O2 leaves most of these loops scalar
#include "render_int.h"
#include <math.h>
#include <png.h>

// ---- pixels ------------------------------------------------------------------
typedef uint8_t u8x16 __attribute__((vector_size(16)));
typedef uint16_t u16x8 __attribute__((vector_size(16)));

static inline uint32_t mul8(uint32_t c, uint32_t a) { // each channel * a / 255, rounded
	uint32_t rb = (c & 0xff00ff) * a + 0x800080, ag = (c >> 8 & 0xff00ff) * a + 0x800080;
	return ((rb + (rb >> 8 & 0xff00ff)) >> 8 & 0xff00ff) | ((ag + (ag >> 8 & 0xff00ff)) & 0xff00ff00);
}
static inline uint8_t mul1(uint32_t a, uint32_t b) { a = a * b + 128; return (uint8_t) ((a + (a >> 8)) >> 8); }
static inline uint32_t over(uint32_t s, uint32_t d) { return s + mul8(d, 255 - (s >> 24)); }
uint32_t premul(uint32_t c) { return (mul8(c, c >> 24) & 0xffffff) | (c & 0xff000000); }

static inline u16x8 lo8(u8x16 v) { return (u16x8) __builtin_shuffle(v, (u8x16) {0}, (u8x16) {0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23}); }
static inline u16x8 hi8(u8x16 v) { return (u16x8) __builtin_shuffle(v, (u8x16) {0}, (u8x16) {8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31}); }
static inline u16x8 vmul(u16x8 a, u16x8 b) { a = a * b + 128; return (a + (a >> 8)) >> 8; }
static inline u8x16 pack(u16x8 l, u16x8 h) { return __builtin_shuffle((u8x16) l, (u8x16) h, (u8x16) {0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30}); }

static void fill(uint32_t* restrict d, int n, uint32_t c) { for (int i = 0; i < n; i++) d[i] = c; }

static void blend_solid(uint32_t* d, int n, uint32_t c) {
	if (c >> 24 == 255) { fill(d, n, c); return; }
	if (!c) return;
	uint16_t ia = (uint16_t) (255 - (c >> 24));
	u16x8 k = (u16x8) {0} + ia;
	uint32_t c4[4] = {c, c, c, c};
	u8x16 s, v;
	memcpy(&s, c4, 16);
	for (; n >= 4; n -= 4, d += 4) {
		memcpy(&v, d, 16);
		v = s + pack(vmul(lo8(v), k), vmul(hi8(v), k));
		memcpy(d, &v, 16);
	}
	for (; n > 0; n--, d++) *d = over(c, *d);
}

static void blend_src(uint32_t* d, const uint32_t* s, int n) {
	const u16x8 al = {3, 3, 3, 3, 7, 7, 7, 7};
	for (; n >= 4; n -= 4, d += 4, s += 4) {
		uint32_t all = s[0] & s[1] & s[2] & s[3], any = s[0] | s[1] | s[2] | s[3];
		if (all >> 24 == 255) { memcpy(d, s, 16); continue; }
		if (!any) continue;
		u8x16 v, w;
		memcpy(&v, d, 16);
		memcpy(&w, s, 16);
		v = w + pack(vmul(lo8(v), 255 - __builtin_shuffle(lo8(w), al)), vmul(hi8(v), 255 - __builtin_shuffle(hi8(w), al)));
		memcpy(d, &v, 16);
	}
	for (; n > 0; n--, d++, s++) *d = over(*s, *d);
}

static void blend_cov(uint32_t* d, const uint8_t* m, int n, uint32_t c) {
	bool op = c >> 24 == 255;
	for (int i = 0; i < n; i++) {
		if (i + 4 <= n) {
			uint32_t q;
			memcpy(&q, m + i, 4);
			if (!q) { i += 3; continue; }
			if (q == 0xffffffff && op) { d[i] = d[i + 1] = d[i + 2] = d[i + 3] = c; i += 3; continue; }
		}
		if (m[i]) d[i] = over(mul8(c, m[i]), d[i]);
	}
}

// ---- path rasteriser ---------------------------------------------------------
// 16 sample lines per pixel row with exact horizontal coverage and a real winding count, so overlapping
// pieces (how strokes are built) and both fill rules come out right.
enum { SUB = 16 };
typedef struct { double x, dx; int y0, y1, wind; } Edge;
typedef struct { float x, y; bool smooth; } Pt; // smooth: inner point of a flattened curve
typedef Vec(Pt) Pts;
static struct {
	Vec(Edge) e;
	Vec(Edge*) act;
	int32_t* acc;
	int acc_cap, h;
	Mat m;
	float hw, tol; // stroke half width and flattening tolerance, path units
	CapStyle cap;
	JoinStyle join;
	float miter;
} R;

static Pt dev_pt(float x, float y) {
	float px = R.m.a * x + R.m.c * y + R.m.tx, py = R.m.b * x + R.m.d * y + R.m.ty;
	return (Pt) {CLAMP(px, -1e6f, 1e6f), CLAMP(py, -1e6f, 1e6f), false};
}

static void edge(Pt a, Pt b, int wind) {
	if (!(a.y != b.y) || !isfinite(a.x + b.x + a.y + b.y)) return;
	if (a.y > b.y) { Pt t = a; a = b; b = t; wind = -wind; }
	double ya = (double) a.y * SUB, yb = (double) b.y * SUB, dx = ((double) b.x - a.x) / (yb - ya);
	int y0 = MAX(0, (int) ceil(ya - .5)), y1 = MIN(R.h * SUB, (int) ceil(yb - .5));
	if (y0 < y1) vec_push(&R.e, ((Edge) {a.x + (y0 + .5 - ya) * dx, dx, y0, y1, wind}));
}

static void poly(const Pt* p, int n) { // convex piece, always the same orientation
	Pt q[72];
	double area = 0;
	n = MIN(n, LEN(q));
	for (int i = 0; i < n; i++) q[i] = dev_pt(p[i].x, p[i].y);
	for (int i = 0; i < n; i++) area += (double) q[i].x * q[(i + 1) % n].y - (double) q[(i + 1) % n].x * q[i].y;
	for (int i = 0; i < n; i++) edge(q[i], q[(i + 1) % n], area < 0 ? -1 : 1);
}

static void fan(Pt c, float a, float sweep) { // pie slice of the pen
	Pt q[72];
	int n = (int) ceilf(fabsf(sweep) / (2 * acosf(MAX(0, 1 - R.tol / R.hw))));
	n = CLAMP(n, 1, 64);
	q[0] = c;
	for (int i = 0; i <= n; i++) {
		float t = a + sweep * (float) i / (float) n;
		q[i + 1] = (Pt) {c.x + R.hw * cosf(t), c.y + R.hw * sinf(t), false};
	}
	poly(q, n + 2);
}

static void cap_at(Pt p, float dx, float dy) { // d: unit vector pointing out of the line
	float nx = -dy * R.hw, ny = dx * R.hw, ex = dx * R.hw, ey = dy * R.hw;
	if (R.cap == CAP_ROUND) fan(p, atan2f(-ny, -nx), (float) M_PI);
	else if (R.cap == CAP_SQUARE) poly((Pt[]) {{p.x + nx, p.y + ny, 0}, {p.x + nx + ex, p.y + ny + ey, 0}, {p.x - nx + ex, p.y - ny + ey, 0}, {p.x - nx, p.y - ny, 0}}, 4);
}

static void join_at(Pt b, float ux, float uy, float vx, float vy) {
	float cross = ux * vy - uy * vx, dot = ux * vx + uy * vy, s = cross > 0 ? R.hw : -R.hw;
	if (fabsf(cross) < 1e-6f && dot > 0) return;
	Pt p = {b.x + uy * s, b.y - ux * s, 0}, q = {b.x + vy * s, b.y - vx * s, 0};
	float ratio = sqrtf(2 / MAX(1 + dot, 1e-6f));
	if (R.join == JOIN_ROUND && !b.smooth) {
		float a = atan2f(p.y - b.y, p.x - b.x), d = atan2f(q.y - b.y, q.x - b.x) - a;
		if (d > (float) M_PI) d -= 2 * (float) M_PI;
		if (d < -(float) M_PI) d += 2 * (float) M_PI;
		fan(b, a, d);
	} else if (b.smooth ? dot > 0 : R.join == JOIN_MITER && ratio <= R.miter) {
		float k = s / (1 + dot);
		poly((Pt[]) {b, p, {b.x + (uy + vy) * k, b.y - (ux + vx) * k, 0}, q}, 4);
	} else poly((Pt[]) {b, p, q}, 3);
}

static void stroke_line(const Pt* p, int n, bool closed) {
	if (n == 1) { // a dot; only visible with caps
		if (R.cap == CAP_ROUND) fan(p[0], 0, 2 * (float) M_PI);
		else if (R.cap == CAP_SQUARE) cap_at(p[0], 1, 0), cap_at(p[0], -1, 0);
		return;
	}
	float fx = 0, fy = 0, lx = 0, ly = 0;
	int segs = closed ? n : n - 1;
	for (int i = 0; i < segs; i++) {
		Pt a = p[i], b = p[(i + 1) % n];
		float dx = b.x - a.x, dy = b.y - a.y, len = hypotf(dx, dy);
		dx /= len, dy /= len;
		float nx = -dy * R.hw, ny = dx * R.hw;
		poly((Pt[]) {{a.x + nx, a.y + ny, 0}, {b.x + nx, b.y + ny, 0}, {b.x - nx, b.y - ny, 0}, {a.x - nx, a.y - ny, 0}}, 4);
		if (i) join_at(a, lx, ly, dx, dy);
		else fx = dx, fy = dy;
		lx = dx, ly = dy;
	}
	if (closed) join_at(p[0], lx, ly, fx, fy);
	else cap_at(p[0], -fx, -fy), cap_at(p[n - 1], lx, ly);
}

static void stroke_dashed(const Pt* p, int n, bool closed, const float* dash, int nd, float off) {
	static Pts out;
	float total = 0, len = 0;
	for (int i = 0; i < nd; i++) total += MAX(dash[i], 0);
	int segs = closed ? n : n - 1;
	for (int i = 0; i < segs; i++) len += hypotf(p[(i + 1) % n].x - p[i].x, p[(i + 1) % n].y - p[i].y);
	if (!(total > 0) || !isfinite(total) || !isfinite(off) || !(len / total * (float) nd < 1e5f)) { stroke_line(p, n, closed); return; }
	if (nd & 1) total *= 2;
	off = fmodf(off, total);
	if (off < 0) off += total;
	int k = 0;
	while (off >= MAX(dash[k % nd], 0)) { // terminates: off < total
		off -= MAX(dash[k % nd], 0);
		if (++k > 2 * nd) { off = 0; break; }
	}
	float left = MAX(dash[k % nd], 0) - off;
	out.n = 0;
	if (!(k & 1)) vec_push(&out, p[0]);
	for (int i = 0; i < segs; i++) {
		Pt a = p[i], b = p[(i + 1) % n];
		float l = hypotf(b.x - a.x, b.y - a.y), at = 0;
		while (l - at > left) {
			at += left;
			Pt c = {a.x + (b.x - a.x) * at / l, a.y + (b.y - a.y) * at / l, false};
			if (!(k & 1)) {
				if (out.n && hypotf(c.x - out.d[out.n - 1].x, c.y - out.d[out.n - 1].y) > 1e-5f) vec_push(&out, c);
				if (out.n) stroke_line(out.d, out.n, false);
				out.n = 0;
			} else {
				out.n = 0;
				vec_push(&out, c);
			}
			k++;
			left = MAX(dash[k % nd], 0);
			if (left == 0 && at >= l) break;
		}
		left -= l - at;
		if (!(k & 1) && out.n && hypotf(b.x - out.d[out.n - 1].x, b.y - out.d[out.n - 1].y) > 1e-5f) vec_push(&out, b);
	}
	if (!(k & 1) && out.n > 1) stroke_line(out.d, out.n, false);
}

static int edge_cmp(const void* a, const void* b) { return ((const Edge*) a)->y0 - ((const Edge*) b)->y0; }

static void raster_path(const Path* p, const Stroke* st, const float* dashes, Mat m, Tex* out) {
	static Pts pl;
	bool stroke = st && st->o.width > 0, evenodd = st && st->o.evenodd && !stroke;
	float scale = MAX(mat_scale(m), 1e-6f), px = 0, py = 0;
	const float* f = p->pts.d;
	R.e.n = R.act.n = pl.n = 0;
	R.m = m, R.h = out->h, R.tol = .06f / scale;
	if (stroke) R.hw = st->o.width / 2, R.cap = st->o.cap, R.join = st->o.join, R.miter = st->o.miter;
	for (int i = 0; i <= p->ops.n; i++) {
		int op = i < p->ops.n ? p->ops.d[i] : PATH_MOVE;
		if (op == PATH_MOVE || op == PATH_CLOSE) {
			bool closed = op == PATH_CLOSE;
			if (stroke) {
				if (closed && pl.n > 1 && hypotf(pl.d[0].x - pl.d[pl.n - 1].x, pl.d[0].y - pl.d[pl.n - 1].y) < 1e-5f) pl.n--;
				bool drawn = pl.n > 1 || (pl.n == 1 && i && p->ops.d[i - 1] != PATH_MOVE) || (pl.n == 1 && closed);
				if (drawn && st->o.ndash && pl.n > 1) stroke_dashed(pl.d, pl.n, closed, dashes + st->dash, st->o.ndash, st->o.dash_off);
				else if (drawn) stroke_line(pl.d, pl.n, closed && pl.n > 2);
			} else {
				for (int k = 0; k < pl.n; k++) edge(dev_pt(pl.d[k].x, pl.d[k].y), dev_pt(pl.d[(k + 1) % pl.n].x, pl.d[(k + 1) % pl.n].y), 1);
			}
			pl.n = 0;
			if (i == p->ops.n || closed) continue;
			px = f[0], py = f[1], f += 2;
			vec_push(&pl, ((Pt) {px, py, false}));
			continue;
		}
		int n = 1;
		const float* q = f;
		if (op == PATH_CUBIC) {
			float d1 = hypotf(px - 2 * q[0] + q[2], py - 2 * q[1] + q[3]), d2 = hypotf(q[0] - 2 * q[2] + q[4], q[1] - 2 * q[3] + q[5]);
			n = CLAMP(f2i(ceilf(sqrtf(.75f * MAX(d1, d2) / R.tol))), 1, 200);
		}
		for (int k = 1; k <= n; k++) {
			float t = (float) k / (float) n, u = 1 - t, x = q[0], y = q[1];
			if (op == PATH_CUBIC) {
				float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
				x = a * px + b * q[0] + c * q[2] + d * q[4], y = a * py + b * q[1] + c * q[3] + d * q[5];
			}
			if (!isfinite(x + y)) continue;
			if (stroke && pl.n && hypotf(x - pl.d[pl.n - 1].x, y - pl.d[pl.n - 1].y) < 1e-5f) continue;
			vec_push(&pl, ((Pt) {x, y, k < n}));
		}
		f += op == PATH_CUBIC ? 6 : 2;
		px = f[-2], py = f[-1];
	}

	int w = out->w, next = 0;
	if (R.acc_cap < w + 2) {
		R.acc = xrealloc(R.acc, (size_t) (w + 2) * sizeof(*R.acc));
		R.acc_cap = w + 2;
	}
	if (R.e.n > 1) qsort(R.e.d, (size_t) R.e.n, sizeof(Edge), edge_cmp);
	for (int y = 0; y < out->h && (next < R.e.n || R.act.n); y++) {
		if (!R.act.n && R.e.d[next].y0 >= (y + 1) * SUB) continue;
		memset(R.acc, 0, (size_t) (w + 2) * sizeof(*R.acc));
		for (int s = y * SUB; s < (y + 1) * SUB; s++) {
			int n = 0, wind = 0;
			for (int i = 0; i < R.act.n; i++) if (R.act.d[i]->y1 > s) R.act.d[n++] = R.act.d[i];
			R.act.n = n;
			while (next < R.e.n && R.e.d[next].y0 <= s) { vec_push(&R.act, &R.e.d[next]); next++; }
			for (int i = 1; i < R.act.n; i++) { // nearly sorted already
				Edge* e = R.act.d[i];
				int j = i;
				for (; j > 0 && R.act.d[j - 1]->x > e->x; j--) R.act.d[j] = R.act.d[j - 1];
				R.act.d[j] = e;
			}
			for (int i = 0; i < R.act.n; i++) {
				Edge* e = R.act.d[i];
				bool was = evenodd ? wind & 1 : wind != 0;
				wind += e->wind;
				bool is = evenodd ? wind & 1 : wind != 0;
				if (was != is) { // coverage steps by one from x to the right end
					int fx = (int) (CLAMP(e->x, 0, w) * 256 + .5), k = is ? 1 : -1;
					R.acc[fx >> 8] += k * (256 - (fx & 255));
					R.acc[(fx >> 8) + 1] += k * (fx & 255);
				}
				e->x += e->dx;
			}
		}
		uint8_t* d = out->px + (size_t) y * (size_t) out->stride;
		int32_t a = 0;
		for (int x = 0; x < w; x++) {
			a += R.acc[x];
			d[x] = (uint8_t) ((a * 255 + 2048) >> 12);
		}
	}
}

static struct { u64 key; Tex* t; int dx, dy; double used; } pc[64];
enum { PC_ONE = 256 << 10, PC_ALL = 2 << 20 };
static size_t pc_size(int i) { return pc[i].t ? (size_t) pc[i].t->stride * (size_t) pc[i].t->h : 0; }

void path_cache_trim(double ms) {
	double t = now_ms();
	for (int i = 0; i < LEN(pc); i++) if (pc[i].t && t - pc[i].used >= ms) tex_unref(pc[i].t), pc[i].t = NULL;
}

Tex* path_mask(const DList* l, const Cmd* c, Mat dev, RectI need, RectI* at) {
	RectI b = cmd_bounds(c, dev);
	need = ri_and(b, need);
	if (ri_empty(need)) return NULL;
	const Stroke* st = c->x >= 0 ? &l->st.d[c->x] : NULL;
	bool keep = (int64_t) b.w * b.h <= PC_ONE;
	float ix = floorf(dev.tx), iy = floorf(dev.ty);
	float k[6] = {dev.a, dev.b, dev.c, dev.d, dev.tx - ix, dev.ty - iy};
	u64 key = hash_bytes(k, sizeof(k), c->oh);
	*at = keep ? b : need;
	if (keep) {
		for (int i = 0; i < LEN(pc); i++) {
			if (!pc[i].t || pc[i].key != key) continue;
			pc[i].used = now_ms();
			*at = (RectI) {f2i(ix) + pc[i].dx, f2i(iy) + pc[i].dy, pc[i].t->w, pc[i].t->h};
			return tex_ref(pc[i].t);
		}
	}
	Tex* t = tex_new(at->w, at->h, TEX_A8);
	if (!t) return NULL;
	dev.tx -= (float) at->x, dev.ty -= (float) at->y;
	raster_path(c->path, st, l->dashes.d, dev, t);
	if (!keep) return t;
	size_t sum = (size_t) t->stride * (size_t) t->h;
	for (int i = 0; i < LEN(pc); i++) sum += pc_size(i);
	int slot = -1;
	do { // evict the oldest until there is room
		int old = -1;
		slot = -1;
		for (int i = 0; i < LEN(pc); i++) {
			if (!pc[i].t) slot = i;
			else if (old < 0 || pc[i].used < pc[old].used) old = i;
		}
		if (old >= 0 && (sum > PC_ALL || slot < 0)) sum -= pc_size(old), tex_unref(pc[old].t), pc[old].t = NULL, slot = -1;
	} while (slot < 0);
	pc[slot].key = key, pc[slot].t = tex_ref(t), pc[slot].used = now_ms();
	pc[slot].dx = b.x - f2i(ix), pc[slot].dy = b.y - f2i(iy);
	return t;
}

// ---- drawing context ---------------------------------------------------------
typedef struct {
	uint32_t* px; // pixel (ox, oy)
	int ox, oy, stride;
	float scale, alpha;
	Clips* cl;
	int nact; // soft clips that touch the current command, in S.act
} Ctx;
static struct {
	uint8_t *clip, *cov;
	uint32_t *src, *tmp;
	int cap;
	Vec(const RR*) act;
	Clips cl;
} S;

static inline uint32_t* at(const Ctx* c, int x, int y) { return c->px + (ptrdiff_t) (y - c->oy) * c->stride + (x - c->ox); }

static RectI begin(Ctx* c, RectI b) {
	b = ri_and(b, c->cl->hard);
	S.act.n = 0;
	if (!ri_empty(b)) for (int i = c->cl->top; i >= 0; i = c->cl->s.d[i].up) if (!rr_covers(&c->cl->s.d[i].rr, b)) vec_push(&S.act, &c->cl->s.d[i].rr);
	c->nact = S.act.n;
	if (b.w > S.cap) {
		S.cap = (b.w + 63) & ~63;
		S.clip = xrealloc(S.clip, (size_t) S.cap), S.cov = xrealloc(S.cov, (size_t) S.cap);
		S.src = xrealloc(S.src, (size_t) S.cap * 4), S.tmp = xrealloc(S.tmp, (size_t) S.cap * 4);
	}
	return b;
}

// Columns [*l, *r) of row y where coverage is the same for every pixel.
static void rr_flat(const RR* o, float inset, int y, int x0, int x1, int* l, int* r) {
	*l = *r = x1;
	if (!o->axis) return;
	float cy = (float) y + .5f, a = 0, b = 0;
	if (cy < o->y0 + MAX(o->rad[0], o->rad[1]) + 1) a = o->rad[0], b = o->rad[1];
	if (cy > o->y1 - MAX(o->rad[2], o->rad[3]) - 1) a = MAX(a, o->rad[3]), b = MAX(b, o->rad[2]);
	*l = CLAMP(f2i(ceilf(o->x0 + a + inset + 1)), x0, x1);
	*r = CLAMP(f2i(floorf(o->x1 - b - inset - 1)), *l, x1);
}

static bool clip_row(const Ctx* c, int x, int y, int n) { // false: fully inside, S.clip untouched
	bool any = false;
	for (int k = 0; k < c->nact; k++) {
		const RR* o = S.act.d[k];
		int l, r;
		rr_flat(o, 0, y, x, x + n, &l, &r);
		float mid = r > l ? rr_cov(o, (float) l + .5f, (float) y + .5f) : 1;
		for (int i = x; i < x + n; i++) {
			if (i == l && r > l) {
				if (mid < 1) {
					if (!any) memset(S.clip, 255, (size_t) n), any = true;
					for (int j = l; j < r; j++) S.clip[j - x] = mul1(S.clip[j - x], (uint32_t) (mid * 255 + .5f));
				}
				i = r - 1;
				continue;
			}
			float v = rr_cov(o, (float) i + .5f, (float) y + .5f);
			if (v >= 1) continue;
			if (!any) memset(S.clip, 255, (size_t) n), any = true;
			S.clip[i - x] = mul1(S.clip[i - x], (uint32_t) (v * 255 + .5f));
		}
	}
	return any;
}

static void span_solid(const Ctx* c, int x, int y, int n, uint32_t col) {
	if (n <= 0) return;
	if (c->nact && clip_row(c, x, y, n)) blend_cov(at(c, x, y), S.clip, n, col);
	else blend_solid(at(c, x, y), n, col);
}
static void span_cov(const Ctx* c, int x, int y, int n, const uint8_t* m, uint32_t col) {
	if (c->nact && clip_row(c, x, y, n)) {
		for (int i = 0; i < n; i++) S.clip[i] = mul1(S.clip[i], m[i]);
		m = S.clip;
	}
	blend_cov(at(c, x, y), m, n, col);
}
static void span_src(const Ctx* c, int x, int y, int n, const uint32_t* s) {
	if (n <= 0) return;
	if (c->nact && clip_row(c, x, y, n)) {
		for (int i = 0; i < n; i++) S.tmp[i] = mul8(s[i], S.clip[i]);
		s = S.tmp;
	}
	blend_src(at(c, x, y), s, n);
}

// ---- gradients ---------------------------------------------------------------
enum { LUT = 1024 };
typedef struct { const Grad* g; Mat inv; const uint32_t* lut; } GradPaint;

static const uint32_t* grad_lut(const Grad* g) { // interpolated premultiplied, as Qt does
	static struct { u64 key; uint32_t px[LUT]; } cache[4];
	static int turn;
	u64 key = hash_bytes(g->s, (size_t) g->n * sizeof(GradStop), 7) | 1;
	for (int i = 0; i < LEN(cache); i++) if (cache[i].key == key) return cache[i].px;
	turn = (turn + 1) % LEN(cache);
	cache[turn].key = key;
	uint32_t* o = cache[turn].px;
	int k = 0;
	for (int i = 0; i < LUT; i++) {
		float t = (float) i / (LUT - 1);
		while (k < g->n && g->s[k].pos <= t) k++;
		uint32_t a = premul(g->s[MAX(k - 1, 0)].color), b = premul(g->s[MIN(k, g->n - 1)].color);
		float p = g->s[MAX(k - 1, 0)].pos, q = g->s[MIN(k, g->n - 1)].pos, f = q > p ? CLAMP((t - p) / (q - p), 0.f, 1.f) : 0;
		o[i] = 0;
		for (int s = 0; s < 32; s += 8) o[i] |= (uint32_t) ((float) (a >> s & 255) * (1 - f) + (float) (b >> s & 255) * f + .5f) << s;
	}
	return o;
}
static bool grad_init(GradPaint* p, const Grad* g, Mat dev) {
	p->g = g;
	if (!mat_invert(dev, &p->inv)) return false;
	p->lut = grad_lut(g);
	return true;
}
static inline uint32_t lut_at(const uint32_t* l, float t) { return l[t > 0 ? t < 1 ? (int) (t * (LUT - 1) + .5f) : LUT - 1 : 0]; }

static void grad_row(const GradPaint* p, int x, int y, int n, uint32_t* o) {
	const Grad* g = p->g;
	const Mat m = p->inv;
	float py = (float) y + .5f, bx = m.c * py + m.tx, by = m.d * py + m.ty;
	if (g->kind == GRAD_LINEAR) {
		float dx = g->x1 - g->x0, dy = g->y1 - g->y0, q = dx * dx + dy * dy;
		q = q > 0 ? 1 / q : 0;
		float kx = (m.a * dx + m.b * dy) * q, k0 = ((bx - g->x0) * dx + (by - g->y0) * dy) * q;
		if (fabsf(kx) * 16384 < .5f / LUT) { fill(o, n, lut_at(p->lut, k0)); return; }
		for (int i = 0; i < n; i++) o[i] = lut_at(p->lut, ((float) (x + i) + .5f) * kx + k0);
		return;
	}
	float cdx = g->x0 - g->x1, cdy = g->y0 - g->y1, dr = g->r0 - g->r1, A = cdx * cdx + cdy * cdy - dr * dr;
	for (int i = 0; i < n; i++) {
		float px = (float) (x + i) + .5f, lx = m.a * px + bx, ly = m.b * px + by, t;
		if (g->kind == GRAD_CONIC) { // counter-clockwise from the start angle
			t = atan2f(g->y0 - ly, lx - g->x0) / (2 * (float) M_PI) - g->r0 / 360;
			t -= floorf(t);
		} else { // the largest circle between focal (t = 0) and centre (t = 1) through the point
			float qx = lx - g->x1, qy = ly - g->y1, B = qx * cdx + qy * cdy + g->r1 * dr, C = qx * qx + qy * qy - g->r1 * g->r1;
			float disc = B * B - A * C;
			if (fabsf(A) < 1e-6f) t = B != 0 ? C / (2 * B) : 1;
			else t = disc < 0 ? 1 : (B + (A < 0 ? -1.f : 1.f) * sqrtf(disc)) / A;
		}
		o[i] = lut_at(p->lut, t);
	}
}

// ---- commands ----------------------------------------------------------------
static inline uint32_t mix(uint32_t f, float cf, uint32_t e, float ce) {
	uint32_t o = 0;
	for (int s = 0; s < 32; s += 8) o |= (uint32_t) ((float) (f >> s & 255) * cf + (float) (e >> s & 255) * ce + .5f) << s;
	return o;
}
static uint32_t tint(const Ctx* c, uint32_t col) { return premul(c->alpha < 1 ? mul_alpha(col, c->alpha) : col); }

static void draw_rrect(Ctx* c, const Cmd* q, Mat dev) {
	RR o, in;
	GradPaint gp;
	RectI b = begin(c, cmd_bounds(q, dev));
	if (ri_empty(b) || !rr_make(&o, dev, q->r, q->u, q->rounded) || (q->grad && !grad_init(&gp, q->grad, dev))) return;
	float bw = q->f * mat_scale(dev);
	uint32_t cf = tint(c, q->color), cb = tint(c, q->color2), ga = tint(c, 0xffffffff) >> 24;
	bool border = bw > 0;
	if (border) in = rr_inset(&o, bw);
	for (int y = b.y; y < b.y + b.h; y++) {
		int x1 = b.x + b.w, l = b.x, r = x1;
		uint32_t* s = S.src;
		if (q->grad) {
			grad_row(&gp, b.x, y, b.w, s);
			if (ga < 255) for (int i = 0; i < b.w; i++) s[i] = mul8(s[i], ga);
		}
		if (border || !rr_crisp(&o)) rr_flat(&o, bw, y, b.x, x1, &l, &r);
		for (int x = b.x; x < x1; x++) {
			int n = x == l && r > l ? r - l : 1;
			float co = rr_cov(&o, (float) x + .5f, (float) y + .5f), ci = border ? MIN(co, rr_cov(&in, (float) x + .5f, (float) y + .5f)) : co;
			if (!q->grad) {
				uint32_t v = ci >= 1 ? cf : mix(cf, ci, cb, co - ci);
				if (n > 1) span_solid(c, x, y, n, v);
				else s[x - b.x] = v;
			} else if (ci < 1) {
				for (int i = x - b.x; i < x - b.x + n; i++) s[i] = mix(s[i], ci, cb, co - ci);
			}
			x += n - 1;
		}
		if (q->grad) { span_src(c, b.x, y, b.w, s); continue; }
		if (r - l <= 1) l = r = x1; // no flat run was drawn
		span_src(c, b.x, y, l - b.x, s);
		span_src(c, r, y, x1 - r, s + (r - b.x));
	}
}

// Samples n pixels of row y: ARGB into o, or coverage (alpha) into m.
static void sample_row(const ImgMap* q, const Tex* t, Filter f, int x, int y, int n, uint32_t* o, uint8_t* m) {
	float py = (float) y + .5f, bu = q->t.c * py + q->t.tx, bv = q->t.d * py + q->t.ty;
	bool a8 = t->fmt == TEX_A8;
	for (int i = 0; i < n; i++) {
		float px = (float) (x + i) + .5f, u = q->t.a * px + bu, v = q->t.b * px + bv;
		u = CLAMP(u, q->u0, q->u1), v = CLAMP(v, q->v0, q->v1);
		int iu, iv, fu = 0, fv = 0;
		if (f == FILTER_NEAREST) iu = (int) u, iv = (int) v;
		else {
			fu = (int) ((u - .5f) * 256 + .5f), fv = (int) ((v - .5f) * 256 + .5f);
			iu = fu >> 8, iv = fv >> 8, fu &= 255, fv &= 255;
		}
		iu = CLAMP(iu, 0, t->w - 1), iv = CLAMP(iv, 0, t->h - 1);
		int ju = MIN(iu + 1, t->w - 1), jv = MIN(iv + 1, t->h - 1);
		const uint8_t *r0 = t->px + (size_t) iv * (size_t) t->stride, *r1 = t->px + (size_t) jv * (size_t) t->stride;
		if (a8) {
			int p = r0[iu] * (256 - fu) + r0[ju] * fu, s = r1[iu] * (256 - fu) + r1[ju] * fu;
			m[i] = (uint8_t) ((p * (256 - fv) + s * fv + 32768) >> 16);
			continue;
		}
		const uint32_t *p0 = (const uint32_t*) (const void*) r0, *p1 = (const uint32_t*) (const void*) r1;
		uint32_t w = p0[iu];
		if (fu | fv) {
			#define LERP(a, b, k, sh) ((((a) >> sh & 0xff00ff) * (uint32_t) (256 - k) + ((b) >> sh & 0xff00ff) * (uint32_t) k + 0x800080) >> 8 & 0xff00ff)
			uint32_t lo = LERP(LERP(p0[iu], p0[ju], fu, 0), LERP(p1[iu], p1[ju], fu, 0), fv, 0);
			uint32_t hi = LERP(LERP(p0[iu], p0[ju], fu, 8), LERP(p1[iu], p1[ju], fu, 8), fv, 0);
			w = lo | hi << 8;
		}
		if (o) o[i] = w;
		else m[i] = (uint8_t) (w >> 24);
	}
}

static void draw_tex(Ctx* c, const ImgMap* q, const Tex* t, Filter f, uint32_t col) {
	RectI b = begin(c, q->b);
	uint32_t pm = tint(c, col), a = pm >> 24;
	if (ri_empty(b) || !a) return;
	for (int y = b.y; y < b.y + b.h; y++) {
		const uint8_t* row = q->fetch ? t->px + (size_t) (y - q->oy) * (size_t) t->stride : NULL;
		if (t->fmt == TEX_A8) {
			const uint8_t* m = row ? row + (b.x - q->ox) : S.cov;
			if (!row) sample_row(q, t, f, b.x, y, b.w, NULL, S.cov);
			if (!q->rr.axis) for (int i = 0; i < b.w; i++) S.cov[i] = mul1(S.cov[i], (uint32_t) (rr_cov(&q->rr, (float) (b.x + i) + .5f, (float) y + .5f) * 255 + .5f));
			span_cov(c, b.x, y, b.w, m, pm);
			continue;
		}
		const uint32_t* s = row ? (const uint32_t*) (const void*) row + (b.x - q->ox) : S.src;
		if (!row) sample_row(q, t, f, b.x, y, b.w, S.src, NULL);
		if (!q->rr.axis) for (int i = 0; i < b.w; i++) S.src[i] = mul8(S.src[i], (uint32_t) (rr_cov(&q->rr, (float) (b.x + i) + .5f, (float) y + .5f) * 255 + .5f));
		if (a < 255) {
			for (int i = 0; i < b.w; i++) S.src[i] = mul8(s[i], a);
			s = S.src;
		}
		if (t->opaque && row && a == 255 && !c->nact) memcpy(at(c, b.x, y), s, (size_t) b.w * 4);
		else span_src(c, b.x, y, b.w, s);
	}
}

static void draw_glyphs(Ctx* c, const Cmd* q, Mat dev) {
	const GlyphRun* g = q->run;
	RectI b = begin(c, cmd_bounds(q, dev));
	if (ri_empty(b)) return;
	bool direct = run_direct(g, dev);
	Mat rm = run_mat(g, q, dev);
	float ox = dev.a * q->u[0] + dev.c * q->u[1] + dev.tx, oy = dev.b * q->u[0] + dev.d * q->u[1] + dev.ty;
	uint32_t pm = tint(c, q->color);
	for (int i = 0; i < g->n; i++) {
		const Tex* t = g->g[i].tex;
		if (!t) continue;
		ImgMap m;
		if (direct) {
			m.fetch = true, m.rr.axis = true;
			m.ox = glyph_pos(ox, g->g[i].x), m.oy = glyph_pos(oy, g->g[i].y);
			m.b = (RectI) {m.ox, m.oy, t->w, t->h};
			if (t->fmt == TEX_A8) {
				RectI d = ri_and(m.b, b);
				for (int y = d.y; y < d.y + d.h; y++) span_cov(c, d.x, y, d.w, t->px + (size_t) (y - m.oy) * (size_t) t->stride + (d.x - m.ox), pm);
				continue;
			}
		} else if (!img_map(&m, rm, t, (RectF) {0, 0, (float) t->w, (float) t->h}, (RectF) {g->g[i].x, g->g[i].y, (float) t->w, (float) t->h})) continue;
		draw_tex(c, &m, t, FILTER_LINEAR, q->color);
		begin(c, b); // draw_tex narrowed the active clips to one glyph
	}
}

static void draw_path(Ctx* c, const DList* l, const Cmd* q, Mat dev) {
	GradPaint gp;
	RectI b = begin(c, cmd_bounds(q, dev)), r;
	if (ri_empty(b) || (q->grad && !grad_init(&gp, q->grad, dev))) return;
	Tex* t = path_mask(l, q, dev, b, &r);
	if (!t) return;
	b = ri_and(b, r);
	uint32_t pm = tint(c, q->color);
	for (int y = b.y; y < b.y + b.h; y++) {
		const uint8_t* m = t->px + (size_t) (y - r.y) * (size_t) t->stride + (b.x - r.x);
		if (!q->grad) { span_cov(c, b.x, y, b.w, m, pm); continue; }
		grad_row(&gp, b.x, y, b.w, S.src);
		for (int i = 0; i < b.w; i++) S.src[i] = mul8(S.src[i], mul1(m[i], pm >> 24));
		span_src(c, b.x, y, b.w, S.src);
	}
	tex_unref(t);
}

// ---- layers --------------------------------------------------------------------
// One box pass in place over w bytes-per-row data; pixels outside count as transparent.
static void box_h(uint8_t* px, int w, int h, int bpp, int r) {
	uint32_t k = (1u << 24) / (uint32_t) (2 * r + 1);
	uint8_t* t = xcalloc((size_t) (w + 2 * r + 1), (size_t) bpp);
	for (int y = 0; y < h; y++, px += w * bpp) {
		uint32_t s[4] = {0};
		memcpy(t + r * bpp + bpp, px, (size_t) (w * bpp)); // t[i + r + 1] = px[i], zeros around
		for (int i = 0; i < MIN(r, w); i++) for (int q = 0; q < bpp; q++) s[q] += px[i * bpp + q];
		for (int i = 0; i < w; i++) for (int q = 0; q < bpp; q++) {
			uint32_t add = i + r < w ? t[(i + 2 * r + 1) * bpp + q] : 0;
			s[q] += add - (i > r ? t[i * bpp + q] : 0);
			px[i * bpp + q] = (uint8_t) ((s[q] * k + (1u << 23)) >> 24);
		}
	}
	free(t);
}
static void box_v(uint8_t* px, int n, int h, int r) {
	uint32_t k = (1u << 24) / (uint32_t) (2 * r + 1);
	uint32_t* s = xcalloc((size_t) n, sizeof(*s));
	uint8_t* ring = xcalloc((size_t) (r + 1), (size_t) n); // originals of the last r + 1 rows
	for (int y = 0; y < MIN(r, h); y++) for (int i = 0; i < n; i++) s[i] += px[y * n + i];
	for (int y = 0; y < h; y++) {
		uint8_t *restrict d = px + y * n, *restrict old = ring + (y % (r + 1)) * n;
		if (y + r < h) {
			const uint8_t* a = px + (y + r) * n;
			for (int i = 0; i < n; i++) s[i] += a[i];
		}
		for (int i = 0; i < n; i++) {
			s[i] -= old[i];
			old[i] = d[i];
			d[i] = (uint8_t) ((s[i] * k + (1u << 23)) >> 24);
		}
	}
	free(s);
	free(ring);
}
static void blur(void* px, int w, int h, int bpp, const int r[3]) {
	for (int i = 0; i < 3; i++) if (r[i]) box_h(px, w, h, bpp, r[i]);
	for (int i = 0; i < 3; i++) if (r[i]) box_v(px, w * bpp, h, r[i]);
}

static void colour_fx(uint32_t* px, int n, const LayerFx* f) { // the order and formulas of MultiEffect
	float cr = (float) (f->colorize_color >> 16 & 255) / 255, cg = (float) (f->colorize_color >> 8 & 255) / 255, cb = (float) (f->colorize_color & 255) / 255;
	float con = 1 + f->contrast, sat = 1 + f->saturation, col = CLAMP(f->colorize, 0.f, 1.f) * (float) (f->colorize_color >> 24) / 255;
	for (int i = 0; i < n; i++) {
		uint32_t p = px[i];
		if (!(p >> 24)) continue;
		float a = (float) (p >> 24), off = a * (.5f - .5f * con + f->brightness);
		float r = (float) (p >> 16 & 255) * con + off, g = (float) (p >> 8 & 255) * con + off, b = (float) (p & 255) * con + off;
		float y = r * .299f + g * .587f + b * .114f;
		r += (y * cr - r) * col, g += (y * cg - g) * col, b += (y * cb - b) * col;
		y = r * .299f + g * .587f + b * .114f;
		r = y + (r - y) * sat, g = y + (g - y) * sat, b = y + (b - y) * sat;
		px[i] = (p & 0xff000000) | (uint32_t) (CLAMP(r, 0.f, a) + .5f) << 16 | (uint32_t) (CLAMP(g, 0.f, a) + .5f) << 8 | (uint32_t) (CLAMP(b, 0.f, a) + .5f);
	}
}

static void run(Ctx* c, const DList* l, int i, int end);

static void draw_layer(Ctx* c, const DList* l, int i, int stop) {
	const Cmd* q = &l->c.d[i];
	LayerInfo li = layer_info(l, i, c->scale);
	RectI vis = ri_and(fx_out(&li.fx, li.b), c->cl->hard);
	if (ri_empty(vis) || !(li.opacity > 0)) return;
	if (li.plain || li.single) { // no need for an offscreen image
		float a = c->alpha;
		int top = c->cl->top;
		clips_push_target(c->cl, vis);
		c->cl->top = top;
		c->alpha *= li.opacity;
		run(c, l, i + 1, stop);
		c->alpha = a;
		clips_pop(c->cl);
		return;
	}
	// Between two blur passes a pixel may matter that is neither content nor visible, so the working area
	// covers everything the content can spread to.
	RectI need = fx_need(&li.fx, vis), in = ri_and(need, li.b);
	RectI w = ri_or(vis, ri_and(need, ri_grow(li.b, MAX(li.fx.spread, li.fx.sspread))));
	if (ri_empty(in)) return;
	size_t n = (size_t) w.w * (size_t) w.h;
	uint32_t* px = calloc(n, 4);
	if (!px) return;
	Ctx sub = {.px = px, .ox = w.x, .oy = w.y, .stride = w.w, .scale = c->scale, .alpha = 1, .cl = c->cl};
	clips_push_target(c->cl, in);
	run(&sub, l, i + 1, stop);
	clips_pop(c->cl);

	const LayerFx* f = q->x >= 0 ? &l->fx.d[q->x] : NULL;
	uint8_t *mask = NULL, *sh = NULL;
	if (li.fx.mask) {
		ImgMap m;
		mask = xcalloc(n, 1);
		if (img_map(&m, mat_dev(c->scale, q->m), f->mask, (RectF) {0, 0, (float) f->mask->w, (float) f->mask->h}, q->r)) {
			RectI r = ri_and(m.b, w);
			for (int y = r.y; y < r.y + r.h; y++) sample_row(&m, f->mask, FILTER_LINEAR, r.x, y, r.w, NULL, mask + (size_t) (y - w.y) * (size_t) w.w + (r.x - w.x));
		}
		if (f->mask_inverted) for (size_t k = 0; k < n; k++) mask[k] = 255 - mask[k];
	}
	if (li.fx.shadow) { // cast by the masked, unblurred content
		sh = xmalloc(n);
		for (size_t k = 0; k < n; k++) sh[k] = (uint8_t) (px[k] >> 24);
		if (mask) for (size_t k = 0; k < n; k++) sh[k] = mul1(sh[k], mask[k]);
		blur(sh, w.w, w.h, 1, li.fx.sr);
	}
	if (li.fx.blur) blur(px, w.w, w.h, 4, li.fx.r);
	if (li.fx.color) colour_fx(px, (int) n, f);
	if (mask) for (size_t k = 0; k < n; k++) px[k] = mul8(px[k], mask[k]);
	if (sh && li.fx.ss) { // enlarged or shrunk: interpolated
		uint32_t sc = premul(mul_alpha(f->shadow_color, f->shadow_opacity));
		float k = 1 / li.fx.ss;
		for (int y = vis.y; y < vis.y + vis.h; y++) for (int x = vis.x; x < vis.x + vis.w; x++) {
			float u = li.fx.scx + ((float) (x - li.fx.dx) + .5f - li.fx.scx) * k - .5f - (float) w.x, v = li.fx.scy + ((float) (y - li.fx.dy) + .5f - li.fx.scy) * k - .5f - (float) w.y;
			if (u <= -1 || v <= -1 || u >= (float) w.w || v >= (float) w.h) continue;
			int x0 = (int) floorf(u), y0 = (int) floorf(v);
			float fx = u - (float) x0, fy = v - (float) y0, a = 0;
			for (int j = 0; j < 4; j++) {
				int px0 = x0 + (j & 1), py0 = y0 + (j >> 1);
				if (px0 < 0 || py0 < 0 || px0 >= w.w || py0 >= w.h) continue;
				a += (float) sh[(size_t) py0 * (size_t) w.w + (size_t) px0] * (j & 1 ? fx : 1 - fx) * (j >> 1 ? fy : 1 - fy);
			}
			uint32_t* p = &px[(size_t) (y - w.y) * (size_t) w.w + (size_t) (x - w.x)];
			*p = over(*p, mul8(sc, (uint8_t) (a + .5f)));
		}
	} else if (sh) {
		uint32_t sc = premul(mul_alpha(f->shadow_color, f->shadow_opacity));
		for (int y = vis.y; y < vis.y + vis.h; y++) for (int x = vis.x; x < vis.x + vis.w; x++) {
			int sx = x - li.fx.dx - w.x, sy = y - li.fx.dy - w.y;
			if (sx < 0 || sy < 0 || sx >= w.w || sy >= w.h) continue;
			uint32_t* p = &px[(size_t) (y - w.y) * (size_t) w.w + (size_t) (x - w.x)];
			*p = over(*p, mul8(sc, sh[(size_t) sy * (size_t) w.w + (size_t) sx]));
		}
	}
	free(mask);
	free(sh);
	RectI b = begin(c, vis);
	uint32_t a = (uint32_t) (li.opacity * 255 + .5f);
	for (int y = b.y; y < b.y + b.h; y++) {
		uint32_t* s = px + (size_t) (y - w.y) * (size_t) w.w + (b.x - w.x);
		if (a < 255) for (int k = 0; k < b.w; k++) s[k] = mul8(s[k], a);
		span_src(c, b.x, y, b.w, s);
	}
	free(px);
}

static void run(Ctx* c, const DList* l, int i, int end) {
	int depth = 0;
	for (; i < end; i++) {
		const Cmd* q = &l->c.d[i];
		Mat dev = mat_dev(c->scale, q->m);
		switch (q->op) {
		case C_CLIP:
			clips_push(c->cl, q, c->scale);
			depth++;
			if (ri_empty(c->cl->hard)) i = (q->link ? q->link : end) - 1;
			break;
		case C_POP_CLIP: clips_pop(c->cl); depth--; break;
		case C_LAYER: {
			int stop = q->link ? q->link : end;
			draw_layer(c, l, i, stop);
			i = stop;
			break;
		}
		case C_RRECT: draw_rrect(c, q, dev); break;
		case C_IMAGE:
		case C_MASK: {
			ImgMap m;
			if (cmd_img(&m, q, dev)) draw_tex(c, &m, q->tex, q->filter, q->color);
			break;
		}
		case C_GLYPHS: draw_glyphs(c, q, dev); break;
		case C_PATH: draw_path(c, l, q, dev); break;
		}
	}
	while (depth-- > 0) clips_pop(c->cl); // clips left open
}

void cpu_render(const DList* l, uint32_t* px, int w, int h, int stride, float scale, RectI clip, uint32_t clear) {
	clip = ri_and(clip, (RectI) {0, 0, w, h});
	if (ri_empty(clip)) return;
	clear = premul(clear);
	for (int y = clip.y; y < clip.y + clip.h; y++) fill(px + (ptrdiff_t) y * stride + clip.x, clip.w, clear);
	clips_reset(&S.cl, clip);
	Ctx c = {.px = px, .stride = stride, .scale = scale, .alpha = 1, .cl = &S.cl};
	run(&c, l, 0, l->c.n);
}

Tex* cpu_render_tex(const DList* l, int w, int h, float scale) {
	Tex* t = tex_new(w, h, TEX_ARGB);
	if (t) cpu_render(l, (uint32_t*) (void*) t->px, w, h, w, scale, (RectI) {0, 0, w, h}, 0);
	return t;
}

// ---- PNG ---------------------------------------------------------------------
bool tex_write_png(const Tex* t, const char* path) {
	if (!t || !path) return false;
	bool a8 = t->fmt == TEX_A8;
	png_image im = {.version = PNG_IMAGE_VERSION, .width = (png_uint_32) t->w, .height = (png_uint_32) t->h, .format = a8 ? PNG_FORMAT_GRAY : PNG_FORMAT_RGBA};
	if (a8) return png_image_write_to_file(&im, path, 0, t->px, t->stride, NULL);
	uint8_t *o = malloc((size_t) t->w * (size_t) t->h * 4), *d = o;
	if (!o) return false;
	for (int y = 0; y < t->h; y++) {
		const uint32_t* s = (const uint32_t*) (const void*) (t->px + (size_t) y * (size_t) t->stride);
		for (int x = 0; x < t->w; x++, d += 4) {
			uint32_t p = s[x], a = p >> 24;
			for (int k = 0; k < 3; k++) d[k] = a ? (uint8_t) MIN(255, ((p >> (16 - 8 * k) & 255) * 255 + a / 2) / a) : 0;
			d[3] = (uint8_t) a;
		}
	}
	bool ok = png_image_write_to_file(&im, path, 0, o, 0, NULL);
	free(o);
	return ok;
}
