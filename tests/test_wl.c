// Wayland client tests. They lock the session and inject input, so they only ever run inside the private
// compositor started by tests/with-sway.sh; started directly, the binary re-executes itself through it.
#include "wl_int.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

ClipTest clip_test;
static int fails, checks;
#define CHECK(c, ...) \
	({ \
		checks++; \
		if (!(c)) { \
			fails++; \
			printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); \
			__VA_OPT__(printf(__VA_ARGS__);) \
			putchar('\n'); \
		} \
	})
#define UNTIL(c, ms) ({ for (double _e = now_ms() + (ms); !(c) && now_ms() < _e && !loop_quitting();) loop_iterate(5); (c); })
static void pump(double ms) { for (double e = now_ms() + ms; now_ms() < e && !loop_quitting();) loop_iterate(5); }

enum { RED = 0xffff0000, GREEN = 0xff00ff00, BLUE = 0xff0000ff, WHITE = 0xffffffff };
typedef struct {
	WlSurf* s;
	int w, h, want_w, want_h; // want: size used when the compositor lets us choose
	uint32_t bg;
	int sq;                   // x of a blue 10x10 square, -1 = none
	DList *cur, *prev;
	int configures, frames, closed, enters, leaves, focus, keys, repeats, btn, ups, downs, state, touches, outs;
	bool spin, free_on_key;
	double x, y, ay, py, scale;
	int key, mods;
	char text[16];
} Win;
static void draw(Win* v) {
	DList* t = v->prev;
	v->prev = v->cur;
	v->cur = t ? t : dl_new();
	dl_clear(v->cur);
	float r[4] = {0};
	dl_rrect(v->cur, (RectF) {0, 0, (float) v->w, (float) v->h}, r, v->bg, NULL, 0, 0);
	if (v->sq >= 0) dl_rrect(v->cur, (RectF) {(float) v->sq, 5, 10, 10}, r, BLUE, NULL, 0, 0);
	wl_surf_present(v->s, v->cur, v->prev, v->w, v->h, 0, false);
}
static void c_configure(void* u, int w, int h) {
	Win* v = u;
	v->configures++;
	v->w = w ? w : v->want_w;
	v->h = h ? h : v->want_h;
}
static void c_closed(void* u) { ((Win*) u)->closed++; }
static void c_frame(void* u) {
	Win* v = u;
	v->frames++;
	if (v->spin) wl_surf_request_frame(v->s);
	draw(v);
}
static void c_scale(void* u, double s) { ((Win*) u)->scale = s; }
static void c_output(void* u, WlOut* o, bool in) { ((Win*) u)->outs += in ? 1 : -1; }
static void c_enter(void* u, double x, double y) { Win* v = u; v->enters++, v->x = x, v->y = y; }
static void c_leave(void* u) { ((Win*) u)->leaves++; }
static void c_motion(void* u, double x, double y, uint32_t t) { Win* v = u; v->x = x, v->y = y; }
static void c_button(void* u, double x, double y, int b, bool down, uint32_t t) {
	Win* v = u;
	v->btn = b;
	if (down) v->downs++;
	else v->ups++;
}
static void c_wheel(void* u, double x, double y, double ax, double ay, double px, double py, bool inv) { Win* v = u; v->ay += ay, v->py += py; }
static void c_key(void* u, int k, uint32_t sc, const char* text, bool down, bool rep) {
	Win* v = u;
	if (!down) return;
	if (rep) {
		v->repeats++;
		return;
	}
	v->keys++;
	v->key = k;
	v->mods = wl_modifiers();
	snprintf(v->text, sizeof v->text, "%s", text);
	if (v->free_on_key) {
		wl_surf_free(v->s);
		v->s = NULL;
	}
}
static void c_focus(void* u, bool in) { ((Win*) u)->focus = in; }
static void c_state(void* u, bool m, bool f, bool a, bool r) { ((Win*) u)->state = m | f << 1 | a << 2 | r << 3; }
static const WlSurfCb cb = {.configure = c_configure, .closed = c_closed, .frame = c_frame, .scale = c_scale, .output = c_output,
	.pointer_enter = c_enter, .pointer_leave = c_leave, .pointer_motion = c_motion, .pointer_button = c_button, .wheel = c_wheel,
	.key = c_key, .focus = c_focus, .toplevel_state = c_state};
static void win_free(Win* v) {
	wl_surf_free(v->s);
	v->s = NULL;
	dl_free(v->cur);
	dl_free(v->prev);
	v->cur = v->prev = NULL;
}

static uint32_t* shot;
static int sw, sh;
static void capture(const char* out) { // through grim, independent of our own code
	char cmd[512], path[256];
	snprintf(path, sizeof path, "%s/shot.ppm", getenv("QS_PRIVATE_SWAY"));
	snprintf(cmd, sizeof cmd, "grim -t ppm -o %s %s", out, path);
	pump(80);
	free(shot);
	shot = NULL;
	sw = sh = 0;
	FILE* f = system(cmd) == 0 ? fopen(path, "rb") : NULL;
	int max;
	if (!f || fscanf(f, "P6 %d %d %d", &sw, &sh, &max) != 3) {
		CHECK(!"grim capture");
		if (f) fclose(f);
		return;
	}
	fgetc(f);
	shot = xcalloc((size_t) (sw * sh), 4);
	for (int i = 0; i < sw * sh; i++) {
		int r = fgetc(f), g = fgetc(f), b = fgetc(f);
		shot[i] = 0xff000000u | (uint32_t) (r << 16 | g << 8 | b);
	}
	fclose(f);
}
static uint32_t at(int x, int y) { return shot && x >= 0 && y >= 0 && x < sw && y < sh ? shot[y * sw + x] : 1; }
#define PIX(x, y, c) CHECK(at(x, y) == (c), "(%d,%d) = %08x", x, y, at(x, y))
static void sway(const char* c) {
	char b[256];
	snprintf(b, sizeof b, "swaymsg -q %s", c);
	CHECK(system(b) == 0, "%s", c);
}
// Live client objects: freed ids are reused in no useful order, but once every gap is filled the highest one counts them.
static uint32_t count_objects(void) {
	struct wl_callback* c[128];
	uint32_t top_id = 0;
	pump(50);
	wl_display_roundtrip(wl_dpy());
	for (int i = 0; i < LEN(c); i++) {
		c[i] = wl_display_sync(wl_dpy());
		top_id = MAX(top_id, wl_proxy_get_id((struct wl_proxy*) c[i]));
	}
	for (int i = 0; i < LEN(c); i++) wl_callback_destroy(c[i]);
	wl_display_roundtrip(wl_dpy());
	return top_id - LEN(c);
}
static uint32_t live_objects(void) { // a frame callback of the other windows may be in flight: the lowest of a few counts has none
	uint32_t n = count_objects();
	for (int i = 0; i < 12; i++) n = MIN(n, count_objects());
	return n;
}
static int wakes;
static void idle(void) {
	wakes++;
	wl_flush();
}

static Win bar = {.bg = RED, .sq = -1, .want_h = 30}, area = {.bg = WHITE, .sq = -1}, top = {.bg = WHITE, .sq = -1, .want_w = 300, .want_h = 200};
static struct zwlr_virtual_pointer_v1* vp;
static struct zwp_virtual_keyboard_v1* vk;

static void t_layer(void) {
	CHECK(wl_out_count() == 1);
	WlOut* o = wl_out_at(0);
	CHECK(o && o->w == 1280 && o->h == 720 && !strcmp(o->name, "HEADLESS-1"));
	LayerOpts lo = {.layer = 2, .ns = "bar", .anchors = EDGE_TOP | EDGE_LEFT | EDGE_RIGHT, .exclusive_zone = 30, .h = 30, .output = o};
	bar.s = wl_surf_layer(&lo, &cb, &bar);
	CHECK(UNTIL(bar.frames, 1000) && bar.w == 1280 && bar.h == 30, "%dx%d", bar.w, bar.h);
	LayerOpts la = {.layer = 1, .ns = "area", .anchors = 15, .keyboard = 2};
	area.s = wl_surf_layer(&la, &cb, &area);
	CHECK(UNTIL(area.frames, 1000) && area.w == 1280 && area.h == 690, "%dx%d", area.w, area.h);
	capture("HEADLESS-1");
	PIX(0, 0, RED), PIX(1279, 29, RED), PIX(0, 30, WHITE), PIX(1279, 719, WHITE);
	CHECK(bar.outs == 1);
	for (int i = 0; i < 12; i++) {
		bar.sq = 20 + i * 15;
		int f = bar.frames;
		wl_surf_request_frame(bar.s);
		CHECK(UNTIL(bar.frames > f, 1000));
	}
	capture("HEADLESS-1");
	int blue = 0;
	for (int i = 0; i < 1280 * 30; i++) blue += shot && shot[i] == BLUE;
	CHECK(blue == 100, "%d", blue);
	PIX(185, 5, BLUE), PIX(194, 14, BLUE), PIX(184, 5, RED), PIX(195, 5, RED);
	lo.h = 50, lo.exclusive_zone = 50;
	wl_surf_layer_update(bar.s, &lo);
	CHECK(UNTIL(bar.h == 50 && area.h == 670, 1000), "%d %d", bar.h, area.h);
	capture("HEADLESS-1");
	PIX(5, 49, RED), PIX(5, 50, WHITE);
	lo.h = 30, lo.exclusive_zone = 30;
	wl_surf_layer_update(bar.s, &lo);
	CHECK(UNTIL(bar.h == 30 && area.h == 690, 1000));
}
static void t_idle(void) {
	bar.spin = true; // frames without visible change must be paced, not spin
	wl_surf_request_frame(bar.s);
	int f = bar.frames;
	pump(500);
	bar.spin = false;
	CHECK(bar.frames - f > 10 && bar.frames - f < 60, "%d", bar.frames - f);
	pump(3300); // past the buffer trim
	int bufs = 0;
	for (int i = 0; i < 3; i++) bufs += bar.s->bufs[i] != NULL;
	CHECK(bufs == 1, "%d", bufs);
	f = bar.frames + area.frames;
	wakes = 0;
	loop_iterate(500);
	loop_iterate(500);
	CHECK(wakes == 2 && bar.frames + area.frames == f, "wakes %d", wakes);
}
static void t_popup(void) {
	Win p = {.bg = GREEN, .sq = -1}, q = {.bg = BLUE, .sq = -1};
	PopupOpts po = {.parent = bar.s, .anchor = {200, 0, 50, 30}, .edges = EDGE_BOTTOM | EDGE_LEFT, .gravity = EDGE_BOTTOM | EDGE_RIGHT, .adjust = 3, .w = 80, .h = 40};
	p.s = wl_surf_popup(&po, &cb, &p);
	CHECK(UNTIL(p.frames, 1000) && p.w == 80 && p.h == 40, "%dx%d", p.w, p.h);
	PopupOpts qo = {.parent = p.s, .anchor = {0, 0, 80, 40}, .edges = EDGE_RIGHT | EDGE_TOP, .gravity = EDGE_RIGHT | EDGE_BOTTOM, .w = 20, .h = 20};
	q.s = wl_surf_popup(&qo, &cb, &q);
	CHECK(UNTIL(q.frames, 1000));
	capture("HEADLESS-1");
	PIX(200, 30, GREEN), PIX(279, 69, GREEN), PIX(199, 31, WHITE), PIX(280, 60, WHITE), PIX(280, 30, BLUE), PIX(299, 49, BLUE), PIX(300, 49, WHITE);
	po.anchor.x = 1240; // slides back on screen
	wl_surf_popup_move(p.s, &po);
	pump(100);
	capture("HEADLESS-1");
	PIX(1200, 31, GREEN), PIX(1279, 69, GREEN), PIX(200, 31, WHITE);
	win_free(&p);
	CHECK(q.closed == 1);
	win_free(&q);
	pump(50);
}
static void t_toplevel(void) {
	ToplevelOpts o = {.title = "t", .app_id = "qs-test", .w = 300, .h = 200, .min_w = 50, .max_w = 20};
	Win early = {.bg = GREEN, .sq = -1};
	win_free(&area);
	top.bg = 0xff123456;
	top.s = wl_surf_toplevel(&o, &cb, &top);
	PopupOpts po = {.parent = top.s, .anchor = {10, 10, 1, 1}, .edges = EDGE_TOP | EDGE_LEFT, .gravity = EDGE_BOTTOM | EDGE_RIGHT, .w = 30, .h = 30};
	early.s = wl_surf_popup(&po, &cb, &early); // parent not mapped yet
	CHECK(UNTIL(top.frames && early.frames, 1000) && top.w == 1280 && top.h == 690, "%dx%d", top.w, top.h);
	CHECK(UNTIL(top.state & 4, 1000), "%d", top.state);
	capture("HEADLESS-1");
	PIX(5, 35, 0xff123456), PIX(10, 40, GREEN), PIX(39, 69, GREEN), PIX(40, 70, 0xff123456);
	win_free(&early);
	wl_surf_set_fullscreen(top.s, true, NULL);
	CHECK(UNTIL(top.h == 720 && top.state & 2, 1000));
	wl_surf_set_fullscreen(top.s, false, NULL);
	CHECK(UNTIL(top.h == 690 && !(top.state & 2), 1000));
	sway("output HEADLESS-1 scale 1.5");
	CHECK(UNTIL(bar.scale == 1.5 && bar.w == 853 && bar.s->bw == 1280, 1500), "%g %d %d", bar.scale, bar.w, bar.s->bw);
	capture("HEADLESS-1");
	PIX(5, 5, RED), PIX(5, 44, RED), PIX(5, 46, 0xff123456), PIX(279, 8, BLUE), PIX(276, 8, RED);
	sway("output HEADLESS-1 scale 1");
	CHECK(UNTIL(bar.scale == 1 && bar.w == 1280 && top.w == 1280, 1500));
}
static void key(uint32_t k, bool down) { zwp_virtual_keyboard_v1_key(vk, (uint32_t) now_ms(), k, down); }
static void move(int x, int y) {
	zwlr_virtual_pointer_v1_motion_absolute(vp, (uint32_t) now_ms(), (uint32_t) x, (uint32_t) y, 1280, 720);
	zwlr_virtual_pointer_v1_frame(vp);
}
static void click(void) {
	zwlr_virtual_pointer_v1_button(vp, (uint32_t) now_ms(), BTN_LEFT, 1);
	zwlr_virtual_pointer_v1_button(vp, (uint32_t) now_ms(), BTN_LEFT, 0);
	zwlr_virtual_pointer_v1_frame(vp);
}
// Other clients are this program again, with a role as argument; they create the file `up` once mapped.
static const char* self;
static const char* up_path(void) {
	static char p[256];
	snprintf(p, sizeof p, "%s/up", getenv("QS_PRIVATE_SWAY"));
	return p;
}
static bool peer_up(void) { return file_exists(up_path()); }
static pid_t peer_start(const char* role) {
	unlink(up_path());
	pid_t pid = fork();
	if (!pid) {
		execl(self, self, role, NULL);
		_exit(9);
	}
	return pid;
}
static void peer_stop(pid_t pid) { kill(pid, SIGKILL); }
static int cover(void) {
	Win v = {.bg = BLUE, .sq = -1};
	loop_init();
	loop_set_idle(wl_flush);
	if (!wl_init()) return 1;
	v.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .anchors = EDGE_BOTTOM | EDGE_RIGHT, .w = 200, .h = 200}, &cb, &v);
	if (!UNTIL(v.frames, 3000)) return 2;
	pump(100);
	fclose(fopen(up_path(), "w"));
	pump(20000);
	return 0;
}
static struct zwp_virtual_keyboard_manager_v1* km;
static void keyboard(void) { // it lives as long as our seat object
	if (vk) zwp_virtual_keyboard_v1_destroy(vk);
	vk = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(km, wl_seat_get());
	struct xkb_context* cx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap* m = xkb_keymap_new_from_names(cx, &(struct xkb_rule_names) {.layout = "us,ru", .variant = "intl,"}, XKB_KEYMAP_COMPILE_NO_FLAGS);
	char* s = xkb_keymap_get_as_string(m, XKB_KEYMAP_FORMAT_TEXT_V1);
	int fd = memfd_create("keymap", MFD_CLOEXEC);
	size_t len = strlen(s) + 1;
	CHECK(write(fd, s, len) == (ssize_t) len);
	zwp_virtual_keyboard_v1_keymap(vk, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t) len);
	close(fd);
	free(s);
	xkb_keymap_unref(m);
	xkb_context_unref(cx);
}
static void t_input(void) {
	uint32_t n1, n2;
	if (!wl_global("zwlr_virtual_pointer_manager_v1", &n1) || !wl_global("zwp_virtual_keyboard_manager_v1", &n2)) {
		CHECK(!"virtual input protocols");
		return;
	}
	struct zwlr_virtual_pointer_manager_v1* pm = wl_registry_bind(wl_reg(), n1, &zwlr_virtual_pointer_manager_v1_interface, 1);
	km = wl_registry_bind(wl_reg(), n2, &zwp_virtual_keyboard_manager_v1_interface, 1);
	vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pm, wl_seat_get());
	keyboard();
	CHECK(UNTIL(top.focus, 1000));

	move(100, 10);
	CHECK(UNTIL(bar.enters, 1000) && bar.x == 100 && bar.y == 10, "%g %g", bar.x, bar.y);
	move(300, 130);
	CHECK(UNTIL(top.enters && top.x == 300, 1000) && bar.leaves == 1 && top.y == 100, "%g %g", top.x, top.y);
	zwlr_virtual_pointer_v1_button(vp, 1, BTN_RIGHT, 1);
	zwlr_virtual_pointer_v1_button(vp, 2, BTN_RIGHT, 0);
	zwlr_virtual_pointer_v1_frame(vp);
	CHECK(UNTIL(top.ups, 1000) && top.downs == 1 && top.btn == BTN_RIGHT_);
	zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_WHEEL);
	zwlr_virtual_pointer_v1_axis_discrete(vp, 3, 0, wl_fixed_from_int(15), 1);
	zwlr_virtual_pointer_v1_frame(vp);
	CHECK(UNTIL(top.ay != 0, 1000) && top.ay == -120 && top.py == 0, "%g %g", top.ay, top.py);
	top.ay = 0;
	zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_FINGER);
	zwlr_virtual_pointer_v1_axis(vp, 4, 0, wl_fixed_from_int(-7));
	zwlr_virtual_pointer_v1_frame(vp);
	CHECK(UNTIL(top.py != 0, 1000) && top.py == 7 && top.ay == 84, "%g %g", top.ay, top.py);
	wl_surf_set_cursor(top.s, 4);
	wl_surf_set_cursor(top.s, 10);

	key(KEY_A, true);
	CHECK(UNTIL(top.keys == 1, 1000) && top.key == 'A' && !strcmp(top.text, "a") && top.mods == 0);
	CHECK(UNTIL(top.repeats >= 3, 2000), "%d", top.repeats);
	key(KEY_A, false);
	pump(100);
	int r = top.repeats;
	pump(200);
	CHECK(top.repeats == r);
	key(KEY_KP7, true), key(KEY_KP7, false);
	CHECK(UNTIL(top.keys == 2, 1000) && top.key == 0x01000010 && top.mods == MOD_KEYPAD, "%x %x", top.key, top.mods);
	key(KEY_APOSTROPHE, true), key(KEY_APOSTROPHE, false); // dead acute + e
	CHECK(UNTIL(top.keys == 3, 1000) && top.key == 0x01001251 && !*top.text, "%x %s", top.key, top.text);
	key(KEY_E, true), key(KEY_E, false);
	CHECK(UNTIL(top.keys == 4, 1000) && (!strcmp(top.text, "é") || !strncmp(getenv("LC_ALL") ? getenv("LC_ALL") : "C", "C", 1)), "%s", top.text);
	zwp_virtual_keyboard_v1_modifiers(vk, 4, 0, 0, 1); // Ctrl on the Cyrillic layout still yields a Latin key
	key(KEY_C, true), key(KEY_C, false);
	CHECK(UNTIL(top.keys == 5, 1000) && top.key == 'C' && top.mods == MOD_CTRL, "%x %x", top.key, top.mods);
	zwp_virtual_keyboard_v1_modifiers(vk, 0, 0, 0, 0);
	CHECK(wl_qt_key(XKB_KEY_Escape) == 0x01000000 && wl_qt_key(XKB_KEY_F12) == 0x0100003b && wl_qt_key(XKB_KEY_eacute) == 0xc9
		&& wl_qt_key(XKB_KEY_XF86AudioPlay) == 0x01000080 && wl_qt_key(XKB_KEY_KP_5) == '5' && wl_qt_key(XKB_KEY_XF86Launch0) == 0x010000a2);

	Win g = {.bg = GREEN, .sq = -1};
	PopupOpts po = {.parent = bar.s, .anchor = {0, 0, 10, 30}, .edges = EDGE_BOTTOM, .gravity = EDGE_BOTTOM | EDGE_RIGHT, .w = 50, .h = 50, .grab = true};
	g.s = wl_surf_popup(&po, &cb, &g);
	CHECK(UNTIL(g.frames, 1000));
	// xdg_popup.grab: "the client owning the grab will receive pointer and touch events for all their surfaces
	// as normal", so a click on our own window is delivered to it and the popup stays.
	int downs = top.downs;
	move(600, 400);
	click();
	CHECK(UNTIL(top.downs > downs, 1000));
	pump(100);
	CHECK(!g.closed);
	pid_t pid = peer_start("cover"); // a click on another client's surface is what dismisses it
	CHECK(UNTIL(peer_up(), 3000));
	move(1200, 650);
	click();
	CHECK(UNTIL(g.closed, 1000) && top.downs == downs + 1);
	win_free(&g);
	peer_stop(pid);
}

static char* got;
static bool got_any;
static void on_clip(void* u, const char* t) {
	free(got);
	got = t ? xstrdup(t) : NULL;
	got_any = true;
}
static int clips;
static void clip_ev(void) { clips++; }
static const char* clip(bool primary) {
	got_any = false;
	wl_clipboard_get(primary, on_clip, NULL);
	CHECK(UNTIL(got_any, 3000));
	return got;
}
// Second client: reads the selection, then takes it over with its length.
static int peer(void) {
	Win v = {.bg = BLUE, .sq = -1, .want_w = 100, .want_h = 100};
	loop_init();
	loop_set_idle(wl_flush);
	wl_on_clipboard = clip_ev;
	if (!wl_init()) return 1;
	v.s = wl_surf_toplevel(&(ToplevelOpts) {.title = "peer", .app_id = "qs-test-float"}, &cb, &v);
	if (!UNTIL(v.focus && clips, 3000)) return 2;
	char b[64], c[64];
	snprintf(b, sizeof b, "len %zu", clip(false) ? strlen(got) : 0);
	snprintf(c, sizeof c, "prim %s", clip(true) ? got : "-");
	wl_clipboard_set(b, false);
	wl_clipboard_set(c, true);
	pump(100);
	wl_surf_free(v.s); // focus returns to the test, the selection stays alive
	pump(3000);
	return 0;
}
static void t_clipboard(void) {
	wl_on_clipboard = clip_ev;
	size_t n = 3 << 20;
	char* big = xmalloc(n + 1);
	memset(big, 'x', n);
	big[n] = 0;
	wl_clipboard_set(big, false);
	wl_clipboard_set("p", true);
	CHECK(clip(false) && strlen(got) == n);
	free(big);
	pump(50);
	int seen = clips;
	pid_t pid = peer_start("peer");
	CHECK(UNTIL(clips > seen && !top.focus, 3000)); // cancelled by the peer, whose window has the focus
	CHECK(UNTIL(top.focus, 3000));
	pump(50);
	CHECK(clip(false) && !strcmp(got, "len 3145728"), "%s", got ? got : "(null)");
	CHECK(clip(true) && !strcmp(got, "prim p"), "%s", got ? got : "(null)");
	peer_stop(pid);
	CHECK(UNTIL(clip(false) == NULL, 1000)); // the owner is gone
}

// The other side of the clipboard: a second device on the same seat, and sources that lack our mark.
static struct wl_data_offer *raw_new, *raw_sel;
static int drip_fd = -1;
static bool drip;
static void rd_offer(void* d, struct wl_data_device* dd, struct wl_data_offer* o) {
	if (raw_new) wl_data_offer_destroy(raw_new);
	raw_new = o;
}
static void rd_enter(void* d, struct wl_data_device* dd, uint32_t n, struct wl_surface* s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer* o) {}
static void rd_leave(void* d, struct wl_data_device* dd) {}
static void rd_motion(void* d, struct wl_data_device* dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) {}
static void rd_selection(void* d, struct wl_data_device* dd, struct wl_data_offer* o) {
	if (raw_sel) wl_data_offer_destroy(raw_sel);
	raw_sel = o;
	raw_new = NULL;
}
static const struct wl_data_device_listener rd_l = {rd_offer, rd_enter, rd_leave, rd_motion, rd_leave, rd_selection};
static void rs_target(void* d, struct wl_data_source* s, const char* m) {}
static void rs_send(void* d, struct wl_data_source* s, const char* m, int32_t fd) {
	if (drip) {
		drip_fd = fd;
		return;
	}
	CHECK(write(fd, "foreign", 7) == 7);
	close(fd);
}
static void rs_cancel(void* d, struct wl_data_source* s) { wl_data_source_destroy(s); }
static void rs_nop(void* d, struct wl_data_source* s) {}
static void rs_action(void* d, struct wl_data_source* s, uint32_t a) {}
static const struct wl_data_source_listener rs_l = {rs_target, rs_send, rs_cancel, rs_nop, rs_nop, rs_action};
static void raw_copy(struct wl_data_device* dd) {
	struct wl_data_source* s = wl_data_device_manager_create_data_source(wlg.data);
	wl_data_source_add_listener(s, &rs_l, NULL);
	wl_data_source_offer(s, "text/plain");
	wl_data_device_set_selection(dd, s, wl_last_serial());
	pump(100);
}
static void raw_receive(int fd) {
	if (raw_sel) wl_data_offer_receive(raw_sel, "text/plain", fd);
	wl_display_flush(wl_dpy());
	close(fd);
}
static void on_drip(void* ud) {
	if (drip_fd >= 0 && write(drip_fd, "x", 1) < 0) {
		close(drip_fd);
		drip_fd = -1;
	}
}
static int hung_up(int* fd, int n) {
	int c = 0;
	for (int i = 0; i < n; i++) {
		struct pollfd p = {.fd = fd[i]};
		c += poll(&p, 1, 0) == 1 && p.revents & POLLHUP;
	}
	return c;
}
static int opened(const char* path) {
	int n = 0;
	for (int i = 0; i < 1024; i++) {
		char l[64], b[512];
		snprintf(l, sizeof l, "/proc/self/fd/%d", i);
		ssize_t k = readlink(l, b, sizeof b - 1);
		if (k > 0) b[k] = 0, n += !strcmp(b, path);
	}
	return n;
}
static char* many(size_t n) {
	char* s = xmalloc(n + 1);
	memset(s, 'x', n);
	s[n] = 0;
	return s;
}
static off_t size_of(const char* path) {
	struct stat st;
	return stat(path, &st) < 0 ? -1 : st.st_size;
}
static void t_clip_early(void) { // no input yet, so the compositor ignores the request
	CHECK(wl_last_serial() == 0);
	wl_clipboard_set("early", false);
	CHECK(!clip(false), "%s", got);
}
static void t_transfers(void) {
	CHECK(UNTIL(top.focus, 1000));
	struct wl_data_device* dd = wl_data_device_manager_get_data_device(wlg.data, wlg.seat);
	wl_data_device_add_listener(dd, &rd_l, NULL);
	raw_copy(dd);
	CHECK(clip(false) && !strcmp(got, "foreign"), "%s", got ? got : "(null)");
	sway("workspace 5"); // a set without the focus gets no answer
	CHECK(UNTIL(!top.focus, 1000));
	wl_clipboard_set("bar", false);
	CHECK(clip(false) && !strcmp(got, "bar"), "%s", got ? got : "(null)");
	sway("workspace 1");
	CHECK(UNTIL(top.focus, 1000));
	pump(50);
	CHECK(clip(false) && !strcmp(got, "bar"), "%s", got ? got : "(null)");
	wl_clipboard_set("a", false); // its offer arrives after the next set
	wl_clipboard_set("b", false);
	pump(100);
	CHECK(clip(false) && !strcmp(got, "b"), "%s", got ? got : "(null)");

	drip = true;
	raw_copy(dd);
	clip_test = (ClipTest) {.idle_ms = 400, .total_ms = 1000};
	Tmr t = {0};
	timer_start(&t, 50, 50, on_drip, NULL);
	got_any = false;
	double t0 = now_ms();
	wl_clipboard_get(false, on_clip, NULL);
	CHECK(UNTIL(got_any, 3000) && !got && now_ms() - t0 > 900, "%g", now_ms() - t0);
	timer_stop(&t);
	if (drip_fd >= 0) close(drip_fd);
	drip_fd = -1;
	CHECK(UNTIL(got_any, 1000));
	drip = false;

	clip_test = (ClipTest) {.send_ms = 1000};
	size_t n = 300000;
	char* s = many(n);
	wl_clipboard_set(s, false);
	free(s);
	pump(100);
	int fd[40], p[2];
	for (int i = 0; i < LEN(fd); i++) {
		CHECK(pipe2(p, O_CLOEXEC) == 0);
		fd[i] = p[0];
		raw_receive(p[1]);
	}
	CHECK(UNTIL(hung_up(fd, 40) >= 8, 800));
	CHECK(hung_up(fd, 8) == 8 && hung_up(fd, 40) == 8, "%d", hung_up(fd, 40)); // the oldest made room
	CHECK(UNTIL(hung_up(fd, 40) == 40, 3000), "%d", hung_up(fd, 40));
	for (int i = 0; i < LEN(fd); i++) close(fd[i]);
	clip_test.send_ms = 400; // slow, but never still for that long
	CHECK(pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0);
	raw_receive(p[1]);
	size_t sum = 0;
	char* b = xmalloc(65536);
	for (int i = 0; i < 20 && sum < n; i++) {
		pump(150);
		ssize_t k = read(p[0], b, 65536);
		if (k > 0) sum += (size_t) k;
	}
	CHECK(sum == n, "%zu", sum);
	free(b);
	close(p[0]);
	clip_test = (ClipTest) {0};

	n = 3 << 20;
	s = many(n);
	wl_clipboard_set(s, false);
	pump(100);
	char path[256];
	snprintf(path, sizeof path, "%s/paste", getenv("QS_PRIVATE_SWAY"));
	raw_receive(open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
	CHECK(UNTIL(size_of(path) == (off_t) n, 1000), "%ld", (long) size_of(path));
	pump(50);
	CHECK(opened(path) == 0, "%d", opened(path));
	FILE* f = fopen(path, "r");
	char* back = xcalloc(n + 1, 1);
	CHECK(f && fread(back, 1, n, f) == n && !strcmp(back, s));
	if (f) fclose(f);
	free(back);
	free(s);

	if (raw_sel) wl_data_offer_destroy(raw_sel);
	if (raw_new) wl_data_offer_destroy(raw_new);
	raw_sel = raw_new = NULL;
	if (wl_data_device_get_version(dd) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION) wl_data_device_release(dd);
	else wl_data_device_destroy(dd);
	pump(50);
}

// Two windows that only their colour and age tell apart.
static int twins(void) {
	Win v[2] = {{.bg = GREEN, .sq = -1, .want_w = 100, .want_h = 100}, {.bg = BLUE, .sq = -1, .want_w = 100, .want_h = 100}};
	loop_init();
	loop_set_idle(wl_flush);
	if (!wl_init()) return 1;
	for (int i = 0; i < 2; i++) {
		v[i].s = wl_surf_toplevel(&(ToplevelOpts) {.title = "twin", .app_id = "qs-test-float"}, &cb, &v[i]);
		if (!UNTIL(v[i].frames, 3000)) return 2;
		pump(100);
	}
	fclose(fopen(up_path(), "w"));
	for (double e = now_ms() + 30000; now_ms() < e && !loop_quitting(); loop_iterate(50))
		for (int i = 0; i < 2; i++)
			if (v[i].s && v[i].closed) win_free(&v[i]);
	return 0;
}
static Vec(WlTop*) tl;
static int t_changed, t_closed, t_wrong;
static void on_top(WlTop* t, TopEvent e) {
	int at = -1;
	for (int i = 0; i < tl.n; i++) if (tl.d[i] == t) at = i;
	t_wrong += (e == TOP_ADDED) != (at < 0);
	if (e == TOP_ADDED) vec_push(&tl, t);
	else if (e == TOP_CHANGED) t_changed++;
	else {
		t_closed++;
		wl_top_close(t); // a request on a dead handle is harmless
		if (at >= 0) vec_del(&tl, at);
	}
}
static WlTop* find_top(const char* title, int nth) {
	for (int i = 0; i < tl.n; i++) if (tl.d[i]->title && !strcmp(tl.d[i]->title, title) && nth-- == 0) return tl.d[i];
	return NULL;
}
typedef struct { WlCap* c; Tex* tex; int n, ended; bool free_in_cb; } Shot;
static void on_shot(void* u, Tex* t) {
	Shot* v = u;
	if (t) v->n++;
	else v->ended++;
	tex_unref(v->tex);
	v->tex = t ? tex_ref(t) : NULL;
	if (!v->free_in_cb) return;
	wl_capture_free(v->c);
	v->c = NULL;
}
static void shot_free(Shot* v) {
	wl_capture_free(v->c);
	tex_unref(v->tex);
	*v = (Shot) {0};
}
static uint32_t tex_at(const Tex* t, int x, int y) { return t && x < t->w && y < t->h ? ((uint32_t*) (t->px + y * t->stride))[x] : 1; }

static void t_tops(void) {
	pid_t a = peer_start("twins"), b = 0;
	CHECK(UNTIL(peer_up(), 5000));
	wl_top_start(on_top); // these exist already, the next ones appear live
	CHECK(UNTIL(tl.n == 3, 1000), "%d", tl.n);
	b = peer_start("twins");
	CHECK(UNTIL(peer_up() && tl.n == 5, 5000), "%d", tl.n);
	WlTop* mine = find_top("t", 0);
	CHECK(mine && !strcmp(mine->app_id, "qs-test") && mine->outs.n == 1 && mine->outs.d[0] == wl_out_at(0) && !mine->activated && !mine->parent);
	for (int i = 0; i < 4; i++) {
		WlTop* t = find_top("twin", i);
		if (!t) {
			CHECK(!"twin");
			continue;
		}
		wl_top_activate(t); // raises it: the screen then shows whose window the handle is
		CHECK(UNTIL(t->activated, 1000));
		capture("HEADLESS-1");
		uint32_t real = at(610, 330); // floating windows are centred
		Shot v = {0};
		v.c = wl_capture(NULL, t, false, false, on_shot, &v);
		CHECK(v.c && UNTIL(v.n, 2000) && v.tex->w == 100 && v.tex->h == 100, "n %d ended %d", v.n, v.ended);
		CHECK((real == GREEN || real == BLUE) && tex_at(v.tex, 5, 5) == real, "twin %d: %08x, on screen %08x", i, tex_at(v.tex, 5, 5), real);
		shot_free(&v);
	}
	WlTop* win = find_top("twin", 1); // `parent` stays untested: sway never sends one
	if (win) {
		wl_top_rect(win, bar.s, (RectI) {1, 2, -3, 4});
		wl_top_rect(win, NULL, (RectI) {0});
		wl_top_set(win, 'f', true, wl_out_at(0));
		CHECK(UNTIL(win->fullscreen, 1000));
		wl_top_set(win, 'f', false, NULL);
		CHECK(UNTIL(!win->fullscreen, 1000));
		Shot v = {0};
		v.c = wl_capture(NULL, win, false, true, on_shot, &v);
		CHECK(UNTIL(v.n, 2000));
		wl_capture_next(v.c);
		wl_top_close(win);
		CHECK(UNTIL(t_closed == 1 && v.ended == 1, 2000) && tl.n == 4, "closed %d ended %d", t_closed, v.ended);
		wl_capture_next(v.c); // over: ignored
		shot_free(&v);
	}
	peer_stop(a);
	peer_stop(b);
	CHECK(UNTIL(tl.n == 1 && top.focus, 2000) && !t_wrong && t_changed);
}
static void same_as_grim(const char* what) {
	Shot v = {0};
	capture("HEADLESS-1");
	v.c = wl_capture(wl_out_at(0), NULL, false, false, on_shot, &v);
	CHECK(v.c && UNTIL(v.n, 2000), "%s", what);
	int bad = 0;
	if (v.tex && v.tex->w == sw && v.tex->h == sh)
		for (int i = 0; i < sw * sh; i++) bad += tex_at(v.tex, i % sw, i / sw) != shot[i];
	else bad = -1;
	CHECK(bad == 0, "%s: %d of %dx%d differ", what, bad, sw, sh);
	shot_free(&v);
}
static void t_capture(void) {
	static const char* const tr[] = {"90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270", "normal"};
	struct ext_image_copy_capture_manager_v1* icc = wlg.icc;
	Win m = {.bg = GREEN, .sq = 3}; // breaks the symmetry of the picture
	m.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .anchors = EDGE_BOTTOM | EDGE_LEFT, .w = 70, .h = 40}, &cb, &m);
	CHECK(UNTIL(m.frames, 1000));
	for (int i = 0; i < LEN(tr); i++) {
		char c[64];
		snprintf(c, sizeof c, "output HEADLESS-1 transform %s", tr[i]);
		sway(c);
		pump(200);
		snprintf(c, sizeof c, "image-copy %s", tr[i]);
		same_as_grim(c);
		wlg.icc = NULL; // the older protocol
		snprintf(c, sizeof c, "screencopy %s", tr[i]);
		same_as_grim(c);
		wlg.icc = icc;
	}
	for (int k = 0; k < 2; k++) { // live: silent while nothing changes
		Shot v = {0};
		if (k) wlg.icc = NULL;
		pump(200);
		v.c = wl_capture(wl_out_at(0), NULL, true, true, on_shot, &v);
		CHECK(UNTIL(v.n == 1, 2000));
		wl_capture_next(v.c);
		wl_capture_next(v.c);
		pump(300);
		int n = v.n;
		CHECK(n <= 2, "%d", n);
		wl_capture_next(v.c);
		m.sq = m.sq == 3 ? 40 : 3;
		wl_surf_request_frame(m.s);
		CHECK(UNTIL(v.n > n, 2000));
		CHECK(tex_at(v.tex, m.sq + 2, 687) == BLUE, "%08x", tex_at(v.tex, m.sq + 2, 687));
		CHECK(tex_at(v.tex, 2, 687) == GREEN && tex_at(v.tex, 43 - m.sq + 2, 687) == GREEN);
		v.free_in_cb = true;
		wl_capture_next(v.c);
		m.bg = RED;
		wl_surf_request_frame(m.s);
		CHECK(UNTIL(!v.c, 2000));
		shot_free(&v);
		wl_capture_free(wl_capture(wl_out_at(0), NULL, false, false, on_shot, &v)); // before any answer
		pump(100);
		CHECK(v.n == 0);
		m.bg = GREEN;
		wl_surf_request_frame(m.s);
		wlg.icc = icc;
	}
	CHECK(!wl_capture(NULL, NULL, false, false, on_shot, NULL));
	win_free(&m);
}
static void on_flag(void* u, bool on) { *(int*) u += on ? 1 : 100; }
static WlMisc* suicide;
static void on_suicide(void* u, bool on) {
	++*(int*) u;
	wl_misc_free(suicide);
}
static void t_misc(void) {
	int any = 0, input = 0, once = 0;
	move(500, 300);
	WlMisc *a = wl_idle_notify(300, true, on_flag, &any), *b = wl_idle_notify(300, false, on_flag, &input);
	suicide = wl_idle_notify(100, true, on_suicide, &once);
	CHECK(a && b && suicide && UNTIL(any && input, 2000) && any == 1 && input == 1 && once == 1);
	move(510, 300);
	CHECK(UNTIL(any > 100 && input > 100, 1000) && any == 101 && input == 101, "%d %d", any, input);
	WlMisc* i = wl_idle_inhibit(bar.s);
	CHECK(i != NULL);
	any = input = 0;
	move(520, 300);
	pump(800);
	CHECK(any == 0 && input == 1 && once == 1, "%d %d", any, input);
	wl_misc_free(i);
	CHECK(UNTIL(any == 1, 1500));
	wl_misc_free(a);
	wl_misc_free(b);
	wl_misc_free(NULL);

	int k1 = 0, k2 = 0;
	CHECK(top.focus);
	WlMisc *x = wl_shortcuts_inhibit(top.s, on_flag, &k1);
	CHECK(x && UNTIL(k1 == 1, 1000));
	WlMisc* y = wl_shortcuts_inhibit(top.s, on_flag, &k2); // the same object: a second one is a protocol error
	CHECK(y && k2 == 0 && UNTIL(k2 == 1, 1000));
	wl_misc_free(x);
	sway("seat seat0 shortcuts_inhibitor deactivate");
	CHECK(UNTIL(k2 == 101, 1000) && k1 == 1, "%d %d", k1, k2);
	wl_misc_free(y);
	// The seat goes and another comes: both kinds are off at once, and work again without being asked for again.
	any = k1 = 0;
	a = wl_idle_notify(300, true, on_flag, &any);
	x = wl_shortcuts_inhibit(top.s, on_flag, &k1);
	CHECK(UNTIL(any == 1 && k1 == 1, 2000), "%d %d", any, k1);
	uint32_t name;
	int ver = wl_global("wl_seat", &name);
	seat_gone();
	CHECK(any == 101 && k1 == 101 && !wl_seat_get(), "%d %d", any, k1);
	int late = 0, k3 = 0; // asked for while there is no seat
	b = wl_idle_notify(300, true, on_flag, &late);
	y = wl_shortcuts_inhibit(top.s, on_flag, &k3);
	CHECK(b && y);
	pump(400);
	CHECK(!late && !k3);
	seat_bind(name, (uint32_t) ver);
	keyboard();
	CHECK(UNTIL(any == 102 && k1 == 102 && late == 1 && k3 == 1, 3000), "%d %d %d %d", any, k1, late, k3);
	wl_misc_free(a);
	wl_misc_free(b);
	wl_misc_free(x);
	wl_misc_free(y);
	CHECK(UNTIL(top.focus, 1000));
	Win v = {.bg = GREEN, .sq = -1}; // the surface goes first
	v.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .w = 40, .h = 40, .keyboard = 1}, &cb, &v);
	CHECK(UNTIL(v.focus, 1000));
	k1 = 0;
	x = wl_shortcuts_inhibit(v.s, on_flag, &k1);
	i = wl_idle_inhibit(v.s);
	CHECK(UNTIL(k1 == 1, 1000));
	win_free(&v);
	CHECK(k1 == 1 && UNTIL(k1 == 101, 1000));
	wl_misc_free(x);
	wl_misc_free(i);
	CHECK(UNTIL(top.focus, 1000));

	CHECK(!wl_hypr_grab(&bar.s, 1, NULL, NULL) && !wl_hypr_shortcut("a", "b", NULL, NULL, on_flag, &k1)); // not on sway
	wl_hypr_surface(bar.s, .5, NULL, -1);
	wl_top_hypr_address(tl.n ? tl.d[0] : NULL, NULL, NULL);
}
static Vec(WlWs*) wl;
static int ws_done, ws_gone, ws_odd, wg_n;
static WlWsGroup* wg;
static void on_ws(WlWs* w, WlWsGroup* g, WsEvent e) {
	int at = -1;
	for (int i = 0; i < wl.n; i++) if (wl.d[i] == w) at = i;
	if (e <= WS_REMOVED) ws_odd += (e == WS_ADDED) != (at < 0);
	if (e == WS_ADDED) vec_push(&wl, w);
	else if (e == WS_REMOVED) {
		ws_gone++;
		if (at >= 0) vec_del(&wl, at);
	} else if (e == WSG_ADDED) wg = g, wg_n++;
	else if (e == WSG_REMOVED) wg_n--;
	else if (e == WS_DONE) ws_done++;
}
static WlWs* ws(const char* name) {
	for (int i = 0; i < wl.n; i++) if (wl.d[i]->name && !strcmp(wl.d[i]->name, name)) return wl.d[i];
	return NULL;
}
static void t_spaces(void) {
	wl_ws_start(on_ws);
	CHECK(UNTIL(ws_done, 1000) && wg_n == 1 && wl.n == 1);
	WlWs* one = ws("1");
	CHECK(one && one->active && !one->urgent && !one->hidden && one->caps & 1 && one->group == wg && wg->outs.n == 1 && wg->outs.d[0] == wl_out_at(0));
	sway("workspace 2");
	CHECK(UNTIL(ws("2") && ws("2")->active && !one->active, 1000));
	wl_ws_request(one, 'a', NULL);
	CHECK(UNTIL(one->active && ws_gone == 1, 1000) && wl.n == 1); // sway drops the empty one
	CHECK(UNTIL(top.focus, 1000) && !ws_odd);
}

static int lock_st = -1;
static void on_lock(void* u, bool l) { lock_st = l; }
static void t_lock(void) {
	Win l = {.bg = 0xff445566, .sq = -1};
	CHECK(wl_lock(on_lock, NULL) && !wl_lock(on_lock, NULL));
	l.s = wl_surf_lock(wl_out_at(0), &cb, &l);
	CHECK(UNTIL(l.frames && lock_st == 1, 3000) && l.w == 1280 && l.h == 720);
	capture("HEADLESS-1");
	PIX(5, 5, 0xff445566), PIX(1279, 719, 0xff445566);
	sway("output HEADLESS-1 resolution 1000x600"); // a wrong buffer size here is a protocol error
	CHECK(UNTIL(l.w == 1000 && l.s->w == 1000, 1500));
	sway("output HEADLESS-1 resolution 1280x720");
	CHECK(UNTIL(l.w == 1280 && l.s->w == 1280, 1500));
	wl_unlock();
	win_free(&l);
	pump(100);
	capture("HEADLESS-1");
	PIX(5, 5, RED), PIX(5, 60, 0xff123456);
	lock_st = -1;
	CHECK(wl_lock(on_lock, NULL));
	wl_unlock(); // before the compositor answers
	pump(1500);
	CHECK(lock_st == -1 && !loop_quitting());
	capture("HEADLESS-1");
	PIX(5, 5, RED);
}
static int added, removed;
static void on_out(WlOut* o, bool add) { add ? added++ : removed++; }
static void t_lifetime(void) {
	wl_on_output = on_out;
	sway("create_output");
	CHECK(UNTIL(added == 1, 1000) && wl_out_count() == 2);
	Win v = {.bg = GREEN, .sq = -1};
	v.s = wl_surf_layer(&(LayerOpts) {.layer = 2, .anchors = 15, .output = wl_out_at(1)}, &cb, &v);
	CHECK(UNTIL(v.frames && v.outs == 1, 1000));
	CHECK(UNTIL(wg_n == 2, 1000));
	Shot c = {0};
	c.c = wl_capture(wl_out_at(1), NULL, false, true, on_shot, &c);
	CHECK(UNTIL(c.n, 1000));
	wl_capture_next(c.c);
	c.free_in_cb = true;
	sway("output HEADLESS-2 unplug");
	CHECK(UNTIL(c.ended == 1 && wg_n == 1, 1000) && !c.c, "%d %d", c.ended, wg_n);
	shot_free(&c);
	CHECK(UNTIL(removed == 1 && v.closed, 1000) && wl_out_count() == 1 && v.outs == 0);
	win_free(&v);
	uint32_t before = 0;
	for (int i = 0; i < 40; i++) {
		if (i == 5) before = live_objects();
		Win a = {.bg = GREEN, .sq = -1}, b = {.bg = BLUE, .sq = -1};
		a.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .w = 40, .h = 40}, &cb, &a);
		b.s = wl_surf_popup(&(PopupOpts) {.parent = a.s, .anchor = {0, 0, 1, 1}, .w = 10, .h = 10}, &cb, &b);
		wl_surf_set_input_region(a.s, &(RectI) {0, 0, 5, 5}, 1);
		if (i % 2) UNTIL(b.frames, 500);
		win_free(&a);
		win_free(&b);
		pump(10);
	}
	uint32_t after = live_objects();
	CHECK(after == before, "live objects went from %u to %u", before, after);
	top.free_on_key = true;
	key(KEY_B, true);
	CHECK(UNTIL(!top.s, 1000));
	pump(100);
}

static char* longer(int n) { // "aéé…": cut at an even byte it would end inside a character
	char* s = xcalloc((size_t) n + 1, 1);
	for (int i = 0; i < n; i++) s[i] = i == 0 ? 'a' : i % 2 ? '\xc3' : '\xa9';
	return s;
}
static void t_text(void) {
	int len[] = {3999, 4000, 5000, 70000};
	for (int i = 0; i < LEN(len); i++) {
		char *s = longer(len[i] | 1), buf[WL_TEXT];
		const char* c = wl_text(s, buf);
		size_t n = strlen(c);
		CHECK(n < 4000 && n >= 3998 && n % 2 && !memcmp(c, s, n), "%zu", n);
		Win a = {.bg = GREEN, .sq = -1, .want_w = 50, .want_h = 50}, b = a;
		a.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .ns = s, .w = 40, .h = 40}, &cb, &a);
		b.s = wl_surf_toplevel(&(ToplevelOpts) {.title = s, .app_id = s, .w = 50, .h = 50}, &cb, &b);
		CHECK(UNTIL(a.frames && b.frames, 1000));
		wl_surf_toplevel_update(b.s, &(ToplevelOpts) {.title = s, .app_id = s, .w = 50, .h = 50});
		pump(50);
		CHECK(!loop_quitting() && !wl_display_get_error(wl_dpy()));
		win_free(&a), win_free(&b);
		free(s);
	}
}
static void t_huge(void) {
	void* px;
	size_t n;
	CHECK(!shm_buffer(1073741924, 1, 400, WL_SHM_FORMAT_ARGB8888, &px, &n)); // 4 times the width, wrapped
	CHECK(!shm_buffer(32767, 32767, 32767 * 4, WL_SHM_FORMAT_ARGB8888, &px, &n));
	Win v = {.bg = GREEN, .sq = -1};
	LayerOpts o = {.layer = 3, .anchors = EDGE_TOP | EDGE_LEFT, .exclusive_zone = -1, .w = 1073741924, .h = 20};
	v.s = wl_surf_layer(&o, &cb, &v);
	CHECK(UNTIL(v.frames, 1000));
	pump(50);
	CHECK(!loop_quitting() && v.s->bw <= 32767 && v.s->has_buffer, "%d", v.s->bw);
	o.w = 60;
	wl_surf_layer_update(v.s, &o);
	CHECK(UNTIL(v.s->bw == 60, 1000));
	capture("HEADLESS-1");
	PIX(59, 5, GREEN), CHECK(at(60, 5) != GREEN);
	win_free(&v);
}
static void t_starved(void) {
	struct rlimit r, none;
	getrlimit(RLIMIT_NOFILE, &r);
	none = r;
	none.rlim_cur = 3;
	Win v = {.bg = GREEN, .sq = -1};
	v.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .anchors = EDGE_TOP | EDGE_LEFT, .exclusive_zone = -1, .w = 60, .h = 20}, &cb, &v);
	setrlimit(RLIMIT_NOFILE, &none);
	pump(500);
	setrlimit(RLIMIT_NOFILE, &r);
	CHECK(v.frames >= 1 && v.frames <= 5 && !v.s->has_buffer, "%d", v.frames);
	CHECK(UNTIL(v.s->has_buffer, 1000));
	for (int k = 0; k < 2; k++) { // three buffers that are never released
		for (int i = 0; i < LEN(v.s->bufs); i++)
			if (v.s->bufs[i]) v.s->bufs[i]->busy = true;
		draw(&v);
		v.sq = 10 + 10 * k;
		draw(&v);
		pump(100);
	}
	for (int i = 0; i < LEN(v.s->bufs); i++)
		if (v.s->bufs[i]) v.s->bufs[i]->busy = true;
	v.sq = 40;
	draw(&v);
	if (!v.s->starved) { // one slot was still free
		pump(100);
		for (int i = 0; i < LEN(v.s->bufs); i++) v.s->bufs[i]->busy = true;
		v.sq = 41;
		draw(&v);
	}
	CHECK(v.s->starved);
	int f = v.frames;
	CHECK(UNTIL(v.frames > f, 4500));
	capture("HEADLESS-1");
	PIX(45, 10, BLUE);
	win_free(&v);
}
static Win* victim;
static void c_closed_free(void* u) {
	c_closed(u);
	wl_surf_free(victim->s);
	victim->s = NULL;
}
static void t_old_popup(void) { // xdg_wm_base 2 cannot move a popup: it is made again, and the one above it closes
	uint32_t name;
	CHECK(wl_global("xdg_wm_base", &name));
	struct xdg_wm_base* wm = wlg.wm;
	wlg.wm = wl_registry_bind(wl_reg(), name, &xdg_wm_base_interface, 2);
	WlSurfCb cf = cb;
	cf.closed = c_closed_free;
	for (int k = 0; k < 3; k++) { // the handler frees nothing, the popup, its parent
		Win a = {.bg = GREEN, .sq = -1}, b = a, c = a, d = {0};
		a.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .w = 40, .h = 40}, &cb, &a);
		PopupOpts po = {.parent = a.s, .anchor = {0, 0, 1, 1}, .w = 20, .h = 20};
		b.s = wl_surf_popup(&po, &cb, &b);
		CHECK(UNTIL(b.frames, 1000));
		c.s = wl_surf_popup(&(PopupOpts) {.parent = b.s, .anchor = {0, 0, 1, 1}, .w = 10, .h = 10}, &cf, &c);
		CHECK(UNTIL(c.frames, 1000));
		victim = k == 0 ? &d : k == 1 ? &b : &a;
		po.anchor.x = 5;
		int f = b.frames;
		wl_surf_popup_move(b.s, &po);
		CHECK(c.closed == 1);
		if (k == 0) CHECK(UNTIL(b.frames > f, 1000));
		pump(100);
		CHECK(!loop_quitting() && !wl_display_get_error(wl_dpy()), "%d", k);
		win_free(&c), win_free(&b), win_free(&a);
	}
	pump(50);
	xdg_wm_base_destroy(wlg.wm);
	wlg.wm = wm;
}
static void t_returns(void) { // globals that go away and come back
	const struct wl_registry_listener* l = wl_proxy_get_listener((struct wl_proxy*) wl_reg());
	struct { const char* iface; void** slot; } g[] = {{"wp_viewporter", (void**) &wlg.viewporter}, {"zwlr_layer_shell_v1", (void**) &wlg.layer}, {"xdg_wm_base", (void**) &wlg.wm}, {"wl_shm", (void**) &wlg.shm}};
	for (int i = 0; i < LEN(g); i++) {
		uint32_t name = 0;
		int ver = wl_global(g[i].iface, &name);
		void* old = *g[i].slot;
		l->global_remove(NULL, wl_reg(), name);
		CHECK(!wl_global(g[i].iface, NULL));
		l->global(NULL, wl_reg(), name, g[i].iface, (uint32_t) ver);
		CHECK(*g[i].slot && *g[i].slot != old, "%s", g[i].iface);
	}
	Win a = {.bg = GREEN, .sq = -1}, b = a;
	a.s = wl_surf_layer(&(LayerOpts) {.layer = 3, .w = 40, .h = 40}, &cb, &a);
	b.s = wl_surf_popup(&(PopupOpts) {.parent = a.s, .anchor = {0, 0, 1, 1}, .w = 20, .h = 20}, &cb, &b);
	CHECK(UNTIL(a.frames && b.frames, 1000));
	win_free(&b), win_free(&a);
	pump(50);
	CHECK(!loop_quitting() && !wl_display_get_error(wl_dpy()));
}

int main(int argc, char** argv) {
	if (!getenv("QS_PRIVATE_SWAY")) {
		execlp("sh", "sh", "tests/with-sway.sh", argv[0], NULL);
		perror("tests/with-sway.sh");
		return 1;
	}
	self = argv[0];
	if (argc > 1 && !strcmp(argv[1], "peer")) return peer();
	if (argc > 1 && !strcmp(argv[1], "cover")) return cover();
	if (argc > 1 && !strcmp(argv[1], "twins")) return twins();
	setvbuf(stdout, NULL, _IOLBF, 0);
	setenv("LC_ALL", "en_US.UTF-8", 1);
	loop_init();
	loop_set_idle(idle);
	if (!wl_init()) return 1;
	t_clip_early();
	t_layer();
	t_idle();
	t_popup();
	t_toplevel();
	t_input();
	t_transfers();
	t_clipboard();
	t_tops();
	t_capture();
	t_misc();
	t_spaces();
	t_text();
	t_huge();
	t_starved();
	t_old_popup();
	t_returns();
	t_lock();
	t_lifetime();
	CHECK(!loop_quitting());
	if (system("swaymsg -q exit")) {} // the reply may be lost with the compositor
	CHECK(UNTIL(false, 3000) || loop_quitting());
	win_free(&bar);
	win_free(&top);
	free(shot);
	free(got);
	vec_free(&tl);
	vec_free(&wl);
	printf("test_wl: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
