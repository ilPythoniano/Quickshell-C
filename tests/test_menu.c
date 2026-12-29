// Platform menus with real pointer and keyboard events in a private headless sway. Run by tests/run.sh.
#include "host.h"
#include "scene.h"
#include "shared.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wl_int.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include <linux/input-event-codes.h>
#include <sys/mman.h>

static int checks, fails;
#define CHECK(c, ...) \
	do { \
		checks++; \
		if (!(c)) fails++, printf("FAIL %d: %s ", __LINE__, #c), printf(" " __VA_ARGS__), puts(""); \
	} while (0)
#define UNTIL(c) ({ for (double e_ = now_ms() + 3000; !(c) && now_ms() < e_;) loop_iterate(5); (c); })
#define WAIT(c) do { bool r_ = UNTIL(c); CHECK(r_ && #c[0], "%s", #c); } while (0)

static QObj *root, *win, *anchor;
static struct zwlr_virtual_pointer_v1* vp;
static struct zwp_virtual_keyboard_v1* vk;
static int closed, opens, closes;
static char last[64];
static void on_idle(void) { scene_polish(), wl_flush(); }
static void on_closed(void* ud) { closed++; }
static void on_trigger(void* ud, QObj* o, int argc, JSValueConst* argv) { snprintf(last, sizeof last, "%s", str_c(o->v[slot_find(o, "text")].s)); }
static void on_open(void* ud, QObj* o, int argc, JSValueConst* argv) { opens++; }
static void on_close(void* ud, QObj* o, int argc, JSValueConst* argv) { closes++; }
static void seti(QObj* o, const char* n, int v) { set_int(o, slot_find(o, n), v); }
static void setb(QObj* o, const char* n, bool v) { set_bool(o, slot_find(o, n), v); }
static void sets(QObj* o, const char* n, const char* v) { set_str(o, slot_find(o, n), v); }
static QObj* add(QObj* up, const char* text) { // NULL: separator
	QObj* e = obj_new(type_find("Quickshell", "QsMenuEntry"), up);
	if (text) sets(e, "text", text);
	else setb(e, "isSeparator", true);
	obj_connect(e, sig_find(e, "triggered"), on_trigger, NULL);
	obj_connect(e, sig_find(e, "opened"), on_open, NULL);
	obj_connect(e, sig_find(e, "closed"), on_close, NULL);
	if (up) setb(up, "hasChildren", true), model_insert(menu_children(up), -1, e);
	return e;
}
static QObj *menu, *plain, *sub, *leaf;
static void make(void) { // rows: 0 Open, 1 Disabled, separator, 2 Check, 3 Radio, 4 More >, 5 Quit
	menu = add(NULL, "root");
	plain = add(menu, "&Open && close");
	sets(plain, "icon", "data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'><circle cx='8' cy='8' r='7' fill='red'/></svg>");
	setb(add(menu, "Disabled"), "enabled", false);
	add(menu, NULL);
	QObj* c = add(menu, "Check");
	seti(c, "buttonType", 1), seti(c, "checkState", 2);
	c = add(menu, "Radio");
	seti(c, "buttonType", 2), seti(c, "checkState", 2);
	sub = add(menu, "More");
	leaf = add(sub, "Leaf");
	add(sub, "Leaf 2");
	add(menu, "Quit");
}
static WlSurf* popup(int k) {
	for (int i = 0; i < wl_surfs.n; i++)
		if (wl_surfs.d[i]->role == ROLE_POPUP && !wl_surfs.d[i]->dead && !k--) return wl_surfs.d[i]->has_buffer ? wl_surfs.d[i] : NULL;
	return NULL;
}
static void move(double x, double y) {
	zwlr_virtual_pointer_v1_motion_absolute(vp, (uint32_t) now_ms(), (uint32_t) x, (uint32_t) y, 1280, 720);
	zwlr_virtual_pointer_v1_frame(vp);
	host_run(40);
}
static void click(double x, double y) {
	move(x, y);
	for (int d = 1; d >= 0; d--) {
		zwlr_virtual_pointer_v1_button(vp, (uint32_t) now_ms(), BTN_LEFT, (uint32_t) d);
		zwlr_virtual_pointer_v1_frame(vp);
		host_run(40);
	}
}
static void key(uint32_t k) {
	for (int d = 1; d >= 0; d--) zwp_virtual_keyboard_v1_key(vk, (uint32_t) now_ms(), k, (uint32_t) d);
	host_run(40);
}
enum { X = 100, Y = 40 }; // where the menu opens; the window is 40 high
static double row_h(void) { return (popup(0)->h - 8 - 9) / 6.; }
static double row_y(int i) { return Y + 4 + (i + .5) * row_h() + (i > 1 ? 9 : 0); }
static void show(void) {
	click(20, 20); // the grab needs a press
	closed = opens = closes = 0;
	*last = 0;
	platform_menu(menu, win, X, Y, on_closed, NULL);
	WAIT(popup(0));
	host_run(60);
}
#define GONE(n) do { WAIT(!popup(0)); CHECK(closed == (n), "%d", closed); CHECK(opens == closes, "%d %d", opens, closes); } while (0)

static void t_pointer(void) {
	show();
	click(X + 30, row_y(0));
	GONE(1);
	CHECK(!strcmp(last, "&Open && close"), "%s", last);
	show();
	click(X + 30, row_y(1)); // disabled
	click(X + 30, Y + 4 + 2 * row_h() + 4); // separator
	CHECK(popup(0) && !*last && !closed);
	move(X + 30, row_y(4)); // hovering opens the submenu
	WAIT(popup(1));
	host_run(60);
	char cmd[128];
	snprintf(cmd, sizeof cmd, "grim %s", getenv("SHOT") ?: "/dev/null");
	CHECK(system(cmd) == 0);
	click(X + popup(0)->w + 20, row_y(4));
	GONE(1);
	CHECK(!strcmp(last, "Leaf"), "%s", last);
	CHECK(opens == 2, "%d", opens);
	show();
	click(X + 30, row_y(4)); // so does a click
	WAIT(popup(1));
	move(X + 30, row_y(0));
	WAIT(!popup(1));
	CHECK(popup(0) && !closed);
	click(900, 600); // nothing there
	GONE(1);
	CHECK(!*last);
	show();
	int n = host_int(root, "clicks");
	click(900, 20); // our own window
	GONE(1);
	CHECK(host_int(root, "clicks") == n);
}
static void t_keys(void) {
	show();
	key(KEY_ESC);
	GONE(1);
	show();
	key(KEY_DOWN), key(KEY_DOWN), key(KEY_ENTER); // skips the disabled entry and the separator
	GONE(1);
	CHECK(!strcmp(last, "Check"), "%s", last);
	show();
	key(KEY_UP), key(KEY_UP), key(KEY_RIGHT);
	WAIT(popup(1));
	key(KEY_LEFT);
	WAIT(!popup(1));
	key(KEY_RIGHT);
	WAIT(popup(1));
	key(KEY_ESC);
	WAIT(!popup(1));
	CHECK(popup(0) && !closed);
	key(KEY_RIGHT), key(KEY_DOWN), key(KEY_ENTER);
	GONE(1);
	CHECK(!strcmp(last, "Leaf 2"), "%s", last);
}
static void t_changes(void) {
	show();
	int h = popup(0)->h;
	double y = row_y(1), rh = row_h();
	model_remove(menu_children(menu), plain);
	obj_destroy(plain);
	WAIT(popup(0) && popup(0)->h < h);
	host_run(60);
	click(X + 30, y - rh); // now the disabled one
	CHECK(popup(0) && !*last);
	move(X + 30, row_y(4));
	QObj* s = sub;
	key(KEY_ESC);
	GONE(1);
	show();
	key(KEY_UP), key(KEY_UP), key(KEY_RIGHT);
	WAIT(popup(1));
	model_remove(menu_children(menu), s);
	obj_destroy(s); // its submenu is open
	WAIT(!popup(1));
	CHECK(popup(0) && !closed);
	obj_destroy(menu);
	WAIT(!popup(0));
	CHECK(closed == 1, "%d", closed);
}
static void t_tall(void) {
	menu = add(NULL, "root");
	char b[32];
	for (int i = 0; i < 100; i++) snprintf(b, sizeof b, "Entry %d", i), add(menu, b);
	show();
	CHECK(popup(0)->h <= 720, "%d", popup(0)->h);
	key(KEY_END), key(KEY_ENTER);
	GONE(1);
	CHECK(!strcmp(last, "Entry 99"), "%s", last);
	show();
	move(X + 30, 300);
	for (int i = 0; i < 80; i++) {
		zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_WHEEL);
		zwlr_virtual_pointer_v1_axis_discrete(vp, (uint32_t) now_ms(), 0, wl_fixed_from_int(15), 1);
		zwlr_virtual_pointer_v1_frame(vp);
		host_run(5);
	}
	host_run(60);
	click(X + 30, 710);
	GONE(1);
	CHECK(!strcmp(last, "Entry 99"), "%s", last);
}
static void call(const char* m) {
	JSValue f = obj_get(anchor, m), r = js_callv(f, JS_UNDEFINED, 0, NULL);
	JS_FreeValue(js, r);
	JS_FreeValue(js, f);
}
static bool logged(const char* want) {
	JSValue v = obj_get(root, "log");
	char* s = js_cstr(v);
	bool ok = !strcmp(s, want);
	if (!ok) printf("  log: %s\n", s);
	free(s);
	JS_FreeValue(js, v);
	obj_set(root, "log", js_str(""));
	return ok;
}
static void t_anchor(void) {
	call("open"); // no menu: an error message
	CHECK(logged(""));
	obj_set(anchor, "menu", obj_js(menu));
	click(20, 20);
	call("open");
	CHECK(logged("opened true;visible true;"));
	WAIT(popup(0));
	call("close");
	CHECK(logged("closed false;visible false;"));
	WAIT(!popup(0));
	call("open");
	WAIT(popup(0));
	logged("");
	obj_destroy(menu);
	CHECK(logged("closed false;visible false;menu null;"));
	WAIT(!popup(0));
}
int main(void) {
	const char* dir = getenv("QS_PRIVATE_SWAY");
	if (!dir) return puts("run it with tests/run.sh"), 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	loop_init();
	engine_init();
	if (!wl_init()) return 2;
	reg_qtcore(), reg_item(), reg_text(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_window(), reg_platform_menu(), reg_qs_core(), reg_tray();
	loop_set_idle(on_idle);
	char* p = path_join(dir, "t.qml");
	FILE* f = fopen(p, "w");
	if (!f) return 2;
	fputs("import QtQuick\nimport Quickshell\nScope { id: root\nproperty string log: ''\nproperty int clicks: 0\nproperty alias win: win\nproperty alias ma: ma\n"
	      "PanelWindow { id: win; anchors { left: true; top: true; right: true } implicitHeight: 40; focusable: true; color: '#808080'\n MouseArea { anchors.fill: parent; onClicked: root.clicks++ } }\n"
	      "QsMenuAnchor { id: ma; anchor.window: win; anchor.rect.x: 600; anchor.rect.y: 40; onOpened: root.log += 'opened ' + visible + ';'; onClosed: root.log += 'closed ' + visible + ';'\n"
	      " onVisibleChanged: root.log += 'visible ' + visible + ';'; onMenuChanged: if (!menu) root.log += 'menu ' + menu + ';' } }\n", f);
	fclose(f);
	root = host_load(p);
	free(p);
	JSValue v = obj_get(root, "win"), a = obj_get(root, "ma");
	win = js_obj(v), anchor = js_obj(a);
	JS_FreeValue(js, v), JS_FreeValue(js, a);
	uint32_t n1 = 0, n2 = 0;
	if (!wl_global("zwlr_virtual_pointer_manager_v1", &n1) || !wl_global("zwp_virtual_keyboard_manager_v1", &n2)) return puts("no virtual input"), 2;
	struct zwlr_virtual_pointer_manager_v1* pm = wl_registry_bind(wl_reg(), n1, &zwlr_virtual_pointer_manager_v1_interface, 1);
	struct zwp_virtual_keyboard_manager_v1* km = wl_registry_bind(wl_reg(), n2, &zwp_virtual_keyboard_manager_v1_interface, 1);
	vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pm, wl_seat_get());
	vk = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(km, wl_seat_get());
	struct xkb_context* cx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap* m = xkb_keymap_new_from_names(cx, &(struct xkb_rule_names) {.layout = "us"}, XKB_KEYMAP_COMPILE_NO_FLAGS);
	char* s = xkb_keymap_get_as_string(m, XKB_KEYMAP_FORMAT_TEXT_V1);
	int fd = memfd_create("keymap", MFD_CLOEXEC);
	size_t len = strlen(s) + 1;
	if (write(fd, s, len) != (ssize_t) len) return 2;
	zwp_virtual_keyboard_v1_keymap(vk, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t) len);
	close(fd);
	free(s);
	xkb_keymap_unref(m);
	xkb_context_unref(cx);
	WAIT(win_surf(win) && win_surf(win)->has_buffer);
	host_run(200);
	make();
	t_pointer();
	t_keys();
	t_changes();
	t_tall();
	t_anchor();
	obj_destroy(root);
	host_run(50);
	zwlr_virtual_pointer_v1_destroy(vp), zwp_virtual_keyboard_v1_destroy(vk);
	zwlr_virtual_pointer_manager_v1_destroy(pm), zwp_virtual_keyboard_manager_v1_destroy(km);
	extern void item_shutdown(void);
	item_shutdown(), win_shutdown(), engine_shutdown();
	printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
