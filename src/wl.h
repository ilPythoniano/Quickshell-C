// wl: Wayland client. Knows nothing about QML; reports everything through callbacks.
#pragma once
#include "render.h"
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

typedef struct WlOut {
	struct wl_output* wl;
	uint32_t global;
	char *name, *description, *make, *model;
	int x, y, w, h;        // logical
	int phys_w, phys_h, mode_w, mode_h, refresh_mhz, scale, transform;
	bool ready;
	bool gone; // being removed: nothing new may start on it
	void* ud;
} WlOut;

typedef struct WlSurf WlSurf;
typedef enum { ROLE_LAYER, ROLE_TOPLEVEL, ROLE_POPUP, ROLE_LOCK } WlRole;
enum { MOD_SHIFT = 0x02000000, MOD_CTRL = 0x04000000, MOD_ALT = 0x08000000, MOD_META = 0x10000000, MOD_KEYPAD = 0x20000000 }; // Qt values
enum { BTN_LEFT_ = 1, BTN_RIGHT_ = 2, BTN_MIDDLE_ = 4, BTN_BACK_ = 8, BTN_FORWARD_ = 16 }; // Qt values

typedef struct {
	void (*configure)(void* ud, int w, int h); // logical size; 0 = choose. Redraw follows
	void (*closed)(void* ud);                  // compositor closed/dismissed it; the role is gone
	void (*frame)(void* ud);                   // ready to draw the frame asked for with wl_surf_request_frame
	void (*scale)(void* ud, double scale);     // fractional
	void (*output)(void* ud, WlOut* o, bool enter);
	void (*pointer_enter)(void* ud, double x, double y);
	void (*pointer_leave)(void* ud);
	void (*pointer_motion)(void* ud, double x, double y, uint32_t time);
	void (*pointer_button)(void* ud, double x, double y, int qt_button, bool down, uint32_t time);
	// Angle in 1/8 degree (120 = one notch), positive = up/left like Qt; pixel deltas for touchpads.
	void (*wheel)(void* ud, double x, double y, double ax, double ay, double px, double py, bool inverted);
	void (*key)(void* ud, int qt_key, uint32_t scancode, const char* text, bool down, bool repeat);
	void (*focus)(void* ud, bool in);          // keyboard focus
	void (*touch)(void* ud, int id, int phase, double x, double y); // 0 down 1 move 2 up 3 cancel
	void (*toplevel_state)(void* ud, bool maximized, bool fullscreen, bool activated, bool resizing);
	void (*lock_state)(void* ud, bool locked); // unused for other roles
	void (*text_input)(void* ud, const char* preedit, const char* commit, int del_before, int del_after);
} WlSurfCb;

typedef enum { EDGE_TOP = 1, EDGE_LEFT = 2, EDGE_RIGHT = 4, EDGE_BOTTOM = 8 } Edge; // Quickshell's Edges values
typedef struct {
	int layer;          // 0 background .. 3 overlay
	const char* ns;
	unsigned anchors;   // Edge bits
	int exclusive_zone;
	int keyboard;       // 0 none 1 exclusive 2 on demand
	int margin_l, margin_r, margin_t, margin_b;
	WlOut* output;      // NULL = compositor's choice
	int w, h;           // 0 when anchored to both sides
} LayerOpts;
typedef struct {
	WlSurf* parent;
	RectI anchor;       // in the parent's surface coordinates
	unsigned edges, gravity; // Edge bits
	unsigned adjust;    // PopupAdjustment: SlideX=1 SlideY=2 FlipX=4 FlipY=8 ResizeX=16 ResizeY=32
	int w, h;
	bool grab;
} PopupOpts;
typedef struct { const char *title, *app_id; int w, h, min_w, min_h, max_w, max_h; WlSurf* parent; } ToplevelOpts;

bool wl_init(void);          // connects and binds globals; adds itself to the loop
struct wl_display* wl_dpy(void);
struct wl_seat* wl_seat_get(void);
uint32_t wl_last_serial(void);
void wl_flush(void);         // call before sleeping
int wl_global(const char* iface, uint32_t* name); // version or 0
struct wl_registry* wl_reg(void);

extern void (*wl_on_output)(WlOut* o, bool added);  // `ready` outputs only
extern void (*wl_on_output_change)(WlOut* o);
int wl_out_count(void);
WlOut* wl_out_at(int i);

WlSurf* wl_surf_layer(const LayerOpts* o, const WlSurfCb* cb, void* ud); // NULL if unsupported
void wl_surf_layer_update(WlSurf* s, const LayerOpts* o); // layer, anchors, zone, margins, keyboard, size
WlSurf* wl_surf_toplevel(const ToplevelOpts* o, const WlSurfCb* cb, void* ud);
void wl_surf_toplevel_update(WlSurf* s, const ToplevelOpts* o);
void wl_surf_set_maximized(WlSurf* s, bool on);
void wl_surf_set_minimized(WlSurf* s);
void wl_surf_set_fullscreen(WlSurf* s, bool on, WlOut* o);
void wl_surf_move(WlSurf* s);
void wl_surf_resize(WlSurf* s, unsigned edges);
WlSurf* wl_surf_popup(const PopupOpts* o, const WlSurfCb* cb, void* ud);
void wl_surf_popup_move(WlSurf* s, const PopupOpts* o);
// Session lock. One WlSurf per output between wl_lock and wl_unlock.
bool wl_lock(void (*state)(void* ud, bool locked), void* ud); // state(false) when refused or finished
void wl_unlock(void);
void wl_lock_settle(void);
WlSurf* wl_surf_lock(WlOut* o, const WlSurfCb* cb, void* ud);
void wl_surf_free(WlSurf* s);

double wl_surf_scale(const WlSurf* s);
void wl_surf_request_frame(WlSurf* s); // throttled by wl_surface.frame
// CPU path: draws the list into a pooled shm buffer (tracks buffer age) and commits. Size in logical px.
// Vulkan is used instead when wl_use_vulkan is set and vk_init succeeded.
extern bool wl_use_vulkan;
void wl_surf_present(WlSurf* s, const DList* cur, const DList* prev, int w, int h, uint32_t clear, bool opaque);
void wl_surf_set_input_region(WlSurf* s, const RectI* r, int n); // n < 0: whole surface
void wl_surf_set_blur_region(WlSurf* s, const RectI* r, int n);  // ext-background-effect; n < 0: none
void wl_surf_set_cursor(WlSurf* s, int qt_cursor_shape);
void wl_surf_text_input(WlSurf* s, bool enabled, RectI cursor);

void wl_clipboard_set(const char* text, bool primary);
void wl_clipboard_get(bool primary, void (*fn)(void* ud, const char* text), void* ud); // NULL when empty
extern void (*wl_on_clipboard)(void);
int wl_modifiers(void); // MOD_* bits
int wl_qt_key(xkb_keysym_t sym);

// Foreign toplevels (wlr-foreign-toplevel-management).
typedef struct WlTop {
	struct zwlr_foreign_toplevel_handle_v1* h;
	char *app_id, *title;
	bool activated, maximized, minimized, fullscreen;
	struct WlTop* parent;
	Vec(WlOut*) outs;
	void* ud;
} WlTop;
typedef enum { TOP_ADDED, TOP_CHANGED, TOP_CLOSED } TopEvent;
void wl_top_start(void (*fn)(WlTop* t, TopEvent e)); // replays existing toplevels
void wl_top_activate(WlTop* t);
void wl_top_close(WlTop* t);
void wl_top_set(WlTop* t, char what, bool on, WlOut* o); // 'm'aximized 'n' minimized 'f'ullscreen
void wl_top_rect(WlTop* t, WlSurf* s, RectI r);

// Screen capture into a Tex. Source: an output or a toplevel.
typedef struct WlCap WlCap;
WlCap* wl_capture(WlOut* o, WlTop* t, bool cursor, bool live, void (*fn)(void* ud, Tex* t), void* ud); // t NULL: failed/ended
void wl_capture_next(WlCap* c); // live: ask for another frame
void wl_capture_free(WlCap* c);

// Idle, inhibitors, grabs, shortcuts. Each returns NULL when the protocol is missing.
typedef struct WlMisc WlMisc;
WlMisc* wl_idle_notify(uint32_t timeout_ms, bool respect_inhibitors, void (*fn)(void* ud, bool idle), void* ud);
WlMisc* wl_idle_inhibit(WlSurf* s);
WlMisc* wl_shortcuts_inhibit(WlSurf* s, void (*fn)(void* ud, bool active), void* ud);
WlMisc* wl_hypr_grab(WlSurf** s, int n, void (*cleared)(void* ud), void* ud);
WlMisc* wl_hypr_shortcut(const char* appid, const char* id, const char* desc, const char* trigger, void (*fn)(void* ud, bool pressed), void* ud);
void wl_misc_free(WlMisc* m);
void wl_hypr_surface(WlSurf* s, double opacity, const RectI* visible, int n); // n < 0: no mask
void wl_top_hypr_address(WlTop* t, void (*fn)(void* ud, uint64_t addr), void* ud); // hyprland-toplevel-mapping
// ext-workspace-v1
typedef struct WlWs { char *id, *name; Vec(uint32_t) coords; bool active, urgent, hidden; unsigned caps; struct WlWsGroup* group; void *h, *ud; } WlWs;
typedef struct WlWsGroup { Vec(WlOut*) outs; unsigned caps; void *h, *ud; } WlWsGroup;
typedef enum { WS_ADDED, WS_CHANGED, WS_REMOVED, WSG_ADDED, WSG_CHANGED, WSG_REMOVED, WS_DONE } WsEvent;
void wl_ws_start(void (*fn)(WlWs* w, WlWsGroup* g, WsEvent e));
void wl_ws_request(WlWs* w, char what, WlWsGroup* g); // 'a'ctivate 'd'eactivate 'r'emove 'g' assign to group
