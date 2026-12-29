// canvas: Canvas and its 2D context.
//
// Drawing calls are recorded in a display list. When a paint is over, or an operation needs pixels, the
// list is rendered on top of the canvas image. The context's attributes (fillStyle, lineWidth, ...) are
// plain JS properties, read when something is drawn.
#include "scene.h"
#include "modules.h"
#include "font.h"
#include "image.h"
#include "loop.h"
#include <math.h>

enum { CV_AVAILABLE = ITEM_NSLOTS, CV_SIZE, CV_TILE, CV_WINDOW, CV_CTXTYPE, CV_CTX, CV_STRATEGY, CV_TARGET, CV_NSLOTS };
typedef struct Img { struct Img* next; struct Canvas* owner; char* url; ImgReq* req; Tex* tex; bool failed, loading; } Img;
typedef struct State { struct State* up; Mat m; Tex* clip; JSValue attr[20]; } State;
typedef struct Canvas {
	Item it;
	JSValue ctx;        // the context object, once asked for
	DList* l;           // drawn since `tex` was last rendered
	int cmds;
	Tex* tex;           // canvas pixels at `scale`
	float scale;
	int w, h;           // of tex
	Path* path;         // in canvas coordinates
	bool path_used;     // a display list holds it: copy before changing
	State* st;
	int depth;          // save() calls
	bool want;
	Img* imgs;
	int s_paint, s_painted, s_loaded;
	JSValue frame;      // requestAnimationFrame callback
	int frame_id;
} Canvas;
static JSClassID cls_ctx, cls_grad;
static bool css_color(const char* s, uint32_t* out) { // what color_parse knows, and rgb(), rgba(), hsl(), hsla()
	if (color_parse(s, out)) return true;
	bool hsl = starts_with(s, "hsl");
	if (!hsl && !starts_with(s, "rgb")) return false;
	const char* p = strchr(s, '(');
	double v[4] = {0, 0, 0, 1};
	int n = 0;
	for (p = p ? p + 1 : ""; *p && *p != ')' && n < 4; n++) {
		char* e;
		p += strspn(p, " ,/");
		v[n] = strtod(p, &e);
		if (e == p) return false;
		p = e;
		if (*p == '%') v[n] = v[n] / 100 * (n == 3 ? 1 : hsl ? 1 : 255), p++;
	}
	if (n < 3) return false;
	if (!hsl) *out = color_rgba(v[0] / 255, v[1] / 255, v[2] / 255, v[3]);
	else {
		double c = (1 - fabs(2 * v[2] - 1)) * v[1], h = fmod(fmod(v[0], 360) + 360, 360) / 60, x = c * (1 - fabs(fmod(h, 2) - 1)), m = v[2] - c / 2;
		const double t[6][3] = {{c, x, 0}, {x, c, 0}, {0, c, x}, {0, x, c}, {x, 0, c}, {c, 0, x}};
		const double* q = t[(int) h % 6];
		*out = color_rgba(q[0] + m, q[1] + m, q[2] + m, v[3]);
	}
	return true;
}
typedef struct { GradKind kind; float v[6]; Vec(GradStop) s; Tex* pattern; } CGrad;
static const char* const attrs[] = {"fillStyle", "strokeStyle", "lineWidth", "lineCap", "lineJoin", "miterLimit", "globalAlpha", "globalCompositeOperation", "font", "textAlign", "textBaseline", "shadowColor", "shadowBlur", "shadowOffsetX", "shadowOffsetY", "lineDashOffset", "fillRule", "_dash"};
enum { NATTR = LEN(attrs) };

// ---- Pixels ------------------------------------------------------------------------------------------------
static RectF whole(const Canvas* c) { return (RectF) {0, 0, (float) item_w(&c->it), (float) item_h(&c->it)}; }
static bool ready(Canvas* c) { // sizes the image; its contents are lost when the size changes
	Win* w = item_win(&c->it);
	float scale = w ? (float) win_scale(w) : c->scale > 0 ? c->scale : 1;
	int pw = (int) ceilf((float) item_w(&c->it) * scale), ph = (int) ceilf((float) item_h(&c->it) * scale);
	if (pw <= 0 || ph <= 0 || pw > 8192 || ph > 8192) return false;
	if (pw != c->w || ph != c->h || scale != c->scale) {
		tex_unref(c->tex);
		c->tex = NULL;
		dl_clear(c->l);
		c->cmds = 0;
		c->w = pw, c->h = ph, c->scale = scale;
	}
	return true;
}
static void put_tex(Canvas* c, DList* l, Tex* t) {
	dl_set_matrix(l, mat_id());
	dl_image(l, t, (RectF) {0, 0, (float) t->w, (float) t->h}, (RectF) {0, 0, (float) t->w / c->scale, (float) t->h / c->scale}, 1, FILTER_NEAREST);
}
static void flush(Canvas* c) { // never schedules a frame: the frame itself calls it
	if (!c->cmds || !ready(c) || !c->cmds) return;
	Tex* t = tex_new(c->w, c->h, TEX_ARGB);
	if (t) {
		if (c->tex) { // under what was recorded
			DList* l = dl_new();
			put_tex(c, l, c->tex);
			Tex* top = cpu_render_tex(c->l, c->w, c->h, c->scale);
			if (top) put_tex(c, l, top);
			tex_unref(top);
			cpu_render(l, (uint32_t*) (void*) t->px, c->w, c->h, c->w, c->scale, (RectI) {0, 0, c->w, c->h}, 0);
			dl_free(l);
		} else cpu_render(c->l, (uint32_t*) (void*) t->px, c->w, c->h, c->w, c->scale, (RectI) {0, 0, c->w, c->h}, 0);
		tex_unref(c->tex);
		c->tex = t;
	}
	dl_clear(c->l);
	c->cmds = 0;
}
static JSValue get(Canvas* c, const char* k) { return js_prop(c->ctx, k); }
static double getn(Canvas* c, const char* k, double def) {
	double v = js_prop_num(c->ctx, k, def);
	return isfinite(v) ? v : def;
}
static bool gets(Canvas* c, const char* k, const char* want) {
	char* s = js_prop_str(c->ctx, k);
	bool eq = s && !strcmp(s, want);
	free(s);
	return eq;
}
typedef enum { OP_OVER, OP_COPY, OP_SRC_IN, OP_SRC_OUT, OP_SRC_ATOP, OP_DST_OVER, OP_DST_IN, OP_DST_OUT, OP_DST_ATOP, OP_XOR, OP_LIGHTER } CompOp;
static CompOp op_now(Canvas* c) {
	static const char* const names[][2] = {{"source-over", ""}, {"copy", "qt-copy"}, {"source-in", ""}, {"source-out", ""}, {"source-atop", ""}, {"destination-over", ""}, {"destination-in", ""}, {"destination-out", ""}, {"destination-atop", ""}, {"xor", "qt-xor"}, {"lighter", "qt-plus"}};
	char* s = js_prop_str(c->ctx, "globalCompositeOperation");
	int r = OP_OVER;
	for (int i = 0; s && i < LEN(names); i++)
		if (!strcmp(s, names[i][0]) || !strcmp(s, names[i][1])) r = i;
	free(s);
	return (CompOp) r;
}
// Every drawing operation goes between begin() and end(). Plain ones are recorded directly.
typedef struct { DList* l; CompOp op; int layers; } Draw;
static bool begin(Canvas* c, Draw* d, CompOp op) {
	if (!ready(c)) return false;
	*d = (Draw) {.op = op};
	if (op == OP_OVER) {
		if (c->cmds > 4000) flush(c); // an endless onPaint must not eat memory
		d->l = c->l;
		c->cmds++;
	} else {
		flush(c);
		d->l = dl_new();
	}
	if (c->st->clip) dl_set_matrix(d->l, mat_id()), dl_push_layer(d->l, (RectF) {0, 0, (float) c->w / c->scale, (float) c->h / c->scale}, 1, &(LayerFx) {.mask = c->st->clip}), d->layers++;
	uint32_t sc = 0;
	char* s = js_prop_str(c->ctx, "shadowColor");
	float blur = (float) getn(c, "shadowBlur", 0), sx = (float) getn(c, "shadowOffsetX", 0), sy = (float) getn(c, "shadowOffsetY", 0);
	if (s && css_color(s, &sc) && sc >> 24 && (blur > 0 || sx != 0 || sy != 0)) {
		dl_set_matrix(d->l, mat_id());
		dl_push_layer(d->l, whole(c), 1, &(LayerFx) {.shadow = true, .shadow_x = sx, .shadow_y = sy, .shadow_blur = blur / 2, .shadow_opacity = 1, .shadow_color = sc});
		d->layers++;
	}
	free(s);
	return true;
}
static void end(Canvas* c, Draw* d) {
	dl_set_matrix(d->l, mat_id());
	while (d->layers--) dl_pop_layer(d->l);
	item_update(&c->it);
	if (d->op == OP_OVER) return;
	Tex* s = cpu_render_tex(d->l, c->w, c->h, c->scale);
	dl_free(d->l);
	Tex* t = s ? tex_new(c->w, c->h, TEX_ARGB) : NULL;
	if (t) {
		const uint32_t *a = (uint32_t*) (void*) s->px, *b = c->tex ? (uint32_t*) (void*) c->tex->px : NULL;
		uint32_t* o = (uint32_t*) (void*) t->px;
		for (size_t i = 0, n = (size_t) c->w * (size_t) c->h; i < n; i++) {
			uint32_t S = a[i], D = b ? b[i] : 0, sa = S >> 24, da = D >> 24, fs, fd, r = 0; // out = S*fs + D*fd
			switch (d->op) {
			case OP_COPY: fs = 255, fd = 0; break;
			case OP_SRC_IN: fs = da, fd = 0; break;
			case OP_SRC_OUT: fs = 255 - da, fd = 0; break;
			case OP_SRC_ATOP: fs = da, fd = 255 - sa; break;
			case OP_DST_OVER: fs = 255 - da, fd = 255; break;
			case OP_DST_IN: fs = 0, fd = sa; break;
			case OP_DST_OUT: fs = 0, fd = 255 - sa; break;
			case OP_DST_ATOP: fs = 255 - da, fd = sa; break;
			case OP_XOR: fs = 255 - da, fd = 255 - sa; break;
			case OP_LIGHTER: fs = fd = 255; break;
			default: fs = 255, fd = 255 - sa;
			}
			for (int k = 0; k < 32; k += 8) r |= MIN(255u, ((S >> k & 255) * fs + (D >> k & 255) * fd + 127) / 255) << k;
			o[i] = r;
		}
		tex_unref(c->tex);
		c->tex = t;
	}
	tex_unref(s);
}

// ---- Styles ----------------------------------------------------------------------------------------------------
static CGrad* js_grad(JSValueConst v) { return JS_GetOpaque(v, cls_grad); }
typedef struct { uint32_t color; Grad* g; Tex* pattern; } Ink;
static bool ink(Canvas* c, const char* which, Ink* out) { // false: draws nothing
	float alpha = (float) CLAMP(getn(c, "globalAlpha", 1), 0, 1);
	JSValue v = get(c, which);
	CGrad* cg = js_grad(v);
	*out = (Ink) {.color = 0xff000000};
	if (cg && cg->pattern) out->pattern = cg->pattern;
	else if (cg) {
		if (!cg->s.n) {
			JS_FreeValue(js, v);
			return false;
		}
		Grad* g = out->g = grad_new(cg->kind, cg->s.n);
		memcpy(g->s, cg->s.d, sizeof(GradStop) * (size_t) cg->s.n);
		for (int i = 1; i < g->n; i++) // by position
			for (int k = i; k > 0 && g->s[k - 1].pos > g->s[k].pos; k--) {
				GradStop t = g->s[k];
				g->s[k] = g->s[k - 1], g->s[k - 1] = t;
			}
		for (int i = 0; i < g->n; i++) g->s[i].color = fade(g->s[i].color, alpha);
		const float* q = cg->v;
		if (cg->kind == GRAD_LINEAR) g->x0 = q[0], g->y0 = q[1], g->x1 = q[2], g->y1 = q[3];
		else if (cg->kind == GRAD_RADIAL) g->x1 = q[0], g->y1 = q[1], g->r1 = q[2], g->x0 = q[3], g->y0 = q[4], g->r0 = q[5];
		else g->x0 = q[0], g->y0 = q[1], g->r0 = q[2];
	} else if (!js_to_color(v, &out->color)) {
		char* s = js_cstr(v);
		if (!css_color(s, &out->color)) out->color = 0xff000000;
		free(s);
	}
	JS_FreeValue(js, v);
	if (!out->g) out->color = fade(out->color, alpha);
	return out->g || out->pattern || out->color >> 24;
}
static Path* path_through(const Path* p, Mat m) {
	Path* q = path_new();
	for (int i = 0; i < p->ops.n; i++) vec_push(&q->ops, p->ops.d[i]);
	for (int i = 0; i + 1 < p->pts.n; i += 2) {
		float x = p->pts.d[i], y = p->pts.d[i + 1];
		vec_push(&q->pts, m.a * x + m.c * y + m.tx);
		vec_push(&q->pts, m.b * x + m.d * y + m.ty);
	}
	path_touch(q);
	return q;
}
// `p` is in canvas coordinates. Pens and gradients live in user space, so the path goes back there.
static void draw_path(Canvas* c, Path* p, bool stroke) {
	Ink k;
	Mat inv, m = c->st->m;
	if (!p->ops.n || !ink(c, stroke ? "strokeStyle" : "fillStyle", &k)) return;
	Draw d;
	if (!mat_invert(m, &inv) || !begin(c, &d, op_now(c))) {
		grad_unref(k.g);
		return;
	}
	bool plain = m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.tx == 0 && m.ty == 0;
	Path* q = plain ? path_ref(p) : path_through(p, inv);
	StrokeOpts o = {.evenodd = js_prop_num(c->ctx, "fillRule", 1) == 0};
	float dash[32];
	if (stroke) {
		o.width = (float) getn(c, "lineWidth", 1);
		if (!(o.width > 0)) o.width = 1;
		o.cap = gets(c, "lineCap", "round") ? CAP_ROUND : gets(c, "lineCap", "square") ? CAP_SQUARE : CAP_FLAT;
		o.join = gets(c, "lineJoin", "round") ? JOIN_ROUND : gets(c, "lineJoin", "bevel") ? JOIN_BEVEL : JOIN_MITER;
		o.miter = (float) getn(c, "miterLimit", 10);
		JSValue a = get(c, "_dash");
		int n = JS_IsArray(a) ? js_len(a) : 0;
		float total = 0;
		for (int i = 0; i < LEN(dash) && i < (n & 1 ? 2 * n : n); i++) {
			JSValue x = js_at(a, i % n);
			dash[i] = (float) js_num(x);
			if (!(dash[i] >= 0)) dash[i] = 0;
			total += dash[i];
			JS_FreeValue(js, x);
			o.ndash = i + 1;
		}
		JS_FreeValue(js, a);
		if (!(total > 0)) o.ndash = 0;
		o.dash = dash;
		o.dash_off = (float) getn(c, "lineDashOffset", 0);
	}
	if (k.pattern) { // tiles seen through the shape
		RectF b = path_bounds(q);
		Tex* mask;
		DList* l = dl_new();
		dl_set_matrix(l, m);
		dl_path(l, q, 0xffffffff, NULL, &o);
		if ((mask = cpu_render_tex(l, c->w, c->h, c->scale))) {
			dl_set_matrix(d.l, mat_id());
			dl_push_layer(d.l, (RectF) {0, 0, (float) c->w / c->scale, (float) c->h / c->scale}, (float) CLAMP(getn(c, "globalAlpha", 1), 0, 1), &(LayerFx) {.mask = mask});
			dl_set_matrix(d.l, m);
			float tw = (float) k.pattern->w, th = (float) k.pattern->h, g = o.width;
			int n = 0;
			for (float y = floorf((b.y - g) / th) * th; y < b.y + b.h + g; y += th)
				for (float x = floorf((b.x - g) / tw) * tw; x < b.x + b.w + g && n++ < 20000; x += tw) dl_image(d.l, k.pattern, (RectF) {0, 0, tw, th}, (RectF) {x, y, tw, th}, 1, FILTER_LINEAR);
			dl_set_matrix(d.l, mat_id());
			dl_pop_layer(d.l);
			tex_unref(mask);
		}
		dl_free(l);
	} else {
		dl_set_matrix(d.l, m);
		dl_path(d.l, q, k.color, k.g, &o);
	}
	path_unref(q);
	grad_unref(k.g);
	end(c, &d);
	c->path_used |= plain && p == c->path;
}

// ---- Path building ------------------------------------------------------------------------------------------------
static Path* own_path(Canvas* c) {
	if (c->path_used) {
		Path* n = path_through(c->path, mat_id());
		path_unref(c->path);
		c->path = n;
		c->path_used = false;
	}
	return c->path;
}
static void append(Canvas* c, const Path* user, bool connect) { // user space → canvas, optionally joined to the current point
	Path *t = path_through(user, c->st->m), *p = own_path(c);
	int k = 0;
	static const int npts[] = {[PATH_MOVE] = 2, [PATH_LINE] = 2, [PATH_CUBIC] = 6, [PATH_CLOSE] = 0};
	for (int i = 0; i < t->ops.n; i++) {
		uint8_t op = t->ops.d[i];
		if (i == 0 && op == PATH_MOVE && connect && p->ops.n) op = PATH_LINE;
		vec_push(&p->ops, op);
		for (int j = 0; j < npts[op]; j++) vec_push(&p->pts, t->pts.d[k + j]);
		k += npts[op];
	}
	path_touch(p);
	path_unref(t);
}
typedef enum { C_BEGIN, C_MOVE, C_LINE, C_QUAD, C_CUBIC, C_ARC, C_ARCTO, C_RECT, C_RRECT, C_ELLIPSE, C_CLOSE, C_FILL, C_STROKE, C_CLIP, C_FILLRECT, C_STROKERECT, C_CLEARRECT, C_SAVE, C_RESTORE, C_TRANSLATE, C_SCALE, C_ROTATE, C_SHEAR,
	C_SETTR, C_TR, C_RESETTR, C_RESET, C_LINEAR, C_RADIAL, C_CONIC, C_PATTERN, C_FILLTEXT, C_STROKETEXT, C_TEXT, C_MEASURE, C_DRAWIMG, C_GETDATA, C_PUTDATA, C_NEWDATA, C_SETDASH, C_GETDASH, C_INPATH } Call;
static void defaults(Canvas* c) {
	static const char* const str[][2] = {{"fillStyle", "#000000"}, {"strokeStyle", "#000000"}, {"lineCap", "butt"}, {"lineJoin", "miter"}, {"globalCompositeOperation", "source-over"}, {"font", "10px sans-serif"}, {"textAlign", "start"}, {"textBaseline", "alphabetic"}, {"shadowColor", "#00000000"}};
	static const struct { const char* k; double v; } num[] = {{"lineWidth", 1}, {"miterLimit", 10}, {"globalAlpha", 1}, {"shadowBlur", 0}, {"shadowOffsetX", 0}, {"shadowOffsetY", 0}, {"lineDashOffset", 0}, {"fillRule", 1}};
	for (int i = 0; i < LEN(str); i++) js_set(c->ctx, str[i][0], js_str(str[i][1]));
	for (int i = 0; i < LEN(num); i++) js_set(c->ctx, num[i].k, JS_NewNumber(js, num[i].v));
	js_set(c->ctx, "_dash", js_array());
}
static void state_pop(Canvas* c) {
	State* s = c->st;
	c->st = s->up;
	tex_unref(s->clip);
	for (int i = 0; i < NATTR; i++) JS_FreeValue(js, s->attr[i]);
	free(s);
}
static void state_push(Canvas* c, bool copy) {
	State *s = xcalloc(1, sizeof *s), *old = c->st;
	s->up = old;
	s->m = copy ? old->m : mat_id();
	s->clip = copy ? tex_ref(old->clip) : NULL;
	for (int i = 0; i < NATTR; i++) s->attr[i] = JS_UNDEFINED;
	c->st = s;
}

// ---- Text ------------------------------------------------------------------------------------------------------------
static void css_font(Canvas* c, FontSpec* f, char** family) { // "italic bold 12px 'Fira Sans', serif"
	char* s = js_prop_str(c->ctx, "font");
	*f = (FontSpec) {.px = 10};
	*family = NULL;
	char* p = s;
	while (p && *p) {
		p += strspn(p, " ");
		size_t n = strcspn(p, " ");
		char* e;
		double v = strtod(p, &e);
		if (e != p) {
			char* unit = e;
			if (starts_with(unit, "px") || starts_with(unit, "pt")) {
				f->px = unit[1] == 'x' ? (float) v : (float) (v * 96 / 72);
				p = unit + 2;
				if (*p == '/') p += strcspn(p, " ");
				p += strspn(p, " ");
				if (*p) {
					char *fam = xstrdup(p), *o = fam;
					for (char* q = fam; *q; q++)
						if (*q != '"' && *q != '\'') *o++ = *q;
					*o = 0;
					*family = fam;
				}
				break;
			}
			f->weight = (int) v;
		} else if (n == 4 && !strncmp(p, "bold", 4)) f->weight = 700;
		else if ((n == 6 && !strncmp(p, "italic", 6)) || (n == 7 && !strncmp(p, "oblique", 7))) f->italic = true;
		p += n;
	}
	free(s);
	if (*family) f->family = str_new(*family);
}
static JSValue text_call(Canvas* c, Call k, int argc, JSValueConst* argv) {
	char *s = js_cstr(ARG(0)), *fam;
	for (char* q = s; *q; q++)
		if (*q == '\n' || *q == '\t') *q = ' ';
	FontSpec f;
	css_font(c, &f, &fam);
	JSValue r = JS_UNDEFINED;
	float w = text_advance(&f, s, (int) strlen(s));
	if (k == C_MEASURE) {
		r = JS_NewObject(js);
		js_set(r, "width", JS_NewFloat64(js, w));
	} else {
		FontMetrics fm = font_metrics(&f);
		float x = (float) js_num(ARG(1)), y = (float) js_num(ARG(2)), maxw = argc > 3 ? (float) js_num(argv[3]) : 0;
		if (gets(c, "textAlign", "center")) x -= w / 2;
		else if (gets(c, "textAlign", "right") || gets(c, "textAlign", "end")) x -= w;
		if (gets(c, "textBaseline", "top") || gets(c, "textBaseline", "hanging")) y += fm.ascent;
		else if (gets(c, "textBaseline", "middle")) y += (fm.ascent - fm.descent) / 2;
		else if (gets(c, "textBaseline", "bottom") || gets(c, "textBaseline", "ideographic")) y -= fm.descent;
		Ink i;
		Draw d;
		if (*s && isfinite(x) && isfinite(y) && ink(c, k == C_STROKETEXT ? "strokeStyle" : "fillStyle", &i)) {
			if (begin(c, &d, op_now(c))) {
				TextLayout* t = text_layout(s, (int) strlen(s), &(TextOpts) {.font = f, .width = -1, .height = -1, .elide = ELIDE_NONE, .align = ALIGN_LEFT, .line_height = 1, .color = i.color});
				Mat m = c->st->m;
				if (maxw > 0 && w > maxw) m = mat_mul(m, (Mat) {maxw / w, 0, 0, 1, x * (1 - maxw / w), 0});
				dl_set_matrix(d.l, m);
				text_draw(t, d.l, x, y - text_info(t).baseline, c->scale, i.g ? i.g->s[0].color : i.color);
				text_layout_free(t);
				end(c, &d);
			}
			grad_unref(i.g);
		}
	}
	if (f.family) str_unref(f.family);
	free(fam);
	free(s);
	return r;
}

// ---- Images ------------------------------------------------------------------------------------------------------------
static Img* img_find(Canvas* c, const char* url) {
	for (Img* i = c->imgs; i; i = i->next)
		if (!strcmp(i->url, url)) return i;
	return NULL;
}
static void img_done(void* ud, Tex* t, int w, int h, const char* error);
static Tex* data_tex(JSValueConst v) { // ImageData → image
	int w = (int) js_prop_num(v, "width", 0), h = (int) js_prop_num(v, "height", 0);
	JSValue d = js_prop(v, "data");
	size_t off = 0, len = 0, el = 0, all = 0;
	JSValue b = JS_IsObject(d) && JS_GetTypedArrayType(d) >= 0 ? JS_GetTypedArrayBuffer(js, d, &off, &len, &el) : JS_UNDEFINED;
	const uint8_t* p = JS_IsObject(b) ? JS_GetArrayBuffer(js, &all, b) : NULL;
	Tex* t = NULL;
	if (p && w > 0 && h > 0 && w <= 8192 && h <= 8192 && el == 1 && len >= (size_t) w * (size_t) h * 4 && off + len <= all && (t = tex_new(w, h, TEX_ARGB))) {
		uint32_t* o = (uint32_t*) (void*) t->px;
		p += off;
		for (size_t i = 0, n = (size_t) w * (size_t) h; i < n; i++, p += 4) {
			uint32_t a = p[3];
			o[i] = a << 24 | (p[0] * a + 127) / 255 << 16 | (p[1] * a + 127) / 255 << 8 | (p[2] * a + 127) / 255;
		}
	}
	JS_FreeValue(js, b);
	JS_FreeValue(js, d);
	return t;
}
static JSValue make_data(int w, int h, uint8_t* px) { // takes px (RGBA) or NULL for blank
	size_t n = (size_t) w * (size_t) h * 4;
	uint8_t* own = px ? px : xcalloc(1, n ? n : 1);
	JSValue b = JS_NewArrayBufferCopy(js, own, n), o = JS_NewObject(js);
	free(own);
	JSValueConst a = b;
	js_set(o, "data", JS_NewTypedArray(js, 1, &a, JS_TYPED_ARRAY_UINT8C));
	JS_FreeValue(js, b);
	js_set(o, "width", JS_NewInt32(js, w));
	js_set(o, "height", JS_NewInt32(js, h));
	return o;
}
static Tex* item_snapshot(Item* it, float scale) {
	int w = (int) ceilf((float) item_w(it) * scale), h = (int) ceilf((float) item_h(it) * scale);
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return NULL;
	DList* l = dl_new();
	Paint p = {.l = l, .m = mat_id(), .alpha = 1, .scale = scale, .clip = {0, 0, (float) item_w(it), (float) item_h(it)}};
	item_paint_contents(it, &p);
	Tex* t = cpu_render_tex(l, w, h, scale);
	dl_free(l);
	return t;
}
static char* full_url(Canvas* c, JSValueConst v) {
	Val u;
	char* s = NULL;
	Ctx* x = obj_ctx(&c->it.o);
	if (val_from_js(v, T_URL, x ? x->doc : NULL, &u)) {
		s = xstrdup(str_c(u.s));
		val_free(&u);
	}
	return s ? s : js_cstr(v);
}
static JSValue draw_image(Canvas* c, int argc, JSValueConst* argv) {
	Tex* t = NULL;
	QObj* o = js_obj(ARG(0));
	JSValue data = o ? JS_UNDEFINED : js_prop(ARG(0), "data");
	if (o && as_item(o)) t = item_snapshot(as_item(o), c->scale);
	else if (!JS_IsUndefined(data)) t = data_tex(ARG(0));
	else {
		char* u = full_url(c, ARG(0));
		Img* i = img_find(c, u);
		if (i) t = tex_ref(i->tex);
		free(u);
	}
	JS_FreeValue(js, data);
	if (!t) return JS_UNDEFINED;
	double a[8];
	for (int i = 0; i < 8; i++) a[i] = js_num(ARG(i + 1));
	double k = o ? c->scale : 1, w = t->w / k, h = t->h / k;
	RectF src = {0, 0, (float) t->w, (float) t->h}, dst = {(float) a[0], (float) a[1], (float) w, (float) h};
	if (argc >= 9) src = (RectF) {(float) (a[0] * k), (float) (a[1] * k), (float) (a[2] * k), (float) (a[3] * k)}, dst = (RectF) {(float) a[4], (float) a[5], (float) a[6], (float) a[7]};
	else if (argc >= 5) dst.w = (float) a[2], dst.h = (float) a[3];
	Draw d;
	if (isfinite(dst.x + dst.y + dst.w + dst.h + src.x + src.y + src.w + src.h) && dst.w > 0 && dst.h > 0 && begin(c, &d, op_now(c))) {
		dl_set_matrix(d.l, c->st->m);
		dl_image(d.l, t, src, dst, (float) CLAMP(getn(c, "globalAlpha", 1), 0, 1), FILTER_LINEAR);
		end(c, &d);
	}
	tex_unref(t);
	return JS_UNDEFINED;
}
static void img_done(void* ud, Tex* t, int w, int h, const char* error) {
	Img* i = ud;
	Canvas* c = i->owner;
	i->req = NULL;
	i->failed = !t;
	if (t) i->tex = tex_ref(t);
	else warn("Canvas: %s: %s", i->url, error ? error : "cannot be loaded");
	if (!i->loading) emit0(&c->it.o, c->s_loaded);
}

// ---- The context's methods ----------------------------------------------------------------------------------------------------
static JSValue new_grad(Canvas* c, GradKind kind, int n, int argc, JSValueConst* argv) {
	CGrad* g = xcalloc(1, sizeof *g);
	g->kind = kind;
	for (int i = 0; i < n; i++) {
		double v = js_num(ARG(i));
		g->v[i] = isfinite(v) ? (float) v : 0;
	}
	JSValue o = JS_NewObjectClass(js, (int) cls_grad);
	JS_SetOpaque(o, g);
	return o;
}
static JSValue grad_stop(JSContext* x, JSValueConst self, int argc, JSValueConst* argv) {
	CGrad* g = js_grad(self);
	if (!g) return JS_UNDEFINED;
	GradStop s = {(float) CLAMP(js_num(ARG(0)), 0, 1), 0};
	if (!js_to_color(ARG(1), &s.color)) {
		char* t = js_cstr(ARG(1));
		css_color(t, &s.color);
		free(t);
	}
	if (s.pos == s.pos && g->s.n < 256) vec_push(&g->s, s);
	return JS_UNDEFINED;
}
static void clip_to(Canvas* c) {
	DList* l = dl_new();
	dl_path(l, c->path, 0xffffffff, NULL, &(StrokeOpts) {.evenodd = js_prop_num(c->ctx, "fillRule", 1) == 0});
	Tex *t = ready(c) ? cpu_render_tex(l, c->w, c->h, c->scale) : NULL, *old = c->st->clip;
	dl_free(l);
	if (!t) return;
	if (old && old->w == t->w && old->h == t->h) {
		uint32_t *a = (uint32_t*) (void*) t->px, *b = (uint32_t*) (void*) old->px;
		for (size_t i = 0, n = (size_t) t->w * (size_t) t->h; i < n; i++) a[i] = ((a[i] >> 24) * (b[i] >> 24) + 127) / 255 * 0x01010101u;
	}
	tex_unref(old);
	c->st->clip = t;
}
static JSValue ctx_call(JSContext* x, JSValueConst self, int argc, JSValueConst* argv, int magic) {
	Canvas* c = JS_GetOpaque(self, cls_ctx);
	if (!c) return JS_UNDEFINED;
	double a[8];
	bool ok = true; // calls with NaN or infinite numbers do nothing, as in browsers and Qt
	static const uint8_t need[] = {[C_MOVE] = 2, [C_LINE] = 2, [C_QUAD] = 4, [C_CUBIC] = 6, [C_ARC] = 5, [C_ARCTO] = 5, [C_RECT] = 4, [C_RRECT] = 6, [C_ELLIPSE] = 4, [C_FILLRECT] = 4, [C_STROKERECT] = 4, [C_CLEARRECT] = 4, [C_TRANSLATE] = 2, [C_SCALE] = 2, [C_ROTATE] = 1, [C_SHEAR] = 2, [C_SETTR] = 6, [C_TR] = 6, [C_GETDATA] = 4, [C_INPATH] = 2};
	int nn = magic < LEN(need) ? need[magic] : 0;
	for (int i = 0; i < 8; i++) {
		a[i] = i < argc ? js_num(argv[i]) : 0;
		if (i < nn && !isfinite(a[i])) ok = false;
	}
	if (!ok) return JS_UNDEFINED;
	float A = (float) a[0], B = (float) a[1], C = (float) a[2], D = (float) a[3], E = (float) a[4], F = (float) a[5];
	Path* p = NULL;
	bool join = false;
	switch ((Call) magic) {
	case C_BEGIN:
		path_unref(c->path);
		c->path = path_new();
		c->path_used = false;
		break;
	case C_MOVE: path_move(p = path_new(), A, B); break;
	case C_LINE: path_move(p = path_new(), A, B); join = true; break;
	case C_QUAD: case C_CUBIC: {
		Mat inv;
		if (!mat_invert(c->st->m, &inv)) break;
		p = path_new();
		Path* own = c->path;
		int n = own->pts.n;
		float x0 = A, y0 = B;
		if (n >= 2) x0 = inv.a * own->pts.d[n - 2] + inv.c * own->pts.d[n - 1] + inv.tx, y0 = inv.b * own->pts.d[n - 2] + inv.d * own->pts.d[n - 1] + inv.ty;
		path_move(p, x0, y0);
		if (magic == C_QUAD) path_quad(p, A, B, C, D);
		else path_cubic(p, A, B, C, D, E, F);
		join = true;
		break;
	}
	case C_ARC: {
		if (a[2] < 0) return js_throw("Canvas: negative radius");
		bool ccw = argc > 5 && JS_ToBool(js, argv[5]) > 0;
		double s = a[3], e = a[4], sweep = e - s, full = 2 * M_PI;
		if (!ccw) sweep = sweep >= full ? full : sweep - full * floor(sweep / full);
		else sweep = -sweep >= full ? -full : -(-sweep - full * floor(-sweep / full));
		path_arc(p = path_new(), A, B, C, C, (float) (s * 180 / M_PI), (float) (sweep * 180 / M_PI), false);
		join = true;
		break;
	}
	case C_ARCTO: { // tangent circle of the corner at (x1, y1)
		Mat inv;
		int n = c->path->pts.n;
		if (n < 2 || !mat_invert(c->st->m, &inv)) break;
		double px = c->path->pts.d[n - 2], py = c->path->pts.d[n - 1], x0 = inv.a * px + inv.c * py + inv.tx, y0 = inv.b * px + inv.d * py + inv.ty;
		double ux = x0 - a[0], uy = y0 - a[1], vx = a[2] - a[0], vy = a[3] - a[1], lu = hypot(ux, uy), lv = hypot(vx, vy), r = a[4], cr = ux * vy - uy * vx;
		p = path_new();
		join = true;
		path_move(p, A, B);
		if (lu < 1e-6 || lv < 1e-6 || fabs(cr) < 1e-9 || r <= 0) break;
		ux /= lu, uy /= lu, vx /= lv, vy /= lv;
		double half = acos(CLAMP(ux * vx + uy * vy, -1, 1)) / 2, t = r / tan(half), bx = ux + vx, by = uy + vy, bl = hypot(bx, by), cd = r / sin(half);
		double ox = a[0] + bx / bl * cd, oy = a[1] + by / bl * cd, sa = atan2(a[1] + uy * t - oy, a[0] + ux * t - ox), ea = atan2(a[1] + vy * t - oy, a[0] + vx * t - ox), sw = ea - sa;
		while (sw > M_PI) sw -= 2 * M_PI;
		while (sw < -M_PI) sw += 2 * M_PI;
		path_unref(p);
		path_arc(p = path_new(), (float) ox, (float) oy, E, E, (float) (sa * 180 / M_PI), (float) (sw * 180 / M_PI), false);
		break;
	}
	case C_RECT: path_rrect(p = path_new(), (RectF) {A, B, C, D}, NULL); break;
	case C_RRECT: path_rrect(p = path_new(), (RectF) {A, B, C, D}, (float[4]) {E, E, E, E}); break;
	case C_ELLIPSE: path_arc(p = path_new(), A + C / 2, B + D / 2, C / 2, D / 2, 0, 360, false); path_close(p); break;
	case C_CLOSE:
		if (c->path->ops.n) path_close(own_path(c));
		break;
	case C_FILL: draw_path(c, c->path, false); break;
	case C_STROKE: draw_path(c, c->path, true); break;
	case C_CLIP: clip_to(c); break;
	case C_FILLRECT: case C_STROKERECT: {
		if (!(C != 0 && D != 0)) break;
		Path* u = path_new();
		path_rrect(u, (RectF) {MIN(A, A + C), MIN(B, B + D), fabsf(C), fabsf(D)}, NULL);
		Path* q = path_through(u, c->st->m);
		draw_path(c, q, magic == C_STROKERECT);
		path_unref(u);
		path_unref(q);
		break;
	}
	case C_CLEARRECT: {
		if (!ready(c)) break;
		RectF r = mat_bounds(c->st->m, (RectF) {MIN(A, A + C), MIN(B, B + D), fabsf(C), fabsf(D)});
		bool straight = c->st->m.b == 0 && c->st->m.c == 0;
		if (straight && !c->st->clip && r.x <= 0 && r.y <= 0 && (r.x + r.w) * c->scale >= (float) c->w - .01f && (r.y + r.h) * c->scale >= (float) c->h - .01f) {
			dl_clear(c->l);
			c->cmds = 0;
			tex_unref(c->tex);
			c->tex = NULL;
			item_update(&c->it);
			break;
		}
		flush(c);
		if (!c->tex) break;
		Draw d = {.l = dl_new(), .op = OP_DST_OUT};
		if (c->st->clip) dl_push_layer(d.l, (RectF) {0, 0, (float) c->w / c->scale, (float) c->h / c->scale}, 1, &(LayerFx) {.mask = c->st->clip}), d.layers = 1;
		dl_set_matrix(d.l, c->st->m);
		dl_rrect(d.l, (RectF) {MIN(A, A + C), MIN(B, B + D), fabsf(C), fabsf(D)}, NULL, 0xffffffff, NULL, 0, 0);
		end(c, &d);
		break;
	}
	case C_SAVE:
		if (++c->depth > 1000) break; // save() without restore()
		state_push(c, true);
		for (int i = 0; i < NATTR; i++) c->st->attr[i] = get(c, attrs[i]);
		break;
	case C_RESTORE:
		if (c->depth > 0 && c->depth-- > 1000) break;
		if (!c->st->up) break;
		for (int i = 0; i < NATTR; i++) js_set(c->ctx, attrs[i], JS_DupValue(js, c->st->attr[i]));
		state_pop(c);
		break;
	case C_TRANSLATE: c->st->m = mat_mul(c->st->m, (Mat) {1, 0, 0, 1, A, B}); break;
	case C_SCALE: c->st->m = mat_mul(c->st->m, (Mat) {A, 0, 0, B, 0, 0}); break;
	case C_ROTATE: c->st->m = mat_mul(c->st->m, (Mat) {cosf(A), sinf(A), -sinf(A), cosf(A), 0, 0}); break;
	case C_SHEAR: c->st->m = mat_mul(c->st->m, (Mat) {1, B, A, 1, 0, 0}); break;
	case C_SETTR: c->st->m = (Mat) {A, B, C, D, E, F}; break;
	case C_TR: c->st->m = mat_mul(c->st->m, (Mat) {A, B, C, D, E, F}); break;
	case C_RESETTR: c->st->m = mat_id(); break;
	case C_RESET:
		while (c->st->up) state_pop(c);
		c->depth = 0;
		c->st->m = mat_id();
		tex_unref(c->st->clip);
		c->st->clip = NULL;
		defaults(c);
		path_unref(c->path);
		c->path = path_new();
		c->path_used = false;
		dl_clear(c->l);
		c->cmds = 0;
		tex_unref(c->tex);
		c->tex = NULL;
		item_update(&c->it);
		break;
	case C_LINEAR: return new_grad(c, GRAD_LINEAR, 4, argc, argv);
	case C_RADIAL: return new_grad(c, GRAD_RADIAL, 6, argc, argv); // the first circle is where it starts
	case C_CONIC: return new_grad(c, GRAD_CONIC, 3, argc, argv);
	case C_PATTERN: {
		JSValue o = new_grad(c, GRAD_NONE, 0, 0, NULL);
		CGrad* g = js_grad(o);
		QObj* q = js_obj(ARG(0));
		if (q && as_item(q)) g->pattern = item_snapshot(as_item(q), 1);
		else {
			char* u = full_url(c, ARG(0));
			Img* i = img_find(c, u);
			if (i) g->pattern = tex_ref(i->tex);
			free(u);
		}
		return o;
	}
	case C_FILLTEXT: case C_STROKETEXT: case C_TEXT: case C_MEASURE: return text_call(c, magic, argc, argv);
	case C_DRAWIMG: return draw_image(c, argc, argv);
	case C_GETDATA: {
		int w = (int) CLAMP(a[2], 0, 8192), h = (int) CLAMP(a[3], 0, 8192), x0 = (int) CLAMP(a[0], -1e6, 1e6), y0 = (int) CLAMP(a[1], -1e6, 1e6);
		flush(c);
		uint8_t* px = xcalloc((size_t) w * (size_t) h + 1, 4);
		for (int j = 0; c->tex && j < h; j++)
			for (int i = 0; i < w; i++) {
				int sx = (int) (((float) (x0 + i) + .5f) * c->scale), sy = (int) (((float) (y0 + j) + .5f) * c->scale);
				if (x0 + i < 0 || y0 + j < 0 || sx >= c->w || sy >= c->h) continue;
				uint32_t v = ((uint32_t*) (void*) (c->tex->px + (size_t) sy * (size_t) c->tex->stride))[sx], al = v >> 24;
				uint8_t* o = px + ((size_t) j * (size_t) w + (size_t) i) * 4;
				if (al) o[0] = (uint8_t) MIN(255u, (v >> 16 & 255) * 255 / al), o[1] = (uint8_t) MIN(255u, (v >> 8 & 255) * 255 / al), o[2] = (uint8_t) MIN(255u, (v & 255) * 255 / al), o[3] = (uint8_t) al;
			}
		return make_data(w, h, px);
	}
	case C_NEWDATA: {
		bool like = argc && JS_IsObject(argv[0]);
		double w = like ? js_prop_num(argv[0], "width", 0) : a[0], h = like ? js_prop_num(argv[0], "height", 0) : a[1];
		return make_data((int) CLAMP(w, 0, 8192), (int) CLAMP(h, 0, 8192), NULL);
	}
	case C_PUTDATA: { // replaces pixels: no blending, clip or transform
		Tex* t = data_tex(ARG(0));
		if (t && ready(c) && isfinite(a[1] + a[2])) {
			State* s = c->st;
			State plain = {.m = mat_id()};
			c->st = &plain;
			RectF dst = {(float) a[1], (float) a[2], (float) t->w, (float) t->h};
			flush(c);
			Draw d = {.l = dl_new(), .op = OP_DST_OUT};
			dl_rrect(d.l, dst, NULL, 0xffffffff, NULL, 0, 0);
			end(c, &d);
			dl_image(c->l, t, (RectF) {0, 0, dst.w, dst.h}, dst, 1, FILTER_NEAREST);
			c->cmds++;
			c->st = s;
		}
		tex_unref(t);
		break;
	}
	case C_SETDASH: js_set(c->ctx, "_dash", JS_IsArray(ARG(0)) ? JS_DupValue(js, argv[0]) : js_array()); break;
	case C_GETDASH: return get(c, "_dash");
	case C_INPATH: {
		DList* l = dl_new();
		dl_set_matrix(l, (Mat) {1, 0, 0, 1, .5f - A, .5f - B});
		dl_path(l, c->path, 0xffffffff, NULL, &(StrokeOpts) {.evenodd = js_prop_num(c->ctx, "fillRule", 1) == 0});
		Tex* t = cpu_render_tex(l, 1, 1, 1);
		bool in = t && *(uint32_t*) (void*) t->px >> 24 > 127;
		tex_unref(t);
		dl_free(l);
		return JS_NewBool(js, in);
	}
	}
	if (p) {
		append(c, p, join);
		path_unref(p);
	}
	return JS_UNDEFINED;
}
static const struct { const char* n; int call; } calls[] = {{"beginPath", C_BEGIN}, {"moveTo", C_MOVE}, {"lineTo", C_LINE}, {"quadraticCurveTo", C_QUAD}, {"bezierCurveTo", C_CUBIC}, {"arc", C_ARC}, {"arcTo", C_ARCTO}, {"rect", C_RECT}, {"roundedRect", C_RRECT}, {"ellipse", C_ELLIPSE}, {"closePath", C_CLOSE},
    {"fill", C_FILL}, {"stroke", C_STROKE}, {"clip", C_CLIP}, {"fillRect", C_FILLRECT}, {"strokeRect", C_STROKERECT}, {"clearRect", C_CLEARRECT}, {"save", C_SAVE}, {"restore", C_RESTORE}, {"translate", C_TRANSLATE}, {"scale", C_SCALE}, {"rotate", C_ROTATE}, {"shear", C_SHEAR},
    {"setTransform", C_SETTR}, {"transform", C_TR}, {"resetTransform", C_RESETTR}, {"reset", C_RESET}, {"createLinearGradient", C_LINEAR}, {"createRadialGradient", C_RADIAL}, {"createConicalGradient", C_CONIC}, {"createPattern", C_PATTERN}, {"fillText", C_FILLTEXT}, {"strokeText", C_STROKETEXT},
    {"measureText", C_MEASURE}, {"drawImage", C_DRAWIMG}, {"getImageData", C_GETDATA}, {"putImageData", C_PUTDATA}, {"createImageData", C_NEWDATA}, {"setLineDash", C_SETDASH}, {"getLineDash", C_GETDASH}, {"isPointInPath", C_INPATH}};
static void grad_fin(JSRuntime* r, JSValueConst v) {
	CGrad* g = JS_GetOpaque(v, cls_grad);
	if (!g) return;
	tex_unref(g->pattern);
	vec_free(&g->s);
	free(g);
}
static void classes(void) {
	if (cls_ctx && JS_IsRegisteredClass(rt, cls_ctx)) return;
	if (!cls_ctx) JS_NewClassID(rt, &cls_ctx), JS_NewClassID(rt, &cls_grad);
	JS_NewClass(rt, cls_ctx, &(JSClassDef) {.class_name = "Context2D"});
	JS_NewClass(rt, cls_grad, &(JSClassDef) {.class_name = "CanvasGradient", .finalizer = grad_fin});
	JSValue p = JS_NewObject(js), g = JS_NewObject(js);
	for (int i = 0; i < LEN(calls); i++) js_set(p, calls[i].n, JS_NewCFunctionMagic(js, ctx_call, calls[i].n, 0, JS_CFUNC_generic_magic, calls[i].call));
	js_set(g, "addColorStop", JS_NewCFunction(js, grad_stop, "addColorStop", 2));
	JS_SetClassProto(js, cls_ctx, p);
	JS_SetClassProto(js, cls_grad, g);
}

// ---- Canvas ------------------------------------------------------------------------------------------------------------------------
static JSValue context_of(Canvas* c) {
	if (JS_IsUndefined(c->ctx)) {
		classes();
		c->ctx = JS_NewObjectClass(js, (int) cls_ctx);
		JS_SetOpaque(c->ctx, c);
		js_set(c->ctx, "canvas", obj_js(&c->it.o));
		defaults(c);
		slot_notify(&c->it.o, CV_CTX);
	}
	return JS_DupValue(js, c->ctx);
}
static JSValue m_context(QObj* o, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	bool ok = !strcasecmp(s, "2d");
	free(s);
	return ok ? context_of((Canvas*) o) : JS_NULL;
}
static JSValue ctx_get(QObj* o, int slot) {
	slot_get(o, slot);
	Canvas* c = (Canvas*) o;
	return JS_IsUndefined(c->ctx) && !str_len(o->v[CV_CTXTYPE].s) ? JS_NULL : context_of(c);
}
static void request(Canvas* c) {
	c->want = true;
	item_polish(&c->it);
}
static void canvas_polish(Item* it) {
	Canvas* c = (Canvas*) it;
	if (!it->o.v[CV_AVAILABLE].b || !item_visible(it) || item_w(it) <= 0 || item_h(it) <= 0) return;
	if (!JS_IsNull(c->frame) && !JS_IsUndefined(c->frame)) {
		JSValue f = c->frame, t = JS_NewFloat64(js, now_ms());
		c->frame = JS_UNDEFINED;
		JSValueConst a = t;
		JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 1, &a));
		JS_FreeValue(js, f);
		if (!obj_alive(&it->o)) return;
	}
	if (!c->want || !ready(c)) return;
	c->want = false;
	JSValue r = js_make_rect(0, 0, item_w(it), item_h(it));
	JSValueConst a = r;
	emit(&it->o, c->s_paint, 1, &a);
	JS_FreeValue(js, r);
	if (!obj_alive(&it->o)) return;
	emit0(&it->o, c->s_painted);
	if (obj_alive(&it->o)) item_update(it);
}
static void canvas_geom(Item* it, RectF old) {
	if (old.w != (float) item_w(it) || old.h != (float) item_h(it)) request((Canvas*) it);
}
static void canvas_visible(Item* it) {
	if (item_visible(it) && ((Canvas*) it)->want) item_polish(it);
}
static void canvas_window(Item* it) {
	bool on = item_win(it) != NULL;
	if (it->o.v[CV_AVAILABLE].b != on) set_bool(&it->o, CV_AVAILABLE, on);
	if (on && obj_alive(&it->o)) request((Canvas*) it);
}
static void canvas_paint(Item* it, Paint* p) {
	Canvas* c = (Canvas*) it;
	if (c->scale != p->scale) request(c); // the window moved to another screen
	flush(c);
	if (c->tex) dl_image(p->l, c->tex, (RectF) {0, 0, (float) c->w, (float) c->h}, (RectF) {0, 0, (float) c->w / c->scale, (float) c->h / c->scale}, p->alpha, FILTER_LINEAR);
}
static const ItemVt canvas_vt = {.paint = canvas_paint, .polish = canvas_polish, .geom = canvas_geom, .visible = canvas_visible, .window = canvas_window};
static void canvas_init(QObj* o) {
	Canvas* c = (Canvas*) o;
	c->it.vt = &canvas_vt;
	c->ctx = c->frame = JS_UNDEFINED;
	c->l = dl_new();
	c->path = path_new();
	c->want = true;
	c->s_paint = sig_find(o, "paint"), c->s_painted = sig_find(o, "painted"), c->s_loaded = sig_find(o, "imageLoaded");
	state_push(c, false);
}
static void canvas_complete(QObj* o) { canvas_window((Item*) o); }
static void img_drop(Img* i) {
	if (i->req) img_cancel(i->req);
	tex_unref(i->tex);
	free(i->url);
	free(i);
}
static void canvas_destroy(QObj* o) {
	Canvas* c = (Canvas*) o;
	if (!JS_IsUndefined(c->ctx)) JS_SetOpaque(c->ctx, NULL);
	JS_FreeValue(js, c->ctx);
	JS_FreeValue(js, c->frame);
	c->ctx = c->frame = JS_UNDEFINED;
	while (c->st) state_pop(c);
	dl_free(c->l);
	path_unref(c->path);
	tex_unref(c->tex);
	while (c->imgs) {
		Img* i = c->imgs;
		c->imgs = i->next;
		img_drop(i);
	}
}
static JSValue m_request(QObj* o, int argc, JSValueConst* argv) {
	request((Canvas*) o);
	return JS_UNDEFINED;
}
static JSValue m_frame(QObj* o, int argc, JSValueConst* argv) {
	Canvas* c = (Canvas*) o;
	JS_FreeValue(js, c->frame);
	c->frame = JS_DupValue(js, ARG(0));
	item_polish(&c->it);
	item_update(&c->it);
	return JS_NewInt32(js, ++c->frame_id);
}
static JSValue m_noframe(QObj* o, int argc, JSValueConst* argv) {
	Canvas* c = (Canvas*) o;
	if (js_int(ARG(0)) == c->frame_id) {
		JS_FreeValue(js, c->frame);
		c->frame = JS_UNDEFINED;
	}
	return JS_UNDEFINED;
}
static JSValue m_load(QObj* o, int argc, JSValueConst* argv) {
	Canvas* c = (Canvas*) o;
	char* u = full_url(c, ARG(0));
	if (img_find(c, u)) {
		free(u);
		return JS_UNDEFINED;
	}
	Img* i = xcalloc(1, sizeof *i);
	i->url = u;
	i->owner = c;
	i->next = c->imgs;
	c->imgs = i;
	i->loading = true;
	i->req = img_load(u, 0, 0, true, true, img_done, i);
	i->loading = false;
	if (!i->req) emit0(o, c->s_loaded);
	return JS_UNDEFINED;
}
static JSValue m_unload(QObj* o, int argc, JSValueConst* argv) {
	Canvas* c = (Canvas*) o;
	char* u = full_url(c, ARG(0));
	for (Img** p = &c->imgs; *p; p = &(*p)->next)
		if (!strcmp((*p)->url, u)) {
			Img* i = *p;
			*p = i->next;
			img_drop(i);
			break;
		}
	free(u);
	return JS_UNDEFINED;
}
static JSValue img_state(QObj* o, int argc, JSValueConst* argv, int what) {
	char* u = full_url((Canvas*) o, ARG(0));
	Img* i = img_find((Canvas*) o, u);
	free(u);
	return JS_NewBool(js, i && (what == 0 ? i->tex != NULL : what == 1 ? i->req != NULL : i->failed));
}
static JSValue m_loaded(QObj* o, int argc, JSValueConst* argv) { return img_state(o, argc, argv, 0); }
static JSValue m_loading(QObj* o, int argc, JSValueConst* argv) { return img_state(o, argc, argv, 1); }
static JSValue m_failed(QObj* o, int argc, JSValueConst* argv) { return img_state(o, argc, argv, 2); }
static JSValue m_save(QObj* o, int argc, JSValueConst* argv) {
	Canvas* c = (Canvas*) o;
	char *s = js_cstr(ARG(0)), *p = url_to_path(s);
	flush(c);
	bool ok = c->tex && tex_write_png(c->tex, p ? p : s);
	free(p);
	free(s);
	return JS_NewBool(js, ok);
}
static JSValue size_get(QObj* o, int slot) { return js_make_size(slot_get(o, IT_W)->d, slot_get(o, IT_H)->d); }
static const PropDef canvas_props[] = {{CV_AVAILABLE, "available", T_BOOL, PF_RO}, {CV_SIZE, "canvasSize", T_VAR, .js_get = size_get}, {CV_TILE, "tileSize", T_VAR}, {CV_WINDOW, "canvasWindow", T_VAR}, {CV_CTXTYPE, "contextType", T_STR}, {CV_CTX, "context", T_VAR, PF_RO, .js_get = ctx_get}, {CV_STRATEGY, "renderStrategy", T_INT, .def = 1}, {CV_TARGET, "renderTarget", T_INT}};
static const SigDef canvas_sigs[] = {{"paint", "region"}, {"painted", NULL}, {"imageLoaded", NULL}};
static const MethodDef canvas_methods[] = {{"getContext", m_context, 1}, {"requestPaint", m_request, 0}, {"markDirty", m_request, 1}, {"requestAnimationFrame", m_frame, 1}, {"cancelRequestAnimationFrame", m_noframe, 1}, {"loadImage", m_load, 1}, {"unloadImage", m_unload, 1},
    {"isImageLoaded", m_loaded, 1}, {"isImageLoading", m_loading, 1}, {"isImageError", m_failed, 1}, {"save", m_save, 1}};
static const EnumDef canvas_enums[] = {{"Image", 0}, {"FramebufferObject", 1}, {"Immediate", 0}, {"Threaded", 1}, {"Cooperative", 2}};
static TypeDef t_canvas = {.name = "Canvas", .module = "QtQuick", .super = &t_item, .size = sizeof(Canvas), .nslots = CV_NSLOTS, PROPS(canvas_props), SIGS(canvas_sigs), METHODS(canvas_methods), ENUMS(canvas_enums), .init = canvas_init, .complete = canvas_complete, .destroy = canvas_destroy};
void reg_canvas(void) { type_register(&t_canvas); }
