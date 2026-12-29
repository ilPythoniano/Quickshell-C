// item: Item, Rectangle, gradients, transforms, anchors and the painting walk.
#include "scene.h"
#include "loop.h"
#include "modules.h"
#include <math.h>

bool (*hook_layer_paint)(Item* it, Paint* p);
enum { E_L = 1, E_R, E_T, E_B, E_HC, E_VC, E_BL };

// ---- Updates --------------------------------------------------------------------
Item* item_root(Item* it) {
	while (it->par) it = it->par;
	return it;
}
Win* item_win(Item* it) { return it ? item_root(it)->win : NULL; }
void item_update(Item* it) {
	Win* w = item_win(it);
	if (w) win_schedule(w);
}
bool item_visible(const Item* it) { return it->o.v[IT_VISIBLE].b; }

static Vec(Item*) polish_q;
void item_polish(Item* it) {
	if (it->polish || !it->vt || !it->vt->polish || it->o.fl & (OF_DEAD | OF_DESTROYING)) return;
	it->polish = true;
	obj_ref(&it->o);
	vec_push(&polish_q, it);
}
static int polish_at, polish_left; // the next one to do; a handler may ask for the rest while one is being done
static void polish_one(int i) {
	Item* it = polish_q.d[i];
	polish_q.d[i] = NULL;
	if (!it) return;
	it->polish = false;
	if (obj_alive(&it->o) && polish_left-- > 0) it->vt->polish(it);
	if (polish_left == 0) warn("%s: layout does not settle", it->o.type->name);
	obj_unref(&it->o);
}
void scene_polish(void) {
	bool outer = !polish_at;
	if (outer) polish_left = 20000; // layouts feeding back into themselves must not hang the shell
	while (polish_at < polish_q.n) polish_one(polish_at++);
	polish_at = polish_q.n = 0;
}
int item_settle_mark(void) { return polish_q.n; }
void item_settle(Item* top, int from) {
	if (!polish_at) polish_left = 20000;
	for (int i = from; i < polish_q.n; i++) {
		const Item* it = polish_q.d[i];
		while (it && it != top) it = it->par;
		if (it) polish_one(i);
	}
}

// ---- Geometry --------------------------------------------------------------------
static void anchors_apply(Item* it);
static void crect_update(Item* it);

static RectF geom_of(const Item* it) { return (RectF) {(float) it->o.v[IT_X].d, (float) it->o.v[IT_Y].d, (float) item_w(it), (float) item_h(it)}; }
void item_child_changed(Item* it) {
	Item* p = it->par;
	if (p && p->vt && p->vt->child_geom) p->vt->child_geom(p, it);
}
static void geom_changed(Item* it, RectF old, bool size) {
	if (it->o.fl & OF_DEAD) return;
	if (it->vt && it->vt->geom) it->vt->geom(it, old);
	if (it->ato_list.n && !it->in_anchors && size) anchors_apply(it);
	for (int i = 0; i < it->anchored.n; i++) anchors_apply(it->anchored.d[i]);
	if (it->par) {
		if (it->par->crect_used) crect_update(it->par);
		if (size) item_child_changed(it);
	}
	item_update(it);
}
static void pos_changed(QObj* o, int slot) { // the old position is only approximated: users look at sizes
	Item* it = (Item*) o;
	geom_changed(it, geom_of(it), false);
}
static void apply_size(Item* it, double w, double h) {
	QObj* o = &it->o;
	if (isnan(w)) w = 0;
	if (isnan(h)) h = 0;
	bool dw = o->v[IT_W].d != w, dh = o->v[IT_H].d != h;
	if (!dw && !dh) return;
	RectF old = geom_of(it);
	o->v[IT_W].d = w;
	o->v[IT_H].d = h;
	geom_changed(it, old, true); // dependents see both dimensions at once
	if (dw) slot_notify(o, IT_W);
	if (dh && obj_alive(o)) slot_notify(o, IT_H);
}
static bool set_dim(QObj* o, int slot, const Val* v) {
	Item* it = (Item*) o;
	bool w = slot == IT_W;
	*(w ? &it->wset : &it->hset) = v != NULL;
	double d = v ? v->d : o->v[w ? IT_IW : IT_IH].d;
	apply_size(it, w ? d : item_w(it), w ? item_h(it) : d);
	return true;
}
void item_set_size(Item* it, double w, double h) {
	it->wset = it->hset = true;
	apply_size(it, w, h);
}
void item_set_pos(Item* it, double x, double y) {
	set_real(&it->o, IT_X, x);
	if (obj_alive(&it->o)) set_real(&it->o, IT_Y, y);
}
static void implicit_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	if (slot == IT_IW ? !it->wset : !it->hset) apply_size(it, it->wset ? item_w(it) : o->v[IT_IW].d, it->hset ? item_h(it) : o->v[IT_IH].d);
	if (obj_alive(o)) item_child_changed(it);
}
void item_set_implicit(Item* it, double w, double h) {
	QObj* o = &it->o;
	bool dw = o->v[IT_IW].d != w, dh = o->v[IT_IH].d != h;
	if (!dw && !dh) return;
	o->v[IT_IW].d = w;
	o->v[IT_IH].d = h;
	apply_size(it, it->wset ? item_w(it) : w, it->hset ? item_h(it) : h);
	item_child_changed(it);
	if (dw) slot_notify(o, IT_IW);
	if (dh && obj_alive(o)) slot_notify(o, IT_IH);
}

// ---- Anchors ------------------------------------------------------------------------
static void anchors_unbind(Item* it) {
	for (int i = 0; i < it->ato_list.n; i++) {
		Item* t = it->ato_list.d[i];
		for (int k = 0; k < t->anchored.n; k++)
			if (t->anchored.d[k] == it) {
				vec_del(&t->anchored, k);
				break;
			}
	}
	it->ato_list.n = 0;
}
static void anchor_dep(Item* it, QObj* o) {
	Item* t = o && !obj_dying(o) ? as_item(o) : NULL;
	if (!t || obj_dying(&it->o)) return;
	for (int i = 0; i < it->ato_list.n; i++)
		if (it->ato_list.d[i] == t) return;
	vec_push(&it->ato_list, t);
	vec_push(&t->anchored, it);
}
// Odd sizes round up, so centred items land on whole pixels (anchors.alignWhenCentered).
static double half(const Item* it, double v) { return it->o.v[AN_ALIGN].b && (int) v % 2 ? ((int) v + 1) / 2 : v / 2; }
static double line_pos(Item* it, int slot, bool* ok) { // in the coordinates of it's parent
	const Val* v = &it->o.v[slot];
	Item* t = obj_alive(v->o) ? as_item(v->o) : NULL;
	*ok = false;
	if (!t || !v->aux) return 0;
	bool par = t == it->par;
	if (!par && t->par != it->par) return 0;
	*ok = true;
	double x = par ? 0 : t->o.v[IT_X].d, y = par ? 0 : t->o.v[IT_Y].d;
	switch (v->aux) {
	case E_L: return x;
	case E_R: return x + item_w(t);
	case E_HC: return x + half(it, item_w(t));
	case E_T: return y;
	case E_B: return y + item_h(t);
	case E_VC: return y + half(it, item_h(t));
	default: return y + t->o.v[IT_BASELINE].d;
	}
}
static void anchors_apply(Item* it) {
	QObj* o = &it->o;
	if (it->in_anchors || o->fl & (OF_DEAD | OF_DESTROYING) || !(o->fl & OF_COMPLETE)) return;
	it->in_anchors = true;
	Val* v = o->v;
	double m = v[AN_MARGINS].d;
	double lm = it->lm ? v[AN_LM].d : m, rm = it->rm ? v[AN_RM].d : m, tm = it->tm ? v[AN_TM].d : m, bm = it->bm ? v[AN_BM].d : m;
	double x = v[IT_X].d, y = v[IT_Y].d, w = item_w(it), h = item_h(it);
	bool sw = false, sh = false;
	Item *fill = obj_alive(v[AN_FILL].o) ? as_item(v[AN_FILL].o) : NULL, *cen = obj_alive(v[AN_CENTER].o) ? as_item(v[AN_CENTER].o) : NULL;
	if (fill && (fill == it->par || fill->par == it->par)) {
		bool p = fill == it->par;
		x = (p ? 0 : fill->o.v[IT_X].d) + lm;
		y = (p ? 0 : fill->o.v[IT_Y].d) + tm;
		w = item_w(fill) - lm - rm;
		h = item_h(fill) - tm - bm;
		sw = sh = true;
	} else if (cen && (cen == it->par || cen->par == it->par)) {
		bool p = cen == it->par;
		x = (p ? 0 : cen->o.v[IT_X].d) + half(it, item_w(cen)) - half(it, w) + v[AN_HCO].d;
		y = (p ? 0 : cen->o.v[IT_Y].d) + half(it, item_h(cen)) - half(it, h) + v[AN_VCO].d;
	} else {
		bool l, r, t, b, c;
		double lp = line_pos(it, AN_L, &l), rp = line_pos(it, AN_R, &r), cp = line_pos(it, AN_HC, &c);
		if (l && r) x = lp + lm, w = rp - rm - x, sw = true;
		else if (l && c) x = lp + lm, w = (cp + v[AN_HCO].d - x) * 2, sw = true;
		else if (r && c) w = (rp - rm - cp - v[AN_HCO].d) * 2, x = rp - rm - w, sw = true;
		else if (l) x = lp + lm;
		else if (r) x = rp - rm - w;
		else if (c) x = cp + v[AN_HCO].d - half(it, w);
		double tp = line_pos(it, AN_T, &t), bp = line_pos(it, AN_B, &b), vp = line_pos(it, AN_VC, &c);
		bool bl;
		double blp = line_pos(it, AN_BL, &bl);
		if (t && b) y = tp + tm, h = bp - bm - y, sh = true;
		else if (t && c) y = tp + tm, h = (vp + v[AN_VCO].d - y) * 2, sh = true;
		else if (b && c) h = (bp - bm - vp - v[AN_VCO].d) * 2, y = bp - bm - h, sh = true;
		else if (t) y = tp + tm;
		else if (b) y = bp - bm - h;
		else if (c) y = vp + v[AN_VCO].d - half(it, h);
		else if (bl) y = blp + v[AN_BLO].d - v[IT_BASELINE].d;
	}
	if (sw) it->wset = true;
	if (sh) it->hset = true;
	if (sw || sh) apply_size(it, w, h);
	if (obj_alive(o)) item_set_pos(it, x, y);
	it->in_anchors = false;
}
static void anchors_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	switch (slot) {
	case AN_LM: it->lm = true; break;
	case AN_RM: it->rm = true; break;
	case AN_TM: it->tm = true; break;
	case AN_BM: it->bm = true; break;
	}
	if (slot >= AN_L && slot <= AN_CENTER) {
		anchors_unbind(it);
		for (int s = AN_L; s <= AN_CENTER; s++) anchor_dep(it, o->v[s].o);
	}
	anchors_apply(it);
}
static bool set_margin(QObj* o, int slot, const Val* v) { // an explicit 0 still overrides anchors.margins
	Item* it = (Item*) o;
	bool set = v != NULL;
	*(slot == AN_LM ? &it->lm : slot == AN_RM ? &it->rm : slot == AN_TM ? &it->tm : &it->bm) = set;
	double d = set ? v->d : o->v[AN_MARGINS].d;
	bool diff = o->v[slot].d != d;
	o->v[slot].d = d;
	anchors_apply(it);
	if (diff && obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void margins_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	const uint8_t own[] = {it->lm, it->rm, it->tm, it->bm};
	for (int i = 0; i < 4; i++)
		if (!own[i] && o->v[AN_LM + i].d != o->v[AN_MARGINS].d) {
			o->v[AN_LM + i].d = o->v[AN_MARGINS].d;
			slot_notify(o, AN_LM + i);
		}
	anchors_apply(it);
}
static bool set_anchor(QObj* o, int slot, const Val* v) { // `undefined` clears the anchor
	Val n = v ? val_dup(*v) : (Val) {.t = (uint8_t) slot_type(o, slot)};
	if (val_eq(&o->v[slot], &n)) return val_free(&n), true;
	slot_store(o, slot, n);
	if (n.t == T_OBJ) obj_unref(n.o); // slot_store took its own reference
	slot_notify(o, slot);
	return true;
}
static JSValue line_get(QObj* o, int slot) {
	Val v = {.t = T_ANCHOR, .o = o, .aux = slot - IT_LINE_L + 1};
	return val_to_js(&v);
}

// ---- Children --------------------------------------------------------------------------
static void set_vis_eff(Item* it, bool parent_vis);
static void set_en_eff(Item* it, bool parent_en);
static void children_eff(Item* it, int slot, bool v) { // handlers may move or remove children meanwhile
	Item *few[16], **k = it->nch > LEN(few) ? xmalloc(sizeof *k * (size_t) it->nch) : few;
	int n = it->nch;
	for (int i = 0; i < n; i++) k[i] = it->ch[i], obj_ref(&k[i]->o);
	for (int i = 0; i < n; i++) {
		if (obj_alive(&k[i]->o) && k[i]->par == it && it->o.v[slot].b == v) (slot == IT_VISIBLE ? set_vis_eff : set_en_eff)(k[i], v);
		obj_unref(&k[i]->o);
	}
	if (k != few) free(k);
}
static void set_vis_eff(Item* it, bool parent_vis) {
	bool v = it->vis_self && parent_vis;
	if (v == it->o.v[IT_VISIBLE].b) return;
	it->o.v[IT_VISIBLE].b = v;
	if (!v) input_item_gone(it);
	if (it->vt && it->vt->visible) it->vt->visible(it);
	children_eff(it, IT_VISIBLE, v);
	slot_notify(&it->o, IT_VISIBLE);
}
static bool set_visible(QObj* o, int slot, const Val* v) {
	Item* it = (Item*) o;
	bool old = it->vis_self;
	it->vis_self = v->b;
	set_vis_eff(it, !it->par || item_visible(it->par));
	if (old != v->b) {
		item_child_changed(it);
		if (it->par && it->par->crect_used) crect_update(it->par);
		if (it->par) item_update(it->par);
	}
	return true;
}
static void set_en_eff(Item* it, bool parent_en) {
	bool v = it->en_self && parent_en;
	if (v == it->o.v[IT_ENABLED].b) return;
	it->o.v[IT_ENABLED].b = v;
	if (!v) input_item_gone(it);
	children_eff(it, IT_ENABLED, v);
	slot_notify(&it->o, IT_ENABLED);
	if (obj_alive(&it->o)) palette_enabled(it);
}
static bool set_enabled(QObj* o, int slot, const Val* v) {
	Item* it = (Item*) o;
	it->en_self = v->b;
	set_en_eff(it, !it->par || it->par->o.v[IT_ENABLED].b);
	return true;
}
void (*hook_item_window)(Item* it);
void item_attach_layer(Item* it, Item* fx) { // not a child: only the way up exists
	item_set_parent(fx, NULL, -1);
	fx->par = it;
}
static void window_changed(Item* it) {
	if (hook_item_window) hook_item_window(it);
	if (it->vt && it->vt->window) it->vt->window(it);
	for (int i = 0; i < it->nch; i++) window_changed(it->ch[i]);
}
int item_gone_at;
static void unlink_child(Item* p, Item* it) {
	for (int i = 0; i < p->nch; i++)
		if (p->ch[i] == it) {
			item_gone_at = i;
			memmove(&p->ch[i], &p->ch[i + 1], sizeof(Item*) * (size_t) (p->nch - i - 1));
			p->nch--;
			return;
		}
}
static void link_child(Item* p, Item* it, int at) {
	if (p->nch == p->capch) {
		p->capch = p->capch ? p->capch * 2 : 4;
		p->ch = xrealloc(p->ch, sizeof(Item*) * (size_t) p->capch);
	}
	if (at < 0 || at > p->nch) at = p->nch;
	memmove(&p->ch[at + 1], &p->ch[at], sizeof(Item*) * (size_t) (p->nch - at));
	p->ch[at] = it;
	p->nch++;
	if (it->o.v[IT_Z].d != 0) p->zsort = true;
}
static void children_notify(Item* p, Item* it, bool added) {
	if (obj_dying(&p->o)) return;
	obj_ref(&p->o);
	if (p->vt && p->vt->child) p->vt->child(p, it, added);
	if (p->crect_used && !obj_dying(&p->o)) crect_update(p);
	if (!obj_dying(&p->o)) slot_notify(&p->o, IT_CHILDREN);
	if (!obj_dying(&p->o)) slot_notify(&p->o, IT_VISCHILDREN);
	obj_unref(&p->o);
}
static bool item_within(const Item* it, const Item* top) {
	while (it && it != top) it = it->par;
	return it;
}
void item_set_parent(Item* it, Item* p, int at) {
	if (p && obj_dying(&p->o)) p = NULL;
	if (it->par == p || (p && obj_dying(&it->o))) return;
	if (p && item_within(p, it)) {
		warn("%s: an item cannot be its own ancestor", it->o.type->name);
		return;
	}
	Item *old = it->par, *want = p;
	Win* ow = item_win(it);
	obj_ref(&it->o);
	if (old) obj_ref(&old->o);
	if (want) obj_ref(&want->o);
	if (old) {
		if (ow != item_win(p)) input_item_gone(it);
		input_detach(it);
		if (it->par != old) goto out; // a focus handler moved it elsewhere
		ow = item_win(it);
		unlink_child(old, it);
		it->par = NULL;
		if (ow) win_schedule(ow);
		children_notify(old, it, false);
		if (!obj_alive(&it->o)) goto out;
		if (it->par) { // so did a handler of the old parent, which could not see the window it came from
			if (ow && !item_win(it)) window_changed(it);
			goto out;
		}
		if (p && (obj_dying(&p->o) || item_within(p, it))) p = NULL;
	}
	it->par = p;
	if (p) link_child(p, it, at);
	slot_store(&it->o, IT_PARENT, v_obj(p ? &p->o : NULL));
	// Every step below runs handlers, which may move it again: go by the parent it has then.
	set_vis_eff(it, !p || item_visible(p));
	if (obj_alive(&it->o)) set_en_eff(it, !it->par || it->par->o.v[IT_ENABLED].b);
	if (it->par) input_attached(it);
	if (obj_alive(&it->o) && ow != item_win(it)) window_changed(it);
	if (p != want && !it->par && obj_alive(&it->o)) input_item_gone(it);
	if (p && it->par == p) children_notify(p, it, true);
	if (!obj_alive(&it->o)) goto out;
	anchors_apply(it);
	if (obj_alive(&it->o)) slot_notify(&it->o, IT_PARENT);
	item_update(it);
out:
	if (want) obj_unref(&want->o);
	if (old) obj_unref(&old->o);
	obj_unref(&it->o);
}
void item_set_visual_parent(QObj* o, QObj* parent) {
	Item *it = o ? as_item(o) : NULL, *p = parent ? as_item(parent) : NULL;
	if (it && p && !it->par) item_set_parent(it, p, -1);
}
void item_restack(Item* it, Item* ref, bool after) {
	Item* p = it->par;
	if (!p || it == ref || ref->par != p) return;
	unlink_child(p, it);
	for (int i = 0; i < p->nch; i++)
		if (p->ch[i] == ref) {
			link_child(p, it, i + after);
			break;
		}
	item_update(it);
}
static bool set_parent(QObj* o, int slot, const Val* v) {
	item_set_parent((Item*) o, v && obj_alive(v->o) ? as_item(v->o) : NULL, -1);
	return true;
}
extern void handler_adopt(QObj* o, Item* it) __attribute__((weak));
static void data_append(QObj* o, int slot, QObj* child) {
	Item* c = as_item(child);
	if (c && slot != IT_RESOURCES) item_set_parent(c, (Item*) o, -1);
	else {
		if (child->parent != o) obj_set_parent(child, o);
		if (handler_adopt && child->parent == o) handler_adopt(child, (Item*) o);
	}
}
static JSValue children_get(QObj* o, int slot) {
	Item* it = (Item*) o;
	JSValue a = JS_NewArray(js);
	uint32_t n = 0;
	if (slot == IT_CHILDREN || slot == IT_VISCHILDREN || slot == IT_DATA)
		for (int i = 0; i < it->nch; i++)
			if (slot != IT_VISCHILDREN || item_visible(it->ch[i])) JS_SetPropertyUint32(js, a, n++, obj_js(&it->ch[i]->o));
	if (slot == IT_RESOURCES || slot == IT_DATA)
		for (int i = 0; i < o->nkids; i++)
			if (!as_item(o->kids[i])) JS_SetPropertyUint32(js, a, n++, obj_js(o->kids[i]));
	return a;
}
static void crect_update(Item* it) {
	double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
	for (int i = 0; i < it->nch; i++) {
		Item* c = it->ch[i];
		double x = c->o.v[IT_X].d, y = c->o.v[IT_Y].d; // hidden children count too, as in Qt
		x0 = MIN(x0, x), y0 = MIN(y0, y);
		x1 = MAX(x1, x + item_w(c)), y1 = MAX(y1, y + item_h(c));
	}
	if (x1 < x0) x0 = y0 = x1 = y1 = 0;
	double v[] = {x0, y0, x1 - x0, y1 - y0, x1, y1};
	for (int i = 0; i < LEN(v) && obj_alive(&it->o); i++) set_real(&it->o, IT_CRX + i, v[i]);
}
static void crect_refresh(QObj* o, int slot) {
	Item* it = (Item*) o;
	if (it->crect_used) return;
	it->crect_used = true;
	crect_update(it);
}

// ---- Matrices ----------------------------------------------------------------------------
enum { TR_ORIGIN_X, TR_ORIGIN_Y, TR_ORIGIN_Z, TR_A, TR_B, TR_C, TR_D, TR_E, TR_NSLOTS };
static Mat mat_at(double ox, double oy, Mat m) { return mat_mul((Mat) {1, 0, 0, 1, (float) ox, (float) oy}, mat_mul(m, (Mat) {1, 0, 0, 1, (float) -ox, (float) -oy})); }
static Mat mat_rot(double deg) {
	double r = deg * M_PI / 180;
	float c = (float) cos(r), s = (float) sin(r);
	return (Mat) {c, s, -s, c, 0, 0};
}
static TypeDef t_rotation, t_translate, t_matrix, t_shear;
extern TypeDef t_scale; // also used by Flipable
static Mat transform_mat(QObj* t) {
	const Val* v = t->v;
	if (t->type == &t_translate) return (Mat) {1, 0, 0, 1, (float) v[0].d, (float) v[1].d};
	double ox = v[TR_ORIGIN_X].d, oy = v[TR_ORIGIN_Y].d;
	if (t->type == &t_shear) // the angles add to the factors
		return mat_at(ox, oy, (Mat) {1, (float) (v[TR_B].d + tan(v[TR_D].d * M_PI / 180)), (float) (v[TR_A].d + tan(v[TR_C].d * M_PI / 180)), 1, 0, 0});
	if (t->type == &t_scale) return mat_at(ox, oy, (Mat) {(float) v[TR_A].d, 0, 0, (float) v[TR_B].d, 0, 0});
	if (t->type == &t_rotation) {
		double ax = v[TR_B].d, ay = v[TR_C].d, az = v[TR_D].d, a = v[TR_A].d;
		if (az != 0 && ax == 0 && ay == 0) return mat_at(ox, oy, mat_rot(az < 0 ? -a : a));
		// Rotation about x or y, without perspective: the projection is a squeeze.
		double n = sqrt(ax * ax + ay * ay + az * az), r = a * M_PI / 180, c = cos(r), s = sin(r);
		if (n == 0) return mat_id();
		ax /= n, ay /= n, az /= n;
		return mat_at(ox, oy, (Mat) {(float) (c + ax * ax * (1 - c)), (float) (ay * ax * (1 - c) + az * s), (float) (ax * ay * (1 - c) - az * s), (float) (c + ay * ay * (1 - c)), 0, 0});
	}
	JSValueConst m = val_js(&v[0]); // Matrix4x4
	return (Mat) {(float) js_prop_num(m, "m11", 1), (float) js_prop_num(m, "m21", 0), (float) js_prop_num(m, "m12", 0), (float) js_prop_num(m, "m22", 1), (float) js_prop_num(m, "m14", 0), (float) js_prop_num(m, "m24", 0)};
}
Mat item_local_mat(Item* it) {
	const Val* v = it->o.v;
	Mat m = {1, 0, 0, 1, (float) v[IT_X].d, (float) v[IT_Y].d};
	const ObjList* l = v[IT_TRANSFORM].l;
	for (int i = l ? l->n - 1 : -1; i >= 0; i--)
		if (obj_alive(l->d[i])) m = mat_mul(m, transform_mat(l->d[i]));
	double s = v[IT_SCALE].d, r = v[IT_ROTATION].d;
	if (s != 1 || r != 0) {
		int g = v[IT_ORIGIN].i;
		double ox = item_w(it) * (g % 3) / 2, oy = item_h(it) * (g / 3) / 2;
		Mat k = r != 0 ? mat_rot(r) : mat_id();
		k = (Mat) {(float) (k.a * s), (float) (k.b * s), (float) (k.c * s), (float) (k.d * s), 0, 0};
		m = mat_mul(m, mat_at(ox, oy, k));
	}
	return m;
}
Mat item_mat(Item* it) {
	Mat m = mat_id();
	for (; it; it = it->par) m = mat_mul(item_local_mat(it), m);
	return m;
}
void item_map(Item* from, Item* to, double* x, double* y) {
	double px = *x, py = *y;
	if (from) {
		Mat m = item_mat(from);
		*x = m.a * px + m.c * py + m.tx;
		*y = m.b * px + m.d * py + m.ty;
	}
	Mat inv;
	if (to && mat_invert(item_mat(to), &inv)) {
		px = *x, py = *y;
		*x = inv.a * px + inv.c * py + inv.tx;
		*y = inv.b * px + inv.d * py + inv.ty;
	}
}
bool item_contains(Item* it, double x, double y) {
	QObj* m = slot_obj(&it->o, IT_MASK);
	if (m && as_item(m)) {
		Item* k = (Item*) m;
		if (k->par != it) return item_contains(k, x - k->o.v[IT_X].d, y - k->o.v[IT_Y].d);
		return item_contains(k, x - k->o.v[IT_X].d, y - k->o.v[IT_Y].d);
	}
	if (it->vt && it->vt->contains) return it->vt->contains(it, x, y);
	return x >= 0 && y >= 0 && x < item_w(it) && y < item_h(it);
}

// ---- Painting --------------------------------------------------------------------------------
int item_paint_order(Item* it, Item*** out) { // stable by z
	Item** a = xmalloc(sizeof(Item*) * (size_t) MAX(it->nch, 1));
	memcpy(a, it->ch, sizeof(Item*) * (size_t) it->nch);
	for (int i = 1; it->zsort && i < it->nch; i++) {
		Item* x = a[i];
		int j = i;
		for (; j > 0 && a[j - 1]->o.v[IT_Z].d > x->o.v[IT_Z].d; j--) a[j] = a[j - 1];
		a[j] = x;
	}
	*out = a;
	return it->nch;
}
static bool overlaps(RectF a, RectF b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }
static RectF intersect(RectF a, RectF b) {
	float x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
	return (RectF) {x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0)};
}
void item_paint_contents(Item* it, Paint* p) {
	bool clip = it->o.v[IT_CLIP].b;
	RectF old = p->clip, r = {0, 0, (float) item_w(it), (float) item_h(it)};
	dl_set_matrix(p->l, p->m);
	if (clip) {
		p->clip = intersect(p->clip, mat_bounds(p->m, r));
		if (p->clip.w <= 0 || p->clip.h <= 0) {
			p->clip = old;
			return;
		}
		dl_push_clip(p->l, snap_rect(p, r), NULL);
	}
	int i = 0;
	Item** ord = it->ch;
	if (it->zsort) {
		item_paint_order(it, &ord);
		for (; i < it->nch && ord[i]->o.v[IT_Z].d < 0; i++) item_paint(ord[i], p); // negative z goes below the parent
		dl_set_matrix(p->l, p->m);
	}
	// Items may paint a little outside themselves (text, shadows), hence the margin.
	RectF b = mat_bounds(p->m, (RectF) {-32, -32, r.w + 64, r.h + 64});
	if (it->vt && it->vt->paint && overlaps(b, p->clip)) it->vt->paint(it, p);
	for (; i < it->nch; i++) item_paint(ord[i], p);
	if (ord != it->ch) free(ord);
	if (it->vt && it->vt->paint_over) {
		dl_set_matrix(p->l, p->m);
		it->vt->paint_over(it, p);
	}
	if (clip) {
		dl_set_matrix(p->l, p->m);
		dl_pop_clip(p->l);
		p->clip = old;
	}
}
void item_paint(Item* it, Paint* p) {
	double op = it->o.v[IT_OPACITY].d;
	// Ancestors are visible here, or an effect paints an invisible subtree: only the item's own flag counts.
	if (!it->vis_self || it->hidden_by || op <= 0) return;
	Paint q = *p;
	q.m = mat_mul(p->m, item_local_mat(it));
	q.alpha = p->alpha * (float) MIN(op, 1);
	if (!(it->o.v[LY_ENABLED].b && hook_layer_paint && hook_layer_paint(it, &q))) item_paint_contents(it, &q);
}
RectF snap_rect(const Paint* p, RectF r) {
	if (p->m.b != 0 || p->m.c != 0 || p->m.a <= 0 || p->m.d <= 0) return r;
	float sx = p->m.a * p->scale, sy = p->m.d * p->scale, ox = p->m.tx * p->scale, oy = p->m.ty * p->scale;
	float x0 = roundf(r.x * sx + ox), y0 = roundf(r.y * sy + oy), x1 = roundf((r.x + r.w) * sx + ox), y1 = roundf((r.y + r.h) * sy + oy);
	return (RectF) {(x0 - ox) / sx, (y0 - oy) / sy, (x1 - x0) / sx, (y1 - y0) / sy};
}
static void visual_changed(QObj* o, int slot) { item_update((Item*) o); }
static void z_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	if (it->par) it->par->zsort = true;
	item_update(it);
}
static void focus_set(QObj* o, int slot) { item_focus_changed((Item*) o); }
static void baseline_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	for (int i = 0; i < it->anchored.n; i++) anchors_apply(it->anchored.d[i]);
	anchors_apply(it);
	item_child_changed(it);
}
static void layer_changed(QObj* o, int slot) {
	Item* it = (Item*) o;
	if (it->layer_fx && (slot == LY_EFFECT || !o->v[LY_ENABLED].b)) {
		obj_delete_later(it->layer_fx);
		obj_unref(it->layer_fx);
		it->layer_fx = NULL;
	}
	item_update(it);
}

// ---- Item: methods ----------------------------------------------------------------------------
static bool arg_point(int argc, JSValueConst* argv, int i, double* x, double* y) {
	if (JS_IsObject(ARG(i))) {
		*x = js_prop_num(ARG(i), "x", 0);
		*y = js_prop_num(ARG(i), "y", 0);
		return true;
	}
	*x = js_num(ARG(i));
	*y = js_num(ARG(i + 1));
	return false;
}
static JSValue mk_point(double x, double y) {
	JSValue o = JS_NewObject(js);
	js_set(o, "x", JS_NewNumber(js, x));
	js_set(o, "y", JS_NewNumber(js, y));
	return o;
}
static JSValue map_args(Item* from, Item* to, int argc, JSValueConst* argv, int i) {
	double x, y;
	bool obj = arg_point(argc, argv, i, &x, &y);
	double w = obj ? js_prop_num(ARG(i), "width", NAN) : js_num(ARG(i + 2)), h = obj ? js_prop_num(ARG(i), "height", NAN) : js_num(ARG(i + 3));
	double x2 = x + w, y2 = y + h;
	item_map(from, to, &x, &y);
	JSValue r = mk_point(x, y);
	if (!isnan(w) && !isnan(h)) {
		item_map(from, to, &x2, &y2);
		js_set(r, "x", JS_NewNumber(js, MIN(x, x2)));
		js_set(r, "y", JS_NewNumber(js, MIN(y, y2)));
		js_set(r, "width", JS_NewNumber(js, fabs(x2 - x)));
		js_set(r, "height", JS_NewNumber(js, fabs(y2 - y)));
	}
	return r;
}
static Item* arg_item(JSValueConst v) {
	QObj* o = js_obj(v);
	return o ? as_item(o) : NULL;
}
static JSValue m_map_to(QObj* o, int argc, JSValueConst* argv) { return map_args((Item*) o, arg_item(ARG(0)), argc, argv, 1); }
static JSValue m_map_from(QObj* o, int argc, JSValueConst* argv) { return map_args(arg_item(ARG(0)), (Item*) o, argc, argv, 1); }
static JSValue m_map_to_g(QObj* o, int argc, JSValueConst* argv) { return map_args((Item*) o, NULL, argc, argv, 0); }
static JSValue m_map_from_g(QObj* o, int argc, JSValueConst* argv) { return map_args(NULL, (Item*) o, argc, argv, 0); }
static JSValue m_contains(QObj* o, int argc, JSValueConst* argv) {
	double x, y;
	arg_point(argc, argv, 0, &x, &y);
	return JS_NewBool(js, item_contains((Item*) o, x, y));
}
static JSValue m_child_at(QObj* o, int argc, JSValueConst* argv) {
	Item *it = (Item*) o, **ord, *r = NULL;
	double x = js_num(ARG(0)), y = js_num(ARG(1));
	int n = item_paint_order(it, &ord);
	for (int i = n - 1; i >= 0 && !r; i--) {
		double cx = x - ord[i]->o.v[IT_X].d, cy = y - ord[i]->o.v[IT_Y].d;
		if (item_visible(ord[i]) && item_contains(ord[i], cx, cy)) r = ord[i];
	}
	free(ord);
	return obj_js(r ? &r->o : NULL);
}
static JSValue m_force_focus(QObj* o, int argc, JSValueConst* argv) { return item_force_focus((Item*) o, argc ? js_int(argv[0]) : 7), JS_UNDEFINED; }
static JSValue m_ensure_polished(QObj* o, int argc, JSValueConst* argv) { return scene_polish(), JS_UNDEFINED; }
extern JSValue item_next_focus(QObj* o, int argc, JSValueConst* argv); // input.c
static void grab_later(QObj* res, JSValueConst fn);
static JSValue m_grab(QObj* o, int argc, JSValueConst* argv) { // grabToImage(callback, targetSize)
	extern char* img_register(const char* prefix, Tex* t);
	Item* it = (Item*) o;
	JSValueConst size = ARG(1);
	double w = ceil(item_w(it)), h = ceil(item_h(it)), s = 1;
	Win* win = item_win(it);
	if (win) s = win_scale(win);
	if (JS_IsObject(size)) {
		double tw = js_prop_num(size, "width", 0);
		if (tw > 0 && w > 0) s = tw / w;
	}
	if (w <= 0 || h <= 0) return JS_FALSE;
	scene_polish();
	DList* l = dl_new();
	Paint p = {l, mat_id(), 1, (float) s, {0, 0, (float) w, (float) h}};
	item_paint_contents(it, &p);
	Tex* t = cpu_render_tex(l, (int) ceil(w * s), (int) ceil(h * s), (float) s);
	dl_free(l);
	if (!t) return JS_FALSE;
	extern QObj* grab_result_new(Tex* t);
	QObj* res = grab_result_new(t);
	tex_unref(t);
	if (JS_IsFunction(js, ARG(0))) grab_later(res, argv[0]);
	return JS_TRUE;
}
// Result object of grabToImage
extern char* img_register(const char* prefix, Tex* t);
extern void img_unregister(const char* url);
typedef struct { QObj o; Tex* t; JSValue fn; Tmr call, expire; QObj* self; } GrabResult; // self: holds itself for a minute, as nobody owns it
static GrabResult* grabs[8];
static JSValue gr_save(QObj* o, int argc, JSValueConst* argv) {
	char *p = js_cstr(ARG(0)), *f = url_to_path(p);
	bool ok = tex_write_png(((GrabResult*) o)->t, f ? f : p);
	free(f);
	free(p);
	return JS_NewBool(js, ok);
}
static void gr_destroy(QObj* o) {
	GrabResult* g = (GrabResult*) o;
	timer_stop(&g->call);
	timer_stop(&g->expire);
	JS_FreeValue(js, g->fn);
	g->fn = JS_UNDEFINED;
	for (int i = 0; i < LEN(grabs); i++)
		if (grabs[i] == g) grabs[i] = NULL;
	img_unregister(str_c(o->v[0].s));
	tex_unref(((GrabResult*) o)->t);
}
static const PropDef gr_props[] = {{0, "url", T_STR, PF_RO}};
static const MethodDef gr_methods[] = {{"saveToFile", gr_save, 1}};
static TypeDef t_grabresult = {.name = "ItemGrabResult", .size = sizeof(GrabResult), .nslots = 1, PROPS(gr_props), METHODS(gr_methods), .destroy = gr_destroy};
static void gr_expire(void* ud) {
	GrabResult* g = ud;
	QObj* o = g->self;
	if (!o) return;
	g->self = NULL;
	timer_stop(&g->expire);
	obj_delete_later(o);
	obj_unref(o);
}
void item_shutdown(void) {
	for (int i = 0; i < LEN(grabs); i++)
		if (grabs[i]) gr_expire(grabs[i]);
}
static void gr_call(void* ud) { // after the caller has returned, as in Qt
	GrabResult* g = ud;
	JSValue f = g->fn, r = obj_js(&g->o);
	g->fn = JS_UNDEFINED;
	JSValueConst a = r;
	JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 1, &a));
	JS_FreeValue(js, f);
	JS_FreeValue(js, r);
}
static void grab_later(QObj* res, JSValueConst fn) {
	GrabResult* g = (GrabResult*) res;
	g->fn = JS_DupValue(js, fn);
	timer_start(&g->call, 0, 0, gr_call, g);
}
QObj* grab_result_new(Tex* t) {
	QObj* o = obj_new(&t_grabresult, NULL);
	GrabResult* g = (GrabResult*) o;
	g->t = tex_ref(t);
	g->fn = JS_UNDEFINED;
	char* u = img_register("image://grab/", t);
	set_str(o, 0, u);
	free(u);
	static int next;
	int i = next++ % LEN(grabs);
	if (grabs[i]) gr_expire(grabs[i]);
	grabs[i] = g;
	g->self = obj_ref(o);
	timer_start(&g->expire, 60000, 0, gr_expire, g);
	return o;
}

// ---- Item: type ----------------------------------------------------------------------------------
static void item_init(QObj* o) {
	Item* it = (Item*) o;
	it->vis_self = it->en_self = true;
}
static void item_complete(QObj* o) {
	Item* it = (Item*) o;
	if (it->ato_list.n) anchors_apply(it);
	if (it->polish == false) item_polish(it);
	item_update(it);
}
static void item_destroy(QObj* o) {
	Item* it = (Item*) o;
	Win* w = item_win(it);
	input_item_gone(it);
	anchors_unbind(it);
	while (it->anchored.n) { // those items keep their last geometry
		Item* d = it->anchored.d[it->anchored.n - 1];
		it->anchored.n--;
		for (int i = 0; i < d->ato_list.n; i++)
			if (d->ato_list.d[i] == it) {
				vec_del(&d->ato_list, i);
				break;
			}
	}
	vec_free(&it->anchored);
	vec_free(&it->ato_list);
	vec_free(&it->hnd);
	while (it->nch) item_set_parent(it->ch[it->nch - 1], NULL, -1); // children owned by someone else survive
	free(it->ch);
	it->ch = NULL;
	it->capch = 0;
	Item* p = it->par;
	if (p) {
		unlink_child(p, it);
		it->par = NULL;
		children_notify(p, it, false);
	}
	if (it->layer_fx) {
		obj_destroy(it->layer_fx);
		obj_unref(it->layer_fx);
	}
	it->layer_fx = NULL;
	if (w) win_schedule(w);
}
#define LINE(i, n) {i, n, T_ANCHOR, PF_RO, .js_get = line_get}
#define ANCH(i, n) {i, "anchors." n, T_ANCHOR, PF_RESET, .set = set_anchor, .changed = anchors_changed}
extern void item_state_changed(QObj* o, int slot);        // anim.c
extern void item_states_append(QObj* o, int slot, QObj* s); // anim.c
static const PropDef item_props[] = {
    {IT_X, "x", T_REAL, .changed = pos_changed}, {IT_Y, "y", T_REAL, .changed = pos_changed}, {IT_Z, "z", T_REAL, .changed = z_changed},
    {IT_W, "width", T_REAL, PF_RESET, .set = set_dim}, {IT_H, "height", T_REAL, PF_RESET, .set = set_dim},
    {IT_IW, "implicitWidth", T_REAL, .changed = implicit_changed}, {IT_IH, "implicitHeight", T_REAL, .changed = implicit_changed},
    {IT_VISIBLE, "visible", T_BOOL, .def = 1, .set = set_visible}, {IT_ENABLED, "enabled", T_BOOL, .def = 1, .set = set_enabled},
    {IT_OPACITY, "opacity", T_REAL, .def = 1, .changed = visual_changed}, {IT_SCALE, "scale", T_REAL, .def = 1, .changed = visual_changed}, {IT_ROTATION, "rotation", T_REAL, .changed = visual_changed},
    {IT_ORIGIN, "transformOrigin", T_INT, .def = 4, .changed = visual_changed}, {IT_CLIP, "clip", T_BOOL, .changed = visual_changed}, {IT_SMOOTH, "smooth", T_BOOL, .def = 1, .changed = visual_changed},
    {IT_AA, "antialiasing", T_BOOL, .changed = visual_changed},
    {IT_FOCUS, "focus", T_BOOL, .changed = focus_set}, {IT_ACTIVEFOCUS, "activeFocus", T_BOOL, PF_RO}, {IT_TABFOCUS, "activeFocusOnTab", T_BOOL}, {IT_FOCUSPOLICY, "focusPolicy", T_INT},
    {IT_PARENT, "parent", T_OBJ, .set = set_parent}, {IT_DATA, "data", T_LIST, .js_get = children_get, .append = data_append}, {IT_CHILDREN, "children", T_LIST, .js_get = children_get, .append = data_append},
    {IT_RESOURCES, "resources", T_LIST, .js_get = children_get, .append = data_append}, {IT_VISCHILDREN, "visibleChildren", T_LIST, PF_RO, .js_get = children_get},
    {IT_TRANSFORM, "transform", T_LIST, .changed = visual_changed}, {IT_STATE, "state", T_STR, .changed = item_state_changed}, {IT_STATES, "states", T_LIST, .append = item_states_append}, {IT_TRANSITIONS, "transitions", T_LIST},
    {IT_CRX, "childrenRect.x", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRY, "childrenRect.y", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRW, "childrenRect.width", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRH, "childrenRect.height", T_REAL, PF_RO, .refresh = crect_refresh},
    {IT_CRR, "childrenRect.right", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRB, "childrenRect.bottom", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRX, "childrenRect.left", T_REAL, PF_RO, .refresh = crect_refresh}, {IT_CRY, "childrenRect.top", T_REAL, PF_RO, .refresh = crect_refresh},
    {IT_BASELINE, "baselineOffset", T_REAL, .changed = baseline_changed}, {IT_MASK, "containmentMask", T_OBJ},
    LINE(IT_LINE_L, "left"), LINE(IT_LINE_R, "right"), LINE(IT_LINE_T, "top"), LINE(IT_LINE_B, "bottom"), LINE(IT_LINE_HC, "horizontalCenter"), LINE(IT_LINE_VC, "verticalCenter"), LINE(IT_LINE_BL, "baseline"),
    ANCH(AN_L, "left"), ANCH(AN_R, "right"), ANCH(AN_T, "top"), ANCH(AN_B, "bottom"), ANCH(AN_HC, "horizontalCenter"), ANCH(AN_VC, "verticalCenter"), ANCH(AN_BL, "baseline"),
    {AN_FILL, "anchors.fill", T_OBJ, PF_RESET, .set = set_anchor, .changed = anchors_changed}, {AN_CENTER, "anchors.centerIn", T_OBJ, PF_RESET, .set = set_anchor, .changed = anchors_changed},
    {AN_MARGINS, "anchors.margins", T_REAL, .changed = margins_changed},
    {AN_LM, "anchors.leftMargin", T_REAL, PF_RESET, .set = set_margin}, {AN_RM, "anchors.rightMargin", T_REAL, PF_RESET, .set = set_margin}, {AN_TM, "anchors.topMargin", T_REAL, PF_RESET, .set = set_margin}, {AN_BM, "anchors.bottomMargin", T_REAL, PF_RESET, .set = set_margin},
    {AN_HCO, "anchors.horizontalCenterOffset", T_REAL, .changed = anchors_changed}, {AN_VCO, "anchors.verticalCenterOffset", T_REAL, .changed = anchors_changed}, {AN_BLO, "anchors.baselineOffset", T_REAL, .changed = anchors_changed}, {AN_ALIGN, "anchors.alignWhenCentered", T_BOOL, .def = 1, .changed = anchors_changed},
    {LY_ENABLED, "layer.enabled", T_BOOL, .changed = layer_changed}, {LY_EFFECT, "layer.effect", T_OBJ, PF_COMP, .changed = layer_changed}, {LY_SMOOTH, "layer.smooth", T_BOOL}, {LY_MIPMAP, "layer.mipmap", T_BOOL}, {LY_SAMPLES, "layer.samples", T_INT},
    {LY_TEXSIZE, "layer.textureSize", T_VAR}, {LY_SRCRECT, "layer.sourceRect", T_VAR}, {LY_SAMPLER, "layer.samplerName", T_STR, .sdef = "source"}, {LY_LIVE, "layer.live", T_BOOL, .def = 1}, {LY_WRAP, "layer.wrapMode", T_INT}, {LY_FORMAT, "layer.format", T_INT},
    {IT_PALETTE, "palette", T_OBJ, .set = palette_assign, .refresh = palette_refresh}};
static JSValue m_update(QObj* o, int argc, JSValueConst* argv) { return visual_changed(o, IT_OPACITY), JS_UNDEFINED; }
static const MethodDef item_methods[] = {{"mapToItem", m_map_to, 5}, {"mapFromItem", m_map_from, 5}, {"mapToGlobal", m_map_to_g, 2}, {"mapFromGlobal", m_map_from_g, 2}, {"contains", m_contains, 1}, {"childAt", m_child_at, 2},
    {"forceActiveFocus", m_force_focus, 1}, {"nextItemInFocusChain", item_next_focus, 1}, {"ensurePolished", m_ensure_polished, 0}, {"grabToImage", m_grab, 2}, {"update", m_update, 0}};
static const EnumDef item_enums[] = {{"TopLeft", 0}, {"Top", 1}, {"TopRight", 2}, {"Left", 3}, {"Center", 4}, {"Right", 5}, {"BottomLeft", 6}, {"Bottom", 7}, {"BottomRight", 8}};
TypeDef t_item = {.name = "Item", .module = "QtQuick", .size = sizeof(Item), .nslots = ITEM_NSLOTS, PROPS(item_props), METHODS(item_methods), ENUMS(item_enums), .default_prop = "data",
    .init = item_init, .complete = item_complete, .destroy = item_destroy};
static void scope_init(QObj* o) { ((Item*) o)->focus_scope = true; }
TypeDef t_focusscope = {.name = "FocusScope", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = ITEM_NSLOTS, .init = scope_init};
Item* item_new(TypeDef* t, Item* parent) {
	QObj* o = obj_alloc(type_shape(t), parent ? &parent->o : NULL);
	if (parent) item_set_parent((Item*) o, parent, -1);
	obj_complete(o);
	return (Item*) o;
}

// ---- Transforms ------------------------------------------------------------------------------------
extern void (*hook_item_transform)(Item* it);
void (*hook_item_transform)(Item* it); // set by qtquick_extra.c, for Flipable
static void transform_changed(QObj* o, int slot) { // owned by the item whose list it is in
	for (QObj* p = o->parent; p; p = p->parent)
		if (as_item(p)) {
			item_update((Item*) p);
			if (hook_item_transform) hook_item_transform((Item*) p);
			return;
		}
}
#define TP(i, n, d) {i, n, T_REAL, .def = d, .changed = transform_changed}
static const PropDef rot_props[] = {TP(TR_ORIGIN_X, "origin.x", 0), TP(TR_ORIGIN_Y, "origin.y", 0), TP(TR_ORIGIN_Z, "origin.z", 0), TP(TR_A, "angle", 0), TP(TR_B, "axis.x", 0), TP(TR_C, "axis.y", 0), TP(TR_D, "axis.z", 1), TP(TR_E, "distanceToPlane", 1024)};
static const PropDef sc_props[] = {TP(TR_ORIGIN_X, "origin.x", 0), TP(TR_ORIGIN_Y, "origin.y", 0), TP(TR_ORIGIN_Z, "origin.z", 0), TP(TR_A, "xScale", 1), TP(TR_B, "yScale", 1), TP(TR_C, "zScale", 1)};
static const PropDef tr_props[] = {TP(0, "x", 0), TP(1, "y", 0), TP(2, "z", 0)};
static const PropDef mt_props[] = {{0, "matrix", T_VAR, .changed = transform_changed}};
TypeDef t_transform = {.name = "Transform", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE};
static TypeDef t_rotation = {.name = "Rotation", .module = "QtQuick", .super = &t_transform, .size = sizeof(QObj), .nslots = 8, PROPS(rot_props)};
TypeDef t_scale = {.name = "Scale", .module = "QtQuick", .super = &t_transform, .size = sizeof(QObj), .nslots = 6, PROPS(sc_props)};
static const PropDef sh_props[] = {TP(TR_ORIGIN_X, "origin.x", 0), TP(TR_ORIGIN_Y, "origin.y", 0), TP(TR_ORIGIN_Z, "origin.z", 0), TP(TR_A, "xFactor", 0), TP(TR_B, "yFactor", 0), TP(TR_C, "xAngle", 0), TP(TR_D, "yAngle", 0)};
static TypeDef t_shear = {.name = "Shear", .module = "QtQuick", .super = &t_transform, .size = sizeof(QObj), .nslots = 7, PROPS(sh_props)};
static TypeDef t_translate = {.name = "Translate", .module = "QtQuick", .super = &t_transform, .size = sizeof(QObj), .nslots = 3, PROPS(tr_props)};
static TypeDef t_matrix = {.name = "Matrix4x4", .module = "QtQuick", .super = &t_transform, .size = sizeof(QObj), .nslots = 1, PROPS(mt_props)};

// ---- Gradients and Rectangle ------------------------------------------------------------------------
enum { GR_STOPS, GR_ORIENT, GR_NSLOTS };
typedef struct { QObj o; Item* user; } Gradient;
static void gradient_changed(QObj* o, int slot) {
	for (QObj* g = o; g; g = g->parent)
		if (obj_isa(g, &t_gradient)) {
			if (((Gradient*) g)->user && obj_alive(&((Gradient*) g)->user->o)) item_update(((Gradient*) g)->user);
			return;
		}
}
static void gradient_destroy(QObj* o) {
	if (((Gradient*) o)->user) obj_unref(&((Gradient*) o)->user->o);
}
void gradient_watch(QObj* g, Item* it) {
	if (!g || !obj_isa(g, &t_gradient) || ((Gradient*) g)->user == it) return;
	gradient_destroy(g);
	((Gradient*) g)->user = it;
	obj_ref(&it->o);
}
static const PropDef gs_props[] = {{0, "position", T_REAL, .changed = gradient_changed}, {1, "color", T_COLOR, .def = 0xff000000, .changed = gradient_changed}};
static TypeDef t_stop = {.name = "GradientStop", .module = "QtQuick", .size = sizeof(QObj), .nslots = 2, PROPS(gs_props)};
static const PropDef gr2_props[] = {{GR_STOPS, "stops", T_LIST, .changed = gradient_changed}, {GR_ORIENT, "orientation", T_INT, .changed = gradient_changed}};
static const EnumDef gr2_enums[] = {{"Vertical", 0}, {"Horizontal", 1}};
TypeDef t_gradient = {.name = "Gradient", .module = "QtQuick", .size = sizeof(Gradient), .nslots = GR_NSLOTS, PROPS(gr2_props), ENUMS(gr2_enums), .default_prop = "stops", .destroy = gradient_destroy};
Grad* gradient_make(QObj* g, RectF r) {
	if (!g || !obj_isa(g, &t_gradient)) return NULL;
	const ObjList* l = g->v[GR_STOPS].l;
	int n = 0;
	for (int i = 0; l && i < l->n; i++) n += obj_isa(l->d[i], &t_stop) && obj_alive(l->d[i]);
	if (!n) return NULL;
	Grad* d = grad_new(GRAD_LINEAR, n);
	int k = 0;
	for (int i = 0; i < l->n; i++) {
		if (!obj_isa(l->d[i], &t_stop) || !obj_alive(l->d[i])) continue;
		GradStop s = {(float) l->d[i]->v[0].d, l->d[i]->v[1].c};
		int j = k++;
		for (; j > 0 && d->s[j - 1].pos > s.pos; j--) d->s[j] = d->s[j - 1];
		d->s[j] = s;
	}
	bool h = g->v[GR_ORIENT].i == 1;
	d->x0 = r.x, d->y0 = r.y;
	d->x1 = h ? r.x + r.w : r.x;
	d->y1 = h ? r.y : r.y + r.h;
	return d;
}

enum { RC_COLOR = ITEM_NSLOTS, RC_RADIUS, RC_TL, RC_TR, RC_BL, RC_BR, RC_BW, RC_BC, RC_BA, RC_GRAD, RC_NSLOTS };
static bool set_border(QObj* o, int slot, const Val* v) { // naming either property switches the border on
	Item* it = (Item*) o;
	bool was = it->border_valid;
	it->border_valid = true;
	if (was && val_eq(&o->v[slot], v)) return true;
	bool diff = !val_eq(&o->v[slot], v);
	slot_store(o, slot, *v);
	if (diff) slot_notify(o, slot);
	if (obj_alive(o)) item_update(it);
	return true;
}
static void rect_paint(Item* it, Paint* p) {
	const Val* v = it->o.v;
	float w = (float) item_w(it), h = (float) item_h(it);
	if (w <= 0 || h <= 0) return;
	float bw = it->border_valid ? (float) v[RC_BW].d : 0;
	if (bw > 0 && v[RC_BA].b) bw = MAX(1, roundf(bw));
	uint32_t bc = fade(v[RC_BC].c, p->alpha), c = fade(v[RC_COLOR].c, p->alpha);
	if (bc >> 24 == 0) bw = 0;
	RectF r = {0, 0, w, h};
	QObj* go = slot_obj((QObj*) it, RC_GRAD);
	Grad* g = go ? gradient_make(go, r) : NULL;
	if (g && p->alpha < 1)
		for (int i = 0; i < g->n; i++) g->s[i].color = fade(g->s[i].color, p->alpha);
	if (!g && c >> 24 == 0 && bw <= 0) return;
	float rad[4], mx = MIN(w, h) / 2;
	const int s[4] = {RC_TL, RC_TR, RC_BR, RC_BL};
	bool round = false;
	for (int i = 0; i < 4; i++) {
		double q = v[s[i]].d < 0 ? v[RC_RADIUS].d : v[s[i]].d;
		rad[i] = (float) CLAMP(q, 0, mx);
		round |= rad[i] > 0;
	}
	if (!round && !v[IT_AA].b) r = snap_rect(p, r);
	dl_rrect(p->l, r, round ? rad : NULL, c, g, bw, bc);
	grad_unref(g);
}
static JSValue corner_get(QObj* o, int slot) { return JS_NewNumber(js, o->v[slot].d < 0 ? o->v[RC_RADIUS].d : o->v[slot].d); }
static bool set_corner(QObj* o, int slot, const Val* v) {
	double d = v ? v->d : -1;
	if (o->v[slot].d != d) {
		o->v[slot].d = d;
		slot_notify(o, slot);
		item_update((Item*) o);
	}
	return true;
}
static void radius_changed(QObj* o, int slot) {
	for (int i = RC_TL; i <= RC_BR; i++)
		if (o->v[i].d < 0) slot_notify(o, i);
	item_update((Item*) o);
}
static void grad_changed(QObj* o, int slot) {
	gradient_watch(slot_obj(o, RC_GRAD), (Item*) o);
	item_update((Item*) o);
}
static const ItemVt rect_vt = {.paint = rect_paint};
static void rect_init(QObj* o) { ((Item*) o)->vt = &rect_vt; }
static const PropDef rect_props[] = {{RC_COLOR, "color", T_COLOR, .def = 0xffffffff, .changed = visual_changed}, {RC_RADIUS, "radius", T_REAL, .changed = radius_changed},
    {RC_TL, "topLeftRadius", T_REAL, PF_RESET, .def = -1, .set = set_corner, .js_get = corner_get}, {RC_TR, "topRightRadius", T_REAL, PF_RESET, .def = -1, .set = set_corner, .js_get = corner_get},
    {RC_BL, "bottomLeftRadius", T_REAL, PF_RESET, .def = -1, .set = set_corner, .js_get = corner_get}, {RC_BR, "bottomRightRadius", T_REAL, PF_RESET, .def = -1, .set = set_corner, .js_get = corner_get},
    {RC_BW, "border.width", T_REAL, .def = 1, .set = set_border}, {RC_BC, "border.color", T_COLOR, .def = 0xff000000, .set = set_border}, {RC_BA, "border.pixelAligned", T_BOOL, .def = 1, .changed = visual_changed},
    {RC_GRAD, "gradient", T_OBJ, .changed = grad_changed}};
TypeDef t_rectangle = {.name = "Rectangle", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = RC_NSLOTS, PROPS(rect_props), .init = rect_init};

extern void reg_layouts(void);
void reg_item(void) {
	TypeDef* t[] = {&t_item, &t_focusscope, &t_rectangle, &t_transform, &t_rotation, &t_scale, &t_translate, &t_shear, &t_matrix, &t_gradient, &t_stop};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	reg_layouts();
}
