// widgets: Quickshell.Widgets. The managers that wrap one child item, and the native half of ClippingRectangle.
#include "modules.h"
#include "scene.h"
#include <math.h>

// ---- WrapperManager ------------------------------------------------------------------------------------------
enum { WM_CHILD, WM_WRAPPER, WM_NSLOTS };
typedef struct {
	QObj o;
	QObj* dflt;     // the wrapper's only declared child; holds a reference
	Watch w, kids;
	bool ready, null_child, many;
} Wrap;
static TypeDef t_margin;
static void margin_attach(Wrap* m, Item* child);
static void margin_update(QObj* o);
static bool usable(const QObj* o) { return o && !(o->fl & (OF_DEAD | OF_DESTROYING)); }
static Item* wrap_kid(Wrap* m) {
	QObj* c = slot_obj(&m->o, WM_CHILD);
	return usable(c) ? (Item*) c : NULL;
}
static Item* wrap_item(Wrap* m) {
	QObj* w = m->ready ? slot_obj(&m->o, WM_WRAPPER) : NULL;
	return usable(w) ? (Item*) w : NULL;
}
static void wrap_warn_many(Wrap* m) { warn("%s: Wrapper component cannot have more than one visual child. Remove all additional children, or pick a specific component to wrap using the child property.", slot_obj(&m->o, WM_WRAPPER)->type->name); }
static void wrap_child(Wrap* m, Item* c) {
	QObj* cur = slot_obj(&m->o, WM_CHILD);
	if (c && &c->o == cur) return;
	Item* w = wrap_item(m);
	bool margins = obj_isa(&m->o, &t_margin);
	if (w && usable(cur)) {
		Item* old = (Item*) cur;
		if (old->par == w) item_set_parent(old, NULL, -1);
		if (margins) item_set_pos(old, 0, 0), item_set_size(old, 0, 0);
	}
	m->null_child = !c;
	slot_store(&m->o, WM_CHILD, v_obj(c ? &c->o : NULL));
	if (w) {
		if (c) item_set_parent(c, w, -1);
		if (margins) margin_attach(m, c);
	}
	slot_notify(&m->o, WM_CHILD);
}
static void wrap_reset(Wrap* m) {
	Item* d = usable(m->dflt) ? (Item*) m->dflt : NULL;
	wrap_child(m, wrap_item(m) ? d : NULL);
	if (!d && m->many && wrap_item(m)) wrap_warn_many(m);
	m->null_child = false;
}
static bool wrap_set_child(QObj* o, int slot, const Val* v) {
	if (!v) wrap_reset((Wrap*) o);
	else {
		Item* c = v->o ? as_item(v->o) : NULL;
		if (v->o && !c) return false;
		wrap_child((Wrap*) o, c);
	}
	return true;
}
static bool wrap_set_wrapper(QObj* o, int slot, const Val* v) {
	if (((Wrap*) o)->ready) return warn("Cannot set wrapper after WrapperManager initialization."), true;
	if (v->o && !as_item(v->o)) return false;
	slot_store(o, slot, *v);
	slot_notify(o, slot);
	return true;
}
static void wrap_kids(Watch* w, QObj* o, int slot) { // a destroyed child leaves the wrapper's children
	Wrap* m = (Wrap*) (void*) ((char*) w - offsetof(Wrap, kids));
	QObj* c = m->o.v[WM_CHILD].o;
	if (c && !usable(c)) wrap_reset(m);
}
static void wrap_complete(QObj* o) {
	Wrap* m = (Wrap*) o;
	Item* w = (Item*) slot_obj(o, WM_WRAPPER);
	if (!w && !(w = o->parent ? as_item(o->parent) : NULL)) {
		warn("Parent of WrapperManager is not an Item.");
		return;
	}
	slot_store(o, WM_WRAPPER, v_obj(&w->o));
	m->ready = true;
	Item* c = (Item*) slot_obj(o, WM_CHILD);
	if (w->nch == 1) {
		m->dflt = obj_ref(&w->ch[0]->o);
		if (!c) c = w->ch[0];
	} else if (w->nch) {
		m->many = true;
		if (!c && !m->null_child) wrap_warn_many(m);
	}
	for (int i = w->nch; i-- > 0;)
		if (i < w->nch && w->ch[i] != c) item_set_parent(w->ch[i], NULL, -1);
	watch_add(&m->kids, &w->o, IT_CHILDREN);
	if (c && !m->null_child) {
		slot_store(o, WM_CHILD, v_obj(NULL)); // it was only remembered so far
		wrap_child(m, c);
	} else if (obj_isa(o, &t_margin)) margin_attach(m, NULL);
	slot_notify(o, WM_WRAPPER);
}
static void wrap_init(QObj* o) { ((Wrap*) o)->kids.fn = wrap_kids; }
static void wrap_destroy(QObj* o) {
	Wrap* m = (Wrap*) o;
	watch_clear(&m->w);
	watch_clear(&m->kids);
	if (m->dflt) obj_unref(m->dflt);
	m->dflt = NULL;
}
static const PropDef wrap_props[] = {{WM_CHILD, "child", T_OBJ, PF_RESET, .set = wrap_set_child}, {WM_WRAPPER, "wrapper", T_OBJ, .set = wrap_set_wrapper}};
static TypeDef t_wrap = {.name = "WrapperManager", .module = "Quickshell.Widgets", .size = sizeof(Wrap), .nslots = WM_NSLOTS, PROPS(wrap_props), .init = wrap_init, .complete = wrap_complete, .destroy = wrap_destroy};

// ---- MarginWrapperManager ------------------------------------------------------------------------------------
// The first six slots hold results; what QML assigned to them is in `own`.
enum { MM_TOP = WM_NSLOTS, MM_BOTTOM, MM_LEFT, MM_RIGHT, MM_IW, MM_IH, MM_MARGIN, MM_EXTRA, MM_RESIZE, MM_NSLOTS };
typedef struct { Wrap b; double own[6], ciw, cih; uint8_t has; bool busy, again; } Margin;
static double margin_pick(Margin* m, int slot, double dflt) { return m->has >> (slot - MM_TOP) & 1 ? m->own[slot - MM_TOP] : dflt; }
static void margin_store(QObj* o, int slot, double d) { // set_real() would go through margin_set()
	if (o->v[slot].d == d || !usable(o)) return;
	slot_store(o, slot, v_real(d));
	slot_notify(o, slot);
}
static void margin_pass(Margin* m) {
	QObj* o = &m->b.o;
	const Val* v = o->v;
	Item* c = wrap_kid(&m->b);
	if (wrap_item(&m->b) && c) m->ciw = c->o.v[IT_IW].d, m->cih = c->o.v[IT_IH].d; // a removed child's size stays, as upstream
	for (int s = MM_TOP; s <= MM_RIGHT; s++) margin_store(o, s, v[MM_EXTRA].d + margin_pick(m, s, v[MM_MARGIN].d));
	double l = v[MM_LEFT].d, r = v[MM_RIGHT].d, t = v[MM_TOP].d, b = v[MM_BOTTOM].d;
	double iw = margin_pick(m, MM_IW, m->ciw + l + r), ih = margin_pick(m, MM_IH, m->cih + t + b);
	Item* w = wrap_item(&m->b);
	if (w) item_set_implicit(w, iw, ih);
	margin_store(o, MM_IW, iw);
	margin_store(o, MM_IH, ih);
	c = wrap_kid(&m->b);
	if (!(w = wrap_item(&m->b)) || !c) return;
	double ww = item_w(w), wh = item_h(w);
	if (v[MM_RESIZE].b) {
		item_set_pos(c, l, t);
		item_set_size(c, ww - l - r, wh - t - b);
	} else { // the free space is shared in proportion to the margins
		item_set_pos(c, round((ww - m->ciw) * (l + r == 0 ? .5 : l / (l + r))), round((wh - m->cih) * (t + b == 0 ? .5 : t / (t + b))));
		item_set_size(c, m->ciw, m->cih);
	}
}
static void margin_update(QObj* o) {
	Margin* m = (Margin*) o;
	if (m->busy) {
		m->again = true;
		return;
	}
	m->busy = true;
	obj_ref(o);
	int n = 0;
	do m->again = false, margin_pass(m);
	while (usable(o) && m->again && ++n < 8);
	m->busy = false;
	obj_unref(o);
}
static void margin_changed(QObj* o, int slot) { margin_update(o); }
static void margin_watch(Watch* w, QObj* o, int slot) { margin_update((QObj*) (void*) ((char*) w - offsetof(Wrap, w))); }
static void margin_attach(Wrap* m, Item* c) {
	static const int geom[] = {IT_X, IT_Y, IT_W, IT_H};
	watch_clear(&m->w);
	m->w.fn = margin_watch;
	Item* w = wrap_item(m);
	watch_add(&m->w, &w->o, IT_W);
	watch_add(&m->w, &w->o, IT_H);
	if (c) {
		for (size_t i = 0; i < LEN(geom); i++) // the manager decides the geometry from here on
			if (slot_has_binding(&c->o, geom[i])) set_slot_js(&c->o, geom[i], JS_NewFloat64(js, c->o.v[geom[i]].d), true);
		watch_add(&m->w, &c->o, IT_IW);
		watch_add(&m->w, &c->o, IT_IH);
	}
	margin_update(&m->o);
}
static bool margin_set(QObj* o, int slot, const Val* v) {
	Margin* m = (Margin*) o;
	int i = slot - MM_TOP;
	if (v) m->own[i] = v->d, m->has |= (uint8_t) (1 << i);
	else m->has &= (uint8_t) ~(1 << i);
	margin_update(o);
	return true;
}
#define OWN(s, n) {s, n, T_REAL, PF_RESET, .set = margin_set}
static const PropDef margin_props[] = {OWN(MM_TOP, "topMargin"), OWN(MM_BOTTOM, "bottomMargin"), OWN(MM_LEFT, "leftMargin"), OWN(MM_RIGHT, "rightMargin"), OWN(MM_IW, "implicitWidth"), OWN(MM_IH, "implicitHeight"),
    {MM_MARGIN, "margin", T_REAL, .changed = margin_changed}, {MM_EXTRA, "extraMargin", T_REAL, .changed = margin_changed}, {MM_RESIZE, "resizeChild", T_BOOL, .def = 1, .changed = margin_changed}};
static TypeDef t_margin = {.name = "MarginWrapperManager", .module = "Quickshell.Widgets", .super = &t_wrap, .size = sizeof(Margin), .nslots = MM_NSLOTS, PROPS(margin_props)};

// ---- ClipArea: ClippingRectangle without its content item ----------------------------------------------------------
enum { CA_COLOR = ITEM_NSLOTS, CA_RADIUS, CA_TL, CA_TR, CA_BR, CA_BL, CA_BW, CA_BC, CA_BA, CA_UNDER, CA_IW, CA_IH, CA_NSLOTS };
typedef struct { Item it; struct { const Paint* p; float alpha; bool layer; } open[8]; int nopen; } ClipArea; // one entry per paint in progress
static bool clip_shape(Item* it, Paint* p, RectF* r, float rad[4]) {
	const Val* v = it->o.v;
	*r = (RectF) {0, 0, (float) item_w(it), (float) item_h(it)};
	bool round = false;
	for (int i = 0; i < 4; i++) {
		double q = v[CA_TL + i].d < 0 ? v[CA_RADIUS].d : v[CA_TL + i].d;
		rad[i] = (float) CLAMP(q, 0, MIN(r->w, r->h) / 2);
		round |= rad[i] > 0;
	}
	if (!round) *r = snap_rect(p, *r);
	return round;
}
static void clip_paint(Item* it, Paint* p) {
	ClipArea* a = (ClipArea*) it;
	const Val* v = it->o.v;
	RectF r;
	float rad[4], bw = (float) MAX(v[CA_BW].i, 0);
	if (a->nopen == (int) LEN(a->open) || item_w(it) <= 0 || item_h(it) <= 0) return;
	bool round = clip_shape(it, p, &r, rad);
	if (bw > 0 && !v[CA_UNDER].b) {
		r = (RectF) {r.x + bw, r.y + bw, MAX(r.w - 2 * bw, 0), MAX(r.h - 2 * bw, 0)};
		for (int i = 0; i < 4; i++) rad[i] = MAX(rad[i] - bw, 0);
	}
	// Background and content are blended first and cut once: cut one by one, the background would show at the corners.
	bool layer = round || p->alpha < 1;
	dl_push_clip(p->l, r, round ? rad : NULL);
	if (layer) dl_push_layer(p->l, r, MIN(p->alpha, .9995f), NULL); // the backends dissolve a layer with opacity 1 and no effect
	a->open[a->nopen].p = p, a->open[a->nopen].alpha = p->alpha, a->open[a->nopen++].layer = layer;
	if (layer) p->alpha = 1;
	uint32_t c = fade(v[CA_COLOR].c, p->alpha);
	if (c >> 24) dl_rrect(p->l, r, NULL, c, NULL, 0, 0);
}
static void clip_paint_over(Item* it, Paint* p) {
	ClipArea* a = (ClipArea*) it;
	if (!a->nopen || a->open[a->nopen - 1].p != p) return; // paint() was skipped
	a->nopen--;
	if (a->open[a->nopen].layer) dl_pop_layer(p->l);
	dl_pop_clip(p->l);
	p->alpha = a->open[a->nopen].alpha;
	RectF r;
	float rad[4], bw = (float) it->o.v[CA_BW].i;
	uint32_t c = fade(it->o.v[CA_BC].c, p->alpha);
	bool round = clip_shape(it, p, &r, rad);
	if (bw > 0 && c >> 24) dl_rrect(p->l, r, round ? rad : NULL, 0, NULL, bw, c);
}
static const ItemVt clip_vt = {.paint = clip_paint, .paint_over = clip_paint_over};
static void clip_init(QObj* o) {
	((Item*) o)->vt = &clip_vt;
	o->v[IT_CLIP].b = true; // also skips the whole subtree when the rectangle is out of sight
}
static void clip_look(QObj* o, int slot) { item_update((Item*) o); }
static void clip_radius(QObj* o, int slot) {
	for (int i = CA_TL; i <= CA_BL; i++)
		if (o->v[i].d < 0) slot_notify(o, i);
	item_update((Item*) o);
}
static JSValue clip_corner(QObj* o, int slot) { return JS_NewNumber(js, o->v[slot].d < 0 ? o->v[CA_RADIUS].d : o->v[slot].d); }
static bool clip_set_corner(QObj* o, int slot, const Val* v) {
	double d = v ? v->d : -1;
	if (o->v[slot].d == d) return true;
	o->v[slot].d = d;
	slot_notify(o, slot);
	item_update((Item*) o);
	return true;
}
static void clip_implicit(QObj* o, int slot) { item_set_implicit((Item*) o, o->v[CA_IW].d, o->v[CA_IH].d); }
#define CORNER(s, n) {s, n, T_REAL, PF_RESET, .def = -1, .set = clip_set_corner, .js_get = clip_corner}
static const PropDef clip_props[] = {{CA_COLOR, "color", T_COLOR, .def = 0xffffffff, .changed = clip_look}, {CA_RADIUS, "radius", T_REAL, .changed = clip_radius},
    CORNER(CA_TL, "topLeftRadius"), CORNER(CA_TR, "topRightRadius"), CORNER(CA_BR, "bottomRightRadius"), CORNER(CA_BL, "bottomLeftRadius"),
    {CA_BW, "border.width", T_INT, .changed = clip_look}, {CA_BC, "border.color", T_COLOR, .def = 0xff000000, .changed = clip_look}, {CA_BA, "border.pixelAligned", T_BOOL, .def = 1},
    {CA_UNDER, "contentUnderBorder", T_BOOL, .changed = clip_look},
    // ClippingWrapperRectangle hides implicitWidth and implicitHeight behind its own: these reach the item's
    {CA_IW, "__implicitWidth", T_REAL, .changed = clip_implicit}, {CA_IH, "__implicitHeight", T_REAL, .changed = clip_implicit}};
static TypeDef t_clip = {.name = "ClipArea", .module = "Quickshell.Widgets.Native", .super = &t_item, .size = sizeof(ClipArea), .nslots = CA_NSLOTS, PROPS(clip_props), .init = clip_init};

void reg_widgets(void) {
	type_register(&t_wrap);
	type_register(&t_margin);
	type_register(&t_clip);
}
