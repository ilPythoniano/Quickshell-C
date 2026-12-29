// wl_int: state shared between wl.c, wl_input.c and wl_ext.c.
#pragma once
#include "loop.h"
#include "wl.h"
#include "cursor-shape-v1-client-protocol.h"
#include "ext-background-effect-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "hyprland-focus-grab-v1-client-protocol.h"
#include "hyprland-global-shortcuts-v1-client-protocol.h"
#include "hyprland-surface-v1-client-protocol.h"
#include "hyprland-toplevel-export-v1-client-protocol.h"
#include "hyprland-toplevel-mapping-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

// Singletons bound at startup; NULL when the compositor lacks them.
typedef struct {
	struct wl_display* dpy;
	struct wl_registry* reg;
	struct wl_compositor* comp;
	struct wl_shm* shm;
	struct wl_data_device_manager* data;
	struct xdg_wm_base* wm;
	struct zwlr_layer_shell_v1* layer;
	struct zxdg_output_manager_v1* xdg_out;
	struct zxdg_decoration_manager_v1* deco;
	struct wp_viewporter* viewporter;
	struct wp_fractional_scale_manager_v1* frac;
	struct wp_cursor_shape_manager_v1* cursor_shape;
	struct zwp_text_input_manager_v3* text_input;
	struct zwp_primary_selection_device_manager_v1* primary;
	struct ext_session_lock_manager_v1* lock;
	struct ext_background_effect_manager_v1* bg_effect;
	struct ext_idle_notifier_v1* idle;
	struct zwp_idle_inhibit_manager_v1* idle_inhibit;
	struct zwp_keyboard_shortcuts_inhibit_manager_v1* sc_inhibit;
	struct ext_image_copy_capture_manager_v1* icc;
	struct ext_output_image_capture_source_manager_v1* icc_out;
	struct ext_foreign_toplevel_image_capture_source_manager_v1* icc_top;
	struct zwlr_screencopy_manager_v1* screencopy;
	struct hyprland_toplevel_export_manager_v1* hypr_export;
	struct hyprland_toplevel_mapping_manager_v1* hypr_mapping;
	struct hyprland_focus_grab_manager_v1* hypr_grab;
	struct hyprland_global_shortcuts_manager_v1* hypr_shortcuts;
	struct hyprland_surface_manager_v1* hypr_surface;
	struct wl_seat* seat;
	uint32_t seat_name;
} WlGlobals;
extern WlGlobals wlg;

typedef struct {
	struct wl_buffer* wl;
	uint32_t* px;
	size_t size;
	int w, h;
	bool busy;     // attached and not released by the compositor yet
	RectI stale;   // area that differs from the surface's current content
	WlSurf* s;
} ShmBuf;

struct WlSurf {
	WlRole role;
	WlSurfCb cb;
	void* ud;
	struct wl_surface* wl;
	struct wp_viewport* viewport;
	struct wp_fractional_scale_v1* frac_obj;
	struct ext_background_effect_surface_v1* bg;
	struct hyprland_surface_v1* hypr;
	struct zwp_keyboard_shortcuts_inhibitor_v1* sc_inhibit;
	int sc_refs;
	bool sc_active;

	struct zwlr_layer_surface_v1* layer;
	struct xdg_surface* xdg;
	struct xdg_toplevel* top;
	struct xdg_popup* popup;
	struct zxdg_toplevel_decoration_v1* deco;
	struct ext_session_lock_surface_v1* lock;
	WlSurf* parent;
	LayerOpts lo;
	PopupOpts po;
	bool grabbed;
	bool closing;      // its role is going or gone: takes no new popups

	bool dead;         // wl_surf_free was called; memory goes away on the next loop pass
	bool configured, has_buffer;
	bool dirty;        // double-buffered state waits for a commit
	bool ack_pending;
	uint32_t serial;
	int cfg_w, cfg_h;  // last configured size
	int pend_w, pend_h;
	int state, pend_state; // toplevel states, -1 = never reported

	double scale, frac;
	int pref_scale;    // wl_surface.preferred_buffer_scale
	Vec(WlOut*) outs;

	struct wl_callback* frame_cb;
	Tmr frame_tmr, trim_tmr;
	bool want_frame, presented;
	double last_frame;

	ShmBuf* bufs[3];
	ShmBuf* attached;
	bool starved;      // a present was dropped because every buffer was busy
	RectI missed;      // damage the compositor has not been given yet
	int w, h, bw, bh;  // what the last commit showed
	uint32_t clear;
	bool opaque;
	VkSurf* vk;
	bool no_vk;
	int vk_fails;
	bool too_big;      // said so

	int cursor;
	bool ti_on;
	RectI ti_rect;
};
typedef Vec(WlSurf*) SurfVec;
extern SurfVec wl_surfs;
#define vec_remove(v, x) \
	do { \
		for (int _j = (v)->n - 1; _j >= 0; _j--) \
			if ((v)->d[_j] == (x)) vec_del(v, _j); \
	} while (0)

#define SCB(s, f, ...) \
	do { \
		if ((s)->cb.f) (s)->cb.f((s)->ud __VA_OPT__(,) __VA_ARGS__); \
	} while (0)

static inline WlSurf* surf_of(struct wl_surface* s) { return s ? wl_surface_get_user_data(s) : NULL; }
static inline WlOut* out_of(struct wl_output* o) { return o ? wl_output_get_user_data(o) : NULL; }
static inline bool rect_empty(RectI r) { return r.w <= 0 || r.h <= 0; }
static inline RectI rect_union(RectI a, RectI b) {
	if (rect_empty(a)) return b;
	if (rect_empty(b)) return a;
	int x = MIN(a.x, b.x), y = MIN(a.y, b.y);
	return (RectI) {x, y, MAX(a.x + a.w, b.x + b.w) - x, MAX(a.y + a.h, b.y + b.h) - y};
}
static inline RectI rect_clip(RectI a, int w, int h) {
	int x = MAX(a.x, 0), y = MAX(a.y, 0);
	int r = MIN(a.x + a.w, w), b = MIN(a.y + a.h, h);
	return r > x && b > y ? (RectI) {x, y, r - x, b - y} : (RectI) {0};
}

// Sealed memfd-backed buffer; NULL on failure. The mapping belongs to the caller.
struct wl_buffer* shm_buffer(int w, int h, int stride, uint32_t fmt, void** px, size_t* size);
enum { WL_TEXT = 4000 };
const char* wl_text_in(const char* s, char* buf, size_t size); // for requests with several texts
const char* wl_text(const char* s, char buf[WL_TEXT]); // user text as a request can carry it; `buf` holds it when it had to be cut
struct wl_region* region_new(const RectI* r, int n);
// Only test programs define this, to shorten the time limits of clipboard transfers; 0 keeps the normal one.
typedef struct { int idle_ms, total_ms, send_ms; } ClipTest;
extern ClipTest clip_test __attribute__((weak, visibility("hidden")));
void surf_input_forget(WlSurf* s); // wl_input.c: drop focus on a dying surface
void surf_cursor_changed(WlSurf* s);
void seat_bind(uint32_t name, uint32_t version);
void seat_gone(void);
void seat_late(void);              // create per-seat objects whose managers have appeared since
uint32_t press_serial(void);       // last button, key or touch press
void ext_bind(void);               // wl_ext.c: a global appeared
void ext_surf_gone(WlSurf* s);
void ext_output_gone(WlOut* o);
void ext_seat_gone(void); // after wlg.seat is NULL
void ext_seat_new(void);
void ext_output_ready(WlOut* o);
