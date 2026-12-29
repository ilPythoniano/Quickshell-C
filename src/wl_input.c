// wl_input: seat, pointer, keyboard, touch, cursor, text input and clipboard.
#include "wl_int.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <unistd.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon-compose.h>

#define CLIP_MAX (16u << 20)
#define CLIP_LIMIT(field, normal) (&clip_test && clip_test.field ? clip_test.field : (normal))
#define CLIP_IDLE_MS CLIP_LIMIT(idle_ms, 10000)   // a read without a new byte
#define CLIP_TOTAL_MS CLIP_LIMIT(total_ms, 60000) // a read as a whole
#define SEND_IDLE_MS CLIP_LIMIT(send_ms, 30000)   // a reader that takes nothing
#define SEND_MAX 32

void (*wl_on_clipboard)(void);
static uint32_t last_serial, pressed_serial;
uint32_t wl_last_serial(void) { return last_serial; }
uint32_t press_serial(void) { return pressed_serial; }

// ---- key codes ------------------------------------------------------------
static const struct { uint32_t sym; int qt; } keymap[] = {
	{XKB_KEY_Escape, 0x01000000}, {XKB_KEY_Tab, 0x01000001}, {XKB_KEY_ISO_Left_Tab, 0x01000002},
	{XKB_KEY_BackSpace, 0x01000003}, {XKB_KEY_Return, 0x01000004}, {XKB_KEY_KP_Enter, 0x01000005},
	{XKB_KEY_Insert, 0x01000006}, {XKB_KEY_KP_Insert, 0x01000006}, {XKB_KEY_Delete, 0x01000007},
	{XKB_KEY_KP_Delete, 0x01000007}, {XKB_KEY_Pause, 0x01000008}, {XKB_KEY_Break, 0x01000008},
	{XKB_KEY_Print, 0x01000009}, {XKB_KEY_Sys_Req, 0x0100000a}, {XKB_KEY_Clear, 0x0100000b},
	{XKB_KEY_KP_Begin, 0x0100000b}, {XKB_KEY_Home, 0x01000010}, {XKB_KEY_KP_Home, 0x01000010},
	{XKB_KEY_End, 0x01000011}, {XKB_KEY_KP_End, 0x01000011}, {XKB_KEY_Left, 0x01000012},
	{XKB_KEY_KP_Left, 0x01000012}, {XKB_KEY_Up, 0x01000013}, {XKB_KEY_KP_Up, 0x01000013},
	{XKB_KEY_Right, 0x01000014}, {XKB_KEY_KP_Right, 0x01000014}, {XKB_KEY_Down, 0x01000015},
	{XKB_KEY_KP_Down, 0x01000015}, {XKB_KEY_Prior, 0x01000016}, {XKB_KEY_KP_Prior, 0x01000016},
	{XKB_KEY_Next, 0x01000017}, {XKB_KEY_KP_Next, 0x01000017}, {XKB_KEY_Shift_L, 0x01000020},
	{XKB_KEY_Shift_R, 0x01000020}, {XKB_KEY_Shift_Lock, 0x01000020}, {XKB_KEY_Control_L, 0x01000021},
	{XKB_KEY_Control_R, 0x01000021}, {XKB_KEY_Meta_L, 0x01000022}, {XKB_KEY_Meta_R, 0x01000022},
	{XKB_KEY_Alt_L, 0x01000023}, {XKB_KEY_Alt_R, 0x01000023}, {XKB_KEY_Caps_Lock, 0x01000024},
	{XKB_KEY_Num_Lock, 0x01000025}, {XKB_KEY_Scroll_Lock, 0x01000026}, {XKB_KEY_Super_L, 0x01000053},
	{XKB_KEY_Super_R, 0x01000054}, {XKB_KEY_Menu, 0x01000055}, {XKB_KEY_Hyper_L, 0x01000056},
	{XKB_KEY_Hyper_R, 0x01000057}, {XKB_KEY_Help, 0x01000058}, {XKB_KEY_ISO_Level3_Shift, 0x01001103},
	{XKB_KEY_Mode_switch, 0x0100117e}, {XKB_KEY_Select, 0x01010000}, {XKB_KEY_Cancel, 0x01020001},
	{XKB_KEY_Execute, 0x01020003}, {XKB_KEY_Undo, 0x01000123}, {XKB_KEY_Redo, 0x01000124},
	{XKB_KEY_Find, 0x01000122}, {XKB_KEY_KP_Space, ' '}, {XKB_KEY_KP_Tab, 0x01000001},
	{XKB_KEY_KP_Equal, '='}, {XKB_KEY_KP_Multiply, '*'}, {XKB_KEY_KP_Add, '+'}, {XKB_KEY_KP_Separator, ','},
	{XKB_KEY_KP_Subtract, '-'}, {XKB_KEY_KP_Decimal, '.'}, {XKB_KEY_KP_Divide, '/'},
	{XKB_KEY_XF86Back, 0x01000061}, {XKB_KEY_XF86Forward, 0x01000062}, {XKB_KEY_XF86Stop, 0x01000063},
	{XKB_KEY_XF86Refresh, 0x01000064}, {XKB_KEY_XF86AudioLowerVolume, 0x01000070},
	{XKB_KEY_XF86AudioMute, 0x01000071}, {XKB_KEY_XF86AudioRaiseVolume, 0x01000072},
	{XKB_KEY_XF86AudioPlay, 0x01000080}, {XKB_KEY_XF86AudioStop, 0x01000081}, {XKB_KEY_XF86AudioPrev, 0x01000082},
	{XKB_KEY_XF86AudioNext, 0x01000083}, {XKB_KEY_XF86AudioRecord, 0x01000084}, {XKB_KEY_XF86AudioPause, 0x01000085},
	{XKB_KEY_XF86HomePage, 0x01000090}, {XKB_KEY_XF86Favorites, 0x01000091}, {XKB_KEY_XF86Search, 0x01000092},
	{XKB_KEY_XF86Standby, 0x01000093}, {XKB_KEY_XF86OpenURL, 0x01000094}, {XKB_KEY_XF86Mail, 0x010000a0},
	{XKB_KEY_XF86AudioMedia, 0x010000a1}, {XKB_KEY_XF86MyComputer, 0x010000a2}, {XKB_KEY_XF86Calculator, 0x010000cb},
	{XKB_KEY_XF86MonBrightnessUp, 0x010000b2}, {XKB_KEY_XF86MonBrightnessDown, 0x010000b3},
	{XKB_KEY_XF86KbdLightOnOff, 0x010000b4}, {XKB_KEY_XF86KbdBrightnessUp, 0x010000b5},
	{XKB_KEY_XF86KbdBrightnessDown, 0x010000b6}, {XKB_KEY_XF86PowerOff, 0x010000b7}, {XKB_KEY_XF86WakeUp, 0x010000b8},
	{XKB_KEY_XF86Eject, 0x010000b9}, {XKB_KEY_XF86ScreenSaver, 0x010000ba}, {XKB_KEY_XF86WWW, 0x010000bb},
	{XKB_KEY_XF86Sleep, 0x01020004}, {XKB_KEY_XF86AudioRewind, 0x010000c5}, {XKB_KEY_XF86AudioForward, 0x01000102},
	{XKB_KEY_XF86AudioRepeat, 0x01000103}, {XKB_KEY_XF86AudioRandomPlay, 0x01000104}, {XKB_KEY_XF86Close, 0x010000ce},
	{XKB_KEY_XF86Copy, 0x010000cf}, {XKB_KEY_XF86Cut, 0x010000d0}, {XKB_KEY_XF86Paste, 0x010000e2},
	{XKB_KEY_XF86Display, 0x010000d1}, {XKB_KEY_XF86Explorer, 0x010000d5}, {XKB_KEY_XF86Game, 0x010000d6},
	{XKB_KEY_XF86LogOff, 0x010000d9}, {XKB_KEY_XF86Music, 0x010000fd}, {XKB_KEY_XF86Battery, 0x010000fe},
	{XKB_KEY_XF86Bluetooth, 0x010000ff}, {XKB_KEY_XF86WLAN, 0x01000100}, {XKB_KEY_XF86WebCam, 0x010000fa},
	{XKB_KEY_XF86Hibernate, 0x01000108}, {XKB_KEY_XF86Suspend, 0x0100010c}, {XKB_KEY_XF86ZoomIn, 0x010000f6},
	{XKB_KEY_XF86ZoomOut, 0x010000f7}, {XKB_KEY_XF86TouchpadToggle, 0x01000110}, {XKB_KEY_XF86TouchpadOn, 0x01000111},
	{XKB_KEY_XF86TouchpadOff, 0x01000112}, {XKB_KEY_XF86AudioMicMute, 0x01000113}, {XKB_KEY_XF86Red, 0x01000114},
	{XKB_KEY_XF86Green, 0x01000115}, {XKB_KEY_XF86Yellow, 0x01000116}, {XKB_KEY_XF86Blue, 0x01000117},
	{XKB_KEY_XF86New, 0x01000120}, {XKB_KEY_XF86Open, 0x01000121}, {XKB_KEY_XF86Save, 0x010000ea},
	{XKB_KEY_XF86Tools, 0x010000f1}, {XKB_KEY_XF86Phone, 0x010000e3}, {XKB_KEY_XF86Calendar, 0x010000e4},
	{XKB_KEY_XF86Reload, 0x010000e6}, {XKB_KEY_XF86Send, 0x010000eb}, {XKB_KEY_XF86Documents, 0x010000d3},
};
int wl_qt_key(xkb_keysym_t sym) {
	if (sym >= XKB_KEY_a && sym <= XKB_KEY_z) return (int) (sym - 32);
	if (sym >= 0x20 && sym <= 0x7e) return (int) sym;
	if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F35) return 0x01000030 + (int) (sym - XKB_KEY_F1);
	if (sym >= XKB_KEY_KP_0 && sym <= XKB_KEY_KP_9) return '0' + (int) (sym - XKB_KEY_KP_0);
	if (sym >= XKB_KEY_KP_F1 && sym <= XKB_KEY_KP_F4) return 0x01000030 + (int) (sym - XKB_KEY_KP_F1);
	for (int i = 0; i < LEN(keymap); i++)
		if (keymap[i].sym == sym) return keymap[i].qt;
	if (sym >= XKB_KEY_XF86Launch0 && sym <= XKB_KEY_XF86LaunchF) return 0x010000a2 + (int) (sym - XKB_KEY_XF86Launch0);
	// Qt keeps the X11 low byte for dead keys and for the CJK block starting at Multi_key.
	if (sym >= XKB_KEY_dead_grave && sym <= XKB_KEY_dead_longsolidusoverlay) return 0x01001200 + (int) (sym & 0xff);
	if (sym >= XKB_KEY_Multi_key && sym <= 0xff3f) return 0x01001100 + (int) (sym & 0xff);
	return (int) xkb_keysym_to_utf32(xkb_keysym_to_upper(sym));
}
static bool is_keypad(xkb_keysym_t s) { return s >= XKB_KEY_KP_Space && s <= XKB_KEY_KP_Equal; }

// ---- cursor ---------------------------------------------------------------
static struct {
	struct wl_pointer* p;
	struct wp_cursor_shape_device_v1* shape;
	WlSurf* focus;
	uint32_t enter;
	double x, y;
	double axis[2], v120[2];
	bool scrolled, inverted, touchpad;
	struct wl_surface* cur_surf;
} ptr;
static struct {
	bool tried;
	int scale;
	struct wl_cursor_theme* theme;
	typeof(wl_cursor_theme_load)* load;
	typeof(wl_cursor_theme_destroy)* destroy;
	typeof(wl_cursor_theme_get_cursor)* get;
	typeof(wl_cursor_image_get_buffer)* buffer;
} cl;

#define CS(n) WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_##n
static const struct { uint32_t shape; const char *a, *b; } cursors[] = { // indexed by Qt::CursorShape
	{CS(DEFAULT), "default", "left_ptr"}, {CS(N_RESIZE), "up_arrow", "n-resize"}, {CS(CROSSHAIR), "crosshair", "cross"},
	{CS(WAIT), "wait", "watch"}, {CS(TEXT), "text", "xterm"}, {CS(NS_RESIZE), "ns-resize", "size_ver"},
	{CS(EW_RESIZE), "ew-resize", "size_hor"}, {CS(NESW_RESIZE), "nesw-resize", "size_bdiag"},
	{CS(NWSE_RESIZE), "nwse-resize", "size_fdiag"}, {CS(ALL_SCROLL), "all-scroll", "size_all"}, {0, NULL, NULL},
	{CS(ROW_RESIZE), "row-resize", "split_v"}, {CS(COL_RESIZE), "col-resize", "split_h"}, {CS(POINTER), "pointer", "hand2"},
	{CS(NOT_ALLOWED), "not-allowed", "forbidden"}, {CS(HELP), "help", "whats_this"}, {CS(PROGRESS), "progress", "left_ptr_watch"},
	{CS(GRAB), "grab", "openhand"}, {CS(GRABBING), "grabbing", "closedhand"}, {CS(COPY), "copy", "dnd-copy"},
	{CS(MOVE), "move", "dnd-move"}, {CS(ALIAS), "alias", "dnd-link"},
};
enum { QT_BLANK = 10 };

static void cursor_from_theme(int shape) {
	if (!cl.tried) {
		cl.tried = true;
		void* l = dlopen("libwayland-cursor.so.0", RTLD_NOW | RTLD_LOCAL);
		if (l) {
			cl.load = dlsym(l, "wl_cursor_theme_load");
			cl.destroy = dlsym(l, "wl_cursor_theme_destroy");
			cl.get = dlsym(l, "wl_cursor_theme_get_cursor");
			cl.buffer = dlsym(l, "wl_cursor_image_get_buffer");
		}
	}
	if (!cl.load || !cl.destroy || !cl.get || !cl.buffer) return;
	int scale = (int) ptr.focus->scale;
	if (scale < ptr.focus->scale) scale++;
	if (!cl.theme || cl.scale != scale) {
		if (cl.theme) cl.destroy(cl.theme);
		const char* sz = getenv("XCURSOR_SIZE");
		int size = sz ? atoi(sz) : 0;
		cl.theme = cl.load(getenv("XCURSOR_THEME"), (size > 0 && size < 512 ? size : 24) * scale, wlg.shm);
		cl.scale = scale;
	}
	if (!cl.theme) return;
	struct wl_cursor* c = cl.get(cl.theme, cursors[shape].a);
	if (!c) c = cl.get(cl.theme, cursors[shape].b);
	if (!c) c = cl.get(cl.theme, "left_ptr");
	if (!c || !c->image_count) return;
	struct wl_cursor_image* im = c->images[0];
	if (!ptr.cur_surf) ptr.cur_surf = wl_compositor_create_surface(wlg.comp);
	wl_surface_set_buffer_scale(ptr.cur_surf, scale);
	wl_surface_attach(ptr.cur_surf, cl.buffer(im), 0, 0);
	wl_surface_damage(ptr.cur_surf, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(ptr.cur_surf);
	wl_pointer_set_cursor(ptr.p, ptr.enter, ptr.cur_surf, (int) im->hotspot_x / scale, (int) im->hotspot_y / scale);
}
static void cursor_apply(void) {
	if (!ptr.p || !ptr.focus) return;
	int s = ptr.focus->cursor;
	if (s == QT_BLANK) return wl_pointer_set_cursor(ptr.p, ptr.enter, NULL, 0, 0);
	if (s < 0 || s >= LEN(cursors)) s = 0;
	if (ptr.shape) wp_cursor_shape_device_v1_set_shape(ptr.shape, ptr.enter, cursors[s].shape);
	else cursor_from_theme(s);
}
void surf_cursor_changed(WlSurf* s) {
	if (s == ptr.focus) cursor_apply();
}

// ---- pointer --------------------------------------------------------------
static void p_axis_flush(void) {
	double ax[2], px[2];
	bool notches = ptr.v120[0] != 0 || ptr.v120[1] != 0;
	for (int i = 0; i < 2; i++) {
		ax[i] = notches ? -ptr.v120[i] : ptr.axis[i] * -12; // same factor as Qt for continuous sources
		px[i] = ptr.touchpad ? -ptr.axis[i] : 0;
	}
	bool fire = ptr.scrolled && (ax[0] != 0 || ax[1] != 0), inv = ptr.inverted;
	memset(ptr.axis, 0, sizeof ptr.axis);
	memset(ptr.v120, 0, sizeof ptr.v120);
	ptr.scrolled = ptr.touchpad = ptr.inverted = false;
	if (fire && ptr.focus) SCB(ptr.focus, wheel, ptr.x, ptr.y, ax[0], ax[1], px[0], px[1], inv);
}
static void p_leave_focus(void) {
	WlSurf* s = ptr.focus;
	ptr.focus = NULL;
	ptr.scrolled = false;
	if (s) SCB(s, pointer_leave);
}
static void p_enter(void* d, struct wl_pointer* p, uint32_t serial, struct wl_surface* w, wl_fixed_t x, wl_fixed_t y) {
	if (ptr.focus) p_leave_focus();
	last_serial = ptr.enter = serial;
	ptr.focus = surf_of(w);
	ptr.x = wl_fixed_to_double(x);
	ptr.y = wl_fixed_to_double(y);
	if (!ptr.focus) return;
	cursor_apply();
	SCB(ptr.focus, pointer_enter, ptr.x, ptr.y);
}
static void p_leave(void* d, struct wl_pointer* p, uint32_t serial, struct wl_surface* w) { p_leave_focus(); }
static void p_motion(void* d, struct wl_pointer* p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
	ptr.x = wl_fixed_to_double(x);
	ptr.y = wl_fixed_to_double(y);
	if (ptr.focus) SCB(ptr.focus, pointer_motion, ptr.x, ptr.y, time);
}
static void p_button(void* d, struct wl_pointer* p, uint32_t serial, uint32_t time, uint32_t btn, uint32_t state) {
	static const uint8_t qt[] = {1, 2, 4, 8, 16, 32, 64, 128}; // BTN_LEFT.. BTN_TASK
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	last_serial = serial;
	if (down) pressed_serial = serial;
	if (ptr.focus && btn >= BTN_LEFT && btn - BTN_LEFT < LEN(qt)) SCB(ptr.focus, pointer_button, ptr.x, ptr.y, qt[btn - BTN_LEFT], down, time);
}
static int axis_idx(uint32_t a) { return a == WL_POINTER_AXIS_HORIZONTAL_SCROLL ? 0 : 1; }
static void p_axis(void* d, struct wl_pointer* p, uint32_t time, uint32_t a, wl_fixed_t v) {
	ptr.axis[axis_idx(a)] += wl_fixed_to_double(v);
	ptr.scrolled = true;
	if (wl_pointer_get_version(p) < WL_POINTER_FRAME_SINCE_VERSION) p_axis_flush();
}
static void p_frame(void* d, struct wl_pointer* p) { p_axis_flush(); }
static void p_source(void* d, struct wl_pointer* p, uint32_t src) {
	ptr.touchpad = src == WL_POINTER_AXIS_SOURCE_FINGER || src == WL_POINTER_AXIS_SOURCE_CONTINUOUS;
}
static void p_stop(void* d, struct wl_pointer* p, uint32_t time, uint32_t a) {}
static void p_discrete(void* d, struct wl_pointer* p, uint32_t a, int32_t n) { ptr.v120[axis_idx(a)] += n * 120; }
static void p_value120(void* d, struct wl_pointer* p, uint32_t a, int32_t n) { ptr.v120[axis_idx(a)] += n; }
static void p_direction(void* d, struct wl_pointer* p, uint32_t a, uint32_t dir) {
	ptr.inverted = dir == WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED;
}
static const struct wl_pointer_listener ptr_l = {
	.enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis, .frame = p_frame,
	.axis_source = p_source, .axis_stop = p_stop, .axis_discrete = p_discrete, .axis_value120 = p_value120,
	.axis_relative_direction = p_direction,
};

// ---- keyboard -------------------------------------------------------------
static struct {
	struct wl_keyboard* k;
	struct xkb_context* ctx;
	struct xkb_keymap* map;
	struct xkb_state* st;
	struct xkb_compose_state* compose;
	WlSurf* focus;
	int rate, delay;
	bool keypad; // the key being delivered is on the keypad
	Tmr repeat;
	uint32_t rcode;
	int rkey;
	bool rkeypad;
	char rtext[64];
} kb = {.rate = 25, .delay = 600};

int wl_modifiers(void) {
	int m = kb.keypad ? MOD_KEYPAD : 0;
	if (!kb.st) return m;
	static const struct { const char* n; int bit; } mods[] = {
		{XKB_MOD_NAME_SHIFT, MOD_SHIFT}, {XKB_MOD_NAME_CTRL, MOD_CTRL}, {XKB_MOD_NAME_ALT, MOD_ALT}, {XKB_MOD_NAME_LOGO, MOD_META}};
	for (int i = 0; i < LEN(mods); i++)
		if (xkb_state_mod_name_is_active(kb.st, mods[i].n, XKB_STATE_MODS_EFFECTIVE) > 0) m |= mods[i].bit;
	return m;
}
static void k_send(uint32_t code, int key, const char* text, bool keypad, bool down, bool repeat) {
	if (!kb.focus) return;
	kb.keypad = keypad;
	SCB(kb.focus, key, key, code, text, down, repeat);
	kb.keypad = false;
}
static void k_repeat(void* ud) { k_send(kb.rcode, kb.rkey, kb.rtext, kb.rkeypad, true, true); }

static void k_keymap(void* d, struct wl_keyboard* k, uint32_t fmt, int32_t fd, uint32_t size) {
	char* s = fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	close(fd);
	if (s == MAP_FAILED) return;
	if (!kb.ctx) {
		kb.ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		const char* loc = getenv("LC_ALL");
		if (!loc || !*loc) loc = getenv("LC_CTYPE");
		if (!loc || !*loc) loc = getenv("LANG");
		if (!loc || !*loc) loc = "C";
		struct xkb_compose_table* t = xkb_compose_table_new_from_locale(kb.ctx, loc, XKB_COMPOSE_COMPILE_NO_FLAGS);
		if (t) {
			kb.compose = xkb_compose_state_new(t, XKB_COMPOSE_STATE_NO_FLAGS);
			xkb_compose_table_unref(t);
		}
	}
	struct xkb_keymap* m = xkb_keymap_new_from_buffer(kb.ctx, s, strnlen(s, size), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(s, size);
	if (!m) {
		warn("the compositor sent an unusable keymap");
		return;
	}
	timer_stop(&kb.repeat);
	xkb_state_unref(kb.st);
	xkb_keymap_unref(kb.map);
	kb.map = m;
	kb.st = xkb_state_new(m);
}
static void k_unfocus(void) {
	WlSurf* s = kb.focus;
	timer_stop(&kb.repeat);
	kb.focus = NULL;
	if (kb.compose) xkb_compose_state_reset(kb.compose);
	if (s) SCB(s, focus, false);
}
static void k_enter(void* d, struct wl_keyboard* k, uint32_t serial, struct wl_surface* w, struct wl_array* keys) {
	last_serial = serial;
	if (kb.focus) k_unfocus();
	kb.focus = surf_of(w);
	if (kb.focus) SCB(kb.focus, focus, true);
}
static void k_leave(void* d, struct wl_keyboard* k, uint32_t serial, struct wl_surface* w) { k_unfocus(); }

// Shortcuts must work on non-Latin layouts: with Ctrl/Alt/Meta held, look for a Latin symbol elsewhere.
static xkb_keysym_t latin_sym(uint32_t code, xkb_keysym_t sym) {
	if (sym < 0x100 || !xkb_keysym_to_utf32(sym) || is_keypad(sym) || !(wl_modifiers() & (MOD_CTRL | MOD_ALT | MOD_META))) return sym;
	for (xkb_layout_index_t l = 0, n = xkb_keymap_num_layouts_for_key(kb.map, code); l < n; l++) {
		const xkb_keysym_t* v;
		if (xkb_keymap_key_get_syms_by_level(kb.map, code, l, 0, &v) == 1 && v[0] >= 0x20 && v[0] < 0x7f) return v[0];
	}
	return sym;
}
static void k_key(void* d, struct wl_keyboard* k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	bool down = state != WL_KEYBOARD_KEY_STATE_RELEASED;
	last_serial = serial;
	if (down) pressed_serial = serial;
	if (!kb.st) return;
	uint32_t code = key + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(kb.st, code);
	bool keypad = is_keypad(sym);
	char text[sizeof kb.rtext] = "";
	enum xkb_compose_status cs = XKB_COMPOSE_NOTHING;
	if (down && kb.compose && xkb_compose_state_feed(kb.compose, sym) == XKB_COMPOSE_FEED_ACCEPTED) cs = xkb_compose_state_get_status(kb.compose);
	if (cs == XKB_COMPOSE_COMPOSED) {
		xkb_compose_state_get_utf8(kb.compose, text, sizeof text);
		xkb_keysym_t cs2 = xkb_compose_state_get_one_sym(kb.compose);
		if (cs2) sym = cs2;
	} else if (cs == XKB_COMPOSE_NOTHING) xkb_state_key_get_utf8(kb.st, code, text, sizeof text);
	if (cs == XKB_COMPOSE_COMPOSED || cs == XKB_COMPOSE_CANCELLED) xkb_compose_state_reset(kb.compose);
	int qk = wl_qt_key(latin_sym(code, sym));
	if (!down && kb.rcode == code) timer_stop(&kb.repeat);
	if (down && kb.rate > 0 && kb.focus && xkb_keymap_key_repeats(kb.map, code)) {
		kb.rcode = code;
		kb.rkey = qk;
		kb.rkeypad = keypad;
		memcpy(kb.rtext, text, sizeof text);
		timer_start(&kb.repeat, kb.delay, 1000.0 / kb.rate, k_repeat, NULL);
	}
	k_send(code, qk, text, keypad, down, false);
}
static void k_mods(void* d, struct wl_keyboard* k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t group) {
	if (kb.st) xkb_state_update_mask(kb.st, dep, lat, lock, 0, 0, group);
}
static void k_info(void* d, struct wl_keyboard* k, int32_t rate, int32_t delay) {
	kb.rate = rate;
	kb.delay = delay;
	if (rate <= 0) timer_stop(&kb.repeat);
}
static const struct wl_keyboard_listener kb_l = {k_keymap, k_enter, k_leave, k_key, k_mods, k_info};

// ---- touch ----------------------------------------------------------------
static struct wl_touch* touch;
static Vec(struct { int id; WlSurf* s; double x; double y; }) points;
static void t_down(void* d, struct wl_touch* t, uint32_t serial, uint32_t time, struct wl_surface* w, int32_t id, wl_fixed_t x, wl_fixed_t y) {
	last_serial = pressed_serial = serial;
	typeof(*points.d) p = {id, surf_of(w), wl_fixed_to_double(x), wl_fixed_to_double(y)};
	if (!p.s) return;
	vec_push(&points, p);
	SCB(p.s, touch, id, 0, p.x, p.y);
}
static void t_up(void* d, struct wl_touch* t, uint32_t serial, uint32_t time, int32_t id) {
	last_serial = serial;
	for (int i = 0; i < points.n; i++)
		if (points.d[i].id == id) {
			typeof(*points.d) p = points.d[i];
			vec_del(&points, i);
			SCB(p.s, touch, id, 2, p.x, p.y);
			return;
		}
}
static void t_motion(void* d, struct wl_touch* t, uint32_t time, int32_t id, wl_fixed_t x, wl_fixed_t y) {
	for (int i = 0; i < points.n; i++)
		if (points.d[i].id == id) {
			double px = points.d[i].x = wl_fixed_to_double(x), py = points.d[i].y = wl_fixed_to_double(y);
			SCB(points.d[i].s, touch, id, 1, px, py);
			return;
		}
}
static void t_frame(void* d, struct wl_touch* t) {}
static void t_cancel(void* d, struct wl_touch* t) {
	while (points.n) {
		typeof(*points.d) p = points.d[--points.n];
		SCB(p.s, touch, p.id, 3, p.x, p.y);
	}
}
static void t_shape(void* d, struct wl_touch* t, int32_t id, wl_fixed_t a, wl_fixed_t b) {}
static void t_orient(void* d, struct wl_touch* t, int32_t id, wl_fixed_t a) {}
static const struct wl_touch_listener touch_l = {t_down, t_up, t_motion, t_frame, t_cancel, t_shape, t_orient};

// ---- text input -----------------------------------------------------------
static struct {
	struct zwp_text_input_v3* t;
	WlSurf* focus;
	bool on, had_preedit;
	char *preedit, *commit;
	int before, after;
} ti;
static void ti_send(void) {
	WlSurf* s = ti.focus;
	if (!s || (!s->ti_on && !ti.on)) return;
	if (s->ti_on) {
		if (!ti.on) {
			zwp_text_input_v3_enable(ti.t);
			zwp_text_input_v3_set_content_type(ti.t, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE, ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
		}
		zwp_text_input_v3_set_cursor_rectangle(ti.t, s->ti_rect.x, s->ti_rect.y, s->ti_rect.w, s->ti_rect.h);
	} else zwp_text_input_v3_disable(ti.t);
	ti.on = s->ti_on;
	zwp_text_input_v3_commit(ti.t);
}
static void ti_reset(void) {
	free(ti.preedit);
	free(ti.commit);
	ti.preedit = ti.commit = NULL;
	ti.before = ti.after = 0;
}
static void ti_enter(void* d, struct zwp_text_input_v3* t, struct wl_surface* w) {
	ti.focus = surf_of(w);
	ti.on = false;
	ti_send();
}
static void ti_leave(void* d, struct zwp_text_input_v3* t, struct wl_surface* w) {
	WlSurf* s = ti.focus;
	bool had = ti.had_preedit;
	if (ti.on) {
		zwp_text_input_v3_disable(t);
		zwp_text_input_v3_commit(t);
	}
	ti.focus = NULL;
	ti.on = ti.had_preedit = false;
	ti_reset();
	if (s && had) SCB(s, text_input, NULL, NULL, 0, 0);
}
static void ti_preedit(void* d, struct zwp_text_input_v3* t, const char* s, int32_t b, int32_t e) {
	free(ti.preedit);
	ti.preedit = s && *s ? xstrdup(s) : NULL;
}
static void ti_commit(void* d, struct zwp_text_input_v3* t, const char* s) {
	free(ti.commit);
	ti.commit = s && *s ? xstrdup(s) : NULL;
}
static void ti_delete(void* d, struct zwp_text_input_v3* t, uint32_t b, uint32_t a) {
	ti.before = (int) b;
	ti.after = (int) a;
}
static void ti_done(void* d, struct zwp_text_input_v3* t, uint32_t serial) {
	char *p = ti.preedit, *c = ti.commit;
	int b = ti.before, a = ti.after;
	bool fire = p || c || b || a || ti.had_preedit; // plain acknowledgements carry nothing
	ti.had_preedit = p != NULL;
	ti.preedit = ti.commit = NULL;
	ti.before = ti.after = 0;
	if (fire && ti.focus) SCB(ti.focus, text_input, p, c, b, a);
	free(p);
	free(c);
}
static const struct zwp_text_input_v3_listener ti_l = {ti_enter, ti_leave, ti_preedit, ti_commit, ti_delete, ti_done};
void wl_surf_text_input(WlSurf* s, bool on, RectI r) {
	if (!s || s->dead || (s->ti_on == on && !memcmp(&s->ti_rect, &r, sizeof r))) return;
	s->ti_on = on;
	s->ti_rect = r;
	if (ti.focus == s) ti_send();
}

// ---- clipboard ------------------------------------------------------------
// The regular and the primary selection differ only in their interfaces; index 1 is primary.
typedef struct { void* obj; bool primary; int best; char* mime; unsigned id; } Offer; // id: of our source, 0 = foreign
// sync: pending until the compositor has handled the request. taken: it offered the source back to us.
typedef struct { void* obj; bool primary, taken; Str* text; unsigned id; uint32_t serial; struct wl_callback* sync; } Source;
static struct wl_data_device* ddev;
static struct zwp_primary_selection_device_v1* pdev;
static Offer *sel[2], *dnd, *fresh[2];
static Source* own[2];

// Deferred and merged: replacing a selection shows up as a cancel followed by the new offer.
static bool clip_due;
static void clip_changed(void* ud) {
	clip_due = false;
	if (wl_on_clipboard) wl_on_clipboard();
}
static void clip_notify(void) {
	if (!clip_due) loop_defer(clip_changed, &clip_due);
	clip_due = true;
}

static const char* const mimes[] = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING"};
static void offer_free(Offer* o) {
	if (!o) return;
	for (int i = 0; i < 2; i++)
		if (fresh[i] == o) fresh[i] = NULL;
	if (o->primary) zwp_primary_selection_offer_v1_destroy(o->obj);
	else wl_data_offer_destroy(o->obj);
	free(o->mime);
	free(o);
}
// A type only this process offers, followed by the number of the source: it tells our own offers from others,
// also when a clipboard manager offers an old one again.
static const char* own_mime(void) {
	static char m[80];
	if (*m) return m;
	uint64_t r;
	if (getrandom(&r, sizeof r, GRND_NONBLOCK) != sizeof r) r = (uint64_t) (now_ms() * 1e3);
	snprintf(m, sizeof m, "application/x-quickshell-%d-%016llx-", (int) getpid(), (unsigned long long) r);
	return m;
}
static void offer_mime(Offer* o, const char* m) {
	size_t n = strlen(own_mime());
	if (!strncmp(m, own_mime(), n)) o->id = (unsigned) strtoul(m + n, NULL, 10);
	for (int i = 0; i < o->best; i++)
		if (!strcasecmp(mimes[i], m)) {
			free(o->mime);
			o->mime = xstrdup(m);
			o->best = i;
		}
}
static void do_offer(void* d, struct wl_data_offer* o, const char* m) { offer_mime(d, m); }
static void do_actions(void* d, struct wl_data_offer* o, uint32_t a) {}
static const struct wl_data_offer_listener do_l = {do_offer, do_actions, do_actions};
static void po_offer(void* d, struct zwp_primary_selection_offer_v1* o, const char* m) { offer_mime(d, m); }
static const struct zwp_primary_selection_offer_v1_listener po_l = {po_offer};

static Offer* offer_new(void* obj, bool primary) {
	offer_free(fresh[primary]); // introduced but never used
	Offer* o = fresh[primary] = xcalloc(1, sizeof *o);
	*o = (Offer) {obj, primary, LEN(mimes), NULL};
	return o;
}
static void source_free(Source* s);
static void selection(void* obj, bool primary) {
	Offer* o = obj ? fresh[primary] : NULL;
	fresh[primary] = NULL;
	offer_free(sel[primary]);
	sel[primary] = o;
	Source* s = own[primary];
	bool known = s && s->taken;
	if (s && o && o->id == s->id) s->taken = true;
	else if (s && !s->sync) source_free(s); // until then the offer may be older than our request
	if (!known || !own[primary]) clip_notify();
}
static void dd_offer(void* d, struct wl_data_device* dd, struct wl_data_offer* o) { wl_data_offer_add_listener(o, &do_l, offer_new(o, false)); }
static void dd_enter(void* d, struct wl_data_device* dd, uint32_t serial, struct wl_surface* s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer* o) {
	offer_free(dnd);
	dnd = o ? fresh[0] : NULL;
	fresh[0] = NULL;
	if (o) wl_data_offer_accept(o, serial, NULL); // drops are not supported
}
static void dd_leave(void* d, struct wl_data_device* dd) {
	offer_free(dnd);
	dnd = NULL;
}
static void dd_motion(void* d, struct wl_data_device* dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) {}
static void dd_selection(void* d, struct wl_data_device* dd, struct wl_data_offer* o) { selection(o, false); }
static const struct wl_data_device_listener dd_l = {dd_offer, dd_enter, dd_leave, dd_motion, dd_leave, dd_selection};
static void pd_offer(void* d, struct zwp_primary_selection_device_v1* p, struct zwp_primary_selection_offer_v1* o) {
	zwp_primary_selection_offer_v1_add_listener(o, &po_l, offer_new(o, true));
}
static void pd_selection(void* d, struct zwp_primary_selection_device_v1* p, struct zwp_primary_selection_offer_v1* o) { selection(o, true); }
static const struct zwp_primary_selection_device_v1_listener pd_l = {pd_offer, pd_selection};

typedef struct { Str* text; int off, fd; FdSrc* src; Tmr tmo; } Send;
static Vec(Send*) sends; // the one that has been still for longest comes first
static void send_unlist(Send* w) {
	for (int i = sends.n - 1; i >= 0; i--)
		if (sends.d[i] == w) vec_del(&sends, i);
}
static void send_end(void* ud) {
	Send* w = ud;
	send_unlist(w);
	timer_stop(&w->tmo);
	loop_del_fd(w->src);
	close(w->fd);
	str_unref(w->text);
	free(w);
}
static void send_more(void* ud);
static void send_step(void* ud, int fd, uint32_t ev) {
	Send* w = ud;
	int from = w->off;
	bool full = false;
	for (int i = 0; i < 16 && !full && w->off < str_len(w->text); i++) { // bounded, as in get_step
		ssize_t n = write(fd, w->text->s + w->off, (size_t) MIN(w->text->len - w->off, 65536));
		if (n > 0) w->off += (int) n;
		else if (n < 0 && errno == EAGAIN) full = true;
		else if (n == 0 || errno != EINTR) return send_end(w);
	}
	if (w->off >= str_len(w->text)) return send_end(w);
	if (w->off > from) {
		send_unlist(w);
		vec_push(&sends, w);
	}
	// Only what has been full can be waited for: epoll refuses regular files.
	if (full && !w->src) w->src = loop_add_fd(fd, EPOLLOUT, send_step, w);
	if (!w->src) timer_start(&w->tmo, 0, 0, send_more, w);
	else if (w->off > from || !timer_active(&w->tmo)) timer_start(&w->tmo, SEND_IDLE_MS, 0, send_end, w);
}
static void send_more(void* ud) { send_step(ud, ((Send*) ud)->fd, 0); }
static void source_send(void* d, const char* mime, int fd) {
	Source* s = d;
	Send* w = xcalloc(1, sizeof *w);
	w->text = str_ref(s->text);
	w->fd = fd;
	set_nonblock(fd);
	if (sends.n >= SEND_MAX) send_end(sends.d[0]);
	vec_push(&sends, w);
	send_more(w);
}
static void source_free(Source* s) {
	if (!s) return;
	if (own[s->primary] == s) own[s->primary] = NULL;
	if (s->sync) wl_callback_destroy(s->sync);
	if (s->primary) zwp_primary_selection_source_v1_destroy(s->obj);
	else wl_data_source_destroy(s->obj);
	str_unref(s->text);
	free(s);
}
static void ds_target(void* d, struct wl_data_source* s, const char* m) {}
static void ds_send(void* d, struct wl_data_source* s, const char* m, int32_t fd) { source_send(d, m, fd); }
static void ds_cancel(void* d, struct wl_data_source* s) {
	source_free(d);
	clip_notify(); // without the focus no selection event follows
}
static void ds_nop(void* d, struct wl_data_source* s) {}
static void ds_action(void* d, struct wl_data_source* s, uint32_t a) {}
static const struct wl_data_source_listener ds_l = {ds_target, ds_send, ds_cancel, ds_nop, ds_nop, ds_action};
static void ps_send(void* d, struct zwp_primary_selection_source_v1* s, const char* m, int32_t fd) { source_send(d, m, fd); }
static void ps_cancel(void* d, struct zwp_primary_selection_source_v1* s) {
	source_free(d);
	clip_notify(); // without the focus no selection event follows
}
static const struct zwp_primary_selection_source_v1_listener ps_l = {ps_send, ps_cancel};

static void source_synced(void* d, struct wl_callback* c, uint32_t t) {
	Source* s = d;
	wl_callback_destroy(c);
	s->sync = NULL;
	Offer* o = sel[s->primary];
	if (!kb.focus || (o && o->id == s->id)) return; // without the focus the answer comes with the next offer
	source_free(s);
	clip_notify();
}
static const struct wl_callback_listener source_sync_l = {source_synced};

void wl_clipboard_set(const char* text, bool primary) {
	if (primary ? !pdev : !ddev) return;
	Source *old = own[primary], *s = NULL;
	if (text && *text) {
		s = xcalloc(1, sizeof *s);
		s->primary = primary;
		s->text = str_new(text);
		s->serial = last_serial;
		static unsigned ids;
		s->id = ++ids;
		char mark[96];
		snprintf(mark, sizeof mark, "%s%u", own_mime(), s->id);
		if (primary) {
			s->obj = zwp_primary_selection_device_manager_v1_create_source(wlg.primary);
			zwp_primary_selection_source_v1_add_listener(s->obj, &ps_l, s);
			for (int i = 0; i < LEN(mimes); i++) zwp_primary_selection_source_v1_offer(s->obj, mimes[i]);
			zwp_primary_selection_source_v1_offer(s->obj, mark);
		} else {
			s->obj = wl_data_device_manager_create_data_source(wlg.data);
			wl_data_source_add_listener(s->obj, &ds_l, s);
			for (int i = 0; i < LEN(mimes); i++) wl_data_source_offer(s->obj, mimes[i]);
			wl_data_source_offer(s->obj, mark);
		}
	}
	if (primary) zwp_primary_selection_device_v1_set_selection(pdev, s ? s->obj : NULL, last_serial);
	else wl_data_device_set_selection(ddev, s ? s->obj : NULL, last_serial);
	if (s) {
		s->sync = wl_display_sync(wlg.dpy);
		wl_callback_add_listener(s->sync, &source_sync_l, s);
	}
	own[primary] = s;
	source_free(old);
	clip_notify();
}

typedef struct { void (*fn)(void*, const char*); void* ud; bool primary; int fd; FdSrc* src; struct wl_callback* sync; Buf buf; Str* text; Tmr tmo; double until; } Get;
static void get_end(Get* g, const char* text) {
	timer_stop(&g->tmo);
	if (g->sync) wl_callback_destroy(g->sync);
	if (g->src) {
		loop_del_fd(g->src);
		close(g->fd);
	}
	g->fn(g->ud, text && *text ? text : NULL);
	buf_free(&g->buf);
	str_unref(g->text);
	free(g);
}
static void get_own(void* ud) { get_end(ud, str_c(((Get*) ud)->text)); }
static void get_timeout(void* ud) {
	dbg("clipboard: the owner stopped sending");
	get_end(ud, NULL);
}
static void get_wait(Get* g) { timer_start(&g->tmo, MIN(CLIP_IDLE_MS, g->until - now_ms()), 0, get_timeout, g); }
static void get_step(void* ud, int fd, uint32_t ev) {
	Get* g = ud;
	char tmp[65536];
	for (int i = 0; i < 16; i++) { // bounded per wakeup so a fast writer can't starve the loop
		ssize_t n = read(fd, tmp, sizeof tmp);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EAGAIN) break;
		if (n <= 0) return get_end(g, n == 0 ? g->buf.d : NULL);
		if (g->buf.n + (size_t) n > CLIP_MAX) {
			warn("clipboard: contents larger than %u MiB ignored", CLIP_MAX >> 20);
			return get_end(g, NULL);
		}
		buf_add(&g->buf, tmp, (size_t) n);
	}
	get_wait(g);
}
static void get_start(Get* g);
static void get_synced(void* d, struct wl_callback* c, uint32_t t) {
	Get* g = d;
	wl_callback_destroy(c);
	g->sync = NULL;
	get_start(g);
}
static const struct wl_callback_listener get_sync_l = {get_synced};
static void get_start(Get* g) {
	bool primary = g->primary;
	Source* s = own[primary];
	if (s && s->sync) { // whose text it is depends on the answer
		g->sync = wl_display_sync(wlg.dpy);
		wl_callback_add_listener(g->sync, &get_sync_l, g);
		return get_wait(g);
	}
	Offer* o = sel[primary];
	int p[2];
	// Set without the focus nobody tells whether it was accepted; without a serial it never is.
	if (s && (s->taken || s->serial)) g->text = str_ref(s->text);
	if (g->text || !o || !o->mime || pipe2(p, O_CLOEXEC | O_NONBLOCK) < 0) {
		timer_stop(&g->tmo);
		loop_defer(get_own, g);
		return;
	}
	fcntl(p[1], F_SETFL, 0); // the owner may not expect a non-blocking pipe
	if (primary) zwp_primary_selection_offer_v1_receive(o->obj, o->mime, p[1]);
	else wl_data_offer_receive(o->obj, o->mime, p[1]);
	wl_display_flush(wlg.dpy);
	close(p[1]);
	g->fd = p[0];
	g->src = loop_add_fd(p[0], EPOLLIN, get_step, g);
	get_wait(g);
}
void wl_clipboard_get(bool primary, void (*fn)(void* ud, const char* text), void* ud) {
	Get* g = xcalloc(1, sizeof *g);
	g->fn = fn;
	g->ud = ud;
	g->primary = primary;
	g->until = now_ms() + CLIP_TOTAL_MS;
	get_start(g);
}

// ---- seat -----------------------------------------------------------------
static void ptr_gone(void) {
	if (!ptr.p) return;
	p_leave_focus();
	if (ptr.shape) wp_cursor_shape_device_v1_destroy(ptr.shape);
	if (ptr.cur_surf) wl_surface_destroy(ptr.cur_surf);
	if (wl_pointer_get_version(ptr.p) >= WL_POINTER_RELEASE_SINCE_VERSION) wl_pointer_release(ptr.p);
	else wl_pointer_destroy(ptr.p);
	memset(&ptr, 0, sizeof ptr);
}
static void kb_gone(void) {
	if (!kb.k) return;
	k_unfocus();
	if (wl_keyboard_get_version(kb.k) >= WL_KEYBOARD_RELEASE_SINCE_VERSION) wl_keyboard_release(kb.k);
	else wl_keyboard_destroy(kb.k);
	kb.k = NULL;
	xkb_state_unref(kb.st);
	xkb_keymap_unref(kb.map);
	kb.st = NULL;
	kb.map = NULL;
}
static void touch_gone(void) {
	if (!touch) return;
	t_cancel(NULL, touch);
	if (wl_touch_get_version(touch) >= WL_TOUCH_RELEASE_SINCE_VERSION) wl_touch_release(touch);
	else wl_touch_destroy(touch);
	touch = NULL;
}
void seat_late(void) {
	if (!wlg.seat) return;
	if (ptr.p && !ptr.shape && wlg.cursor_shape) ptr.shape = wp_cursor_shape_manager_v1_get_pointer(wlg.cursor_shape, ptr.p);
	if (!ddev && wlg.data) {
		ddev = wl_data_device_manager_get_data_device(wlg.data, wlg.seat);
		wl_data_device_add_listener(ddev, &dd_l, NULL);
	}
	if (!pdev && wlg.primary) {
		pdev = zwp_primary_selection_device_manager_v1_get_device(wlg.primary, wlg.seat);
		zwp_primary_selection_device_v1_add_listener(pdev, &pd_l, NULL);
	}
	if (!ti.t && wlg.text_input) {
		ti.t = zwp_text_input_manager_v3_get_text_input(wlg.text_input, wlg.seat);
		zwp_text_input_v3_add_listener(ti.t, &ti_l, NULL);
	}
}
static void seat_caps(void* d, struct wl_seat* s, uint32_t caps) {
	if (!(caps & WL_SEAT_CAPABILITY_POINTER)) ptr_gone();
	else if (!ptr.p) {
		ptr.p = wl_seat_get_pointer(s);
		wl_pointer_add_listener(ptr.p, &ptr_l, NULL);
		seat_late();
	}
	if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD)) kb_gone();
	else if (!kb.k) {
		kb.k = wl_seat_get_keyboard(s);
		wl_keyboard_add_listener(kb.k, &kb_l, NULL);
	}
	if (!(caps & WL_SEAT_CAPABILITY_TOUCH)) touch_gone();
	else if (!touch) {
		touch = wl_seat_get_touch(s);
		wl_touch_add_listener(touch, &touch_l, NULL);
	}
}
static void seat_name(void* d, struct wl_seat* s, const char* n) {}
static const struct wl_seat_listener seat_l = {seat_caps, seat_name};

void seat_bind(uint32_t name, uint32_t ver) {
	wlg.seat = wl_registry_bind(wlg.reg, name, &wl_seat_interface, MIN(ver, 9));
	wlg.seat_name = name;
	wl_seat_add_listener(wlg.seat, &seat_l, NULL);
	seat_late();
	ext_seat_new();
}
void seat_gone(void) {
	ptr_gone();
	kb_gone();
	touch_gone();
	if (ti.t) {
		ti_leave(NULL, ti.t, NULL);
		zwp_text_input_v3_destroy(ti.t);
		ti.t = NULL;
	}
	for (int i = 0; i < 2; i++) {
		offer_free(sel[i]);
		offer_free(fresh[i]);
		sel[i] = NULL;
		source_free(own[i]);
	}
	dd_leave(NULL, NULL);
	if (ddev) wl_data_device_destroy(ddev);
	if (pdev) zwp_primary_selection_device_v1_destroy(pdev);
	ddev = NULL;
	pdev = NULL;
	if (wl_seat_get_version(wlg.seat) >= WL_SEAT_RELEASE_SINCE_VERSION) wl_seat_release(wlg.seat);
	else wl_seat_destroy(wlg.seat);
	wlg.seat = NULL;
	ext_seat_gone();
}
void surf_input_forget(WlSurf* s) {
	if (ptr.focus == s) ptr.focus = NULL;
	if (kb.focus == s) {
		kb.focus = NULL;
		timer_stop(&kb.repeat);
	}
	if (ti.focus == s) ti.focus = NULL;
	for (int i = points.n - 1; i >= 0; i--)
		if (points.d[i].s == s) vec_del(&points, i);
}
