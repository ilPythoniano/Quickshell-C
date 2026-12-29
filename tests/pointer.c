// pointer: a virtual mouse for tests/programs. Reads "move X Y", "click", "scroll" and "quit" lines from stdin.
// "keyboard" adds a virtual keyboard, "key CODE" presses one of its keys (evdev code).
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

static struct zwlr_virtual_pointer_manager_v1* man;
static struct zwp_virtual_keyboard_manager_v1* kman;
static struct wl_seat* seat;
static void on_global(void* d, struct wl_registry* r, uint32_t n, const char* iface, uint32_t v) {
	if (!strcmp(iface, "zwlr_virtual_pointer_manager_v1")) man = wl_registry_bind(r, n, &zwlr_virtual_pointer_manager_v1_interface, 1);
	else if (!strcmp(iface, "zwp_virtual_keyboard_manager_v1")) kman = wl_registry_bind(r, n, &zwp_virtual_keyboard_manager_v1_interface, 1);
	else if (!strcmp(iface, "wl_seat")) seat = wl_registry_bind(r, n, &wl_seat_interface, 1);
}
static void on_gone(void* d, struct wl_registry* r, uint32_t n) {}
static const struct wl_registry_listener reg = {on_global, on_gone};
static uint32_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t) (t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static struct zwp_virtual_keyboard_v1* keyboard(void) {
	struct xkb_context* c = xkb_context_new(0);
	struct xkb_keymap* m = xkb_keymap_new_from_names(c, &(struct xkb_rule_names) {.layout = "us"}, 0);
	char* s = xkb_keymap_get_as_string(m, XKB_KEYMAP_FORMAT_TEXT_V1);
	int fd = memfd_create("keymap", MFD_CLOEXEC);
	if (write(fd, s, strlen(s) + 1) < 0) exit(3);
	struct zwp_virtual_keyboard_v1* k = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(kman, seat);
	zwp_virtual_keyboard_v1_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t) strlen(s) + 1);
	close(fd);
	free(s);
	xkb_keymap_unref(m);
	xkb_context_unref(c);
	return k;
}
int main(void) {
	if (!getenv("QS_PRIVATE_SWAY")) return fputs("pointer: private compositor only\n", stderr), 9;
	struct wl_display* d = wl_display_connect(NULL);
	if (!d) return fputs("pointer: no display\n", stderr), 2;
	struct wl_registry* r = wl_display_get_registry(d);
	wl_registry_add_listener(r, &reg, NULL);
	wl_display_roundtrip(d);
	if (!man || !seat) return fputs("pointer: no virtual pointer\n", stderr), 2;
	struct zwlr_virtual_pointer_v1* p = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(man, seat);
	struct zwp_virtual_keyboard_v1* k = NULL;
	char line[128];
	while (fgets(line, sizeof line, stdin) && strncmp(line, "quit", 4)) {
		unsigned x, y;
		if (!strncmp(line, "key", 3)) {
			if (!k && kman) k = keyboard();
			if (k && sscanf(line, "key %u", &x) == 1)
				for (uint32_t down = 2; down--;) zwp_virtual_keyboard_v1_key(k, now(), x, down);
			wl_display_roundtrip(d);
			continue;
		}
		if (sscanf(line, "move %u %u", &x, &y) == 2) zwlr_virtual_pointer_v1_motion_absolute(p, now(), x, y, 1280, 720);
		else if (!strncmp(line, "click", 5)) {
			zwlr_virtual_pointer_v1_button(p, now(), BTN_LEFT, 1);
			zwlr_virtual_pointer_v1_frame(p);
			wl_display_roundtrip(d);
			zwlr_virtual_pointer_v1_button(p, now(), BTN_LEFT, 0);
		}
		else if (!strncmp(line, "scroll", 6)) {
			zwlr_virtual_pointer_v1_axis_source(p, WL_POINTER_AXIS_SOURCE_WHEEL);
			zwlr_virtual_pointer_v1_axis_discrete(p, now(), WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_int(15), 1);
		}
		zwlr_virtual_pointer_v1_frame(p);
		wl_display_roundtrip(d);
	}
	if (k) zwp_virtual_keyboard_v1_destroy(k);
	if (kman) zwp_virtual_keyboard_manager_v1_destroy(kman);
	zwlr_virtual_pointer_v1_destroy(p);
	zwlr_virtual_pointer_manager_v1_destroy(man);
	wl_seat_destroy(seat);
	wl_registry_destroy(r);
	wl_display_disconnect(d);
	return 0;
}
