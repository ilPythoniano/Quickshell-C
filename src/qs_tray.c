// qs_tray: StatusNotifierItem host and watcher (Quickshell.Services.SystemTray).
#include "dbus.h"
#include "image.h"
#include "modules.h"
#include "shared.h"
#include <strings.h>
#include <unistd.h>

#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM_IFACE "org.kde.StatusNotifierItem"
enum {
	MAX_ITEMS = 256,    // shown by the host
	MAX_ENTRIES = 512,  // tracked by the watcher
	MAX_TEXT = 4096,
	MAX_SIDE = 1024,    // pixmap pixels per side
	MAX_PIXMAPS = 32,
	ICON_SIZE = 128     // preferred source size; items are usually shown smaller
};

enum { ST_PASSIVE, ST_ACTIVE, ST_ATTENTION };
static const EnumDef status_enums[] = {{"Passive", ST_PASSIVE}, {"Active", ST_ACTIVE}, {"NeedsAttention", ST_ATTENTION}};
static const EnumDef category_enums[] = {{"Hardware", 0}, {"SystemServices", 1}, {"ApplicationStatus", 2}, {"Communications", 3}};

// ---- Items ----------------------------------------------------------------
enum { S_ID, S_TITLE, S_STATUS, S_CATEGORY, S_ICON, S_TIPTITLE, S_TIPDESC, S_HASMENU, S_MENU, S_ONLYMENU, S_NSLOTS };
enum {
	W_ID, W_TITLE, W_STATUS, W_CATEGORY, W_THEME, W_ICON, W_ICON_PIX, W_OVER, W_OVER_PIX, W_ATT, W_ATT_PIX,
	W_TIP, W_ISMENU, W_MENU, W_N
};
static const char* const wire[W_N] = {
	"Id", "Title", "Status", "Category", "IconThemePath", "IconName", "IconPixmap", "OverlayIconName", "OverlayIconPixmap",
	"AttentionIconName", "AttentionIconPixmap", "ToolTip", "ItemIsMenu", "Menu"
};

typedef struct Sni Sni;
typedef struct { Sni* s; bool busy, again; } Get;
struct Sni {
	QObj o;
	sd_bus* b;
	char *address, *dest, *path, *owner;
	BusObj* props;
	BusWatch* watch;
	sd_bus_slot* sigs;
	Get get[W_N];
	char *theme, *icon, *over, *att, *menu_path;
	Tex *icon_pix, *over_pix, *att_pix;
	char* url; // registered composite
	bool ready, has_theme;
};
static Vec(Sni*) snis;
static QObj* tray;       // the SystemTray singleton
static QObj* tray_items; // its model
static bool watcher_ours;

static bool filled(const char* s) { return s && *s; }

static Tex* themed_tex(const char* name, int size) {
	char* path = icon_find(name, size, 1);
	ImgFrames* f = path ? img_decode_file(path, size, size, false, NULL) : NULL;
	Tex* t = f && f->n > 0 ? tex_ref(f->f[0]) : NULL;
	if (f) img_frames_free(f);
	free(path);
	return t;
}

// The overlay covers the whole icon, like the original does.
static Tex* overlay(Tex* base, Tex* over) {
	Tex *out = tex_new(base->w, base->h, TEX_ARGB), *top = tex_scaled(over, base->w, base->h);
	if (!out || !top || base->fmt != TEX_ARGB || top->fmt != TEX_ARGB || top->w != base->w || top->h != base->h) {
		if (out) tex_unref(out);
		if (top) tex_unref(top);
		return tex_ref(base);
	}
	for (int y = 0; y < out->h; y++) {
		const uint8_t *b = base->px + (size_t) y * (size_t) base->stride, *t = top->px + (size_t) y * (size_t) top->stride;
		uint8_t* d = out->px + (size_t) y * (size_t) out->stride;
		for (int x = 0; x < out->w * 4; x++) d[x] = (uint8_t) MIN(255, t[x] + (b[x] * (255 - t[x | 3]) + 127) / 255);
	}
	tex_unref(top);
	return out;
}

static void sni_icon(Sni* s) {
	bool att = s->o.v[S_STATUS].i == ST_ATTENTION;
	const char* name = att ? s->att : s->icon;
	char* old = s->url;
	char* icon = NULL;
	s->url = NULL;
	if (filled(name) && (att || !filled(s->over))) {
		icon = filled(s->theme) ? xasprintf("image://icon/%s?path=%s", name, s->theme) : xasprintf("image://icon/%s", name);
	} else {
		Tex* base = filled(name) ? themed_tex(name, ICON_SIZE) : att && s->att_pix ? tex_ref(s->att_pix) : s->icon_pix ? tex_ref(s->icon_pix) : NULL;
		Tex* over = att || !base ? NULL : filled(s->over) ? themed_tex(s->over, base->w) : s->over_pix ? tex_ref(s->over_pix) : NULL;
		if (over) {
			Tex* out = overlay(base, over);
			tex_unref(over);
			tex_unref(base);
			base = out;
		}
		if (base) {
			s->url = img_register("qspixmap", base);
			tex_unref(base);
		}
	}
	set_str(&s->o, S_ICON, icon ? icon : s->url ? s->url : "");
	free(icon);
	if (old) img_unregister(old);
	free(old);
}

static void sni_menu(Sni* s) {
	bool has = filled(s->menu_path) && strcmp(s->menu_path, "/NO_DBUSMENU");
	QObj* old = slot_obj(&s->o, S_MENU);
	set_obj(&s->o, S_MENU, has ? dbusmenu_new(&s->o, s->dest, s->menu_path) : NULL);
	set_bool(&s->o, S_HASMENU, has);
	if (old) obj_delete_later(old);
}

// Strings keep at most MAX_TEXT bytes, cut between characters.
static char* bounded(const char* t) {
	size_t n = strnlen(t, MAX_TEXT);
	while (n && t[n] && ((unsigned char) t[n] & 0xC0) == 0x80) n--;
	return xstrndup(t, n);
}
static char* read_text(sd_bus_message* m) {
	char t;
	const char *sig, *v;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0 || (t != 's' && t != 'o') || sd_bus_message_read_basic(m, t, &v) <= 0) return NULL;
	return bounded(v);
}
static bool take_text(sd_bus_message* m, char** out) {
	char* t = read_text(m);
	bool same = t && !strcmp(t, *out ? *out : "");
	if (!t || same) {
		free(t);
		return false;
	}
	free(*out);
	*out = t;
	return true;
}

// a(iiay), pixels are ARGB in network byte order. Keeps the one closest to ICON_SIZE.
static bool read_pixmaps(sd_bus_message* m, Tex** out) {
	int bw = 0, bh = 0;
	const uint8_t* best = NULL;
	if (sd_bus_message_enter_container(m, 'a', "(iiay)") <= 0) return false;
	for (int i = 0; sd_bus_message_enter_container(m, 'r', "iiay") > 0; i++) {
		int w, h;
		const void* d;
		size_t n;
		if (sd_bus_message_read(m, "ii", &w, &h) <= 0 || sd_bus_message_read_array(m, 'y', &d, &n) < 0 || sd_bus_message_exit_container(m) < 0) return false;
		if (i >= MAX_PIXMAPS || w <= 0 || h <= 0 || w > MAX_SIDE || h > MAX_SIDE || n != (size_t) w * (size_t) h * 4) continue;
		bool had = bw >= ICON_SIZE && bh >= ICON_SIZE, has = w >= ICON_SIZE && h >= ICON_SIZE, smaller = w < bw || h < bh;
		if (!best || (had && has && smaller) || (!had && !smaller)) best = d, bw = w, bh = h;
	}
	if (*out) tex_unref(*out);
	*out = NULL;
	if (best) {
		size_t n = (size_t) bw * (size_t) bh * 4;
		uint8_t* rgba = xmalloc(n);
		for (size_t i = 0; i < n; i += 4) {
			rgba[i] = best[i + 1];
			rgba[i + 1] = best[i + 2];
			rgba[i + 2] = best[i + 3];
			rgba[i + 3] = best[i];
		}
		*out = tex_from_rgba(rgba, bw, bh, bw * 4, true);
		free(rgba);
	}
	return true;
}

static int enum_value(const EnumDef* e, int n, const char* s) {
	for (int i = 0; i < n; i++)
		if (!strcmp(e[i].name, s)) return e[i].v;
	return -1;
}
static void sni_status(Sni* s, const char* v) {
	int st = enum_value(status_enums, LEN(status_enums), v);
	if (st < 0) {
		warn("tray: %s sent the nonconformant status \"%.64s\"", s->address, v);
		return;
	}
	if (st == s->o.v[S_STATUS].i) return;
	set_int(&s->o, S_STATUS, st);
	if (s->props) sni_icon(s);
}

static void sni_tooltip(Sni* s, sd_bus_message* m) {
	const char *icon, *title, *desc;
	if (sd_bus_message_enter_container(m, 'r', "sa(iiay)ss") <= 0) return;
	if (sd_bus_message_read_basic(m, 's', &icon) > 0 && sd_bus_message_skip(m, "a(iiay)") >= 0 && sd_bus_message_read(m, "ss", &title, &desc) > 0) {
		char *t = bounded(title), *d = bounded(desc);
		set_str(&s->o, S_TIPTITLE, t);
		set_str(&s->o, S_TIPDESC, d);
		free(t);
		free(d);
	}
	sd_bus_message_exit_container(m);
}

static void on_item_prop(void* ud, const char* name, sd_bus_message* m) {
	Sni* s = ud;
	QObj* o = &s->o;
	int w = 0;
	while (w < W_N && strcmp(wire[w], name)) w++;
	char* t = NULL;
	bool icon = false;
	switch (w) {
	case W_ID:
	case W_TITLE:
		if ((t = read_text(m))) set_str(o, w == W_ID ? S_ID : S_TITLE, t);
		break;
	case W_STATUS:
		if ((t = read_text(m))) sni_status(s, t);
		break;
	case W_CATEGORY:
		if ((t = read_text(m))) {
			int c = enum_value(category_enums, LEN(category_enums), t);
			if (c >= 0) set_int(o, S_CATEGORY, c);
			else warn("tray: %s sent the nonconformant category \"%.64s\"", s->address, t);
		}
		break;
	case W_THEME: s->has_theme = true; icon = take_text(m, &s->theme); break;
	case W_ICON: icon = take_text(m, &s->icon); break;
	case W_OVER: icon = take_text(m, &s->over); break;
	case W_ATT: icon = take_text(m, &s->att); break;
	case W_ICON_PIX: icon = read_pixmaps(m, &s->icon_pix); break;
	case W_OVER_PIX: icon = read_pixmaps(m, &s->over_pix); break;
	case W_ATT_PIX: icon = read_pixmaps(m, &s->att_pix); break;
	case W_TIP: sni_tooltip(s, m); break;
	case W_ISMENU: {
		int b;
		if (sd_bus_message_read_basic(m, 'b', &b) > 0) set_bool(o, S_ONLYMENU, b);
		break;
	}
	case W_MENU:
		if (take_text(m, &s->menu_path)) sni_menu(s);
		break;
	}
	free(t);
	// Before it is ready nobody sees the item: the icon is composed once in on_item_ready.
	if (icon && s->ready) sni_icon(s);
}

static void on_item_get(void* ud, sd_bus_message* m, const char* error);
static void sni_get(Sni* s, int w) {
	Get* g = &s->get[w];
	if (!s->props) return;
	if (g->busy) { g->again = true; return; }
	*g = (Get) {s, true, false};
	bus_call(s->b, s->dest, s->path, "org.freedesktop.DBus.Properties", "Get", on_item_get, g, "ss", ITEM_IFACE, wire[w]);
}
static void on_item_get(void* ud, sd_bus_message* m, const char* error) {
	Get* g = ud;
	Sni* s = g->s;
	int w = (int) (g - s->get);
	bool again = g->again;
	char t;
	const char* sig;
	g->busy = g->again = false;
	if (error) dbg("tray: reading %s of %s failed: %s", wire[w], s->address, error);
	else if (sd_bus_message_peek_type(m, &t, &sig) > 0 && t == 'v' && sd_bus_message_enter_container(m, 'v', sig) > 0) on_item_prop(s, wire[w], m);
	if (again) sni_get(s, w);
}

static int on_item_signal(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Sni* s = ud;
	const char *from = sd_bus_message_get_sender(m), *member = sd_bus_message_get_member(m), *v;
	if (!from || !member || !s->owner || strcmp(from, s->owner)) return 0;
	int icon = !strcmp(member, "NewIcon") ? W_ICON : !strcmp(member, "NewOverlayIcon") ? W_OVER : !strcmp(member, "NewAttentionIcon") ? W_ATT : -1;
	if (icon >= 0) {
		sni_get(s, icon);
		sni_get(s, icon + 1); // the pixmaps
		if (s->has_theme) sni_get(s, W_THEME);
	} else if (!strcmp(member, "NewTitle")) sni_get(s, W_TITLE);
	else if (!strcmp(member, "NewToolTip")) sni_get(s, W_TIP);
	else if (!strcmp(member, "NewStatus") && sd_bus_message_read(m, "s", &v) > 0) sni_status(s, v);
	return 0;
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) { return 0; }

static void on_item_owner(void* ud, const char* owner) {
	Sni* s = ud;
	free(s->owner);
	s->owner = *owner ? xstrdup(owner) : NULL;
}

static bool item_before(const QObj* a, const QObj* b) {
	return a->v[S_CATEGORY].i < b->v[S_CATEGORY].i || strcasecmp(str_c(a->v[S_ID].s), str_c(b->v[S_ID].s)) >= 0;
}

static void on_item_ready(void* ud, bool ok) {
	Sni* s = ud;
	if (!ok) {
		warn("tray: failed to load item %s%s", s->address, watcher_ours ? "" : " (another StatusNotifier host seems to be running)");
		return;
	}
	s->ready = true;
	sni_icon(s);
	if (!s->props || !tray_items) return;
	int at = 0;
	while (at < model_count(tray_items) && item_before(&s->o, model_at(tray_items, at))) at++;
	model_insert(tray_items, at, &s->o);
}

static void sni_stop(Sni* s) {
	busobj_free(s->props);
	s->props = NULL;
	bus_unwatch(s->watch);
	s->watch = NULL;
	s->sigs = sd_bus_slot_unref(s->sigs);
	bus_cancel(s);
	for (int i = 0; i < W_N; i++) bus_cancel(&s->get[i]);
}
static void sni_destroy(QObj* o) {
	Sni* s = (Sni*) o;
	sni_stop(s);
	for (int i = 0; i < snis.n; i++)
		if (snis.d[i] == s) { vec_del(&snis, i); break; }
	if (tray_items) model_remove(tray_items, o);
	if (s->url) img_unregister(s->url);
	Tex* t[] = {s->icon_pix, s->over_pix, s->att_pix};
	for (int i = 0; i < LEN(t); i++)
		if (t[i]) tex_unref(t[i]);
	char* str[] = {s->address, s->dest, s->path, s->owner, s->theme, s->icon, s->over, s->att, s->menu_path, s->url};
	for (int i = 0; i < LEN(str); i++) free(str[i]);
}

static void on_activated(void* ud, sd_bus_message* m, const char* error) {
	Sni* s = ud;
	if (error && !strstr(error, "UnknownMethod")) warn("tray: activating %s failed: %s", s->address, error);
}
static void activate_now(void* ud, sd_bus_message* m, const char* error) {
	Sni* s = ud;
	if (error && !strstr(error, "UnknownMethod")) warn("tray: %s rejected the activation token: %s", s->address, error);
	if (s->props) busobj_call(s->props, "Activate", on_activated, s, "ii", 0, 0);
}
static void on_token(void* ud, const char* token) {
	Sni* s = ud;
	if (obj_alive(&s->o) && s->props) {
		if (filled(token)) busobj_call(s->props, "ProvideXdgActivationToken", activate_now, s, "s", token);
		else activate_now(s, NULL, NULL);
	}
	obj_unref(&s->o);
}
static JSValue m_activate(QObj* o, int argc, JSValueConst* argv) {
	activation_token(on_token, obj_ref(o));
	return JS_UNDEFINED;
}
static JSValue m_secondary(QObj* o, int argc, JSValueConst* argv) {
	Sni* s = (Sni*) o;
	if (s->props) busobj_call(s->props, "SecondaryActivate", on_activated, s, "ii", 0, 0);
	return JS_UNDEFINED;
}
static JSValue m_scroll(QObj* o, int argc, JSValueConst* argv) {
	Sni* s = (Sni*) o;
	if (s->props) busobj_call(s->props, "Scroll", NULL, NULL, "is", js_int(ARG(0)), JS_ToBool(js, ARG(1)) > 0 ? "horizontal" : "vertical");
	return JS_UNDEFINED;
}
static void display_closed(void* ud) { obj_unref(ud); }
static JSValue m_display(QObj* o, int argc, JSValueConst* argv) {
	QObj *menu = slot_obj(o, S_MENU), *win = js_obj(ARG(0));
	if (!menu) {
		warn("tray: %s has no menu to display", ((Sni*) o)->address);
		return JS_UNDEFINED;
	}
	if (!win) return js_throw("display: the first argument must be a window");
	platform_menu(menu, win, js_int(ARG(1)), js_int(ARG(2)), display_closed, obj_ref(o));
	return JS_UNDEFINED;
}

static const PropDef sni_props[] = {
	{S_ID, "id", T_STR, PF_RO},
	{S_TITLE, "title", T_STR, PF_RO},
	{S_STATUS, "status", T_INT, PF_RO},
	{S_CATEGORY, "category", T_INT, PF_RO},
	{S_ICON, "icon", T_STR, PF_RO},
	{S_TIPTITLE, "tooltipTitle", T_STR, PF_RO},
	{S_TIPDESC, "tooltipDescription", T_STR, PF_RO},
	{S_HASMENU, "hasMenu", T_BOOL, PF_RO},
	{S_MENU, "menu", T_OBJ, PF_RO},
	{S_ONLYMENU, "onlyMenu", T_BOOL, PF_RO},
};
static const SigDef sni_sigs[] = {{"ready", NULL}};
static const MethodDef sni_methods[] = {{"activate", m_activate, 0}, {"secondaryActivate", m_secondary, 0}, {"scroll", m_scroll, 2}, {"display", m_display, 3}};
static TypeDef t_sni = {
	.name = "SystemTrayItem", .module = "Quickshell.Services.SystemTray", .fl = TF_UNCREATABLE, .size = sizeof(Sni), .nslots = S_NSLOTS,
	PROPS(sni_props), SIGS(sni_sigs), METHODS(sni_methods), .destroy = sni_destroy
};

// ---- Host -----------------------------------------------------------------
static char* host_id;
static char* watcher_owner;
static BusWatch* watcher_watch;
static sd_bus_slot *host_sigs, *vtable_slot, *watcher_req, *host_req;
static char host_get; // identifies the pending property read

static void host_add(const char* address) {
	const char* slash = strchr(address, '/');
	if (snis.n >= MAX_ITEMS || strlen(address) > MAX_TEXT) return;
	for (int i = 0; i < snis.n; i++)
		if (!strcmp(snis.d[i]->address, address)) return;
	char* dest = slash ? xstrndup(address, (size_t) (slash - address)) : xstrdup(address);
	const char* path = slash ? slash : "/StatusNotifierItem";
	if (sd_bus_service_name_is_valid(dest) <= 0 || sd_bus_object_path_is_valid(path) <= 0) {
		warn("tray: ignoring the invalid item address \"%.200s\"", address);
		free(dest);
		return;
	}
	Sni* s = (Sni*) obj_new(&t_sni, tray);
	s->b = bus_session();
	s->address = xstrdup(address);
	s->dest = dest;
	s->path = xstrdup(path);
	vec_push(&snis, s);
	s->watch = bus_watch_name(s->b, dest, on_item_owner, s);
	char* r = xasprintf("type='signal',sender='%s',path='%s',interface='" ITEM_IFACE "'", dest, path);
	if (s->b) sd_bus_add_match_async(s->b, &s->sigs, r, on_item_signal, on_match, s);
	free(r);
	s->props = busobj_new(s->b, dest, path, ITEM_IFACE, on_item_prop, on_item_ready, s);
}

static void host_remove(Sni* s) {
	for (int i = 0; i < snis.n; i++)
		if (snis.d[i] == s) { vec_del(&snis, i); break; }
	sni_stop(s);
	if (tray_items) model_remove(tray_items, &s->o);
	obj_delete_later(&s->o);
}

static void on_registered_items(void* ud, sd_bus_message* m, const char* error) {
	const char* a;
	if (error) warn("tray: reading the registered items failed: %s", error);
	else if (sd_bus_message_enter_container(m, 'v', "as") > 0 && sd_bus_message_enter_container(m, 'a', "s") > 0)
		while (sd_bus_message_read_basic(m, 's', &a) > 0) host_add(a);
}

static int on_host_signal(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *from = sd_bus_message_get_sender(m), *member = sd_bus_message_get_member(m), *a;
	if (!from || !member || !watcher_owner || strcmp(from, watcher_owner)) return 0;
	bool add = !strcmp(member, "StatusNotifierItemRegistered");
	if ((!add && strcmp(member, "StatusNotifierItemUnregistered")) || sd_bus_message_read(m, "s", &a) <= 0) return 0;
	if (add) host_add(a);
	else for (int i = 0; i < snis.n; i++)
		if (!strcmp(snis.d[i]->address, a)) { host_remove(snis.d[i]); break; }
	return 0;
}

static int on_watcher_name(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	uint32_t r = 0;
	watcher_ours = !sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "u", &r) > 0 && (r == 1 || r == 4);
	if (!watcher_ours) dbg("tray: another watcher is active, acting as host only");
	return 0;
}
static int on_host_name(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	if (sd_bus_message_is_method_error(m, NULL)) warn("tray: could not register the host name");
	return 0;
}

// Also drives the watcher role: whenever nobody owns the name, try to.
static void on_watcher_owner(void* ud, const char* owner) {
	free(watcher_owner);
	watcher_owner = *owner ? xstrdup(owner) : NULL;
	bus_cancel(&host_get);
	while (snis.n) host_remove(snis.d[0]);
	sd_bus* b = bus_session();
	if (!b) return;
	if (!watcher_owner) {
		watcher_ours = false;
		sd_bus_slot_unref(watcher_req);
		watcher_req = NULL;
		sd_bus_request_name_async(b, &watcher_req, WATCHER, 0, on_watcher_name, NULL);
		return;
	}
	bus_call(b, WATCHER, WATCHER_PATH, WATCHER, "RegisterStatusNotifierHost", NULL, NULL, "s", host_id);
	bus_call(b, WATCHER, WATCHER_PATH, "org.freedesktop.DBus.Properties", "Get", on_registered_items, &host_get, "ss", WATCHER, "RegisteredStatusNotifierItems");
}

// ---- Watcher --------------------------------------------------------------
typedef struct { char* id; BusWatch* w; bool host, listed; } Entry;
static Vec(Entry*) entries;

static void entry_free(Entry* e) {
	for (int i = 0; i < entries.n; i++)
		if (entries.d[i] == e) { vec_del(&entries, i); break; }
	bus_unwatch(e->w);
	free(e->id);
	free(e);
}
static void watcher_signal(const Entry* e, bool on) {
	sd_bus* b = bus_session();
	if (!b) return;
	if (e->host) sd_bus_emit_signal(b, WATCHER_PATH, WATCHER, on ? "StatusNotifierHostRegistered" : "StatusNotifierHostUnregistered", NULL);
	else sd_bus_emit_signal(b, WATCHER_PATH, WATCHER, on ? "StatusNotifierItemRegistered" : "StatusNotifierItemUnregistered", "s", e->id);
}
static void on_entry_owner(void* ud, const char* owner) {
	Entry* e = ud;
	if (*owner) {
		if (e->listed) return;
		e->listed = true;
		watcher_signal(e, true);
	} else {
		if (e->listed) watcher_signal(e, false);
		else warn("tray: ignoring the registration of %s, which is not on the bus", e->id);
		entry_free(e);
	}
}

static int on_register(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *arg, *from = sd_bus_message_get_sender(m);
	bool host = !strcmp(sd_bus_message_get_member(m), "RegisterStatusNotifierHost");
	int r = sd_bus_message_read(m, "s", &arg);
	if (r < 0) return r;
	size_t n = strlen(arg);
	if (n > 1024 || !from) return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "invalid name");
	char* id = host ? xstrdup(arg) : *arg == '/' ? xasprintf("%s%s", from, arg) : strchr(arg, '/') ? xstrdup(arg) : xasprintf("%s/StatusNotifierItem", arg);
	char* svc = xstrndup(id, strcspn(id, "/"));
	bool dup = false;
	for (int i = 0; i < entries.n && !dup; i++) dup = entries.d[i]->host == host && !strcmp(entries.d[i]->id, id);
	bool ok = sd_bus_service_name_is_valid(svc) > 0 && (host || sd_bus_object_path_is_valid(id + strlen(svc)) > 0);
	if (ok && !dup && entries.n < MAX_ENTRIES) {
		Entry* e = xcalloc(1, sizeof *e);
		e->id = id;
		e->host = host;
		id = NULL;
		vec_push(&entries, e);
		e->w = bus_watch_name(bus_session(), svc, on_entry_owner, e);
	}
	free(id);
	free(svc);
	if (!ok) return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "invalid name");
	return sd_bus_reply_method_return(m, NULL);
}

static int get_items(sd_bus* b, const char* path, const char* iface, const char* prop, sd_bus_message* m, void* ud, sd_bus_error* ret) {
	int r = sd_bus_message_open_container(m, 'a', "s");
	for (int i = 0; r >= 0 && i < entries.n; i++)
		if (!entries.d[i]->host && entries.d[i]->listed) r = sd_bus_message_append(m, "s", entries.d[i]->id);
	return r < 0 ? r : sd_bus_message_close_container(m);
}
static int get_host(sd_bus* b, const char* path, const char* iface, const char* prop, sd_bus_message* m, void* ud, sd_bus_error* ret) { return sd_bus_message_append(m, "b", 1); }
static int get_version(sd_bus* b, const char* path, const char* iface, const char* prop, sd_bus_message* m, void* ud, sd_bus_error* ret) { return sd_bus_message_append(m, "i", 0); }

static const sd_bus_vtable watcher_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", on_register, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", on_register, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", get_items, 0, 0),
	SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", get_host, 0, 0),
	SD_BUS_PROPERTY("ProtocolVersion", "i", get_version, 0, 0),
	SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
	SD_BUS_SIGNAL("StatusNotifierHostUnregistered", "", 0),
	SD_BUS_VTABLE_END
};

// ---- SystemTray -----------------------------------------------------------
enum { T_ITEMS, T_NSLOTS };
static void tray_init(QObj* o) {
	tray = o;
	tray_items = model_new(o);
	slot_store(o, T_ITEMS, v_obj(tray_items));
	sd_bus* b = bus_session();
	if (!b) {
		warn("tray: no session bus, the system tray will not work");
		return;
	}
	host_id = xasprintf("org.kde.StatusNotifierHost-%d-%.0f", (int) getpid(), wall_ms());
	sd_bus_add_object_vtable(b, &vtable_slot, WATCHER_PATH, WATCHER, watcher_vtable, NULL);
	sd_bus_request_name_async(b, &host_req, host_id, 0, on_host_name, NULL);
	sd_bus_add_match_async(b, &host_sigs, "type='signal',sender='" WATCHER "',path='" WATCHER_PATH "',interface='" WATCHER "'", on_host_signal, on_match, NULL);
	watcher_watch = bus_watch_name(b, WATCHER, on_watcher_owner, NULL);
}
static void tray_destroy(QObj* o) {
	bus_unwatch(watcher_watch);
	bus_cancel(&host_get);
	while (entries.n) entry_free(entries.d[0]);
	vec_free(&entries);
	vec_free(&snis);
	sd_bus_slot** s[] = {&host_sigs, &vtable_slot, &watcher_req, &host_req};
	for (int i = 0; i < LEN(s); i++) *s[i] = sd_bus_slot_unref(*s[i]);
	free(host_id);
	free(watcher_owner);
	host_id = watcher_owner = NULL;
	watcher_watch = NULL;
	tray = tray_items = NULL;
}
static const PropDef tray_props[] = {{T_ITEMS, "items", T_OBJ, PF_RO}};
static TypeDef t_tray = {
	.name = "SystemTray", .module = "Quickshell.Services.SystemTray", .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = T_NSLOTS,
	PROPS(tray_props), .init = tray_init, .destroy = tray_destroy
};

void reg_menu(void); // qs_menu.c
void reg_tray(void) {
	reg_menu();
	type_register(&t_sni);
	type_register(&t_tray);
	enum_register("Quickshell.Services.SystemTray", "Status", status_enums, LEN(status_enums));
	enum_register("Quickshell.Services.SystemTray", "Category", category_enums, LEN(category_enums));
}
