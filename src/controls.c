// controls: the native part of QtQuick.Controls. The controls themselves are QML files under qml/QtQuick/Controls.
#include "engine_int.h"
#include "font.h"
#include "model.h"
#include "modules.h"
#include "scene.h"

// ---- Control: font, paddings, insets, content and background ---------------------------------
enum { F_FAMILY, F_STYLE, F_PX, F_PT, F_WEIGHT, F_BOLD, F_ITALIC, F_UNDER, F_STRIKE, F_OVER, F_LSP, F_WSP, F_CAPS, F_FEATURES, F_AXES, F_HINTING, F_KERNING, F_SHAPING, F_N };
enum { CT_FONT = ITEM_NSLOTS, CT_PAD = CT_FONT + F_N, CT_HPAD, CT_VPAD, CT_LPAD, CT_RPAD, CT_TPAD, CT_BPAD, CT_LIN, CT_RIN, CT_TIN, CT_BIN, CT_SPACING,
	CT_AW, CT_AH, CT_CONTENT, CT_BG, CT_ICW, CT_ICH, CT_IBW, CT_IBH,
	CT_FX, CT_FY, CT_FW, CT_FH /* part of the available area the content takes */, CT_SCOPE, CT_NSLOTS };
typedef struct { Item it; uint32_t own; bool busy; Item *content, *bg; bool bgw, bgh; } Control;
static ItemVt ctl_vt;

static void place(Item* k, double x, double y, double w, double h, bool sw, bool sh) { // a geometry written in QML wins
	QObj* o = &k->o;
	item_set_pos(k, slot_has_binding(o, IT_X) ? o->v[IT_X].d : x, slot_has_binding(o, IT_Y) ? o->v[IT_Y].d : y);
	item_set_size(k, sw && !slot_has_binding(o, IT_W) ? w : item_w(k), sh && !slot_has_binding(o, IT_H) ? h : item_h(k));
}
static void back(Item* k, double x, double y, double w, double h, bool sw, bool sh) { // a background with a size of its own, or moved without insets, stays
	const Val* v = k->o.v;
	sw = sw && (x || !v[IT_X].d), sh = sh && (y || !v[IT_Y].d);
	place(k, sw ? x : v[IT_X].d, sh ? y : v[IT_Y].d, w, h, sw, sh);
}
static void ctl_layout(Control* c) {
	QObj* o = &c->it.o;
	Val* v = o->v;
	double w = item_w(&c->it), h = item_h(&c->it);
	set_real(o, CT_AW, MAX(0, w - v[CT_LPAD].d - v[CT_RPAD].d));
	set_real(o, CT_AH, MAX(0, h - v[CT_TPAD].d - v[CT_BPAD].d));
	Item *k = as_item(slot_obj(o, CT_CONTENT)), *b = as_item(slot_obj(o, CT_BG));
	if (k) place(k, v[CT_LPAD].d + v[CT_FX].d * v[CT_AW].d, v[CT_TPAD].d + v[CT_FY].d * v[CT_AH].d, v[CT_FW].d * v[CT_AW].d, v[CT_FH].d * v[CT_AH].d, true, true);
	if (b) back(b, v[CT_LIN].d, v[CT_TIN].d, w - v[CT_LIN].d - v[CT_RIN].d, h - v[CT_TIN].d - v[CT_BIN].d, c->bgw || v[CT_LIN].d || v[CT_RIN].d, c->bgh || v[CT_TIN].d || v[CT_BIN].d);
}
static void ctl_implicit(Control* c) {
	QObj* o = &c->it.o;
	for (int i = 0; i < 2; i++) {
		Item* k = as_item(slot_obj(o, CT_CONTENT + i));
		set_real(o, CT_ICW + 2 * i, k ? k->o.v[IT_IW].d : 0);
		set_real(o, CT_ICH + 2 * i, k ? k->o.v[IT_IH].d : 0);
	}
}
static void ctl_geom(Item* it, RectF old) { ctl_layout((Control*) it); }
static void ctl_child_geom(Item* it, Item* k) {
	Control* c = (Control*) it;
	if (&k->o == slot_obj(&it->o, CT_CONTENT) || &k->o == slot_obj(&it->o, CT_BG)) ctl_implicit(c);
}
static void part_changed(QObj* o, int slot) {
	Control* c = (Control*) o;
	Item **was = slot == CT_BG ? &c->bg : &c->content, *k = as_item(slot_obj(o, slot));
	if (*was && *was != k && obj_alive(&(*was)->o) && (*was)->par == &c->it) item_set_parent(*was, NULL, -1);
	if (*was) obj_unref(&(*was)->o);
	*was = k;
	if (k) {
		obj_ref(&k->o);
		if (slot == CT_BG) {
			c->bgw = !k->wset, c->bgh = !k->hset;
			if (!k->o.v[IT_Z].d) set_real(&k->o, IT_Z, -1);
		}
		item_set_parent(k, &c->it, -1);
	}
	ctl_implicit(c);
	ctl_layout(c);
}
static void pads(Control* c) { // the more specific one wins
	Val* v = c->it.o.v;
	const int from[] = {CT_PAD, CT_PAD, CT_HPAD, CT_HPAD, CT_VPAD, CT_VPAD};
	for (int i = 0; i < 6; i++) { // not with set_real: that goes through set_pad and would count as set by the user
		if (c->own >> (i + 1) & 1 || v[CT_HPAD + i].d == v[from[i]].d) continue;
		slot_store(&c->it.o, CT_HPAD + i, v_real(v[from[i]].d));
		slot_notify(&c->it.o, CT_HPAD + i);
	}
	ctl_layout(c);
}
static bool set_pad(QObj* o, int slot, const Val* v) {
	Control* c = (Control*) o;
	uint32_t bit = 1u << (slot - CT_PAD);
	if (v) c->own |= bit;
	else c->own &= ~bit;
	if (v && o->v[slot].d != v->d) slot_store(o, slot, v_real(v->d)), slot_notify(o, slot);
	pads(c);
	return true;
}
static void inset_changed(QObj* o, int slot) { ctl_layout((Control*) o); }
static void size_changed(QObj* o, int slot) {
	Control* c = (Control*) o;
	if (c->busy) return;
	c->busy = true;
	Val* v = o->v + CT_FONT;
	if (slot == CT_FONT + F_PX) set_real(o, CT_FONT + F_PT, v[F_PX].i * .75);
	else if (slot == CT_FONT + F_PT) set_int(o, CT_FONT + F_PX, (int) lround(v[F_PT].d / .75));
	else if (slot == CT_FONT + F_BOLD) set_int(o, CT_FONT + F_WEIGHT, v[F_BOLD].b ? 700 : 400);
	else set_bool(o, CT_FONT + F_BOLD, v[F_WEIGHT].i > 500);
	c->busy = false;
}
static void scope_changed(QObj* o, int slot) { ((Item*) o)->focus_scope = o->v[slot].b; }
#define F(s) {CT_FONT + s
#define PAD(i, n) {i, n, T_REAL, PF_RESET, .set = set_pad}
#define RO(i, n) {i, n, T_REAL, PF_RO}
static const PropDef ctl_props[] = {F(F_FAMILY), "font.family", T_STR, .sdef = "Sans Serif"}, F(F_STYLE), "font.styleName", T_STR}, F(F_PX), "font.pixelSize", T_INT, .def = 12, .changed = size_changed},
    F(F_PT), "font.pointSize", T_REAL, .def = 9, .changed = size_changed}, F(F_WEIGHT), "font.weight", T_INT, .def = 400, .changed = size_changed}, F(F_BOLD), "font.bold", T_BOOL, .changed = size_changed},
    F(F_ITALIC), "font.italic", T_BOOL}, F(F_UNDER), "font.underline", T_BOOL}, F(F_STRIKE), "font.strikeout", T_BOOL}, F(F_OVER), "font.overline", T_BOOL}, F(F_LSP), "font.letterSpacing", T_REAL}, F(F_WSP), "font.wordSpacing", T_REAL},
    F(F_CAPS), "font.capitalization", T_INT}, F(F_FEATURES), "font.features", T_VAR}, F(F_AXES), "font.variableAxes", T_VAR}, F(F_HINTING), "font.hintingPreference", T_INT}, F(F_KERNING), "font.kerning", T_BOOL, .def = 1}, F(F_SHAPING), "font.preferShaping", T_BOOL, .def = 1},
    PAD(CT_PAD, "padding"), PAD(CT_HPAD, "horizontalPadding"), PAD(CT_VPAD, "verticalPadding"), PAD(CT_LPAD, "leftPadding"), PAD(CT_RPAD, "rightPadding"), PAD(CT_TPAD, "topPadding"), PAD(CT_BPAD, "bottomPadding"),
    {CT_LIN, "leftInset", T_REAL, .changed = inset_changed}, {CT_RIN, "rightInset", T_REAL, .changed = inset_changed}, {CT_TIN, "topInset", T_REAL, .changed = inset_changed}, {CT_BIN, "bottomInset", T_REAL, .changed = inset_changed}, {CT_SPACING, "spacing", T_REAL},
    RO(CT_AW, "availableWidth"), RO(CT_AH, "availableHeight"), {CT_CONTENT, "contentItem", T_OBJ, .changed = part_changed}, {CT_BG, "background", T_OBJ, .changed = part_changed},
    RO(CT_ICW, "implicitContentWidth"), RO(CT_ICH, "implicitContentHeight"), RO(CT_IBW, "implicitBackgroundWidth"), RO(CT_IBH, "implicitBackgroundHeight"),
    {CT_FX, "__fx", T_REAL, .changed = inset_changed}, {CT_FY, "__fy", T_REAL, .changed = inset_changed}, {CT_FW, "__fw", T_REAL, .def = 1, .changed = inset_changed}, {CT_FH, "__fh", T_REAL, .def = 1, .changed = inset_changed}, {CT_SCOPE, "__scope", T_BOOL, .changed = scope_changed}};
static const SigDef ctl_sigs[] = {{"pressed()", NULL} /* of the buttons; the brackets keep it apart from their property of that name */, {"__finish", NULL} /* everything is in place, no Component.onCompleted has run yet */};
static void ctl_complete(QObj* o) { emit_name(o, "__finish", 0, NULL); }
static void ctl_init(QObj* o) {
	((Item*) o)->vt = &ctl_vt;
}
static void ctl_destroy(QObj* o) {
	Control* c = (Control*) o;
	if (c->content) obj_unref(&c->content->o);
	if (c->bg) obj_unref(&c->bg->o);
	c->content = c->bg = NULL;
}
static TypeDef t_control = {.name = "NativeControl", .module = "QtQuick.NativeControls", .super = &t_item, .size = sizeof(Control), .nslots = CT_NSLOTS, PROPS(ctl_props), SIGS(ctl_sigs), .init = ctl_init, .complete = ctl_complete, .destroy = ctl_destroy};

// ---- ComboBox: the model behind one interface, and an index that knows who set it -----------------
enum { CB_MODEL = CT_NSLOTS, CB_COUNT, CB_INDEX, CB_REV /* moves with every change of the data */, CB_NSLOTS };
typedef struct { Control c; Rows r; bool own, ready; } Combo;
static void combo_store(QObj* o, int i) {
	if (o->v[CB_INDEX].i == i) return;
	slot_store(o, CB_INDEX, v_int(i));
	slot_notify(o, CB_INDEX);
}
static void combo_rows(void* ud) {
	QObj* o = ud;
	int n = rows_count(&((Combo*) o)->r);
	obj_ref(o);
	if (((Combo*) o)->ready && !n) combo_store(o, -1);
	if (obj_alive(o)) set_int(o, CB_COUNT, n);
	if (obj_alive(o)) set_int(o, CB_REV, o->v[CB_REV].i + 1);
	obj_unref(o);
}
static void combo_model(QObj* o, int slot) {
	Combo* c = (Combo*) o;
	JSValue v = val_to_js(&o->v[slot]);
	bool other = rows_set(&c->r, v);
	JS_FreeValue(js, v);
	if (!other) return;
	obj_ref(o);
	if (c->ready) combo_store(o, rows_count(&c->r) ? 0 : -1);
	if (obj_alive(o)) combo_rows(o);
	obj_unref(o);
}
static bool combo_index(QObj* o, int slot, const Val* v) {
	((Combo*) o)->own = true; // even -1 is a choice
	combo_store(o, v ? v->i : -1);
	return true;
}
static JSValue m_combo_ready(QObj* o, int argc, JSValueConst* argv) {
	Combo* c = (Combo*) o;
	c->ready = true;
	if (!c->own && rows_count(&c->r)) combo_store(o, 0);
	return JS_UNDEFINED;
}
static JSValue m_combo_data(QObj* o, int argc, JSValueConst* argv) {
	Combo* c = (Combo*) o;
	int i = (int) js_num(ARG(0));
	if (i < 0 || i >= rows_count(&c->r)) return JS_UNDEFINED;
	char* role = js_cstr(ARG(1));
	JSValue v = role && *role && strcmp(role, "modelData") ? rows_role(&c->r, i, role) : rows_data(&c->r, i);
	free(role);
	return v;
}
static void combo_ins(void* ud, int at, int n) { combo_rows(ud); }
static void combo_mov(void* ud, int from, int to) { combo_rows(ud); }
static void combo_init(QObj* o) {
	rows_init(&((Combo*) o)->r, &(ModelWatch) {combo_ins, combo_ins, combo_mov, combo_rows, o, combo_ins});
}
static void combo_destroy(QObj* o) { rows_clear(&((Combo*) o)->r); }
static const PropDef combo_props[] = {{CB_MODEL, "model", T_VAR, .changed = combo_model}, {CB_COUNT, "count", T_INT, PF_RO}, {CB_INDEX, "currentIndex", T_INT, .def = -1, .set = combo_index}, {CB_REV, "__rev", T_INT, PF_RO}};
static const MethodDef combo_methods[] = {{"__loaded", m_combo_ready, 0}, {"__data", m_combo_data, 2}};
static TypeDef t_combo = {.name = "NativeCombo", .module = "QtQuick.NativeControls", .super = &t_control, .size = sizeof(Combo), .nslots = CB_NSLOTS, PROPS(combo_props), METHODS(combo_methods), .init = combo_init, .destroy = combo_destroy};

// ---- Tumbler: how many entries there are, which index is possible, and what follows from the count until it is set --------
enum { TU_MODEL, TU_COUNT, TU_INDEX, TU_ITEMS, TU_WRAP, TU_DECEL, TU_NSLOTS };
typedef struct { QObj o; Rows r; bool ready, wrap, decel; } Tumbler;
static void tumbler_store(QObj* o, int slot, Val v, bool same) {
	if (!same && obj_alive(o)) slot_store(o, slot, v), slot_notify(o, slot);
}
static void tumbler_at(QObj* o, int i) { tumbler_store(o, TU_INDEX, v_int(i), o->v[TU_INDEX].i == i); }
static void tumbler_ends(QObj* o, bool wrap) {
	tumbler_store(o, TU_WRAP, v_bool(wrap), o->v[TU_WRAP].b == wrap);
	double d = wrap ? 100 : 1500;
	if (!((Tumbler*) o)->decel) tumbler_store(o, TU_DECEL, v_real(d), o->v[TU_DECEL].d == d);
}
static void tumbler_rows(void* ud) {
	QObj* o = ud;
	Tumbler* t = ud;
	int n = rows_count(&t->r);
	obj_ref(o);
	if (n && !t->wrap) tumbler_ends(o, n >= o->v[TU_ITEMS].i);
	if (obj_alive(o)) set_int(o, TU_COUNT, n);
	if (obj_alive(o) && t->ready && (o->v[TU_INDEX].i >= n || o->v[TU_INDEX].i < 0)) tumbler_at(o, n ? 0 : -1);
	obj_unref(o);
}
static void tumbler_model(QObj* o, int slot) {
	JSValue v = val_to_js(&o->v[slot]);
	if (rows_set(&((Tumbler*) o)->r, v)) tumbler_rows(o);
	JS_FreeValue(js, v);
}
static bool tumbler_index(QObj* o, int slot, const Val* v) { // while loading anything may still become possible
	int i = v ? v->i : -1, n = rows_count(&((Tumbler*) o)->r);
	if (i >= -1 && (!((Tumbler*) o)->ready || (n ? i >= 0 && i < n : i < 0))) tumbler_at(o, i);
	return true;
}
static bool tumbler_wrap(QObj* o, int slot, const Val* v) {
	((Tumbler*) o)->wrap = v != NULL;
	tumbler_ends(o, v ? v->b : !o->v[TU_COUNT].i || o->v[TU_COUNT].i >= o->v[TU_ITEMS].i);
	return true;
}
static bool tumbler_decel(QObj* o, int slot, const Val* v) {
	((Tumbler*) o)->decel = v != NULL;
	double d = v ? v->d : o->v[TU_WRAP].b ? 100 : 1500;
	tumbler_store(o, slot, v_real(d), o->v[slot].d == d);
	return true;
}
static JSValue m_tumbler_ready(QObj* o, int argc, JSValueConst* argv) {
	((Tumbler*) o)->ready = true;
	tumbler_rows(o);
	return JS_UNDEFINED;
}
static void tumbler_ins(void* ud, int at, int n) { tumbler_rows(ud); }
static void tumbler_mov(void* ud, int from, int to) {}
static void tumbler_init(QObj* o) {
	rows_init(&((Tumbler*) o)->r, &(ModelWatch) {tumbler_ins, tumbler_ins, tumbler_mov, tumbler_rows, o, tumbler_ins});
}
static void tumbler_destroy(QObj* o) { rows_clear(&((Tumbler*) o)->r); }
static const PropDef tumbler_props[] = {{TU_MODEL, "model", T_VAR, .changed = tumbler_model}, {TU_COUNT, "count", T_INT, PF_RO}, {TU_INDEX, "currentIndex", T_INT, .def = -1, .set = tumbler_index}, {TU_ITEMS, "visibleItemCount", T_INT, .def = 5},
    {TU_WRAP, "wrap", T_BOOL, PF_RESET, .def = 1, .set = tumbler_wrap}, {TU_DECEL, "flickDeceleration", T_REAL, PF_RESET, .def = 100, .set = tumbler_decel}};
static const MethodDef tumbler_methods[] = {{"__ready", m_tumbler_ready, 0}};
static TypeDef t_tumbler = {.name = "NativeTumbler", .module = "QtQuick.NativeControls", .size = sizeof(Tumbler), .nslots = TU_NSLOTS, PROPS(tumbler_props), METHODS(tumbler_methods), .init = tumbler_init, .destroy = tumbler_destroy};

// ---- TextField, TextArea and Label: the text items with a palette ---------------------------------
extern TypeDef t_text, t_textinput, t_textedit;
static TypeDef t_label = {.name = "NativeLabel", .module = "QtQuick.NativeControls", .super = &t_text};
enum { OWN_W, OWN_H, OWN_SET, OWN_N }; // see own_slots
static PropDef own_props[2][OWN_N];
static TypeDef t_field = {.name = "NativeField", .module = "QtQuick.NativeControls", .super = &t_textinput, PROPS(own_props[0])};
static TypeDef t_area = {.name = "NativeArea", .module = "QtQuick.NativeControls", .super = &t_textedit, PROPS(own_props[1])};

// The text items publish the size of the text as their implicit size; a field has one of its own, written in QML.
// It is kept after the item's own slots, and TextField.qml puts it back whenever the text has replaced it.
static Val* own_slots(QObj* o) {
	TypeDef* t = o->type;
	while (t != &t_field && t != &t_area) t = t->super;
	return o->v + t->super->nslots;
}
static void own_apply(QObj* o) {
	const Val* v = own_slots(o);
	int set = v[OWN_SET].i;
	item_set_implicit((Item*) o, set & 1 ? v[OWN_W].d : o->v[IT_IW].d, set & 2 ? v[OWN_H].d : o->v[IT_IH].d);
}
static bool own_set(QObj* o, int slot, const Val* v) {
	Val* own = own_slots(o);
	int bit = slot == IT_IW ? 1 : 2;
	if (v) own[slot == IT_IW ? OWN_W : OWN_H].d = v->d, own[OWN_SET].i |= bit;
	else own[OWN_SET].i &= ~bit;
	own_apply(o);
	return true;
}
static void own_hook(TypeDef* t, SlotInfo si[2], PropDef pd[2]) {
	for (int i = 0; i < 2; i++) {
		int s = i ? IT_IH : IT_IW;
		si[i] = *t->shape->slots.d[s], pd[i] = *si[i].def;
		pd[i].set = own_set, pd[i].changed = NULL, si[i].def = &pd[i];
		t->shape->slots.d[s] = &si[i];
	}
}
static JSValue m_keep(QObj* o, int argc, JSValueConst* argv) {
	QObj* t = js_obj(ARG(0));
	if (t) own_apply(t);
	return JS_UNDEFINED;
}

// ---- Ctl.write: what the user's hand changes keeps the binding the property has ------------------
static JSValue m_write(QObj* o, int argc, JSValueConst* argv) {
	QObj* t = js_obj(ARG(0));
	char* n = js_cstr(ARG(1));
	int s = t ? slot_find(t, n) : -1;
	free(n);
	return JS_NewBool(js, s >= 0 && set_slot_js(t, s, ARG(2), false));
}
// ---- Ctl.part(control, "slot", item): the item, shown in the control instead of the one `slot` remembers. For a binding:
// a handler for the change does not run for the part a control starts with -----------------------
static JSValue m_part(QObj* o, int argc, JSValueConst* argv) {
	QObj *c = js_obj(ARG(0)), *k = js_obj(ARG(2));
	char* n = js_cstr(ARG(1));
	int s = c ? slot_find(c, n) : -1;
	free(n);
	if (s < 0) return JS_UNDEFINED;
	Item* was = as_item(slot_obj(c, s));
	if (was && &was->o != k && was->par == as_item(c)) item_set_parent(was, NULL, -1);
	set_obj(c, s, k);
	if (as_item(k)) item_set_parent(as_item(k), as_item(c), -1);
	return JS_NewBool(js, k != NULL);
}
// ---- Ctl.fit(item, x, y, w, h, free): a background of an item that is no Control; Ctl.loose(item) tells which sizes are free and puts it below ---
static JSValue m_loose(QObj* o, int argc, JSValueConst* argv) {
	Item* k = as_item(js_obj(ARG(0)));
	if (k && !k->o.v[IT_Z].d) set_real(&k->o, IT_Z, -1);
	return JS_NewInt32(js, k ? (!k->wset) | (!k->hset) << 1 : 0);
}
static JSValue m_fit(QObj* o, int argc, JSValueConst* argv) {
	Item* k = as_item(js_obj(ARG(0)));
	int free = (int) js_num(ARG(5));
	if (k) back(k, js_num(ARG(1)), js_num(ARG(2)), js_num(ARG(3)), js_num(ARG(4)), free & 1, free & 2);
	return JS_NewBool(js, k != NULL);
}
// ---- Ctl.lay(item, x, y, w, h, free): in place, resized where it is free to be; Ctl.lay(item) tells what is, before the first time -----
static JSValue m_lay(QObj* o, int argc, JSValueConst* argv) {
	Item* k = as_item(js_obj(ARG(0)));
	if (!k) return JS_NewInt32(js, 0);
	if (argc > 5) {
		int free = (int) js_num(ARG(5));
		item_set_pos(k, js_num(ARG(1)), js_num(ARG(2)));
		item_set_size(k, free & 1 ? js_num(ARG(3)) : item_w(k), free & 2 ? js_num(ARG(4)) : item_h(k));
	}
	return JS_NewInt32(js, (!k->wset) | (!k->hset) << 1);
}
// ---- Ctl.send(object, "signal", ...): for a signal that has the name of a property -----------------------
static JSValue m_send(QObj* o, int argc, JSValueConst* argv) {
	QObj* t = js_obj(ARG(0));
	char* n = js_cstr(ARG(1));
	if (t && n) emit_name(t, n, argc > 2 ? argc - 2 : 0, argv + 2);
	free(n);
	return JS_UNDEFINED;
}
// ---- Ctl.control(item): the control the item is or belongs to ------------------------------------------
static JSValue m_control(QObj* o, int argc, JSValueConst* argv) {
	Item* k = as_item(js_obj(ARG(0)));
	while (k && !obj_isa(&k->o, &t_control) && !obj_isa(&k->o, &t_field) && !obj_isa(&k->o, &t_area)) k = k->par;
	return obj_js(k ? &k->o : NULL);
}
// ---- Ctl.drop(item): destroyed, also when QML code may not do it itself ------------------------------------
static JSValue m_drop(QObj* o, int argc, JSValueConst* argv) {
	QObj* k = js_obj(ARG(0));
	if (k) obj_delete_later(k);
	return JS_UNDEFINED;
}
static JSValue m_sentinel(QObj* o, int argc, JSValueConst* argv), m_pressed(QObj* o, int argc, JSValueConst* argv);
static void overlay_sentinel(Item* root);
static const MethodDef impl_methods[] = {{"sentinel", m_sentinel, 1}, {"pressed", m_pressed, 2}, {"drop", m_drop, 1}, {"control", m_control, 1}, {"send", m_send, 2}, {"lay", m_lay, 6}, {"write", m_write, 3}, {"keep", m_keep, 1}, {"part", m_part, 3}, {"loose", m_loose, 1}, {"fit", m_fit, 6}};
static TypeDef t_impl = {.name = "Ctl", .module = "QtQuick.NativeControls", .size = sizeof(QObj), METHODS(impl_methods), .fl = TF_SINGLETON};

// ---- Popup: what Popup.qml cannot say in QML ----------------------------------------------------
enum { PO_VISIBLE, PO_OPENED, PO_CENTER, PO_NSLOTS };
typedef struct { QObj o; struct ItemTrans* run; bool want; } Popup;
static bool set_visible(QObj* o, int slot, const Val* v) { // a request: `visible` itself changes when the popup does
	JSValue on = JS_NewBool(js, v && v->b);
	((Popup*) o)->want = v && v->b; // while loading nobody listens yet
	emit_name(o, "wanted", 1, &on);
	return true;
}
static JSValue m_host(QObj* o, int argc, JSValueConst* argv) {
	Item* it = as_item(o->parent);
	return obj_js(it ? &it->o : NULL);
}
static JSValue m_attach(QObj* o, int argc, JSValueConst* argv) { // on top of everything in the window of the second one
	Item *layer = as_item(js_obj(ARG(0))), *host = as_item(js_obj(ARG(1)));
	if (host && slot_find(&host->o, "__overlay") >= 0 && host->par && host->par->par) item_set_parent(host, item_root(host), -1); // made before its surroundings were in the window
	if (layer && host) item_set_parent(layer, item_root(host), -1), overlay_sentinel(item_root(host));
	return JS_UNDEFINED;
}
static JSValue m_wanted(QObj* o, int argc, JSValueConst* argv) {
	Popup* p = (Popup*) o;
	if (argc) p->want = JS_ToBool(js, ARG(0));
	return JS_NewBool(js, p->want);
}
static JSValue m_shown(QObj* o, int argc, JSValueConst* argv) {
	bool on = JS_ToBool(js, ARG(0));
	slot_store(o, PO_VISIBLE, v_bool(on));
	if (on) emit_name(o, "aboutToShow", 0, NULL); // sees the new value, but before visibleChanged
	slot_notify(o, PO_VISIBLE);
	return JS_UNDEFINED;
}
static JSValue m_opened(QObj* o, int argc, JSValueConst* argv) {
	bool on = JS_ToBool(js, ARG(0));
	set_bool(o, PO_OPENED, on);
	if (on) emit_name(o, "opened", 0, NULL);
	return JS_UNDEFINED;
}
static void run_done(void* ud, Item* it) {
	Popup* p = ud;
	p->run = NULL;
	emit_name(&p->o, "settled", 0, NULL);
}
static JSValue m_run(QObj* o, int argc, JSValueConst* argv) {
	Popup* p = (Popup*) o;
	Item* it = as_item(js_obj(ARG(1)));
	QObj* t = js_obj(ARG(0));
	if (p->run) trans_stop(p->run), p->run = NULL;
	if (t && it) p->run = trans_run(t, it, 0, it->o.v[IT_X].d, it->o.v[IT_Y].d, it->o.v[IT_X].d, it->o.v[IT_Y].d, run_done, p);
	if (!p->run) emit_name(o, "settled", 0, NULL);
	return JS_UNDEFINED;
}
static void popup_destroy(QObj* o) {
	Popup* p = (Popup*) o;
	if (p->run) trans_stop(p->run), p->run = NULL;
}
static const PropDef popup_props[] = {{PO_VISIBLE, "visible", T_BOOL, .set = set_visible}, {PO_OPENED, "opened", T_BOOL, PF_RO}, {PO_CENTER, "anchors.centerIn", T_OBJ}};
static const SigDef popup_sigs[] = {{"opened", NULL}, {"aboutToShow", NULL}, {"wanted", "on"}, {"settled", NULL}};
static const MethodDef popup_methods[] = {{"__host", m_host, 0}, {"__attach", m_attach, 2}, {"__wanted", m_wanted, 1}, {"__shown", m_shown, 1}, {"__opened", m_opened, 1}, {"__run", m_run, 2}};
static TypeDef t_popup = {.name = "NativePopup", .module = "QtQuick.NativeControls", .size = sizeof(Popup), .nslots = PO_NSLOTS, PROPS(popup_props), SIGS(popup_sigs), METHODS(popup_methods), .destroy = popup_destroy};

// ---- ScrollBar.vertical / ScrollBar.horizontal ------------------------------------------------
static void bar_changed(QObj* o, int slot) {
	QObj* b = slot_obj(o, slot);
	Item *host = as_item(o->parent), *it = as_item(b);
	int f = b ? slot_find(b, "__flick") : -1, d = b ? slot_find(b, "orientation") : -1;
	if (!host || !it || f < 0 || d < 0) return;
	if (!it->par || slot_find(&it->par->o, "contentY") < 0) item_set_parent(it, host, -1);
	JSValue way = JS_NewInt32(js, slot ? 1 : 2);
	set_slot_js(b, d, way, true); // not a plain write: the default is a binding that may still have to run
	int view = slot_find(&host->o, "__flickable"); // a ScrollView
	set_obj(b, f, view >= 0 ? slot_obj(&host->o, view) : &host->o);
}
static const PropDef bar_props[] = {{0, "vertical", T_OBJ, .changed = bar_changed}, {1, "horizontal", T_OBJ, .changed = bar_changed}};
static TypeDef t_bar_att = {.name = "ScrollBarAttached", .size = sizeof(QObj), .nslots = 2, PROPS(bar_props)};
// in a module of its own: the name must be known, but must not hide ScrollBar.qml
static TypeDef t_bar = {.name = "ScrollBar", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_bar_att};
static TypeDef t_indicator = {.name = "ScrollIndicator", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_bar_att};

QObj* create_from_source(const char* src, const char* name, QObj* parent);
// ---- ToolTip.text, ToolTip.visible, ...: a ToolTip of the item's own, made when it is first shown -----------------------
enum { TT_TEXT, TT_DELAY, TT_TIMEOUT, TT_VISIBLE, TT_TIP, TT_NSLOTS };
static void tip_set(QObj* t, const char* n, JSValue v) { obj_set(t, n, v); }
static void tip_changed(QObj* o, int slot);
static void tip_make(QObj* o, bool on) {
	if (on && !slot_obj(o, TT_TIP) && as_item(o->parent)) {
		QObj* t = create_from_source("import QtQuick.Controls\nToolTip { property var __for; onVisibleChanged: if (__for) __for.__shown(visible) }", "ToolTip", o);
		if (!t) return;
		set_obj(o, TT_TIP, t);
		tip_set(t, "parent", obj_js(o->parent));
		tip_set(t, "__for", obj_js(o));
		tip_changed(o, -1);
	}
}
static void tip_changed(QObj* o, int slot) {
	QObj* t = slot_obj(o, TT_TIP);
	if (!t) return;
	if (slot < 0 || slot == TT_TEXT) tip_set(t, "text", obj_get(o, "text"));
	if (slot < 0 || slot == TT_DELAY) tip_set(t, "delay", obj_get(o, "delay"));
	if (slot < 0 || slot == TT_TIMEOUT) tip_set(t, "timeout", obj_get(o, "timeout"));
}
static bool tip_visible(QObj* o, int slot, const Val* v) { // a request: the slot follows the tip, which may wait
	tip_make(o, v && v->b);
	QObj* t = slot_obj(o, TT_TIP);
	if (t) tip_set(t, "visible", JS_NewBool(js, v && v->b));
	return true;
}
static JSValue m_tip_shown(QObj* o, int argc, JSValueConst* argv) {
	slot_store(o, TT_VISIBLE, v_bool(JS_ToBool(js, ARG(0)))), slot_notify(o, TT_VISIBLE);
	return JS_UNDEFINED;
}
static JSValue m_tip_show(QObj* o, int argc, JSValueConst* argv) {
	tip_make(o, true);
	QObj* t = slot_obj(o, TT_TIP);
	if (!t) return JS_UNDEFINED;
	JSValue self = obj_js(t), fn = obj_get(t, "show");
	JS_FreeValue(js, js_callv(fn, self, argc, argv));
	JS_FreeValue(js, self), JS_FreeValue(js, fn);
	return JS_UNDEFINED;
}
static JSValue m_tip_hide(QObj* o, int argc, JSValueConst* argv) { return tip_set(o, "visible", JS_FALSE), JS_UNDEFINED; }
static const PropDef tip_props[] = {{TT_TEXT, "text", T_STR, .changed = tip_changed}, {TT_DELAY, "delay", T_INT, .def = 700, .changed = tip_changed}, {TT_TIMEOUT, "timeout", T_INT, .def = 10000, .changed = tip_changed}, {TT_VISIBLE, "visible", T_BOOL, .set = tip_visible}, {TT_TIP, "toolTip", T_OBJ, PF_RO}};
static const MethodDef tip_methods[] = {{"show", m_tip_show, 2}, {"hide", m_tip_hide, 0}, {"__shown", m_tip_shown, 1}};
static TypeDef t_tip_att = {.name = "ToolTipAttached", .size = sizeof(QObj), .nslots = TT_NSLOTS, PROPS(tip_props), METHODS(tip_methods)};
static TypeDef t_tip = {.name = "ToolTip", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_tip_att};

// ---- ContextMenu.menu, ContextMenu.onRequested: a right press that nothing else wanted -----------------------------------
enum { CM_MENU, CM_NSLOTS };
typedef struct { QObj o; bool set; } CtxMenu; // `set`: chosen in QML, be it null
static TypeDef t_ctx;
static bool ctx_set(QObj* o, int slot, const Val* v) {
	((CtxMenu*) o)->set = true;
	if (val_eq(&o->v[slot], v)) return true;
	slot_store(o, slot, *v); // takes a reference of its own
	slot_notify(o, slot);
	return true;
}
static void ctx_own(QObj* o, int slot) { // text fields have a menu from the start; made when somebody looks
	CtxMenu* c = (CtxMenu*) o;
	if (c->set || !o->parent || (o->parent->type != &t_field && o->parent->type != &t_area)) return;
	c->set = true;
	QObj* m = create_from_source("import QtQuick.Controls\nTextEditingContextMenu { }", "ContextMenu", o);
	if (!m) return;
	obj_set(m, "editor", obj_js(o->parent)), obj_set(m, "parent", obj_js(o->parent));
	slot_store(o, CM_MENU, v_obj(m));
}
bool context_menu(Item* it, double x, double y) { // false: the next item below may have one
	QObj* a = attached_get(&it->o, &t_ctx, it->o.type == &t_field || it->o.type == &t_area);
	if (!a) return false;
	int k = sig_find(a, "requested");
	bool heard = sig_connected(a, k);
	if (!slot_get(a, CM_MENU)->o && !heard) return false;
	obj_ref(a);
	JSValue p = JS_NewObject(js);
	js_set(p, "x", JS_NewFloat64(js, x)), js_set(p, "y", JS_NewFloat64(js, y));
	if (heard) emit(a, k, 1, (JSValueConst*) &p);
	QObj* m = obj_alive(a) ? slot_obj(a, CM_MENU) : NULL;
	if (m) {
		JSValue self = obj_js(m), fn = obj_get(m, "popup"), args[] = {obj_js(&it->o), p};
		JS_FreeValue(js, js_callv(fn, self, 2, (JSValueConst*) args));
		JS_FreeValue(js, args[0]), JS_FreeValue(js, fn), JS_FreeValue(js, self);
	}
	JS_FreeValue(js, p);
	obj_unref(a);
	return true;
}
static const PropDef ctx_props[] = {{CM_MENU, "menu", T_OBJ, .set = ctx_set, .refresh = ctx_own}};
static const SigDef ctx_sigs[] = {{"requested", "position"}};
static TypeDef t_ctx_att = {.name = "ContextMenuAttached", .size = sizeof(CtxMenu), .nslots = CM_NSLOTS, PROPS(ctx_props), SIGS(ctx_sigs)};
static TypeDef t_ctx = {.name = "ContextMenu", .module = "QtQuick.Controls", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_ctx_att};

// ---- ButtonGroup.group ------------------------------------------------------------------------
static void group_changed(QObj* o, int slot) {
	QObj *was = o->parent, *g = slot_obj(o, 0);
	if (!was || !g) return;
	JSValue b = obj_js(was), self = obj_js(g), fn = obj_get(g, "addButton");
	JS_FreeValue(js, js_callv(fn, self, 1, &b));
	JS_FreeValue(js, b), JS_FreeValue(js, self), JS_FreeValue(js, fn);
}
static const PropDef group_props[] = {{0, "group", T_OBJ, .changed = group_changed}};
static TypeDef t_group_att = {.name = "ButtonGroupAttached", .size = sizeof(QObj), .nslots = 1, PROPS(group_props)};
static TypeDef t_group = {.name = "ButtonGroup", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_group_att};
static TypeDef t_agroup = {.name = "ActionGroup", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_group_att};

// ---- Overlay.overlay: an item over the whole window; Overlay.modal, Overlay.modeless: what dims it behind a popup --------
enum { OV_OVERLAY, OV_MODAL, OV_MODELESS, OV_NSLOTS };
static QObj** overs; // every attached one: they tell of presses in their window
static int novers, cap_overs;
static void overlay_init(QObj* o) {
	if (novers == cap_overs) overs = xrealloc(overs, (cap_overs = cap_overs ? 2 * cap_overs : 8) * sizeof *overs);
	overs[novers++] = o;
}
static void overlay_destroy(QObj* o) {
	for (int i = 0; i < novers; i++) if (overs[i] == o) { memmove(overs + i, overs + i + 1, (--novers - i) * sizeof *overs); break; }
	if (!novers) free(overs), overs = NULL, cap_overs = 0;
}
static Item* overlay_root(QObj* o) {
	Item* it = NULL;
	for (QObj* p = o->parent; p && !it; p = p->parent) it = as_item(p); // a popup: the window it was declared in
	return it ? item_root(it) : NULL;
}
static Item* overlay_child(Item* root, const char* mark) {
	for (int i = 0; root && i < root->nch; i++) if (slot_find(&root->ch[i]->o, mark) >= 0) return root->ch[i];
	return NULL;
}
static void overlay_sentinel(Item* root) { // sees every press in the window first
	if (!root || overlay_child(root, "__sentinel")) return;
	QObj* n = create_from_source("import QtQuick\nimport QtQuick.NativeControls\nItem { id: s; property bool __sentinel: true; z: 1000003; width: parent ? parent.width : 0; height: parent ? parent.height : 0; "
	    "PointHandler { acceptedButtons: Qt.LeftButton; onActiveChanged: Ctl.pressed(s.parent, active) } }", "Overlay", &root->o);
	if (as_item(n)) item_set_parent(as_item(n), root, -1);
}
static JSValue m_sentinel(QObj* o, int argc, JSValueConst* argv) { return overlay_sentinel(as_item(js_obj(ARG(0)))), JS_UNDEFINED; }
static JSValue m_pressed(QObj* o, int argc, JSValueConst* argv) { // Ctl.pressed(root, down): only told while a popup shows or there is a drawer
	Item* root = as_item(js_obj(ARG(0)));
	const char* sig = JS_ToBool(js, ARG(1)) ? "pressed" : "released";
	bool on = false;
	for (int i = 0; root && i < root->nch && !on; i++) {
		QObj* k = &root->ch[i]->o;
		on = slot_find(k, "__drawer") >= 0 || (slot_find(k, "__modal") >= 0 && k->v[IT_VISIBLE].b);
	}
	if (!on) return JS_UNDEFINED;
	Item* over = overlay_child(root, "__overlay");
	if (over) emit_name(&over->o, sig, 0, NULL);
	int n = novers;
	QObj** all = xmalloc((n + 1) * sizeof *all);
	for (int i = 0; i < n; i++) all[i] = overs[i];
	for (int i = 0; i < n; i++) {
		bool there = false; // a handler may have destroyed it
		for (int k = 0; k < novers && !there; k++) there = overs[k] == all[i];
		if (there && overlay_root(all[i]) == root) emit_name(all[i], sig, 0, NULL);
	}
	free(all);
	return JS_UNDEFINED;
}
static void overlay_refresh(QObj* o, int slot) {
	Item *root = overlay_root(o), *over = overlay_child(root, "__overlay");
	if (root && !over) {
		QObj* n = create_from_source("import QtQuick\nItem { signal pressed(); signal released(); property bool __overlay: true; z: 1000000; width: parent ? parent.width : 0; height: parent ? parent.height : 0 }", "Overlay", &root->o);
		if ((over = as_item(n))) item_set_parent(over, root, -1);
	}
	slot_store(o, slot, v_obj(over ? &over->o : NULL));
}
static const PropDef overlay_props[] = {{OV_OVERLAY, "overlay", T_OBJ, PF_RO, .refresh = overlay_refresh}, {OV_MODAL, "modal", T_OBJ, PF_COMP}, {OV_MODELESS, "modeless", T_OBJ, PF_COMP}};
static const SigDef overlay_sigs[] = {{"pressed", NULL}, {"released", NULL}};
static TypeDef t_overlay_att = {.name = "OverlayAttached", .size = sizeof(QObj), .nslots = OV_NSLOTS, PROPS(overlay_props), SIGS(overlay_sigs), .init = overlay_init, .destroy = overlay_destroy};
#define OVERLAY(m) {.name = "Overlay", .module = m, .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_overlay_att}
static TypeDef t_overlay[] = {OVERLAY("QtQuick.Controls"), OVERLAY("QtQuick.Templates")}; // no file of that name, so nothing to hide

// ---- what a container tells its pages: SwipeView.index, TabBar.index, StackView.status, ... -----------------
static JSValue m_att_set(QObj* o, int argc, JSValueConst* argv) { // __set("property", value)
	char* n = js_cstr(ARG(0));
	int s = slot_find(o, n);
	free(n);
	if (s >= 0) set_slot_js(o, s, ARG(1), false);
	return JS_UNDEFINED;
}
static const MethodDef att_methods[] = {{"__set", m_att_set, 2}};
static const PropDef swipe_props[] = {{0, "index", T_INT, .def = -1}, {1, "isCurrentItem", T_BOOL}, {2, "isNextItem", T_BOOL}, {3, "isPreviousItem", T_BOOL}, {4, "view", T_OBJ}};
static const PropDef tab_props[] = {{0, "index", T_INT, .def = -1}, {1, "tabBar", T_OBJ}, {2, "position", T_INT}};
static const PropDef stack_props[] = {{0, "index", T_INT, .def = -1}, {1, "view", T_OBJ}, {2, "status", T_INT}};
static const SigDef stack_sigs[] = {{"activated", NULL}, {"activating", NULL}, {"deactivated", NULL}, {"deactivating", NULL}, {"removed", NULL}};
static const PropDef reel_props[] = {{0, "tumbler", T_OBJ}, {1, "displacement", T_REAL}};
static const PropDef role_props[] = {{0, "buttonRole", T_INT, .def = -1}, {1, "buttonBox", T_OBJ}};
enum { SV_VIEW, SV_MINW, SV_MINH, SV_PW, SV_PH, SV_MAXW, SV_MAXH, SV_FILLW, SV_FILLH, SV_NSLOTS };
static bool split_set(QObj* o, int slot, const Val* v) {
	double d = v ? v->d : slot < SV_PW ? 0 : slot < SV_MAXW ? -1 : INFINITY;
	if (o->v[slot].d != d) slot_store(o, slot, v_real(d)), slot_notify(o, slot);
	return true;
}
#define SP(s, n, ...) {s, n, T_REAL, PF_RESET, .set = split_set, __VA_ARGS__}
static const PropDef split_props[] = {{SV_VIEW, "view", T_OBJ}, SP(SV_MINW, "minimumWidth"), SP(SV_MINH, "minimumHeight"), SP(SV_PW, "preferredWidth", .def = -1), SP(SV_PH, "preferredHeight", .def = -1),
    SP(SV_MAXW, "maximumWidth", .def = INFINITY), SP(SV_MAXH, "maximumHeight", .def = INFINITY), {SV_FILLW, "fillWidth", T_BOOL}, {SV_FILLH, "fillHeight", T_BOOL}};
static const PropDef grip_props[] = {{0, "hovered", T_BOOL}, {1, "pressed", T_BOOL}};
static TypeDef t_grip_att = {.name = "SplitHandleAttached", .size = sizeof(QObj), .nslots = 2, PROPS(grip_props), METHODS(att_methods)};
#define GRIP(m) {.name = "SplitHandle", .module = m, .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_grip_att}
static TypeDef t_grip[] = {GRIP("QtQuick.Controls"), GRIP("QtQuick.Templates")};
static TypeDef t_page_att[] = {
    {.name = "SwipeViewAttached", .size = sizeof(QObj), .nslots = 5, PROPS(swipe_props), METHODS(att_methods)},
    {.name = "TabBarAttached", .size = sizeof(QObj), .nslots = 3, PROPS(tab_props), METHODS(att_methods)},
    {.name = "StackViewAttached", .size = sizeof(QObj), .nslots = 3, PROPS(stack_props), SIGS(stack_sigs), METHODS(att_methods)},
    {.name = "DialogButtonBoxAttached", .size = sizeof(QObj), .nslots = 2, PROPS(role_props), METHODS(att_methods)},
    {.name = "SplitViewAttached", .size = sizeof(QObj), .nslots = SV_NSLOTS, PROPS(split_props), METHODS(att_methods)},
    {.name = "TumblerAttached", .size = sizeof(QObj), .nslots = 2, PROPS(reel_props), METHODS(att_methods)}};
#define PAGES(n, i) {.name = n, .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_page_att[i]}
static TypeDef t_pages[] = {PAGES("SwipeView", 0), PAGES("TabBar", 1), PAGES("StackView", 2), PAGES("DialogButtonBox", 3), PAGES("SplitView", 4), PAGES("Tumbler", 5)};

// ---- ApplicationWindow.window and friends: read from the window around the item, if it is one ----------------
enum { AW_WINDOW, AW_CONTENT, AW_HEADER, AW_FOOTER, AW_MENU, AW_FOCUS, AW_NSLOTS };
static void app_refresh(QObj* o, int slot) {
	static const char* const from[] = {NULL, "__body", "header", "footer", "menuBar", "activeFocusControl"};
	JSAtom name = JS_NewAtom(js, "Window");
	TypeDef* t = attached_type(name);
	JS_FreeAtom(js, name);
	QObj* w = NULL;
	for (QObj* p = t ? o->parent : NULL; p && !w;) { // what is in a popup that was never open: the window the popup was declared in
		QObj* a = attached_get(p, t, true);
		w = a ? slot_get(a, slot_find(a, "window"))->o : NULL;
		p = as_item(p) ? item_root(as_item(p))->o.parent : p->parent;
	}
	int s = w && slot_find(w, "__body") >= 0 ? slot ? slot_find(w, from[slot]) : 0 : -1;
	slot_store(o, slot, v_obj(s < 0 ? NULL : slot ? slot_get(w, s)->o : w));
}
#define AW(s, n) {s, n, T_OBJ, PF_RO, .refresh = app_refresh}
static const PropDef app_props[] = {AW(AW_WINDOW, "window"), AW(AW_CONTENT, "contentItem"), AW(AW_HEADER, "header"), AW(AW_FOOTER, "footer"), AW(AW_MENU, "menuBar"), AW(AW_FOCUS, "activeFocusControl")};
static TypeDef t_app_att = {.name = "ApplicationWindowAttached", .size = sizeof(QObj), .nslots = AW_NSLOTS, PROPS(app_props)};
static TypeDef t_app = {.name = "ApplicationWindow", .module = "QtQuick.NativeAttached", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_app_att};

// ---- NativeList: children of any kind, in the order they were written --------------------------------
static const PropDef list_props[] = {{0, "items", T_LIST}};
static TypeDef t_list = {.name = "NativeList", .module = "QtQuick.NativeControls", .size = sizeof(QObj), .nslots = 1, PROPS(list_props), .default_prop = "items"};

void reg_controls(void) {
	ctl_vt = (ItemVt) {.geom = ctl_geom, .child_geom = ctl_child_geom};
	type_register(&t_control);
	type_register(&t_combo);
	type_register(&t_tumbler);
	type_register(&t_impl);
	static SlotInfo own_si[2][2];
	static PropDef own_pd[2][2];
	TypeDef* texts[] = {&t_label, &t_field, &t_area};
	for (int i = 0; i < 3; i++) {
		texts[i]->size = texts[i]->super->size, texts[i]->nslots = texts[i]->super->nslots + (i ? OWN_N : 0);
		if (i) for (int k = 0; k < OWN_N; k++) own_props[i - 1][k] = (PropDef) {texts[i]->super->nslots + k, (const char*[]) {"__ownWidth", "__ownHeight", "__ownSet"}[k], k == OWN_SET ? T_INT : T_REAL};
		type_register(texts[i]);
		if (i) own_hook(texts[i], own_si[i - 1], own_pd[i - 1]);
	}
	type_register(&t_popup);
	type_register(&t_list);
	type_register(&t_bar);
	type_register(&t_indicator);
	type_register(&t_tip);
	type_register(&t_ctx);
	type_register(&t_group);
	type_register(&t_agroup);
	type_register(&t_overlay[0]);
	type_register(&t_overlay[1]);
	for (int i = 0; i < LEN(t_pages); i++) type_register(&t_pages[i]);
	type_register(&t_grip[0]);
	type_register(&t_grip[1]);
	type_register(&t_app);
}
