// palette: Item.palette with its colour groups, and SystemPalette. A role that an item does not set comes from the
// nearest ancestor that does, then from the default colours of Qt's Fusion style.
#include "engine_int.h"
#include "modules.h"
#include "scene.h"

enum { ROLES = 21, P_ACTIVE = ROLES, P_INACTIVE, P_DISABLED, P_GROUP, P_NSLOTS };
typedef struct { QObj o; uint32_t set, col[ROLES]; int group; /* of a sub-object, -1: the palette itself */ } Group_;
static const struct { const char* name; uint32_t on, off; } roles[ROLES] = {
	{"window", 0xffefefef, 0xffefefef}, {"windowText", 0xff000000, 0xffbebebe}, {"base", 0xffffffff, 0xffefefef}, {"alternateBase", 0xfff7f7f7, 0xfff7f7f7},
	{"text", 0xff000000, 0xffbebebe}, {"button", 0xffefefef, 0xffefefef}, {"buttonText", 0xff000000, 0xffbebebe}, {"brightText", 0xffffffff, 0xffffffff},
	{"light", 0xffffffff, 0xffffffff}, {"midlight", 0xffcacaca, 0xffcacaca}, {"mid", 0xffb8b8b8, 0xffb8b8b8}, {"dark", 0xff9f9f9f, 0xffbebebe},
	{"shadow", 0xff767676, 0xffb1b1b1}, {"highlight", 0xff308cc6, 0xff919191}, {"highlightedText", 0xffffffff, 0xffffffff}, {"placeholderText", 0x80000000, 0x80000000},
	{"toolTipBase", 0xffffffdc, 0xffffffdc}, {"toolTipText", 0xff000000, 0xff000000}, {"link", 0xff0000ff, 0xff0000ff}, {"accent", 0xff308cc6, 0xff919191},
	{"linkVisited", 0xffff00ff, 0xffff00ff}};
static TypeDef t_group, t_palette;

static Group_* pal_of(const QObj* o) { // NULL until somebody asks for it, and while its tree goes away
	QObj* p = o->v ? o->v[IT_PALETTE].o : NULL;
	return obj_alive(p) ? (Group_*) p : NULL;
}
static uint32_t role(const Item* it, int group, int r) {
	for (; it; it = it->par) {
		const Group_* p = pal_of(&it->o);
		if (!p) continue;
		const Group_* g = (Group_*) p->o.v[P_ACTIVE + group].o;
		if (obj_alive((QObj*) g) && g->set >> r & 1) return g->col[r];
		if (p->set >> r & 1) return p->col[r];
	}
	return group == 2 ? roles[r].off : roles[r].on;
}
static void role_refresh(QObj* o, int slot) {
	const Group_* g = (Group_*) o;
	QObj* own = g->group < 0 ? o->parent : o->parent ? o->parent->parent : NULL;
	Item* it = own ? as_item(own) : NULL;
	int k = g->group < 0 ? it && !it->o.v[IT_ENABLED].b ? 2 : 0 : g->group;
	slot_store(o, slot, v_color(role(it, k, slot)));
}
static void tell(QObj* o, int slot) {
	if (obj_alive(o)) slot_notify(o, slot);
}
static void tell_tree(Item* it, int r, bool deep) { // r < 0: every role
	Group_* p = pal_of(&it->o);
	if (p) {
		obj_ref(&p->o);
		for (int s = r < 0 ? 0 : r; s < (r < 0 ? ROLES : r + 1); s++) {
			tell(&p->o, s);
			for (int k = 0; k < 3 && r >= 0 && obj_alive(&p->o); k++)
				if (p->o.v[P_ACTIVE + k].o) tell(p->o.v[P_ACTIVE + k].o, s);
		}
		obj_unref(&p->o);
	}
	for (int i = 0; deep && i < it->nch; i++) tell_tree(it->ch[i], r, true);
}
void palette_enabled(Item* it) { tell_tree(it, -1, false); }
static bool role_set(QObj* o, int slot, const Val* v) {
	Group_* g = (Group_*) o;
	uint32_t old = g->col[slot];
	bool had = g->set >> slot & 1;
	if (v) g->set |= 1u << slot, g->col[slot] = v->c;
	else g->set &= ~(1u << slot);
	if (had == (v != NULL) && (!v || old == v->c)) return true;
	QObj* own = g->group < 0 ? o->parent : o->parent->parent;
	if (own && as_item(own)) tell_tree((Item*) own, slot, true);
	else tell(o, slot);
	return true;
}
static void sub_refresh(QObj* o, int slot) { // the groups exist once somebody uses them
	if (o->v[slot].o) return;
	QObj* k = obj_new(&t_group, o);
	((Group_*) k)->group = slot - P_ACTIVE;
	slot_store(o, slot, v_obj(k));
}
static void pal_init(QObj* o) { ((Group_*) o)->group = -1; }
void palette_refresh(QObj* o, int slot) {
	if (!o->v[slot].o && obj_alive(o)) slot_store(o, slot, v_obj(obj_new(&t_palette, o)));
}
bool palette_assign(QObj* o, int slot, const Val* v) { // `palette: other.palette` copies what the other one shows
	QObj* from = v->o;
	if (!obj_alive(from) || !obj_isa(from, &t_palette) || from == o->v[slot].o) return true;
	palette_refresh(o, slot);
	QObj* to = o->v[slot].o;
	for (int i = 0; i < ROLES && obj_alive(to) && obj_alive(from); i++) role_set(to, i, slot_get(from, i));
	return true;
}

#define R(i) {i, NULL, T_COLOR, PF_RESET, .set = role_set, .refresh = role_refresh}
static PropDef group_props[ROLES] = {R(0), R(1), R(2), R(3), R(4), R(5), R(6), R(7), R(8), R(9), R(10), R(11), R(12), R(13), R(14), R(15), R(16), R(17), R(18), R(19), R(20)};
static const PropDef pal_props[] = {{P_ACTIVE, "active", T_OBJ, PF_RO, .refresh = sub_refresh}, {P_INACTIVE, "inactive", T_OBJ, PF_RO, .refresh = sub_refresh}, {P_DISABLED, "disabled", T_OBJ, PF_RO, .refresh = sub_refresh}, {P_GROUP, "currentGroup", T_INT}};
static TypeDef t_group = {.name = "ColorGroup", .module = "QtQuick", .size = sizeof(Group_), .nslots = ROLES, PROPS(group_props)};
static TypeDef t_palette = {.name = "Palette", .module = "QtQuick", .super = &t_group, .size = sizeof(Group_), .nslots = P_NSLOTS, PROPS(pal_props), .init = pal_init};

// ---- SystemPalette ---------------------------------------------------------------------------
enum { SP_GROUP = ROLES, SP_NSLOTS };
static void sys_refresh(QObj* o, int slot) { slot_store(o, slot, v_color(o->v[SP_GROUP].i == 1 ? roles[slot].off : roles[slot].on)); }
static PropDef sys_props[ROLES + 1];
static TypeDef t_sys;
static void sys_changed(QObj* o, int slot) {
	for (int i = 0; i < t_sys.nprops - 1 && obj_alive(o); i++) slot_notify(o, sys_props[i].slot);
}
static const EnumDef sys_enums[] = {{"Active", 0}, {"Disabled", 1}, {"Inactive", 2}};
static TypeDef t_sys = {.name = "SystemPalette", .module = "QtQuick", .size = sizeof(QObj), .nslots = SP_NSLOTS, PROPS(sys_props), ENUMS(sys_enums), .fl = TF_GAPS};
void reg_palette(void) {
	int n = 0;
	for (int i = 0; i < ROLES; i++) {
		const char* s = group_props[i].name = roles[i].name;
		if (!starts_with(s, "link") && !starts_with(s, "toolTip") && strcmp(s, "brightText")) // Qt's SystemPalette has no such roles
			sys_props[n++] = (PropDef) {i, s, T_COLOR, PF_RO, .refresh = sys_refresh};
	}
	t_sys.nprops = n + 1;
	sys_props[n] = (PropDef) {SP_GROUP, "colorGroup", T_INT, .changed = sys_changed};
	type_register(&t_group);
	type_register(&t_palette);
	type_register(&t_sys);
}
