// effects: QtQuick.Effects, Qt5Compat.GraphicalEffects, ShaderEffectSource and layer.effect.
//
// An effect paints its source item's contents again, inside a display-list layer that carries the effect.
// What a layer cannot express (masks, recolouring) goes through a rendered image, redone only when the
// source's display list changed.
#include "scene.h"
#include "modules.h"
#include "loop.h"
#include <math.h>

static int depth; // effects whose sources contain each other
typedef struct { DList* l; Tex *raw, *tex; int w, h; float scale; uint64_t key; } Shot; // picture of an item
static void shot_free(Shot* s) {
	if (s->l) dl_free(s->l);
	tex_unref(s->raw);
	tex_unref(s->tex);
	*s = (Shot) {0};
}
static float mat_scale(Mat m) { return MAX(hypotf(m.a, m.b), hypotf(m.c, m.d)); }
static void contents(Item* src, DList* l, Mat m, float alpha, float scale, RectF clip) {
	Paint p = {.l = l, .m = m, .alpha = alpha, .scale = scale, .clip = clip};
	item_paint_contents(src, &p);
	dl_set_matrix(l, m);
}
// Renders `src` at `scale`. `key` stands for the parameters of `edit`, which turns raw pixels into the result.
static Tex* shot_take(Shot* s, Item* src, float scale, uint64_t key, void (*edit)(uint32_t* px, size_t n, const void* ud), const void* ud) {
	int w = (int) ceilf((float) item_w(src) * scale - .01f), h = (int) ceilf((float) item_h(src) * scale - .01f);
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return NULL;
	DList* l = dl_new();
	contents(src, l, mat_id(), 1, scale, (RectF) {0, 0, (float) item_w(src), (float) item_h(src)});
	bool same = s->l && s->w == w && s->h == h && s->scale == scale && dl_equal(l, s->l);
	if (same) dl_free(l);
	else {
		shot_free(s);
		*s = (Shot) {.l = l, .w = w, .h = h, .scale = scale, .raw = cpu_render_tex(l, w, h, scale)};
	}
	if (!s->raw) return NULL;
	if (!s->tex || s->key != key) {
		tex_unref(s->tex);
		s->tex = tex_new(w, h, TEX_ARGB);
		s->key = key;
		if (s->tex) {
			memcpy(s->tex->px, s->raw->px, (size_t) s->raw->stride * (size_t) h);
			if (edit) edit((uint32_t*) (void*) s->tex->px, (size_t) w * (size_t) h, ud);
		}
	}
	return s->tex;
}
static uint64_t hash_bytes(const void* p, size_t n) {
	uint64_t h = 1469598103934665603u;
	for (const uint8_t* b = p; n--; b++) h = (h ^ *b) * 1099511628211u;
	return h;
}
static uint32_t clamp8(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (uint32_t) (v + .5f); }

// ---- The source of an effect: an item, or a ShaderEffectSource standing for one -----------------------------
enum { SS_ITEM = ITEM_NSLOTS, SS_HIDE, SS_LIVE, SS_RECURSIVE, SS_RECT, SS_TEXSIZE, SS_WRAP, SS_FORMAT, SS_MIPMAP, SS_SAMPLES, SS_MIRROR, SS_NSLOTS };
typedef struct { Item it; Item* hiding; } Source;
static TypeDef t_source;
static Item* source_item(QObj* o, int slot) {
	QObj* s = slot_obj(o, slot);
	return s ? as_item(s) : NULL;
}
static Item* painted_source(QObj* o, int slot) {
	Item* s = source_item(o, slot);
	return s == (Item*) o ? NULL : s;
}
static bool stretch(Item* src, Mat m, RectF dst, Mat* out) { // maps the source's own rectangle onto dst
	float w = (float) item_w(src), h = (float) item_h(src);
	if (w <= 0 || h <= 0) return false;
	*out = mat_mul(m, (Mat) {dst.w / w, 0, 0, dst.h / h, dst.x, dst.y});
	return true;
}
static RectF grown(RectF r, float d) { return (RectF) {r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d}; }
// Paints `src` over `self` through `fx`.
static void through(Item* self, Paint* p, Item* src, const LayerFx* fx) {
	RectF r = {0, 0, (float) item_w(self), (float) item_h(self)};
	Mat m;
	if (!src || depth >= 6 || r.w <= 0 || r.h <= 0 || !stretch(src, p->m, r, &m)) return;
	float reach = fx ? 3 * (fx->blur + (fx->shadow ? fx->shadow_blur : 0)) + (fx->shadow ? fabsf(fx->shadow_x) + fabsf(fx->shadow_y) : 0) : 0;
	depth++;
	dl_push_layer(p->l, r, p->alpha, fx);
	contents(src, p->l, m, 1, p->scale, grown(p->clip, reach * mat_scale(p->m)));
	dl_set_matrix(p->l, p->m);
	dl_pop_layer(p->l);
	depth--;
}
static void through_shot(Item* self, Paint* p, Item* src, Shot* s, const void* key, size_t nkey, void (*edit)(uint32_t*, size_t, const void*)) {
	if (!src || depth >= 6) return;
	depth++;
	Tex* t = shot_take(s, src, p->scale * mat_scale(p->m), hash_bytes(key, nkey), edit, key);
	depth--;
	if (t) dl_image(p->l, t, (RectF) {0, 0, (float) t->w, (float) t->h}, (RectF) {0, 0, (float) item_w(self), (float) item_h(self)}, p->alpha, FILTER_LINEAR);
}
static void look(QObj* o, int slot) { item_update((Item*) o); }
#define P(sl, n, t, ...) {sl, n, t, .changed = look, ##__VA_ARGS__}

// ---- MultiEffect --------------------------------------------------------------------------------------------
enum { ME_SOURCE = ITEM_NSLOTS, ME_AUTOPAD, ME_PADDING, ME_BRIGHT, ME_CONTRAST, ME_SAT, ME_COLORIZE, ME_COLOR, ME_BLUR_ON, ME_BLUR, ME_BLURMAX, ME_BLURMUL, ME_SH_ON, ME_SH_OP, ME_SH_BLUR, ME_SH_X, ME_SH_Y, ME_SH_COLOR, ME_SH_SCALE,
	ME_MASK_ON, ME_MASK, ME_MIN, ME_MAX, ME_SPMIN, ME_SPMAX, ME_INV, ME_ITEMRECT, ME_FRAG, ME_VERT, ME_PROXY, ME_NSLOTS };
typedef struct { Item it; Shot mask, src; } Effect;
static void effect_destroy(QObj* o) {
	Effect* e = (Effect*) o;
	shot_free(&e->mask);
	shot_free(&e->src);
}
static float smooth(float a, float b, float x) {
	if (b <= a) return x > a ? 1 : 0;
	float t = CLAMP((x - a) / (b - a), 0, 1);
	return t * t * (3 - 2 * t);
}
typedef struct { float min, max, spmin, spmax; } MaskCut;
static void mask_edit(uint32_t* px, size_t n, const void* ud) { // Qt's thresholds on the mask's alpha
	const MaskCut* c = ud;
	uint32_t lut[256];
	float lo = c->min * (c->spmin + 1), hi = (1 - c->max) * (c->spmax + 1);
	for (int i = 0; i < 256; i++) {
		float a = (float) i / 255, k = smooth(lo - c->spmin, lo, a);
		if (hi > 0 || c->spmax > 0) k *= smooth(hi - c->spmax, hi, 1 - a);
		lut[i] = clamp8(k * 255) * 0x01010101u;
	}
	for (size_t i = 0; i < n; i++) px[i] = lut[px[i] >> 24];
}
// MultiEffect mixes ever smaller copies of the picture. Seen as a gaussian, its width follows no simple rule:
// these are measured on Qt, for blur * blurMax = 4, 8, ... 64.
static float blur_sigma(double amount, const Val* v) {
	static const float s[] = {.7f, 1.5f, 2.9f, 7.8f, 20.2f};
	float r = (float) (CLAMP(amount, 0, 1) * v[ME_BLURMAX].i), k = 1 + (float) v[ME_BLURMUL].d;
	if (r <= 4) return MAX(r, 0) / 4 * s[0] * k;
	float l = MIN(log2f(r / 4), 3.999f);
	int i = (int) l;
	return s[i] * powf(s[i + 1] / s[i], l - (float) i) * k;
}
static void multi_paint(Item* it, Paint* p) {
	const Val* v = it->o.v;
	Item* src = painted_source(&it->o, ME_SOURCE);
	if (!src) return;
	LayerFx f = {.brightness = (float) v[ME_BRIGHT].d, .contrast = (float) v[ME_CONTRAST].d, .saturation = (float) v[ME_SAT].d, .colorize = (float) v[ME_COLORIZE].d, .colorize_color = v[ME_COLOR].c};
	if (v[ME_BLUR_ON].b) f.blur = blur_sigma(v[ME_BLUR].d, v);
	if (v[ME_SH_ON].b) {
		f.shadow = true;
		f.shadow_x = (float) v[ME_SH_X].d, f.shadow_y = (float) v[ME_SH_Y].d;
		f.shadow_blur = blur_sigma(v[ME_SH_BLUR].d, v);
		f.shadow_opacity = (float) v[ME_SH_OP].d;
		f.shadow_scale = (float) v[ME_SH_SCALE].d;
		f.shadow_color = v[ME_SH_COLOR].c;
	}
	Item* m = v[ME_MASK_ON].b ? painted_source(&it->o, ME_MASK) : NULL;
	if (m && depth < 6) {
		MaskCut c = {(float) v[ME_MIN].d, (float) v[ME_MAX].d, (float) v[ME_SPMIN].d, (float) v[ME_SPMAX].d};
		depth++;
		f.mask = shot_take(&((Effect*) it)->mask, m, p->scale * mat_scale(p->m), hash_bytes(&c, sizeof c), mask_edit, &c);
		depth--;
		f.mask_inverted = v[ME_INV].b;
	}
	through(it, p, src, &f);
}
static const ItemVt multi_vt = {.paint = multi_paint};
static void multi_init(QObj* o) { ((Item*) o)->vt = &multi_vt; }
static JSValue multi_rect(QObj* o, int slot) { return js_make_rect(0, 0, slot_get(o, IT_W)->d, slot_get(o, IT_H)->d); }
static const PropDef multi_props[] = {
    P(ME_SOURCE, "source", T_OBJ), {ME_AUTOPAD, "autoPaddingEnabled", T_BOOL, .def = 1}, {ME_PADDING, "paddingRect", T_VAR}, P(ME_BRIGHT, "brightness", T_REAL), P(ME_CONTRAST, "contrast", T_REAL), P(ME_SAT, "saturation", T_REAL),
    P(ME_COLORIZE, "colorization", T_REAL), P(ME_COLOR, "colorizationColor", T_COLOR, .def = 0xffff0000), P(ME_BLUR_ON, "blurEnabled", T_BOOL), P(ME_BLUR, "blur", T_REAL), P(ME_BLURMAX, "blurMax", T_INT, .def = 32), P(ME_BLURMUL, "blurMultiplier", T_REAL),
    P(ME_SH_ON, "shadowEnabled", T_BOOL), P(ME_SH_OP, "shadowOpacity", T_REAL, .def = 1), P(ME_SH_BLUR, "shadowBlur", T_REAL, .def = 1), P(ME_SH_X, "shadowHorizontalOffset", T_REAL), P(ME_SH_Y, "shadowVerticalOffset", T_REAL),
    P(ME_SH_COLOR, "shadowColor", T_COLOR, .def = 0xff000000), P(ME_SH_SCALE, "shadowScale", T_REAL, .def = 1), P(ME_MASK_ON, "maskEnabled", T_BOOL), P(ME_MASK, "maskSource", T_OBJ), P(ME_MIN, "maskThresholdMin", T_REAL), P(ME_MAX, "maskThresholdMax", T_REAL, .def = 1),
    P(ME_SPMIN, "maskSpreadAtMin", T_REAL), P(ME_SPMAX, "maskSpreadAtMax", T_REAL), P(ME_INV, "maskInverted", T_BOOL), {ME_ITEMRECT, "itemRect", T_VAR, PF_RO, .js_get = multi_rect}, {ME_FRAG, "fragmentShader", T_STR, PF_RO}, {ME_VERT, "vertexShader", T_STR, PF_RO}, {ME_PROXY, "hasProxySource", T_BOOL, PF_RO}};
static TypeDef t_multi = {.name = "MultiEffect", .module = "QtQuick.Effects", .super = &t_item, .size = sizeof(Effect), .nslots = ME_NSLOTS, PROPS(multi_props), .init = multi_init, .destroy = effect_destroy};

// RectangularShadow and RectangularGlow: a blurred rounded rectangle.
enum { RS_OX = ITEM_NSLOTS, RS_OY, RS_COLOR, RS_BLUR, RS_RADIUS, RS_TL, RS_TR, RS_BL, RS_BR, RS_SPREAD, RS_CACHED, RS_NSLOTS };
static void soft_rect(Item* it, Paint* p, float dx, float dy, float grow, float sigma, uint32_t color, const float radii[4]) {
	RectF r = grown((RectF) {dx, dy, (float) item_w(it), (float) item_h(it)}, grow);
	if (r.w <= 0 || r.h <= 0 || !(color >> 24)) return;
	float rad[4], mx = MIN(r.w, r.h) / 2;
	for (int i = 0; i < 4; i++) rad[i] = CLAMP(radii[i] + grow, 0, mx);
	if (sigma > .3f) dl_push_layer(p->l, r, p->alpha, &(LayerFx) {.blur = sigma});
	dl_rrect(p->l, r, rad, sigma > .3f ? color : fade(color, p->alpha), NULL, 0, 0);
	if (sigma > .3f) dl_pop_layer(p->l);
}
static void rshadow_paint(Item* it, Paint* p) {
	const Val* v = it->o.v;
	float rad[4];
	static const int sl[4] = {RS_TL, RS_TR, RS_BR, RS_BL};
	for (int i = 0; i < 4; i++) rad[i] = (float) (v[sl[i]].d < 0 ? v[RS_RADIUS].d : v[sl[i]].d);
	soft_rect(it, p, (float) v[RS_OX].d, (float) v[RS_OY].d, (float) v[RS_SPREAD].d, (float) v[RS_BLUR].d * .41f, v[RS_COLOR].c, rad);
}
static const ItemVt rshadow_vt = {.paint = rshadow_paint};
static void rshadow_init(QObj* o) { ((Item*) o)->vt = &rshadow_vt; }
static const PropDef rshadow_props[] = {P(RS_OX, "offset.x", T_REAL), P(RS_OY, "offset.y", T_REAL), P(RS_COLOR, "color", T_COLOR, .def = 0xff000000), P(RS_BLUR, "blur", T_REAL, .def = 10), P(RS_RADIUS, "radius", T_REAL), P(RS_TL, "topLeftRadius", T_REAL, .def = -1), P(RS_TR, "topRightRadius", T_REAL, .def = -1),
    P(RS_BL, "bottomLeftRadius", T_REAL, .def = -1), P(RS_BR, "bottomRightRadius", T_REAL, .def = -1), P(RS_SPREAD, "spread", T_REAL), {RS_CACHED, "cached", T_BOOL}};
static TypeDef t_rshadow = {.name = "RectangularShadow", .module = "QtQuick.Effects", .super = &t_item, .size = sizeof(Item), .nslots = RS_NSLOTS, PROPS(rshadow_props), .init = rshadow_init};

// ---- Qt5Compat.GraphicalEffects ---------------------------------------------------------------------------------
#define COMPAT "Qt5Compat.GraphicalEffects"
enum { GE_SOURCE = ITEM_NSLOTS, GE_CACHED, GE_A, GE_B, GE_C, GE_D, GE_E, GE_F, GE_G, GE_H, GE_NSLOTS };
#define GE_BASE P(GE_SOURCE, "source", T_OBJ), {GE_CACHED, "cached", T_BOOL}
#define GAUSS(r) (((float) (r) + 1) / 3.3333f) // the deviation Qt derives from a radius
static void nothing_edit(uint32_t* px, size_t n, const void* ud) {}

static void opacitymask_paint(Item* it, Paint* p) {
	Item* m = painted_source(&it->o, GE_A);
	LayerFx f = {.mask_inverted = it->o.v[GE_B].b};
	if (!m || depth >= 6) return;
	depth++;
	f.mask = shot_take(&((Effect*) it)->mask, m, p->scale * mat_scale(p->m), 1, nothing_edit, NULL);
	depth--;
	if (f.mask) through(it, p, painted_source(&it->o, GE_SOURCE), &f);
}
static const PropDef opacitymask_props[] = {GE_BASE, P(GE_A, "maskSource", T_OBJ), P(GE_B, "invert", T_BOOL)};
static void shadow_paint(Item* it, Paint* p) { // DropShadow, Glow
	const Val* v = it->o.v;
	LayerFx f = {.shadow = true, .shadow_blur = GAUSS(v[GE_A].d), .shadow_color = v[GE_C].c, .shadow_opacity = 1, .shadow_x = (float) v[GE_E].d, .shadow_y = (float) v[GE_F].d};
	through(it, p, painted_source(&it->o, GE_SOURCE), &f);
}
static const PropDef dropshadow_props[] = {GE_BASE, P(GE_A, "radius", T_REAL, .def = 4), P(GE_B, "samples", T_INT, .def = 9), P(GE_C, "color", T_COLOR, .def = 0xff000000), P(GE_D, "spread", T_REAL), P(GE_E, "horizontalOffset", T_REAL), P(GE_F, "verticalOffset", T_REAL), {GE_G, "transparentBorder", T_BOOL, .def = 1}};
static const PropDef glow_props[] = {GE_BASE, P(GE_A, "radius", T_REAL, .def = 5), P(GE_B, "samples", T_INT, .def = 11), P(GE_C, "color", T_COLOR, .def = 0xffffffff), P(GE_D, "spread", T_REAL, .def = .5), {GE_G, "transparentBorder", T_BOOL, .def = 1}};
static void blur_paint(Item* it, Paint* p) { // FastBlur, GaussianBlur
	through(it, p, painted_source(&it->o, GE_SOURCE), &(LayerFx) {.blur = it->o.v[GE_A].d > 0 ? GAUSS(it->o.v[GE_A].d) : 0});
}
static const PropDef blur_props[] = {GE_BASE, P(GE_A, "radius", T_REAL), P(GE_B, "samples", T_INT, .def = 9), {GE_C, "transparentBorder", T_BOOL}, {GE_D, "deviation", T_REAL}};
static void overlay_edit(uint32_t* px, size_t n, const void* ud) {
	uint32_t c = *(const uint32_t*) ud, ca = c >> 24;
	for (size_t i = 0; i < n; i++) {
		uint32_t a = px[i] >> 24, r = a << 24;
		for (int k = 0; k < 24; k += 8) r |= ((px[i] >> k & 255) * (255 - ca) + (c >> k & 255) * a * ca / 255 + 127) / 255 << k;
		px[i] = r;
	}
}
static void overlay_paint(Item* it, Paint* p) {
	uint32_t c = it->o.v[GE_A].c;
	through_shot(it, p, painted_source(&it->o, GE_SOURCE), &((Effect*) it)->src, &c, sizeof c, overlay_edit);
}
static const PropDef overlay_props[] = {GE_BASE, P(GE_A, "color", T_COLOR, .def = 0)};

typedef struct { float h, s, l; int mode; } Hsl; // mode 0: shift (HueSaturation), 1: replace (Colorize), 2: Desaturate
static float hue1(float p, float q, float t) {
	t -= floorf(t);
	return t < 1.f / 6 ? p + (q - p) * 6 * t : t < .5f ? q : t < 2.f / 3 ? p + (q - p) * (2.f / 3 - t) * 6 : p;
}
static void hsl_edit(uint32_t* px, size_t n, const void* ud) {
	const Hsl* o = ud;
	for (size_t i = 0; i < n; i++) {
		uint32_t a = px[i] >> 24;
		if (!a) continue;
		float k = 1 / (float) a, r = (float) (px[i] >> 16 & 255) * k, g = (float) (px[i] >> 8 & 255) * k, b = (float) (px[i] & 255) * k;
		float mx = MAX(r, MAX(g, b)), mn = MIN(r, MIN(g, b)), l = (mx + mn) / 2, d = mx - mn, h = 0, s = 0;
		if (o->mode == 2) {
			r += (l - r) * o->s, g += (l - g) * o->s, b += (l - b) * o->s;
		} else {
			if (d > 0) {
				s = l > .5f ? d / (2 - mx - mn) : d / (mx + mn);
				h = (mx == r ? (g - b) / d : mx == g ? 2 + (b - r) / d : 4 + (r - g) / d) / 6;
			}
			if (o->mode == 1) h = o->h, s = o->s, l = (r * .2126f + g * .7152f + b * .0722f);
			else h += o->h, s = CLAMP(s * (1 + o->s), 0, 1);
			l = CLAMP(o->l > 0 ? l + (1 - l) * o->l : l * (1 + o->l), 0, 1);
			float q = l < .5f ? l * (1 + s) : l + s - l * s, pp = 2 * l - q;
			r = hue1(pp, q, h + 1.f / 3), g = hue1(pp, q, h), b = hue1(pp, q, h - 1.f / 3);
		}
		float m = (float) a;
		px[i] = a << 24 | MIN(a, clamp8(r * m)) << 16 | MIN(a, clamp8(g * m)) << 8 | MIN(a, clamp8(b * m));
	}
}
static void hsl_paint(Item* it, Paint* p, int mode) {
	const Val* v = it->o.v;
	Hsl o = {(float) v[GE_A].d, (float) v[GE_B].d, (float) v[GE_C].d, mode};
	through_shot(it, p, painted_source(&it->o, GE_SOURCE), &((Effect*) it)->src, &o, sizeof o, hsl_edit);
}
static void huesat_paint(Item* it, Paint* p) { hsl_paint(it, p, 0); }
static void colorize_paint(Item* it, Paint* p) { hsl_paint(it, p, 1); }
static void desat_paint(Item* it, Paint* p) { hsl_paint(it, p, 2); }
static const PropDef huesat_props[] = {GE_BASE, P(GE_A, "hue", T_REAL), P(GE_B, "saturation", T_REAL), P(GE_C, "lightness", T_REAL)};
static const PropDef colorize_props[] = {GE_BASE, P(GE_A, "hue", T_REAL), P(GE_B, "saturation", T_REAL, .def = 1), P(GE_C, "lightness", T_REAL)};
static const PropDef desat_props[] = {GE_BASE, P(GE_B, "desaturation", T_REAL)};
static void bricon_paint(Item* it, Paint* p) { through(it, p, painted_source(&it->o, GE_SOURCE), &(LayerFx) {.brightness = (float) it->o.v[GE_A].d, .contrast = (float) it->o.v[GE_B].d}); }
static const PropDef bricon_props[] = {GE_BASE, P(GE_A, "brightness", T_REAL), P(GE_B, "contrast", T_REAL)};
static void rglow_paint(Item* it, Paint* p) {
	const Val* v = it->o.v;
	float r = (float) v[GE_A].d, c = (float) v[GE_D].d, rad[4] = {c, c, c, c};
	soft_rect(it, p, 0, 0, r * (float) v[GE_B].d / 2, r / 2, v[GE_C].c, rad);
}
static const PropDef rglow_props[] = {{GE_SOURCE, "_source", T_OBJ}, {GE_CACHED, "cached", T_BOOL}, P(GE_A, "glowRadius", T_REAL), P(GE_B, "spread", T_REAL), P(GE_C, "color", T_COLOR, .def = 0xffffffff), P(GE_D, "cornerRadius", T_REAL)};

// Gradient items; with a source, its alpha cuts them out.
static void grad_item(Item* it, Paint* p, GradKind kind) {
	const Val* v = it->o.v;
	RectF r = {0, 0, (float) item_w(it), (float) item_h(it)};
	Grad* g = gradient_make(slot_obj(&it->o, GE_A), r);
	if (!g) return;
	gradient_watch(slot_obj(&it->o, GE_A), it);
	if (kind == GRAD_LINEAR) {
		JSValueConst s = val_js(&v[GE_B]), e = val_js(&v[GE_C]);
		g->x0 = (float) js_prop_num(s, "x", 0), g->y0 = (float) js_prop_num(s, "y", 0);
		g->x1 = (float) js_prop_num(e, "x", 0), g->y1 = (float) js_prop_num(e, "y", r.h);
	} else {
		g->kind = kind;
		g->x0 = g->x1 = r.w / 2 + (float) v[GE_D].d, g->y0 = g->y1 = r.h / 2 + (float) v[GE_E].d;
		if (kind == GRAD_CONIC) { // Qt5's runs clockwise from the top
			g->r0 = 90 - (float) v[GE_F].d;
			for (int i = 0; i < g->n; i++) g->s[i].pos = 1 - g->s[i].pos;
			for (int i = 0, j = g->n - 1; i < j; i++, j--) {
				GradStop t = g->s[i];
				g->s[i] = g->s[j], g->s[j] = t;
			}
		} else g->r0 = (float) (v[GE_G].d > 0 ? v[GE_G].d : r.w), g->r1 = 0;
	}
	Item* src = painted_source(&it->o, GE_SOURCE);
	LayerFx f = {0};
	if (src && depth < 6) {
		depth++;
		f.mask = shot_take(&((Effect*) it)->mask, src, p->scale * mat_scale(p->m), 1, nothing_edit, NULL);
		depth--;
	}
	Mat m = p->m;
	float ry = (float) (v[GE_H].d > 0 ? v[GE_H].d : r.h);
	dl_push_layer(p->l, r, p->alpha, f.mask ? &f : NULL);
	if (kind == GRAD_RADIAL && ry != g->r0) { // an ellipse: squash the plane around the centre
		Mat sq = {1, 0, 0, ry / g->r0, 0, g->y0 * (1 - ry / g->r0)};
		dl_set_matrix(p->l, mat_mul(m, sq));
		float k = g->r0 / ry;
		dl_rrect(p->l, (RectF) {0, g->y0 * (1 - k), r.w, r.h * k}, NULL, 0, g, 0, 0);
		dl_set_matrix(p->l, m);
	} else dl_rrect(p->l, r, NULL, 0, g, 0, 0);
	dl_pop_layer(p->l);
	grad_unref(g);
}
static void lgrad_paint(Item* it, Paint* p) { grad_item(it, p, GRAD_LINEAR); }
static void rgrad_paint(Item* it, Paint* p) { grad_item(it, p, GRAD_RADIAL); }
static void cgrad_paint(Item* it, Paint* p) { grad_item(it, p, GRAD_CONIC); }
static const PropDef lgrad_props[] = {GE_BASE, P(GE_A, "gradient", T_OBJ), P(GE_B, "start", T_VAR), P(GE_C, "end", T_VAR)};
static const PropDef rgrad_props[] = {GE_BASE, P(GE_A, "gradient", T_OBJ), P(GE_D, "horizontalOffset", T_REAL), P(GE_E, "verticalOffset", T_REAL), P(GE_F, "angle", T_REAL), P(GE_G, "horizontalRadius", T_REAL), P(GE_H, "verticalRadius", T_REAL)};
static const PropDef cgrad_props[] = {GE_BASE, P(GE_A, "gradient", T_OBJ), P(GE_D, "horizontalOffset", T_REAL), P(GE_E, "verticalOffset", T_REAL), P(GE_F, "angle", T_REAL)};
#define COMPAT_TYPES(X) X(OpacityMask, opacitymask) X(DropShadow, dropshadow) X(Glow, glow) X(FastBlur, blur) X(GaussianBlur, gblur) X(ColorOverlay, overlay) X(HueSaturation, huesat) X(Colorize, colorize) X(Desaturate, desat) \
	X(BrightnessContrast, bricon) X(RectangularGlow, rglow) X(LinearGradient, lgrad) X(RadialGradient, rgrad) X(ConicalGradient, cgrad)
#define dropshadow_paint shadow_paint
#define glow_paint shadow_paint
#define gblur_paint blur_paint
#define gblur_props blur_props
#define X(N, n) \
	static const ItemVt n##_vt = {.paint = n##_paint}; \
	static void n##_init(QObj* o) { ((Item*) o)->vt = &n##_vt; } \
	static TypeDef t_##n = {.name = #N, .module = COMPAT, .super = &t_item, .size = sizeof(Effect), .nslots = GE_NSLOTS, .fl = TF_GAPS, PROPS(n##_props), .init = n##_init, .destroy = effect_destroy};
COMPAT_TYPES(X)
#undef X

// ---- ShaderEffectSource, ShaderEffect ------------------------------------------------------------------------------
static void source_hide(QObj* o, int slot) {
	Source* s = (Source*) o;
	Item* want = o->v[SS_HIDE].b ? painted_source(o, SS_ITEM) : NULL;
	if (want != s->hiding) {
		if (s->hiding) {
			if (obj_alive(&s->hiding->o)) s->hiding->hidden_by--, item_update(s->hiding);
			obj_unref(&s->hiding->o);
		}
		s->hiding = want;
		if (want) obj_ref(&want->o), want->hidden_by++, item_update(want);
	}
	item_update((Item*) o);
}
static void source_destroy(QObj* o) {
	Source* s = (Source*) o;
	if (!s->hiding) return;
	if (obj_alive(&s->hiding->o)) s->hiding->hidden_by--, item_update(s->hiding);
	obj_unref(&s->hiding->o);
}
static void source_paint(Item* it, Paint* p) {
	Item* src = painted_source(&it->o, SS_ITEM);
	RectF r = {0, 0, (float) item_w(it), (float) item_h(it)};
	if (!src || depth >= 6 || r.w <= 0 || r.h <= 0) return;
	JSValueConst q = val_js(&it->o.v[SS_RECT]);
	float x = (float) js_prop_num(q, "x", 0), y = (float) js_prop_num(q, "y", 0), w = (float) js_prop_num(q, "width", 0), h = (float) js_prop_num(q, "height", 0);
	if (w <= 0 || h <= 0) x = y = 0, w = (float) item_w(src), h = (float) item_h(src);
	if (w <= 0 || h <= 0) return;
	Mat m = mat_mul(p->m, (Mat) {r.w / w, 0, 0, r.h / h, -x * r.w / w, -y * r.h / h});
	depth++;
	dl_push_layer(p->l, r, p->alpha, NULL);
	contents(src, p->l, m, 1, p->scale, p->clip);
	dl_set_matrix(p->l, p->m);
	dl_pop_layer(p->l);
	depth--;
}
static const ItemVt source_vt = {.paint = source_paint};
static void source_init(QObj* o) { ((Item*) o)->vt = &source_vt; }
static JSValue source_update(QObj* o, int argc, JSValueConst* argv) {
	item_update((Item*) o);
	return JS_UNDEFINED;
}
static const PropDef source_props[] = {{SS_ITEM, "sourceItem", T_OBJ, .changed = source_hide}, {SS_HIDE, "hideSource", T_BOOL, .changed = source_hide}, {SS_LIVE, "live", T_BOOL, .def = 1}, {SS_RECURSIVE, "recursive", T_BOOL}, P(SS_RECT, "sourceRect", T_VAR), {SS_TEXSIZE, "textureSize", T_VAR},
    {SS_WRAP, "wrapMode", T_INT}, {SS_FORMAT, "format", T_INT, .def = 0x8058}, {SS_MIPMAP, "mipmap", T_BOOL}, {SS_SAMPLES, "samples", T_INT}, {SS_MIRROR, "textureMirroring", T_INT, .def = 2}};
static const MethodDef source_methods[] = {{"scheduleUpdate", source_update, 0}};
static const EnumDef source_enums[] = {{"ClampToEdge", 0}, {"RepeatHorizontally", 1}, {"RepeatVertically", 2}, {"Repeat", 3}, {"RGBA8", 0x8058}, {"RGBA16F", 0x881A}, {"RGBA32F", 0x8814}, {"Alpha", 0x1906}, {"RGB", 0x1907}, {"RGBA", 0x8058}, {"NoMirroring", 0}, {"MirrorHorizontally", 1}, {"MirrorVertically", 2}};
static TypeDef t_source = {.name = "ShaderEffectSource", .module = "QtQuick", .super = &t_item, .size = sizeof(Source), .nslots = SS_NSLOTS, PROPS(source_props), METHODS(source_methods), ENUMS(source_enums), .init = source_init, .destroy = source_destroy};

enum { SE_FRAG = ITEM_NSLOTS, SE_VERT, SE_BLEND, SE_MESH, SE_CULL, SE_STATUS, SE_LOG, SE_ATLAS, SE_NSLOTS };
static void shader_paint(Item* it, Paint* p) { // custom shaders cannot run: show the source as it is
	JSValue s = slot_find(&it->o, "source") >= 0 ? obj_get(&it->o, "source") : JS_UNDEFINED;
	Item* src = as_item(js_obj(s) ?: &it->o);
	JS_FreeValue(js, s);
	if (src && src != it && src->o.type == &t_source) src = painted_source(&src->o, SS_ITEM);
	if (src && src != it) through(it, p, src, NULL);
}
static void shader_set(QObj* o, int slot) {
	static bool told;
	if (!told && str_len(o->v[slot].s)) warn("ShaderEffect: custom shaders are not supported, the source is shown unchanged");
	told = true;
}
static const ItemVt shader_vt = {.paint = shader_paint};
static void shader_init(QObj* o) { ((Item*) o)->vt = &shader_vt; }
static const PropDef shader_props[] = {{SE_FRAG, "fragmentShader", T_URL, .changed = shader_set}, {SE_VERT, "vertexShader", T_URL, .changed = shader_set}, {SE_BLEND, "blending", T_BOOL, .def = 1}, {SE_MESH, "mesh", T_VAR}, {SE_CULL, "cullMode", T_INT}, {SE_STATUS, "status", T_INT, PF_RO, .def = 1}, {SE_LOG, "log", T_STR, PF_RO}, {SE_ATLAS, "supportsAtlasTextures", T_BOOL}};
static const EnumDef shader_enums[] = {{"NoCulling", 0}, {"BackFaceCulling", 1}, {"FrontFaceCulling", 2}, {"Compiled", 0}, {"Uncompiled", 1}, {"Error", 2}};
static TypeDef t_shader = {.name = "ShaderEffect", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = SE_NSLOTS, PROPS(shader_props), ENUMS(shader_enums), .init = shader_init};

// ---- layer.enabled -----------------------------------------------------------------------------------------------------
static bool layer_paint(Item* it, Paint* p) {
	RectF r = {0, 0, (float) item_w(it), (float) item_h(it)};
	if (r.w <= 0 || r.h <= 0) return true;
	QObj* c = slot_obj(&it->o, LY_EFFECT);
	if (!it->layer_fx && c && obj_isa(c, &t_component)) {
		char* e = NULL;
		Component* co = (Component*) c;
		QObj* o = co->comp ? comp_create(co->comp, co->ctx, &it->o, NULL, JS_UNDEFINED, &e) : NULL;
		if (e) warn("layer.effect: %s", e);
		free(e);
		Item* fx = o ? as_item(o) : NULL;
		if (fx) {
			it->layer_fx = obj_ref(o);
			item_attach_layer(it, fx);
			const char* name = str_c(it->o.v[LY_SAMPLER].s);
			obj_set(o, *name ? name : "source", obj_js(&it->o));
		} else if (o) obj_destroy(o);
	}
	Item* fx = it->layer_fx && obj_alive(it->layer_fx) ? (Item*) it->layer_fx : NULL;
	if (fx && depth < 6) {
		if (item_w(fx) != r.w || item_h(fx) != r.h) item_set_size(fx, r.w, r.h);
		Paint q = *p;
		q.alpha *= (float) CLAMP(fx->o.v[IT_OPACITY].d, 0, 1);
		item_paint_contents(fx, &q);
		return true;
	}
	dl_set_matrix(p->l, p->m);
	dl_push_layer(p->l, r, p->alpha, NULL);
	contents(it, p->l, p->m, 1, p->scale, p->clip);
	dl_pop_layer(p->l);
	return true;
}

void reg_effects(void) {
	type_register(&t_multi);
	type_register(&t_rshadow);
	type_register(&t_source);
	type_register(&t_shader);
#define X(N, n) type_register(&t_##n);
	COMPAT_TYPES(X)
#undef X
	hook_layer_paint = layer_paint;
}
