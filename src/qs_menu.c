// qs_menu: QsMenuHandle/QsMenuEntry/QsMenuOpener and their com.canonical.dbusmenu implementation.
#include "dbus.h"
#include "image.h"
#include "loop.h"
#include "modules.h"
#include "shared.h"
#include <time.h>

#define MENU_IFACE "com.canonical.dbusmenu"
enum {
	MAX_LEVELS = 16,            // submenu nesting
	MAX_ITEMS = 2048,           // per menu
	MAX_TEXT = 4096,            // bytes in a label or icon name
	MAX_ICON = 512,             // pixels per side
	MAX_PIXELS = 16 << 20,      // decoded icons per menu
	MAX_REQS = 32               // layout requests in flight
};

typedef struct Opener Opener;
typedef struct { QObj o; Opener* openers; } Handle;
typedef struct { Handle h; int refs; QObj* children; } Entry;
struct Opener { QObj o; Handle* h; QObj* root; Opener* next; QObj* empty; };

typedef struct Menu Menu;
typedef struct Item {
	Entry e;
	int id;
	Menu* m; // the owner, so it outlives the item
	struct Item* up;
	Vec(int) kids;
	bool show, loaded, visible;
	bool stale; // a child was shown or hidden, `children` does not know yet
	char* icon_name;
	size_t npng; // length and hash of the icon data in use
	uint64_t png_sum;
	char* png_url;
	int pixels;
} Item;
typedef struct Req { struct Req* next; Menu* m; int id; bool again; } Req;
typedef struct DHandle DHandle;
struct Menu {
	QObj o;
	DHandle* h; // NULL once replaced
	sd_bus* b;
	char *dest, *path, *owner, *theme;
	BusObj* props;
	BusWatch* watch;
	sd_bus_slot* sigs;
	Req* reqs;
	int pixels;
	bool stale; // some item is
	Item* root;
	Vec(Item*) items; // by id
};
struct DHandle { Handle h; char *dest, *path; int refs; Menu* m; bool loaded; };

// ---- Types without behaviour ----------------------------------------------
enum { BTN_NONE, BTN_CHECK, BTN_RADIO };
static const EnumDef button_enums[] = {{"None", BTN_NONE}, {"CheckBox", BTN_CHECK}, {"RadioButton", BTN_RADIO}};
static JSValue button_to_string(QObj* o, int argc, JSValueConst* argv) {
	int v = js_int(ARG(0));
	return js_str(v == BTN_NONE ? "None" : v == BTN_CHECK ? "CheckBox" : v == BTN_RADIO ? "RadioButton" : "Invalid button type");
}
static const MethodDef button_methods[] = {{"toString", button_to_string, 1}};
static TypeDef t_button = {
	.name = "QsMenuButtonType", .module = "Quickshell", .fl = TF_SINGLETON, .size = sizeof(QObj),
	METHODS(button_methods), ENUMS(button_enums)
};

static void opener_update(Opener* p);

static void handle_destroy(QObj* o) {
	Handle* h = (Handle*) o;
	while (h->openers) {
		Opener* p = h->openers;
		h->openers = p->next;
		p->h = NULL;
		opener_update(p);
	}
}
static const SigDef handle_sigs[] = {{"menuChanged", NULL}};
TypeDef t_menuhandle = {
	.name = "QsMenuHandle", .module = "Quickshell", .fl = TF_UNCREATABLE, .size = sizeof(Handle),
	SIGS(handle_sigs), .destroy = handle_destroy
};

enum { E_SEP, E_ENABLED, E_TEXT, E_ICON, E_BUTTON, E_CHECK, E_HASKIDS, E_NSLOTS };
static const PropDef entry_props[] = {
	{E_SEP, "isSeparator", T_BOOL, PF_RO},
	{E_ENABLED, "enabled", T_BOOL, PF_RO, 1},
	{E_TEXT, "text", T_STR, PF_RO},
	{E_ICON, "icon", T_STR, PF_RO},
	{E_BUTTON, "buttonType", T_INT, PF_RO},
	{E_CHECK, "checkState", T_INT, PF_RO},
	{E_HASKIDS, "hasChildren", T_BOOL, PF_RO},
};
static const SigDef entry_sigs[] = {{"triggered", NULL}, {"opened", NULL}, {"closed", NULL}};

static void display_closed(void* ud) { obj_unref(ud); }
static JSValue entry_display(QObj* o, int argc, JSValueConst* argv) {
	QObj* win = js_obj(ARG(0));
	if (!win) return js_throw("display: the first argument must be a window");
	platform_menu(o, win, js_int(ARG(1)), js_int(ARG(2)), display_closed, obj_ref(o));
	return JS_UNDEFINED;
}
static const MethodDef entry_methods[] = {{"display", entry_display, 3}};
static void entry_init(QObj* o) { ((Entry*) o)->children = model_new(o); }
static TypeDef t_menuentry = {
	.name = "QsMenuEntry", .module = "Quickshell", .super = &t_menuhandle, .fl = TF_UNCREATABLE, .size = sizeof(Entry), .nslots = E_NSLOTS,
	PROPS(entry_props), SIGS(entry_sigs), METHODS(entry_methods), .init = entry_init
};

// ---- QsMenuOpener ---------------------------------------------------------
enum { O_MENU, O_CHILDREN, O_NSLOTS };

static void opener_root(Opener* p, QObj* root) {
	if (root == p->root) return;
	QObj* old = p->root;
	p->root = root ? obj_ref(root) : NULL;
	if (old) {
		if (obj_alive(old)) menu_opened(old, false);
		obj_unref(old);
	}
	if (root) menu_opened(root, true);
}

// Brings the visible properties in line with p->h and its current root.
static void opener_update(Opener* p) {
	QObj* root = p->h ? menu_root(&p->h->o) : NULL;
	opener_root(p, root);
	QObj* h = p->h ? &p->h->o : NULL;
	if (p->o.v[O_MENU].o != h) { // set_obj would come back through opener_set_menu
		slot_store(&p->o, O_MENU, v_obj(h));
		slot_notify(&p->o, O_MENU);
	}
	set_obj(&p->o, O_CHILDREN, root ? ((Entry*) root)->children : p->empty);
}

static void opener_attach(Opener* p, Handle* h) {
	if (h == p->h) return;
	Handle* old = p->h;
	if (old) {
		for (Opener** q = &old->openers; *q; q = &(*q)->next)
			if (*q == p) { *q = p->next; break; }
	}
	p->h = h;
	if (h) {
		p->next = h->openers;
		h->openers = p;
		obj_ref(&h->o);
		menu_ref(&h->o, true);
	}
	// "closed" has to be sent while the old menu is still connected
	opener_root(p, h ? menu_root(&h->o) : NULL);
	if (old) menu_ref(&old->o, false);
	if (h) obj_unref(&h->o);
	opener_update(p);
}

static bool opener_set_menu(QObj* o, int slot, const Val* v) {
	QObj* h = v ? v->o : NULL;
	if (h && !obj_isa(h, &t_menuhandle)) return false;
	opener_attach((Opener*) o, (Handle*) h);
	return true;
}
static void opener_init(QObj* o) {
	Opener* p = (Opener*) o;
	p->empty = model_new(o);
	slot_store(o, O_CHILDREN, v_obj(p->empty));
}
static void opener_destroy(QObj* o) {
	Opener* p = (Opener*) o;
	Handle* h = p->h;
	if (!h) return;
	for (Opener** q = &h->openers; *q; q = &(*q)->next)
		if (*q == p) { *q = p->next; break; }
	p->h = NULL;
	opener_root(p, NULL);
	menu_ref(&h->o, false);
}
static const PropDef opener_props[] = {
	{O_MENU, "menu", T_OBJ, 0, .set = opener_set_menu},
	{O_CHILDREN, "children", T_OBJ, PF_RO},
};
static TypeDef t_opener = {
	.name = "QsMenuOpener", .module = "Quickshell", .size = sizeof(Opener), .nslots = O_NSLOTS,
	PROPS(opener_props), .init = opener_init, .destroy = opener_destroy
};

// ---- Items ----------------------------------------------------------------
enum { I_MENU = E_NSLOTS, I_NSLOTS };
enum { M_MENU, M_NSLOTS };

typedef enum {
	P_LABEL = 1, P_ENABLED = 2, P_VISIBLE = 4, P_ICON_NAME = 8, P_ICON_DATA = 16,
	P_TYPE = 32, P_TOGGLE_TYPE = 64, P_TOGGLE_STATE = 128, P_CHILDREN = 256, P_EVERY = 511
} PropBit;
static const struct { const char* name; char type; } item_props[] = {
	{"label", 's'}, {"enabled", 'b'}, {"visible", 'b'}, {"icon-name", 's'}, {"icon-data", 'y'},
	{"type", 's'}, {"toggle-type", 's'}, {"toggle-state", 'i'}, {"children-display", 's'}
};
// Strings and data point into the message.
typedef struct { unsigned has; const char* s[LEN(item_props)]; int i[LEN(item_props)]; const void* png; size_t npng; } Props;
typedef struct Layout { int id; Props p; Vec(struct Layout) kids; } Layout;

static int item_place(const Menu* m, int id) { // the first item from `id` on
	int lo = 0, hi = m->items.n;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (m->items.d[mid]->id < id) lo = mid + 1;
		else hi = mid;
	}
	return lo;
}
static Item* item_find(Menu* m, int id) {
	int i = item_place(m, id);
	return i < m->items.n && m->items.d[i]->id == id ? m->items.d[i] : NULL;
}

static void menu_event(QObj* o, const char* ev) {
	Item* it = (Item*) o;
	Menu* m = it->m;
	if (m->props) bus_call(m->b, m->dest, m->path, MENU_IFACE, "Event", NULL, NULL, "isvu", it->id, ev, "i", 0, (uint32_t) time(NULL));
}
static void on_opened(void* ud, QObj* o, int argc, JSValueConst* argv) { menu_event(o, "opened"); }
static void on_closed(void* ud, QObj* o, int argc, JSValueConst* argv) { menu_event(o, "closed"); }
static void on_triggered(void* ud, QObj* o, int argc, JSValueConst* argv) { menu_event(o, "clicked"); }

static void item_init(QObj* o) {
	((Item*) o)->visible = true;
	obj_connect(o, sig_find(o, "opened"), on_opened, NULL);
	obj_connect(o, sig_find(o, "closed"), on_closed, NULL);
	obj_connect(o, sig_find(o, "triggered"), on_triggered, NULL);
}

static void png_drop(Item* it) {
	if (it->png_url) img_unregister(it->png_url);
	free(it->png_url);
	it->png_url = NULL;
	it->m->pixels -= it->pixels;
	it->pixels = 0;
	it->npng = 0;
}

static void item_unlist(Item* it) {
	Menu* m = it->m;
	for (int i = 0; i < m->items.n; i++)
		if (m->items.d[i] == it) { vec_del(&m->items, i); break; }
	// children keep a pointer to their parent until they are deleted themselves
	for (int i = 0; i < m->items.n; i++)
		if (m->items.d[i]->up == it) m->items.d[i]->up = NULL;
}

static void item_destroy(QObj* o) {
	Item* it = (Item*) o;
	item_unlist(it);
	png_drop(it);
	vec_free(&it->kids);
	free(it->icon_name);
}

static void menu_layout(Menu* m, int id);
static JSValue item_update_layout(QObj* o, int argc, JSValueConst* argv) {
	Item* it = (Item*) o;
	if (it->show && it->loaded) menu_layout(it->m, it->id);
	return JS_UNDEFINED;
}
static const PropDef item_defs[] = {{I_MENU, "menuHandle", T_OBJ, PF_RO}};
static const SigDef item_sigs[] = {{"layoutUpdated", NULL}};
static const MethodDef item_methods[] = {{"updateLayout", item_update_layout, 0}};
static TypeDef t_item = {
	.name = "DBusMenuItem", .module = "Quickshell.DBusMenu", .super = &t_menuentry, .fl = TF_UNCREATABLE, .size = sizeof(Item), .nslots = I_NSLOTS,
	PROPS(item_defs), SIGS(item_sigs), METHODS(item_methods), .init = item_init, .destroy = item_destroy
};

static Item* item_new(Menu* m, Item* up, int id) {
	Item* it = (Item*) obj_new(&t_item, &m->o);
	it->id = id;
	it->m = m;
	it->up = up;
	it->show = up && up->show;
	slot_store(&it->e.h.o, I_MENU, v_obj(&m->o));
	if (!id) slot_store(&it->e.h.o, E_HASKIDS, v_bool(true));
	int at = item_place(m, id);
	vec_push(&m->items, it);
	memmove(&m->items.d[at + 1], &m->items.d[at], sizeof(Item*) * (size_t) (m->items.n - 1 - at));
	m->items.d[at] = it;
	return it;
}

static void item_remove(Menu* m, int id) {
	Item* it = item_find(m, id);
	if (!it || it == m->root) return;
	Vec(int) kids = {it->kids.d, it->kids.n, it->kids.cap};
	it->kids.d = NULL;
	it->kids.n = it->kids.cap = 0;
	for (int i = 0; i < kids.n; i++) item_remove(m, kids.d[i]);
	vec_free(&kids);
	item_unlist(it);
	obj_delete_later(&it->e.h.o);
}

// Makes the public model equal to the visible children, moving as little as possible.
static void item_sync_children(Item* it) {
	it->stale = false;
	QObj* mod = it->e.children;
	Vec(QObj*) want = {0};
	for (int i = 0; i < it->kids.n; i++) {
		Item* k = item_find(it->m, it->kids.d[i]);
		if (k && k->visible) vec_push(&want, &k->e.h.o);
	}
	for (int i = model_count(mod); i-- > 0;) {
		QObj* x = model_at(mod, i);
		bool keep = false;
		for (int j = 0; j < want.n && !keep; j++) keep = want.d[j] == x;
		if (!keep) model_remove(mod, x);
	}
	for (int i = 0; i < want.n; i++) {
		int at = model_index(mod, want.d[i]);
		if (at < 0) model_insert(mod, i, want.d[i]);
		else if (at != i) model_move(mod, at, i);
	}
	vec_free(&want);
}

// Once per message: comparing the lists for every item would be quadratic.
static void menu_flush(Menu* m) {
	if (!m->stale || !m->props) return;
	m->stale = false;
	for (int i = 0; i < m->items.n; i++)
		if (m->items.d[i]->stale) item_sync_children(m->items.d[i]);
}

static void item_icon(Item* it) {
	const char* name = it->icon_name;
	char* s = NULL;
	if (name && *name) s = it->m->theme && *it->m->theme ? xasprintf("image://icon/%s?path=%s", name, it->m->theme) : xasprintf("image://icon/%s", name);
	set_str(&it->e.h.o, E_ICON, s ? s : it->png_url ? it->png_url : "");
	free(s);
}

static uint32_t be32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

static uint64_t hash64(const uint8_t* d, size_t n) { // FNV-1a
	uint64_t h = 0xcbf29ce484222325;
	for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 0x100000001b3;
	return h;
}

static void item_png(Item* it, const uint8_t* d, size_t n) {
	if (n == it->npng && (!n || hash64(d, n) == it->png_sum)) return;
	png_drop(it);
	if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
		if (n) warn("dbusmenu: icon of item %d is not a PNG", it->id);
		return;
	}
	uint32_t w = be32(d + 16), h = be32(d + 20);
	if (!w || !h || w > MAX_ICON || h > MAX_ICON || it->m->pixels + (int) (w * h) > MAX_PIXELS) {
		warn("dbusmenu: icon of item %d is too large (%ux%u)", it->id, w, h);
		return;
	}
	char* e = NULL;
	ImgFrames* f = img_decode(d, n, 0, 0, false, &e);
	if (f && f->n > 0) {
		it->png_url = img_register("qsimage", f->f[0]);
		it->pixels = (int) (w * h);
		it->m->pixels += it->pixels;
		it->npng = n;
		it->png_sum = hash64(d, n);
	} else warn("dbusmenu: cannot decode the icon of item %d: %s", it->id, e ? e : "unknown error");
	if (f) img_frames_free(f);
	free(e);
}

// Mnemonic markers go away: "_File" → "File", "a__b" → "a_b". A trailing underscore is kept.
static Str* clean_label(const char* s) {
	size_t n = strnlen(s, MAX_TEXT);
	while (n && s[n] && ((unsigned char) s[n] & 0xC0) == 0x80) n--; // cut between characters
	char* t = xstrndup(s, n);
	size_t w = 0;
	for (size_t r = 0; r < n; r++) {
		if (t[r] == '_' && r + 1 < n) r++;
		t[w++] = t[r];
	}
	Str* out = str_newn(t, w);
	free(t);
	return out;
}

// Applies `p`; properties in `reset` that `p` lacks return to their defaults.
static void item_apply(Item* it, const Props* p, unsigned reset) {
	QObj* o = &it->e.h.o;
	unsigned ch = p->has | reset;
#define HAS(b) (p->has & (b))
#define PS(b) p->s[__builtin_ctz(b)]
#define PI(b) p->i[__builtin_ctz(b)]
	if (ch & P_VISIBLE) {
		bool v = HAS(P_VISIBLE) ? PI(P_VISIBLE) : true;
		if (v != it->visible && it->up) it->up->stale = it->m->stale = true; // see menu_flush
		it->visible = v;
	}
	if (ch & P_LABEL) set_val(o, E_TEXT, v_str(clean_label(HAS(P_LABEL) ? PS(P_LABEL) : "")));
	if (ch & P_ENABLED) set_bool(o, E_ENABLED, HAS(P_ENABLED) ? PI(P_ENABLED) : true);
	if (ch & P_TOGGLE_TYPE) {
		const char* s = HAS(P_TOGGLE_TYPE) ? PS(P_TOGGLE_TYPE) : "";
		int t = !strcmp(s, "checkmark") ? BTN_CHECK : !strcmp(s, "radio") ? BTN_RADIO : BTN_NONE;
		if (*s && t == BTN_NONE) warn("dbusmenu: unrecognized toggle type \"%.64s\"", s);
		set_int(o, E_BUTTON, t);
	}
	if (ch & P_TOGGLE_STATE) { // Qt.Unchecked, Qt.Checked, Qt.PartiallyChecked
		int s = HAS(P_TOGGLE_STATE) ? PI(P_TOGGLE_STATE) : 0;
		set_int(o, E_CHECK, s == 0 ? 0 : s == 1 ? 2 : 1);
	}
	if (ch & P_TYPE) set_bool(o, E_SEP, HAS(P_TYPE) && !strcmp(PS(P_TYPE), "separator"));
	if (ch & P_CHILDREN) {
		const char* s = HAS(P_CHILDREN) ? PS(P_CHILDREN) : "";
		bool sub = !strcmp(s, "submenu");
		if (*s && !sub) warn("dbusmenu: unrecognized children-display mode \"%.64s\"", s);
		set_bool(o, E_HASKIDS, sub || it->id == 0);
	}
	if (ch & P_ICON_NAME) {
		free(it->icon_name);
		it->icon_name = HAS(P_ICON_NAME) ? xstrndup(PS(P_ICON_NAME), MAX_TEXT) : NULL;
	}
	if (ch & P_ICON_DATA) item_png(it, HAS(P_ICON_DATA) ? p->png : NULL, HAS(P_ICON_DATA) ? p->npng : 0);
	if (ch & (P_ICON_NAME | P_ICON_DATA)) item_icon(it);
}

// ---- Message parsing ------------------------------------------------------
static int prop_index(const char* name) {
	for (int i = 0; i < LEN(item_props); i++)
		if (!strcmp(item_props[i].name, name)) return i;
	return -1;
}

static bool read_props(sd_bus_message* m, Props* p) {
	*p = (Props) {0};
	if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return false;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		const char *k, *sig;
		char t;
		if (sd_bus_message_read_basic(m, 's', &k) <= 0 || sd_bus_message_peek_type(m, &t, &sig) <= 0) return false;
		int i = prop_index(k);
		char want = i < 0 ? 0 : item_props[i].type;
		bool num = !strcmp(sig, "i") || !strcmp(sig, "b") || !strcmp(sig, "u");
		if ((want == 's' && !strcmp(sig, "s")) || (want == 'y' && !strcmp(sig, "ay")) || ((want == 'b' || want == 'i') && num)) {
			if (sd_bus_message_enter_container(m, 'v', sig) <= 0) return false;
			int r = want == 's' ? sd_bus_message_read_basic(m, 's', &p->s[i])
			      : want == 'y' ? sd_bus_message_read_array(m, 'y', &p->png, &p->npng)
			                    : sd_bus_message_read_basic(m, sig[0], &p->i[i]);
			if (r < 0 || sd_bus_message_exit_container(m) < 0) return false;
			p->has |= 1u << i;
		} else if (sd_bus_message_skip(m, "v") < 0) return false;
		if (sd_bus_message_exit_container(m) < 0) return false;
	}
	return sd_bus_message_exit_container(m) >= 0;
}

static void layout_free(Layout* l) {
	for (int i = 0; i < l->kids.n; i++) layout_free(&l->kids.d[i]);
	vec_free(&l->kids);
}

// Children beyond the limits are skipped; false when the message is malformed.
static bool read_layout(sd_bus_message* m, Layout* l, int depth, int* budget) {
	if (sd_bus_message_enter_container(m, 'r', "ia{sv}av") <= 0) return false;
	if (sd_bus_message_read_basic(m, 'i', &l->id) <= 0 || !read_props(m, &l->p)) return false;
	if (sd_bus_message_enter_container(m, 'a', "v") <= 0) return false;
	char t;
	const char* sig;
	while (sd_bus_message_peek_type(m, &t, &sig) > 0) {
		if (depth <= 0 || *budget <= 0 || strcmp(sig, "(ia{sv}av)")) {
			if (sd_bus_message_skip(m, "v") < 0) return false;
			continue;
		}
		--*budget;
		Layout k = {0};
		bool ok = sd_bus_message_enter_container(m, 'v', sig) > 0 && read_layout(m, &k, depth - 1, budget) && sd_bus_message_exit_container(m) >= 0;
		vec_push(&l->kids, k);
		if (!ok) return false;
	}
	return sd_bus_message_exit_container(m) >= 0 && sd_bus_message_exit_container(m) >= 0;
}

// ---- Menu -----------------------------------------------------------------
static bool layout_has(const Layout* l, int id) {
	for (int i = 0; i < l->kids.n; i++)
		if (l->kids.d[i].id == id) return true;
	return false;
}
static bool ids_have(const Item* it, int id) {
	for (int i = 0; i < it->kids.n; i++)
		if (it->kids.d[i] == id) return true;
	return false;
}

static void menu_apply(Menu* m, const Layout* l, Item* it) {
	item_apply(it, &l->p, P_EVERY);
	bool changed = false;
	for (int i = 0; i < it->kids.n;) {
		if (it->show && layout_has(l, it->kids.d[i])) { i++; continue; }
		int id = it->kids.d[i];
		vec_del(&it->kids, i);
		item_remove(m, id);
		changed = true;
	}
	for (int i = 0; it->show && i < l->kids.n; i++) {
		const Layout* c = &l->kids.d[i];
		Item* k = item_find(m, c->id);
		if (k && k->up != it) {
			// Moved here from another submenu. An ancestor (or the root) as a child would be a cycle.
			bool cycle = k == m->root;
			for (Item* a = it; a && !cycle; a = a->up) cycle = a == k;
			if (cycle) continue;
			Item* from = k->up;
			for (int j = 0; from && j < from->kids.n; j++)
				if (from->kids.d[j] == c->id) { vec_del(&from->kids, j); break; }
			item_remove(m, c->id);
			if (from) item_sync_children(from);
			k = NULL;
		}
		if (!k) {
			if (m->items.n >= MAX_ITEMS) continue;
			k = item_new(m, it, c->id);
		}
		if (!ids_have(it, c->id)) changed = true;
		menu_apply(m, c, k);
	}
	// order matters too, so always rebuild from the layout
	Vec(int) ids = {0};
	for (int i = 0; it->show && i < l->kids.n; i++) {
		Item* k = item_find(m, l->kids.d[i].id);
		bool dup = !k || k->up != it;
		for (int j = 0; j < ids.n && !dup; j++) dup = ids.d[j] == k->id;
		if (!dup) vec_push(&ids, k->id);
	}
	if (ids.n != it->kids.n || (ids.n && memcmp(ids.d, it->kids.d, (size_t) ids.n * sizeof(int)))) changed = true;
	vec_free(&it->kids);
	it->kids.d = ids.d;
	it->kids.n = ids.n;
	it->kids.cap = ids.cap;
	if (changed || it->stale) item_sync_children(it);
	if (it->show) it->loaded = true;
	emit_name(&it->e.h.o, "layoutUpdated", 0, NULL);
}

static void dhandle_changed(DHandle* h) {
	Opener* n;
	emit_name(&h->h.o, "menuChanged", 0, NULL);
	for (Opener* p = h->h.openers; p; p = n) {
		n = p->next;
		opener_update(p);
	}
}

static void on_layout(void* ud, sd_bus_message* msg, const char* error) {
	Req* q = ud;
	Menu* m = q->m;
	int id = q->id;
	bool again = q->again;
	for (Req** p = &m->reqs; *p; p = &(*p)->next)
		if (*p == q) { *p = q->next; break; }
	free(q);
	uint32_t rev;
	Layout l = {0};
	int budget = MAX_ITEMS;
	if (error) warn("dbusmenu: reading the layout of %s%s failed: %s", m->dest, m->path, error);
	else if (sd_bus_message_read_basic(msg, 'u', &rev) <= 0 || !read_layout(msg, &l, MAX_LEVELS, &budget)) warn("dbusmenu: malformed layout from %s%s", m->dest, m->path);
	else {
		Item* it = item_find(m, l.id);
		obj_ref(&m->o);
		if (it) menu_apply(m, &l, it);
		menu_flush(m);
		if (m->h && !m->h->loaded && m->root->loaded) {
			m->h->loaded = true;
			dhandle_changed(m->h);
		}
		if (m->props && again) menu_layout(m, id);
		obj_unref(&m->o);
		again = false;
	}
	layout_free(&l);
	if (again) menu_layout(m, id);
}

static void menu_layout(Menu* m, int id) {
	if (!m->props) return;
	int n = 0;
	for (Req* q = m->reqs; q; q = q->next, n++)
		if (q->id == id) { q->again = true; return; } // the reply under way may predate the change
	if (n >= MAX_REQS) {
		if (id) menu_layout(m, 0);
		return;
	}
	Req* q = xcalloc(1, sizeof *q);
	*q = (Req) {m->reqs, m, id, false};
	m->reqs = q;
	bus_call(m->b, m->dest, m->path, MENU_IFACE, "GetLayout", on_layout, q, "iias", id, -1, 0);
}

static void on_about(void* ud, sd_bus_message* msg, const char* error) {
	if (error) dbg("dbusmenu: AboutToShow failed, showing anyway: %s", error);
	menu_layout(ud, 0);
}

static void props_updated(Menu* m, sd_bus_message* msg) {
	int id;
	Props p;
	if (sd_bus_message_enter_container(msg, 'a', "(ia{sv})") <= 0) return;
	while (sd_bus_message_enter_container(msg, 'r', "ia{sv}") > 0) {
		if (sd_bus_message_read_basic(msg, 'i', &id) <= 0 || !read_props(msg, &p) || sd_bus_message_exit_container(msg) < 0) return;
		Item* it = item_find(m, id);
		if (it) item_apply(it, &p, 0);
		if (!m->props) return; // a handler let go of the menu
	}
	if (sd_bus_message_exit_container(msg) < 0 || sd_bus_message_enter_container(msg, 'a', "(ias)") <= 0) return;
	while (sd_bus_message_enter_container(msg, 'r', "ias") > 0) {
		const char* k;
		unsigned gone = 0;
		if (sd_bus_message_read_basic(msg, 'i', &id) <= 0 || sd_bus_message_enter_container(msg, 'a', "s") <= 0) return;
		while (sd_bus_message_read_basic(msg, 's', &k) > 0) {
			int i = prop_index(k);
			if (i >= 0) gone |= 1u << i;
		}
		if (sd_bus_message_exit_container(msg) < 0 || sd_bus_message_exit_container(msg) < 0) return;
		Item* it = item_find(m, id);
		if (it && gone) item_apply(it, &(Props) {0}, gone);
		if (!m->props) return;
	}
}
static int on_menu_signal(sd_bus_message* msg, void* ud, sd_bus_error* ret) {
	Menu* m = ud;
	const char* from = sd_bus_message_get_sender(msg);
	if (!from || !m->owner || strcmp(from, m->owner)) return 0;
	if (sd_bus_message_is_signal(msg, MENU_IFACE, "LayoutUpdated")) {
		uint32_t rev;
		int id;
		if (sd_bus_message_read(msg, "ui", &rev, &id) > 0 && item_find(m, id)) menu_layout(m, id);
	} else if (sd_bus_message_is_signal(msg, MENU_IFACE, "ItemsPropertiesUpdated")) {
		obj_ref(&m->o);
		props_updated(m, msg);
		menu_flush(m); // also when the rest of the message was malformed
		obj_unref(&m->o);
	}
	return 0;
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) { return 0; }

static void on_menu_owner(void* ud, const char* owner) {
	Menu* m = ud;
	free(m->owner);
	m->owner = *owner ? xstrdup(owner) : NULL;
}

// IconThemePath is a list of directories, joined with ':' like the icon provider expects.
static void on_menu_prop(void* ud, const char* name, sd_bus_message* msg) {
	Menu* m = ud;
	if (strcmp(name, "IconThemePath")) return;
	Buf b = {0};
	const char* s;
	if (sd_bus_message_enter_container(msg, 'a', "s") <= 0) return;
	while (sd_bus_message_read_basic(msg, 's', &s) > 0) {
		if (b.n + strlen(s) > MAX_TEXT) continue;
		if (b.n) buf_putc(&b, ':');
		buf_puts(&b, s);
	}
	free(m->theme);
	m->theme = xstrdup(b.d ? b.d : "");
	buf_free(&b);
	for (int i = 0; i < m->items.n; i++) item_icon(m->items.d[i]);
}

static void menu_stop(Menu* m) {
	m->h = NULL;
	busobj_free(m->props);
	m->props = NULL;
	bus_unwatch(m->watch);
	m->watch = NULL;
	m->sigs = sd_bus_slot_unref(m->sigs);
	bus_cancel(m);
	for (Req *q = m->reqs, *n; q; q = n) {
		n = q->next;
		bus_cancel(q);
		free(q);
	}
	m->reqs = NULL;
}
static void menu_destroy(QObj* o) {
	Menu* m = (Menu*) o;
	menu_stop(m);
	vec_free(&m->items);
	free(m->dest);
	free(m->path);
	free(m->owner);
	free(m->theme);
}
static const PropDef menu_props[] = {{M_MENU, "menu", T_OBJ, PF_RO}};
static TypeDef t_menu = {
	.name = "DBusMenuHandle", .module = "Quickshell.DBusMenu", .fl = TF_UNCREATABLE, .size = sizeof(Menu), .nslots = M_NSLOTS,
	PROPS(menu_props), .destroy = menu_destroy
};

static Menu* menu_new(DHandle* h) {
	Menu* m = (Menu*) obj_new(&t_menu, &h->h.o);
	m->h = h;
	m->b = bus_session();
	m->dest = xstrdup(h->dest);
	m->path = xstrdup(h->path);
	m->root = item_new(m, NULL, 0);
	m->root->show = true;
	slot_store(&m->o, M_MENU, v_obj(&m->root->e.h.o));
	m->watch = bus_watch_name(m->b, m->dest, on_menu_owner, m);
	if (m->b && sd_bus_service_name_is_valid(m->dest) > 0 && sd_bus_object_path_is_valid(m->path) > 0) {
		char* s = xasprintf("type='signal',sender='%s',path='%s',interface='" MENU_IFACE "'", m->dest, m->path);
		sd_bus_add_match_async(m->b, &m->sigs, s, on_menu_signal, on_match, m);
		free(s);
	}
	m->props = busobj_new(m->b, m->dest, m->path, MENU_IFACE, on_menu_prop, NULL, m);
	bus_call(m->b, m->dest, m->path, MENU_IFACE, "AboutToShow", on_about, m, "i", 0);
	return m;
}

// ---- Handle ---------------------------------------------------------------
static void dhandle_drop(DHandle* h) {
	Menu* m = h->m;
	if (!m) return;
	menu_stop(m);
	h->m = NULL;
	h->loaded = false;
	obj_delete_later(&m->o); // may be running one of its callbacks
	dhandle_changed(h);
}
static void dhandle_ref(DHandle* h, bool on) {
	h->refs += on ? 1 : -1;
	if (!on) {
		if (h->refs == 0) dhandle_drop(h);
	} else if (h->m) item_update_layout(&h->m->root->e.h.o, 0, NULL);
	else h->m = menu_new(h);
}
static void dhandle_destroy(QObj* o) {
	DHandle* h = (DHandle*) o;
	h->m = NULL; // destroyed with the other children
	h->loaded = false;
	free(h->dest);
	free(h->path);
	h->dest = h->path = NULL;
}
static TypeDef t_dhandle = {.super = &t_menuhandle, .fl = TF_UNCREATABLE, .size = sizeof(DHandle), .destroy = dhandle_destroy};

QObj* dbusmenu_new(QObj* parent, const char* dest, const char* path) {
	DHandle* h = (DHandle*) obj_new(&t_dhandle, parent);
	h->dest = xstrdup(dest);
	h->path = xstrdup(path);
	return &h->h.o;
}

// ---- shared.h -------------------------------------------------------------
QObj* menu_root(QObj* o) {
	if (!obj_alive(o)) return NULL;
	if (obj_isa(o, &t_menuentry)) return o;
	if (!obj_isa(o, &t_dhandle)) return NULL;
	DHandle* h = (DHandle*) o;
	return h->loaded && h->m ? &h->m->root->e.h.o : NULL;
}
void menu_ref(QObj* o, bool on) {
	if (obj_alive(o) && !(o->fl & OF_DESTROYING) && obj_isa(o, &t_dhandle)) dhandle_ref((DHandle*) o, on);
}
QObj* menu_children(QObj* o) { return obj_alive(o) && obj_isa(o, &t_menuentry) ? ((Entry*) o)->children : NULL; }
void menu_opened(QObj* o, bool open) {
	if (!obj_alive(o) || !obj_isa(o, &t_menuentry)) return;
	Entry* e = (Entry*) o;
	e->refs += open ? 1 : -1;
	if (e->refs == (open ? 1 : 0)) emit_name(o, open ? "opened" : "closed", 0, NULL);
}
void menu_trigger(QObj* o) {
	if (obj_alive(o) && obj_isa(o, &t_menuentry)) emit_name(o, "triggered", 0, NULL);
}

void reg_menu(void) {
	type_register(&t_button);
	type_register(&t_menuhandle);
	type_register(&t_menuentry);
	type_register(&t_opener);
	type_register(&t_menu);
	type_register(&t_item);
}
