// wl_ext: foreign toplevels, screen capture, idle, inhibitors, workspaces and the Hyprland protocols.
#include "wl_int.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include <sys/mman.h>

static bool take_str(char** d, const char* s) {
	if (*d && !strcmp(*d, s)) return false;
	free(*d);
	*d = xstrdup(s);
	return true;
}
static bool same_str(const char* a, const char* b) { return !strcmp(a ? a : "", b ? b : ""); }
#define HAS(v, x) \
	({ \
		bool _h = false; \
		for (int _i = 0; _i < (v)->n; _i++) _h |= (v)->d[_i] == (x); \
		_h; \
	})

// ---- foreign toplevels ----------------------------------------------------
typedef struct {
	WlTop t; // first: WlTop* and TopP* are interchangeable
	bool said, dirty;
	WlSurf* rect_surf;
} TopP;
// The same windows as seen by ext-foreign-toplevel-list: the only handles image capture accepts.
typedef struct { struct ext_foreign_toplevel_handle_v1* h; char *app_id, *title; } ExtTop;
typedef struct { struct hyprland_toplevel_window_mapping_handle_v1* h; WlTop* t; void (*fn)(void* ud, uint64_t addr); void* ud; } Addr;

static struct zwlr_foreign_toplevel_manager_v1* top_mgr;
static struct ext_foreign_toplevel_list_v1* ext_list;
static bool top_over;
static void (*top_fn)(WlTop* t, TopEvent e);
static Vec(TopP*) tops; // in the compositor's order
static Vec(ExtTop*) ext_tops;
static Vec(Addr*) addrs;
static void caps_end(WlOut* o, WlTop* t);

static void top_say(TopP* p) {
	if (!p->said || !p->dirty) return;
	p->dirty = false;
	top_fn(&p->t, TOP_CHANGED);
}
static void th_title(void* d, struct zwlr_foreign_toplevel_handle_v1* h, const char* s) { ((TopP*) d)->dirty |= take_str(&((TopP*) d)->t.title, s); }
static void th_app_id(void* d, struct zwlr_foreign_toplevel_handle_v1* h, const char* s) { ((TopP*) d)->dirty |= take_str(&((TopP*) d)->t.app_id, s); }
static void th_enter(void* d, struct zwlr_foreign_toplevel_handle_v1* h, struct wl_output* wo) {
	TopP* p = d;
	WlOut* o = out_of(wo);
	if (!o || HAS(&p->t.outs, o)) return;
	vec_push(&p->t.outs, o);
	p->dirty = true;
}
static void th_leave(void* d, struct zwlr_foreign_toplevel_handle_v1* h, struct wl_output* wo) {
	TopP* p = d;
	WlOut* o = out_of(wo);
	if (!o || !HAS(&p->t.outs, o)) return;
	vec_remove(&p->t.outs, o);
	p->dirty = true;
}
static void th_state(void* d, struct zwlr_foreign_toplevel_handle_v1* h, struct wl_array* a) {
	TopP* p = d;
	unsigned st = 0;
	uint32_t* v;
	wl_array_for_each(v, a) if (*v < 4) st |= 1u << *v;
#define TAKE(f, bit) \
	do { \
		bool on = st >> (bit) & 1; \
		p->dirty |= p->t.f != on; \
		p->t.f = on; \
	} while (0)
	TAKE(maximized, ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED);
	TAKE(minimized, ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED);
	TAKE(activated, ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED);
	TAKE(fullscreen, ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN);
#undef TAKE
}
static void th_done(void* d, struct zwlr_foreign_toplevel_handle_v1* h) {
	TopP* p = d;
	if (p->said) return top_say(p);
	p->said = true;
	p->dirty = false;
	top_fn(&p->t, TOP_ADDED);
}
static void top_free(void* ud) {
	TopP* p = ud;
	free(p->t.app_id);
	free(p->t.title);
	vec_free(&p->t.outs);
	free(p);
}
static void th_closed(void* d, struct zwlr_foreign_toplevel_handle_v1* h) {
	TopP* p = d;
	vec_remove(&tops, p);
	for (int i = addrs.n - 1; i >= 0; i--) {
		Addr* a = addrs.d[i];
		if (a->t != &p->t) continue;
		hyprland_toplevel_window_mapping_handle_v1_destroy(a->h);
		free(a);
		vec_del(&addrs, i);
	}
	p->t.h = NULL; // requests made from the callbacks below are ignored
	caps_end(NULL, &p->t);
	zwlr_foreign_toplevel_handle_v1_destroy(h);
	for (int i = 0; i < tops.n; i++)
		if (tops.d[i]->t.parent == &p->t) {
			tops.d[i]->t.parent = NULL;
			tops.d[i]->dirty = true;
			top_say(tops.d[i]);
		}
	if (p->said) top_fn(&p->t, TOP_CLOSED);
	loop_defer(top_free, p);
}
static void th_parent(void* d, struct zwlr_foreign_toplevel_handle_v1* h, struct zwlr_foreign_toplevel_handle_v1* parent) {
	TopP* p = d;
	WlTop* n = parent ? zwlr_foreign_toplevel_handle_v1_get_user_data(parent) : NULL;
	p->dirty |= n != p->t.parent;
	p->t.parent = n;
}
static const struct zwlr_foreign_toplevel_handle_v1_listener th_l = {th_title, th_app_id, th_enter, th_leave, th_state, th_done, th_closed, th_parent};
static void tm_toplevel(void* d, struct zwlr_foreign_toplevel_manager_v1* m, struct zwlr_foreign_toplevel_handle_v1* h) {
	TopP* p = xcalloc(1, sizeof *p);
	p->t.h = h;
	vec_push(&tops, p);
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &th_l, p);
}
static void tm_finished(void* d, struct zwlr_foreign_toplevel_manager_v1* m) {
	zwlr_foreign_toplevel_manager_v1_destroy(m);
	top_mgr = NULL;
	top_over = true;
}
static const struct zwlr_foreign_toplevel_manager_v1_listener tm_l = {tm_toplevel, tm_finished};

static void eh_closed(void* d, struct ext_foreign_toplevel_handle_v1* h) {
	ExtTop* x = d;
	vec_remove(&ext_tops, x);
	ext_foreign_toplevel_handle_v1_destroy(h);
	free(x->app_id);
	free(x->title);
	free(x);
}
static void eh_done(void* d, struct ext_foreign_toplevel_handle_v1* h) {}
static void eh_title(void* d, struct ext_foreign_toplevel_handle_v1* h, const char* s) { take_str(&((ExtTop*) d)->title, s); }
static void eh_app_id(void* d, struct ext_foreign_toplevel_handle_v1* h, const char* s) { take_str(&((ExtTop*) d)->app_id, s); }
static void eh_ident(void* d, struct ext_foreign_toplevel_handle_v1* h, const char* s) {}
static const struct ext_foreign_toplevel_handle_v1_listener eh_l = {eh_closed, eh_done, eh_title, eh_app_id, eh_ident};
static void el_toplevel(void* d, struct ext_foreign_toplevel_list_v1* l, struct ext_foreign_toplevel_handle_v1* h) {
	ExtTop* x = xcalloc(1, sizeof *x);
	x->h = h;
	vec_push(&ext_tops, x);
	ext_foreign_toplevel_handle_v1_add_listener(h, &eh_l, x);
}
static void el_finished(void* d, struct ext_foreign_toplevel_list_v1* l) {
	ext_foreign_toplevel_list_v1_destroy(l);
	ext_list = NULL;
}
static const struct ext_foreign_toplevel_list_v1_listener el_l = {el_toplevel, el_finished};

static bool export_ok(void) {
	return wlg.hypr_export && hyprland_toplevel_export_manager_v1_get_version(wlg.hypr_export)
		>= HYPRLAND_TOPLEVEL_EXPORT_MANAGER_V1_CAPTURE_TOPLEVEL_WITH_WLR_TOPLEVEL_HANDLE_SINCE_VERSION;
}
static void tops_bind(void) {
	uint32_t name;
	int v = top_fn && !top_mgr && !top_over ? wl_global("zwlr_foreign_toplevel_manager_v1", &name) : 0;
	if (!v) return;
	top_mgr = wl_registry_bind(wlg.reg, name, &zwlr_foreign_toplevel_manager_v1_interface, (uint32_t) MIN(v, 3));
	zwlr_foreign_toplevel_manager_v1_add_listener(top_mgr, &tm_l, NULL);
	// Bound together so both lists come in the same order; see ext_match.
	if (export_ok() || !wlg.icc || !wlg.icc_top || !wl_global("ext_foreign_toplevel_list_v1", &name)) return;
	ext_list = wl_registry_bind(wlg.reg, name, &ext_foreign_toplevel_list_v1_interface, 1);
	ext_foreign_toplevel_list_v1_add_listener(ext_list, &el_l, NULL);
}
void wl_top_start(void (*fn)(WlTop* t, TopEvent e)) {
	top_fn = fn;
	for (int i = 0; i < tops.n; i++)
		if (tops.d[i]->said) fn(&tops.d[i]->t, TOP_ADDED);
	tops_bind();
}
void wl_top_activate(WlTop* t) {
	if (t && t->h && wlg.seat) zwlr_foreign_toplevel_handle_v1_activate(t->h, wlg.seat);
}
void wl_top_close(WlTop* t) {
	if (t && t->h) zwlr_foreign_toplevel_handle_v1_close(t->h);
}
void wl_top_set(WlTop* t, char what, bool on, WlOut* o) {
	if (!t || !t->h) return;
	if (what == 'm') (on ? zwlr_foreign_toplevel_handle_v1_set_maximized : zwlr_foreign_toplevel_handle_v1_unset_maximized)(t->h);
	else if (what == 'n') (on ? zwlr_foreign_toplevel_handle_v1_set_minimized : zwlr_foreign_toplevel_handle_v1_unset_minimized)(t->h);
	else if (what == 'f' && zwlr_foreign_toplevel_handle_v1_get_version(t->h) >= ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_SET_FULLSCREEN_SINCE_VERSION) {
		if (on) zwlr_foreign_toplevel_handle_v1_set_fullscreen(t->h, o ? o->wl : NULL);
		else zwlr_foreign_toplevel_handle_v1_unset_fullscreen(t->h);
	}
}
void wl_top_rect(WlTop* t, WlSurf* s, RectI r) { // s NULL: forget the rectangle
	TopP* p = (TopP*) t;
	if (!t || !t->h || (s && s->dead)) return;
	if (!s) r = (RectI) {0};
	WlSurf* on = s ? s : p->rect_surf;
	p->rect_surf = s;
	if (on) zwlr_foreign_toplevel_handle_v1_set_rectangle(t->h, on->wl, r.x, r.y, MAX(r.w, 0), MAX(r.h, 0)); // negative is a protocol error
}

static void addr_end(Addr* a, uint64_t v) {
	vec_remove(&addrs, a);
	hyprland_toplevel_window_mapping_handle_v1_destroy(a->h);
	a->fn(a->ud, v);
	free(a);
}
static void ad_address(void* d, struct hyprland_toplevel_window_mapping_handle_v1* h, uint32_t hi, uint32_t lo) { addr_end(d, (uint64_t) hi << 32 | lo); }
static void ad_failed(void* d, struct hyprland_toplevel_window_mapping_handle_v1* h) { addr_end(d, 0); }
static const struct hyprland_toplevel_window_mapping_handle_v1_listener ad_l = {ad_address, ad_failed};
void wl_top_hypr_address(WlTop* t, void (*fn)(void* ud, uint64_t addr), void* ud) { // 0 = unknown to the compositor
	if (!t || !t->h || !wlg.hypr_mapping) return;
	Addr* a = xcalloc(1, sizeof *a);
	*a = (Addr) {hyprland_toplevel_mapping_manager_v1_get_window_for_toplevel_wlr(wlg.hypr_mapping, t->h), t, fn, ud};
	hyprland_toplevel_window_mapping_handle_v1_add_listener(a->h, &ad_l, a);
	vec_push(&addrs, a);
}

// ---- screen capture -------------------------------------------------------
// Shifts of each channel in a little-endian pixel; a < 0 = no alpha. Earlier entries are preferred.
typedef struct { uint32_t shm; int8_t bytes, bits, r, g, b, a; } Fmt;
static const Fmt fmts[] = {
	{WL_SHM_FORMAT_ARGB8888, 4, 8, 16, 8, 0, 24}, {WL_SHM_FORMAT_XRGB8888, 4, 8, 16, 8, 0, -1},
	{WL_SHM_FORMAT_ABGR8888, 4, 8, 0, 8, 16, 24}, {WL_SHM_FORMAT_XBGR8888, 4, 8, 0, 8, 16, -1},
	{WL_SHM_FORMAT_RGBA8888, 4, 8, 24, 16, 8, 0}, {WL_SHM_FORMAT_RGBX8888, 4, 8, 24, 16, 8, -1},
	{WL_SHM_FORMAT_BGRA8888, 4, 8, 8, 16, 24, 0}, {WL_SHM_FORMAT_BGRX8888, 4, 8, 8, 16, 24, -1},
	{WL_SHM_FORMAT_ARGB2101010, 4, 10, 20, 10, 0, 30}, {WL_SHM_FORMAT_XRGB2101010, 4, 10, 20, 10, 0, -1},
	{WL_SHM_FORMAT_ABGR2101010, 4, 10, 0, 10, 20, 30}, {WL_SHM_FORMAT_XBGR2101010, 4, 10, 0, 10, 20, -1},
	{WL_SHM_FORMAT_RGB888, 3, 8, 16, 8, 0, -1}, {WL_SHM_FORMAT_BGR888, 3, 8, 0, 8, 16, -1},
};
static const Fmt* fmt_find(uint32_t shm) {
	for (int i = 0; i < LEN(fmts); i++)
		if (fmts[i].shm == shm) return &fmts[i];
	return NULL;
}

typedef struct { int w, h, stride; const Fmt* f; } CapBuf;
typedef enum { CAP_ICC, CAP_WLR, CAP_HYPR } CapKind;
struct WlCap {
	CapKind kind;
	WlOut* o;
	WlTop* t;
	bool cursor, live;
	void (*fn)(void* ud, Tex* t);
	void* ud;
	bool dead;   // freed by the owner; memory goes away on the next loop pass
	bool ended;  // reported NULL
	bool busy;   // a frame was asked for and has not been delivered
	bool ready;  // ICC: constraints are complete
	bool stale;  // the buffer does not hold the previous frame
	bool have;   // at least one frame delivered
	CapBuf want, buf;
	struct wl_buffer* wl;
	uint8_t* px;
	size_t size;
	uint32_t transform;
	bool y_invert;
	RectI damage;
	Tex* tex;
	struct wl_callback* sync;
	struct ext_image_copy_capture_session_v1* sess;
	void* frame; // the kind's frame object
};
static Vec(WlCap*) caps;

static void frame_drop(WlCap* c) {
	if (!c->frame) return;
	if (c->kind == CAP_ICC) ext_image_copy_capture_frame_v1_destroy(c->frame);
	else if (c->kind == CAP_WLR) zwlr_screencopy_frame_v1_destroy(c->frame);
	else hyprland_toplevel_export_frame_v1_destroy(c->frame);
	c->frame = NULL;
}
static void cap_buf_drop(WlCap* c) {
	if (!c->wl) return;
	wl_buffer_destroy(c->wl);
	munmap(c->px, c->size);
	c->wl = NULL;
}
static void cap_stop(WlCap* c) {
	c->ended = true;
	frame_drop(c);
	if (c->sess) ext_image_copy_capture_session_v1_destroy(c->sess);
	if (c->sync) wl_callback_destroy(c->sync);
	c->sess = NULL;
	c->sync = NULL;
	cap_buf_drop(c);
}
static void cap_fail(void* ud) {
	WlCap* c = ud;
	if (c->ended) return;
	cap_stop(c);
	c->fn(c->ud, NULL);
}
static void caps_end(WlOut* o, WlTop* t) {
	for (int i = 0; i < caps.n; i++) {
		WlCap* c = caps.d[i];
		if (c->ended || !((o && c->o == o) || (t && c->t == t))) continue;
		cap_fail(c);
		i = -1; // the callback may have changed the list
	}
}

static inline uint32_t px_get(const uint8_t* p, const Fmt* f, bool opaque) {
	uint32_t v = p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16;
	if (f->bytes == 4) v |= (uint32_t) p[3] << 24;
	int drop = f->bits - 8;
	uint32_t a = opaque ? 255 : f->bits == 8 ? v >> f->a & 255 : (v >> f->a & 3) * 85;
	return a << 24 | (v >> (f->r + drop) & 255) << 16 | (v >> (f->g + drop) & 255) << 8 | (v >> (f->b + drop) & 255);
}
// Copies the captured buffer into the texture, turned upright.
static bool cap_copy(WlCap* c) {
	const CapBuf* b = &c->buf;
	unsigned tr = c->transform & 7;
	int w = tr & 1 ? b->h : b->w, h = tr & 1 ? b->w : b->h;
	bool opaque = c->o || b->f->a < 0;
	RectI d = rect_clip(c->damage, w, h);
	if (!c->tex || c->tex->w != w || c->tex->h != h) {
		tex_unref(c->tex);
		c->tex = tex_new(w, h, TEX_ARGB);
		if (!c->tex) return false;
		d = (RectI) {0, 0, w, h};
	}
	if (tr || c->y_invert) d = (RectI) {0, 0, w, h};
	c->tex->opaque = opaque;
	c->tex->gen++;
	// Buffer position of the upright pixel (x, y): o + x * dx + y * dy.
	int ox = 0, oy = 0, xx = 1, xy = 0, yx = 0, yy = 1;
	switch (tr & 3) { // the content was turned counter-clockwise by this many quarters
	case 1: oy = w - 1, xx = 0, xy = -1, yx = 1, yy = 0; break;
	case 2: ox = w - 1, oy = h - 1, xx = -1, yy = -1; break;
	case 3: ox = h - 1, xx = 0, xy = 1, yx = -1, yy = 0; break;
	}
	if (tr & 4) ox += (w - 1) * xx, oy += (w - 1) * xy, xx = -xx, xy = -xy;
	if (c->y_invert) oy = b->h - 1 - oy, xy = -xy, yy = -yy;
	ptrdiff_t step = xx * b->f->bytes + (ptrdiff_t) xy * b->stride;
	bool plain = step == 4 && b->f->bits == 8 && b->f->r == 16;
	for (int y = d.y; y < d.y + d.h; y++) {
		const uint8_t* s = c->px + (ptrdiff_t) (oy + y * yy + d.x * xy) * b->stride + (ptrdiff_t) (ox + y * yx + d.x * xx) * b->f->bytes;
		uint32_t* o = (uint32_t*) (c->tex->px + (size_t) y * (size_t) c->tex->stride) + d.x;
		if (plain) {
			memcpy(o, s, (size_t) d.w * 4);
			if (opaque)
				for (int x = 0; x < d.w; x++) o[x] |= 0xff000000u;
		} else
			for (int x = 0; x < d.w; x++, s += step) o[x] = px_get(s, b->f, opaque);
	}
	return true;
}
static void cap_ready(WlCap* c) {
	frame_drop(c);
	c->busy = false;
	c->stale = false;
	if (!cap_copy(c)) return cap_fail(c);
	c->damage = (RectI) {0};
	c->have = true;
	c->fn(c->ud, c->tex);
}
static bool cap_buffer(WlCap* c) { // makes c->wl fit c->want
	const CapBuf* n = &c->want;
	if (!n->f || n->w <= 0 || n->h <= 0 || n->w > 16384 || n->h > 16384 || n->stride < n->w * n->f->bytes) {
		warn("screen capture: no usable buffer format");
		return false;
	}
	if (c->wl && !memcmp(n, &c->buf, sizeof *n)) return true;
	cap_buf_drop(c);
	void* px;
	c->wl = shm_buffer(n->w, n->h, n->stride, n->f->shm, &px, &c->size);
	if (!c->wl) return false;
	c->px = px;
	c->buf = *n;
	c->stale = true;
	return true;
}

// ext-image-copy-capture. A session describes its buffers up front and reports every change.
static void icc_go(WlCap* c);
static void icc_change(WlCap* c) { // the compositor describes everything anew
	if (c->ready) c->want = (CapBuf) {0};
	c->ready = false;
}
static void ic_transform(void* d, struct ext_image_copy_capture_frame_v1* f, uint32_t t) { ((WlCap*) d)->transform = t; }
static void ic_damage(void* d, struct ext_image_copy_capture_frame_v1* f, int32_t x, int32_t y, int32_t w, int32_t h) {
	WlCap* c = d;
	c->damage = rect_union(c->damage, rect_clip((RectI) {x, y, w, h}, c->buf.w, c->buf.h));
}
static void ic_time(void* d, struct ext_image_copy_capture_frame_v1* f, uint32_t hi, uint32_t lo, uint32_t ns) {}
static void ic_ready(void* d, struct ext_image_copy_capture_frame_v1* f) {
	WlCap* c = d;
	if (c->stale) c->damage = (RectI) {0, 0, c->buf.w, c->buf.h};
	cap_ready(c);
}
static void ic_failed(void* d, struct ext_image_copy_capture_frame_v1* f, uint32_t why) {
	WlCap* c = d;
	frame_drop(c);
	c->stale = true;
	if (why == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED) return; // the session says so too
	if (why != EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS) return cap_fail(c);
	// New constraints either overtook this frame or are still on their way.
	if (c->ready && memcmp(&c->want, &c->buf, sizeof c->buf)) icc_go(c);
	else icc_change(c);
}
static const struct ext_image_copy_capture_frame_v1_listener ic_l = {ic_transform, ic_damage, ic_time, ic_ready, ic_failed};
static void icc_go(WlCap* c) {
	if (!cap_buffer(c)) return loop_defer(cap_fail, c);
	c->frame = ext_image_copy_capture_session_v1_create_frame(c->sess);
	ext_image_copy_capture_frame_v1_add_listener(c->frame, &ic_l, c);
	ext_image_copy_capture_frame_v1_attach_buffer(c->frame, c->wl);
	// Between frames nobody writes to the buffer, so only a new one needs filling.
	if (c->stale) ext_image_copy_capture_frame_v1_damage_buffer(c->frame, 0, 0, c->buf.w, c->buf.h);
	ext_image_copy_capture_frame_v1_capture(c->frame);
}
static void is_size(void* d, struct ext_image_copy_capture_session_v1* s, uint32_t w, uint32_t h) {
	WlCap* c = d;
	icc_change(c);
	c->want.w = (int) MIN(w, 65535u);
	c->want.h = (int) MIN(h, 65535u);
}
static void is_shm(void* d, struct ext_image_copy_capture_session_v1* s, uint32_t shm) {
	WlCap* c = d;
	icc_change(c);
	const Fmt* f = fmt_find(shm);
	if (f && (!c->want.f || f < c->want.f)) c->want.f = f;
}
static void is_dev(void* d, struct ext_image_copy_capture_session_v1* s, struct wl_array* dev) { icc_change(d); }
static void is_dma(void* d, struct ext_image_copy_capture_session_v1* s, uint32_t f, struct wl_array* mods) { icc_change(d); }
static void is_done(void* d, struct ext_image_copy_capture_session_v1* s) {
	WlCap* c = d;
	c->ready = true;
	if (c->want.f) c->want.stride = (c->want.w * c->want.f->bytes + 3) & ~3;
	if (c->busy && !c->frame) icc_go(c);
}
static void is_stopped(void* d, struct ext_image_copy_capture_session_v1* s) { cap_fail(d); }
static const struct ext_image_copy_capture_session_v1_listener is_l = {is_size, is_shm, is_dev, is_dma, is_done, is_stopped};
static void icc_open(WlCap* c, struct ext_image_capture_source_v1* src) {
	c->sess = ext_image_copy_capture_manager_v1_create_session(wlg.icc, src, c->cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
	ext_image_copy_capture_session_v1_add_listener(c->sess, &is_l, c);
	ext_image_capture_source_v1_destroy(src);
}
// No protocol relates the two kinds of toplevel handles: match by app id and title, and by position among equals.
static ExtTop* ext_match(const WlTop* t) {
	int nth = 0;
	for (int i = 0; i < tops.n && &tops.d[i]->t != t; i++) {
		const WlTop* o = &tops.d[i]->t;
		nth += same_str(o->app_id, t->app_id) && same_str(o->title, t->title);
	}
	for (int i = 0; i < ext_tops.n; i++) {
		ExtTop* x = ext_tops.d[i];
		if (same_str(x->app_id, t->app_id) && same_str(x->title, t->title) && nth-- == 0) return x;
	}
	return NULL;
}
static bool icc_top_open(WlCap* c) {
	ExtTop* x = ext_match(c->t);
	if (x) icc_open(c, ext_foreign_toplevel_image_capture_source_manager_v1_create_source(wlg.icc_top, x->h));
	return x;
}
static void sync_done(void* d, struct wl_callback* cb, uint32_t t) {
	WlCap* c = d;
	wl_callback_destroy(cb);
	c->sync = NULL;
	if (!icc_top_open(c)) cap_fail(c);
}
static const struct wl_callback_listener sync_l = {sync_done};

// wlr-screencopy and hyprland-toplevel-export: one object per frame, with the same events.
static void f_offer(WlCap* c, uint32_t fmt, uint32_t w, uint32_t h, uint32_t stride) {
	const Fmt* f = fmt_find(fmt);
	if (!f || (c->want.f && c->want.f <= f)) return;
	c->want = (CapBuf) {(int) MIN(w, 65535u), (int) MIN(h, 65535u), (int) MIN(stride, 1u << 20), f};
}
static void f_copy(WlCap* c) {
	if (!cap_buffer(c)) return cap_fail(c);
	// Live views wait for damage, so a still screen costs nothing.
	bool wait = c->live && c->have;
	if (c->kind == CAP_HYPR) hyprland_toplevel_export_frame_v1_copy(c->frame, c->wl, !wait);
	else if (wait && zwlr_screencopy_frame_v1_get_version(c->frame) >= ZWLR_SCREENCOPY_FRAME_V1_COPY_WITH_DAMAGE_SINCE_VERSION)
		zwlr_screencopy_frame_v1_copy_with_damage(c->frame, c->wl);
	else zwlr_screencopy_frame_v1_copy(c->frame, c->wl);
}
static void f_ready(WlCap* c) {
	c->transform = c->o ? (uint32_t) c->o->transform : 0;
	c->damage = (RectI) {0, 0, INT32_MAX, INT32_MAX};
	cap_ready(c);
}
static void sc_buffer(void* d, struct zwlr_screencopy_frame_v1* f, uint32_t fmt, uint32_t w, uint32_t h, uint32_t stride) {
	f_offer(d, fmt, w, h, stride);
	if (zwlr_screencopy_frame_v1_get_version(f) < ZWLR_SCREENCOPY_FRAME_V1_BUFFER_DONE_SINCE_VERSION) f_copy(d);
}
static void sc_flags(void* d, struct zwlr_screencopy_frame_v1* f, uint32_t v) { ((WlCap*) d)->y_invert = v & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT; }
static void sc_ready(void* d, struct zwlr_screencopy_frame_v1* f, uint32_t hi, uint32_t lo, uint32_t ns) { f_ready(d); }
static void sc_failed(void* d, struct zwlr_screencopy_frame_v1* f) { cap_fail(d); }
static void sc_damage(void* d, struct zwlr_screencopy_frame_v1* f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {}
static void sc_dmabuf(void* d, struct zwlr_screencopy_frame_v1* f, uint32_t fmt, uint32_t w, uint32_t h) {}
static void sc_done(void* d, struct zwlr_screencopy_frame_v1* f) { f_copy(d); }
static const struct zwlr_screencopy_frame_v1_listener sc_l = {sc_buffer, sc_flags, sc_ready, sc_failed, sc_damage, sc_dmabuf, sc_done};
static void he_buffer(void* d, struct hyprland_toplevel_export_frame_v1* f, uint32_t fmt, uint32_t w, uint32_t h, uint32_t stride) { f_offer(d, fmt, w, h, stride); }
static void he_damage(void* d, struct hyprland_toplevel_export_frame_v1* f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {}
static void he_flags(void* d, struct hyprland_toplevel_export_frame_v1* f, uint32_t v) { ((WlCap*) d)->y_invert = v & HYPRLAND_TOPLEVEL_EXPORT_FRAME_V1_FLAGS_Y_INVERT; }
static void he_ready(void* d, struct hyprland_toplevel_export_frame_v1* f, uint32_t hi, uint32_t lo, uint32_t ns) { f_ready(d); }
static void he_failed(void* d, struct hyprland_toplevel_export_frame_v1* f) { cap_fail(d); }
static void he_dmabuf(void* d, struct hyprland_toplevel_export_frame_v1* f, uint32_t fmt, uint32_t w, uint32_t h) {}
static void he_done(void* d, struct hyprland_toplevel_export_frame_v1* f) { f_copy(d); }
static const struct hyprland_toplevel_export_frame_v1_listener he_l = {he_buffer, he_damage, he_flags, he_ready, he_failed, he_dmabuf, he_done};

void wl_capture_next(WlCap* c) {
	if (!c || c->ended || c->busy || (c->o ? c->o->gone : !c->t->h)) return;
	c->busy = true;
	if (c->kind == CAP_ICC) {
		if (c->ready) icc_go(c); // otherwise is_done does
		return;
	}
	c->want = (CapBuf) {0};
	c->y_invert = false;
	if (c->kind == CAP_WLR) {
		c->frame = zwlr_screencopy_manager_v1_capture_output(wlg.screencopy, c->cursor, c->o->wl);
		zwlr_screencopy_frame_v1_add_listener(c->frame, &sc_l, c);
	} else {
		c->frame = hyprland_toplevel_export_manager_v1_capture_toplevel_with_wlr_toplevel_handle(wlg.hypr_export, c->cursor, c->t->h);
		hyprland_toplevel_export_frame_v1_add_listener(c->frame, &he_l, c);
	}
}
WlCap* wl_capture(WlOut* o, WlTop* t, bool cursor, bool live, void (*fn)(void* ud, Tex* t), void* ud) {
	CapKind k;
	if (o ? !o->wl || o->gone : !t || !t->h) return NULL;
	if (o && wlg.icc && wlg.icc_out) k = CAP_ICC;
	else if (o && wlg.screencopy) k = CAP_WLR;
	else if (!o && export_ok()) k = CAP_HYPR; // names the window exactly, unlike ext_match
	else if (!o && wlg.icc && wlg.icc_top && ext_list) k = CAP_ICC;
	else return NULL;
	WlCap* c = xcalloc(1, sizeof *c);
	*c = (WlCap) {.kind = k, .o = o, .t = o ? NULL : t, .cursor = cursor, .live = live, .fn = fn, .ud = ud};
	vec_push(&caps, c);
	if (k == CAP_ICC && o) icc_open(c, ext_output_image_capture_source_manager_v1_create_source(wlg.icc_out, o->wl));
	else if (k == CAP_ICC && !icc_top_open(c)) { // the other list may lag behind by a few events
		c->sync = wl_display_sync(wlg.dpy);
		wl_callback_add_listener(c->sync, &sync_l, c);
	}
	wl_capture_next(c);
	return c;
}
void wl_capture_free(WlCap* c) {
	if (!c || c->dead) return;
	c->dead = true;
	cap_stop(c);
	vec_remove(&caps, c);
	tex_unref(c->tex);
	c->tex = NULL;
	loop_defer_cancel(cap_fail, c);
	loop_defer(free, c); // the caller may be one of our handlers
}

// ---- idle, inhibitors, grabs, shortcuts -----------------------------------
typedef enum { M_IDLE, M_IDLE_INHIBIT, M_KEYS, M_GRAB, M_SHORTCUT } MiscKind;
struct WlMisc {
	MiscKind kind;
	bool dead, active;
	void* obj;
	WlSurf* s;
	SurfVec grab;
	uint32_t ms;  // idle: what was asked for
	bool respect;
	union {
		void (*flag)(void* ud, bool on);
		void (*plain)(void* ud);
	} fn;
	void* ud;
};
typedef Vec(WlMisc*) MiscVec;
static MiscVec miscs;

static WlMisc* misc_new(MiscKind k, void* obj, void* ud) {
	WlMisc* m = xcalloc(1, sizeof *m);
	m->kind = k;
	m->obj = obj;
	m->ud = ud;
	vec_push(&miscs, m);
	return m;
}
static void misc_flag(WlMisc* m, bool on) {
	if (m->dead || m->active == on) return;
	m->active = on;
	if (m->fn.flag) m->fn.flag(m->ud, on);
}

static void id_idled(void* d, struct ext_idle_notification_v1* n) { misc_flag(d, true); }
static void id_resumed(void* d, struct ext_idle_notification_v1* n) { misc_flag(d, false); }
static const struct ext_idle_notification_v1_listener id_l = {id_idled, id_resumed};
static void idle_ask(WlMisc* m) { // without a seat it waits for the next one
	if (!wlg.seat || m->obj) return;
	struct ext_idle_notification_v1* n = m->respect ? ext_idle_notifier_v1_get_idle_notification(wlg.idle, m->ms, wlg.seat)
		: ext_idle_notifier_v1_get_input_idle_notification(wlg.idle, m->ms, wlg.seat);
	ext_idle_notification_v1_add_listener(n, &id_l, m);
	m->obj = n;
}
WlMisc* wl_idle_notify(uint32_t ms, bool respect, void (*fn)(void* ud, bool idle), void* ud) {
	if (!wlg.idle) return NULL;
	if (!respect && ext_idle_notifier_v1_get_version(wlg.idle) < EXT_IDLE_NOTIFIER_V1_GET_INPUT_IDLE_NOTIFICATION_SINCE_VERSION) {
		warn("the compositor cannot ignore idle inhibitors: ext_idle_notifier_v1 version 2 is missing");
		respect = true;
	}
	WlMisc* m = misc_new(M_IDLE, NULL, ud);
	m->fn.flag = fn;
	m->ms = ms;
	m->respect = respect;
	idle_ask(m);
	return m;
}
WlMisc* wl_idle_inhibit(WlSurf* s) {
	if (!s || s->dead || !wlg.idle_inhibit) return NULL;
	WlMisc* m = misc_new(M_IDLE_INHIBIT, zwp_idle_inhibit_manager_v1_create_inhibitor(wlg.idle_inhibit, s->wl), NULL);
	m->s = s;
	return m;
}

// A second inhibitor on one surface is a protocol error, so its users share the object kept in WlSurf.
static void keys_report(WlMisc* m) { misc_flag(m, m->s && m->s->sc_active); }
static void keys_late(void* ud) { keys_report(container_of(ud, WlMisc, active)); }
static void keys_set(WlSurf* s, bool on) {
	s->sc_active = on;
	MiscVec v = {0};
	for (int i = 0; i < miscs.n; i++)
		if (miscs.d[i]->kind == M_KEYS && miscs.d[i]->s == s) vec_push(&v, miscs.d[i]);
	for (int i = 0; i < v.n; i++) keys_report(v.d[i]); // freed ones stay readable, `dead`
	vec_free(&v);
}
static void ki_active(void* d, struct zwp_keyboard_shortcuts_inhibitor_v1* k) { keys_set(d, true); }
static void ki_inactive(void* d, struct zwp_keyboard_shortcuts_inhibitor_v1* k) { keys_set(d, false); }
static const struct zwp_keyboard_shortcuts_inhibitor_v1_listener ki_l = {ki_active, ki_inactive};
static void keys_drop(WlSurf* s) {
	if (s->sc_inhibit) zwp_keyboard_shortcuts_inhibitor_v1_destroy(s->sc_inhibit);
	s->sc_inhibit = NULL;
	s->sc_active = false;
	s->sc_refs = 0;
}
static void keys_ask(WlSurf* s) {
	if (!wlg.seat || !wlg.sc_inhibit || !s->sc_refs || s->sc_inhibit) return;
	s->sc_inhibit = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(wlg.sc_inhibit, s->wl, wlg.seat);
	zwp_keyboard_shortcuts_inhibitor_v1_add_listener(s->sc_inhibit, &ki_l, s);
}
WlMisc* wl_shortcuts_inhibit(WlSurf* s, void (*fn)(void* ud, bool active), void* ud) {
	if (!s || s->dead || !wlg.sc_inhibit) return NULL;
	s->sc_refs++;
	keys_ask(s);
	WlMisc* m = misc_new(M_KEYS, NULL, ud);
	m->fn.flag = fn;
	m->s = s;
	if (s->sc_active) loop_defer(keys_late, &m->active);
	return m;
}

// Both belong to a seat. Their objects go with it and are made again for the next; until then they are off.
void ext_seat_gone(void) {
	MiscVec v = {0};
	for (int i = 0; i < miscs.n; i++) {
		WlMisc* m = miscs.d[i];
		if (m->kind == M_IDLE && m->obj) {
			ext_idle_notification_v1_destroy(m->obj);
			m->obj = NULL;
		} else if (m->kind != M_KEYS) continue;
		if (m->kind == M_KEYS && m->s) {
			if (m->s->sc_inhibit) zwp_keyboard_shortcuts_inhibitor_v1_destroy(m->s->sc_inhibit);
			m->s->sc_inhibit = NULL;
			m->s->sc_active = false;
		}
		vec_push(&v, m);
	}
	for (int i = 0; i < v.n; i++) misc_flag(v.d[i], false); // freed ones stay readable, `dead`
	vec_free(&v);
}
void ext_seat_new(void) {
	for (int i = 0; i < miscs.n; i++) {
		if (miscs.d[i]->kind == M_IDLE) idle_ask(miscs.d[i]);
		else if (miscs.d[i]->kind == M_KEYS && miscs.d[i]->s) keys_ask(miscs.d[i]->s);
	}
}

static void gr_cleared(void* d, struct hyprland_focus_grab_v1* g) {
	WlMisc* m = d;
	m->active = false;
	if (m->fn.plain) m->fn.plain(m->ud);
}
static const struct hyprland_focus_grab_v1_listener gr_l = {gr_cleared};
WlMisc* wl_hypr_grab(WlSurf** s, int n, void (*cleared)(void* ud), void* ud) {
	SurfVec v = {0};
	for (int i = 0; i < n && wlg.hypr_grab; i++)
		if (s[i] && !s[i]->dead) vec_push(&v, s[i]);
	if (!v.n) return NULL;
	struct hyprland_focus_grab_v1* g = hyprland_focus_grab_manager_v1_create_grab(wlg.hypr_grab);
	WlMisc* m = misc_new(M_GRAB, g, ud);
	m->fn.plain = cleared;
	m->grab = v;
	m->active = true;
	hyprland_focus_grab_v1_add_listener(g, &gr_l, m);
	for (int i = 0; i < v.n; i++) hyprland_focus_grab_v1_add_surface(g, v.d[i]->wl);
	hyprland_focus_grab_v1_commit(g);
	return m;
}

static void gs_pressed(void* d, struct hyprland_global_shortcut_v1* s, uint32_t hi, uint32_t lo, uint32_t ns) { misc_flag(d, true); }
static void gs_released(void* d, struct hyprland_global_shortcut_v1* s, uint32_t hi, uint32_t lo, uint32_t ns) { misc_flag(d, false); }
static const struct hyprland_global_shortcut_v1_listener gs_l = {gs_pressed, gs_released};
WlMisc* wl_hypr_shortcut(const char* appid, const char* id, const char* desc, const char* trigger, void (*fn)(void* ud, bool pressed), void* ud) {
	if (!wlg.hypr_shortcuts) return NULL;
	char b[4][960]; // together they have to fit into one message
	struct hyprland_global_shortcut_v1* s = hyprland_global_shortcuts_manager_v1_register_shortcut(wlg.hypr_shortcuts, wl_text_in(id, b[0], sizeof b[0]),
		wl_text_in(appid, b[1], sizeof b[1]), wl_text_in(desc ? desc : "", b[2], sizeof b[2]), wl_text_in(trigger ? trigger : "", b[3], sizeof b[3]));
	WlMisc* m = misc_new(M_SHORTCUT, s, ud);
	m->fn.flag = fn;
	hyprland_global_shortcut_v1_add_listener(s, &gs_l, m);
	return m;
}

void wl_misc_free(WlMisc* m) {
	if (!m || m->dead) return;
	m->dead = true;
	if (m->kind == M_KEYS && m->s && --m->s->sc_refs == 0) keys_drop(m->s);
	if (m->obj) switch (m->kind) {
		case M_IDLE: ext_idle_notification_v1_destroy(m->obj); break;
		case M_IDLE_INHIBIT: zwp_idle_inhibitor_v1_destroy(m->obj); break;
		case M_GRAB: hyprland_focus_grab_v1_destroy(m->obj); break;
		case M_SHORTCUT: hyprland_global_shortcut_v1_destroy(m->obj); break;
		case M_KEYS: break;
	}
	vec_free(&m->grab);
	vec_remove(&miscs, m);
	loop_defer_cancel(keys_late, &m->active);
	loop_defer(free, m);
}

// ---- workspaces -----------------------------------------------------------
typedef struct { WlWs w; bool said, dirty, gone; } WsP;          // the public struct comes first in both
typedef struct { WlWsGroup g; bool said, dirty, gone; } GroupP;
static struct ext_workspace_manager_v1* ws_mgr;
static bool ws_over;
static void (*ws_fn)(WlWs* w, WlWsGroup* g, WsEvent e);
static Vec(WsP*) spaces;
static Vec(GroupP*) groups;

static void ws_free(void* ud) {
	WsP* p = ud;
	free(p->w.id);
	free(p->w.name);
	vec_free(&p->w.coords);
	free(p);
}
static void group_free(void* ud) {
	vec_free(&((GroupP*) ud)->g.outs);
	free(ud);
}
static void ws_say(bool replay) {
	for (int i = 0; i < groups.n; i++) {
		GroupP* p = groups.d[i];
		if (p->gone || !(replay ? p->said : p->dirty || !p->said)) continue;
		WsEvent e = p->said && !replay ? WSG_CHANGED : WSG_ADDED;
		p->said = true;
		p->dirty = false;
		ws_fn(NULL, &p->g, e);
	}
	for (int i = 0; i < spaces.n; i++) {
		WsP* p = spaces.d[i];
		if (p->gone || !(replay ? p->said : p->dirty || !p->said)) continue;
		WsEvent e = p->said && !replay ? WS_CHANGED : WS_ADDED;
		p->said = true;
		p->dirty = false;
		ws_fn(&p->w, p->w.group, e);
	}
	for (int i = spaces.n - 1; i >= 0; i--) {
		WsP* p = spaces.d[i];
		if (!p->gone) continue;
		vec_del(&spaces, i);
		if (p->said) ws_fn(&p->w, p->w.group, WS_REMOVED);
		loop_defer(ws_free, p);
	}
	for (int i = groups.n - 1; i >= 0; i--) {
		GroupP* p = groups.d[i];
		if (!p->gone) continue;
		vec_del(&groups, i);
		if (p->said) ws_fn(NULL, &p->g, WSG_REMOVED);
		loop_defer(group_free, p);
	}
	ws_fn(NULL, NULL, WS_DONE);
}

static void wh_id(void* d, struct ext_workspace_handle_v1* h, const char* s) { ((WsP*) d)->dirty |= take_str(&((WsP*) d)->w.id, s); }
static void wh_name(void* d, struct ext_workspace_handle_v1* h, const char* s) { ((WsP*) d)->dirty |= take_str(&((WsP*) d)->w.name, s); }
static void wh_coords(void* d, struct ext_workspace_handle_v1* h, struct wl_array* a) {
	WsP* p = d;
	uint32_t* v;
	p->w.coords.n = 0;
	wl_array_for_each(v, a) vec_push(&p->w.coords, *v);
	p->dirty = true;
}
static void wh_state(void* d, struct ext_workspace_handle_v1* h, uint32_t st) {
	WsP* p = d;
	p->w.active = st & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE;
	p->w.urgent = st & EXT_WORKSPACE_HANDLE_V1_STATE_URGENT;
	p->w.hidden = st & EXT_WORKSPACE_HANDLE_V1_STATE_HIDDEN;
	p->dirty = true;
}
static void wh_caps(void* d, struct ext_workspace_handle_v1* h, uint32_t c) {
	((WsP*) d)->w.caps = c;
	((WsP*) d)->dirty = true;
}
static void wh_removed(void* d, struct ext_workspace_handle_v1* h) {
	WsP* p = d;
	p->gone = true;
	p->w.h = NULL;
	ext_workspace_handle_v1_destroy(h);
}
static const struct ext_workspace_handle_v1_listener wh_l = {wh_id, wh_name, wh_coords, wh_state, wh_caps, wh_removed};

static void wg_caps(void* d, struct ext_workspace_group_handle_v1* h, uint32_t c) {
	((GroupP*) d)->g.caps = c;
	((GroupP*) d)->dirty = true;
}
static void wg_out(GroupP* p, struct wl_output* wo, bool in) {
	WlOut* o = out_of(wo);
	if (!o) return;
	vec_remove(&p->g.outs, o);
	if (in) vec_push(&p->g.outs, o);
	p->dirty = true;
}
static void wg_out_enter(void* d, struct ext_workspace_group_handle_v1* h, struct wl_output* o) { wg_out(d, o, true); }
static void wg_out_leave(void* d, struct ext_workspace_group_handle_v1* h, struct wl_output* o) { wg_out(d, o, false); }
static void wg_enter(void* d, struct ext_workspace_group_handle_v1* h, struct ext_workspace_handle_v1* w) {
	WsP* p = w ? ext_workspace_handle_v1_get_user_data(w) : NULL;
	if (!p) return;
	p->w.group = d;
	p->dirty = true;
}
static void wg_leave(void* d, struct ext_workspace_group_handle_v1* h, struct ext_workspace_handle_v1* w) {
	WsP* p = w ? ext_workspace_handle_v1_get_user_data(w) : NULL;
	if (!p || p->w.group != d) return;
	p->w.group = NULL;
	p->dirty = true;
}
static void wg_removed(void* d, struct ext_workspace_group_handle_v1* h) {
	GroupP* p = d;
	p->gone = true;
	p->g.h = NULL;
	for (int i = 0; i < spaces.n; i++)
		if (spaces.d[i]->w.group == &p->g) spaces.d[i]->w.group = NULL, spaces.d[i]->dirty = true;
	ext_workspace_group_handle_v1_destroy(h);
}
static const struct ext_workspace_group_handle_v1_listener wg_l = {wg_caps, wg_out_enter, wg_out_leave, wg_enter, wg_leave, wg_removed};

static void wm_group(void* d, struct ext_workspace_manager_v1* m, struct ext_workspace_group_handle_v1* h) {
	GroupP* p = xcalloc(1, sizeof *p);
	p->g.h = h;
	vec_push(&groups, p);
	ext_workspace_group_handle_v1_add_listener(h, &wg_l, p);
}
static void wm_space(void* d, struct ext_workspace_manager_v1* m, struct ext_workspace_handle_v1* h) {
	WsP* p = xcalloc(1, sizeof *p);
	p->w.h = h;
	vec_push(&spaces, p);
	ext_workspace_handle_v1_add_listener(h, &wh_l, p);
}
static void wm_done(void* d, struct ext_workspace_manager_v1* m) { ws_say(false); }
static void wm_finished(void* d, struct ext_workspace_manager_v1* m) {
	ext_workspace_manager_v1_destroy(m);
	ws_mgr = NULL;
	ws_over = true;
}
static const struct ext_workspace_manager_v1_listener wm_l = {wm_group, wm_space, wm_done, wm_finished};
static void spaces_bind(void) {
	uint32_t name;
	if (!ws_fn || ws_mgr || ws_over || !wl_global("ext_workspace_manager_v1", &name)) return;
	ws_mgr = wl_registry_bind(wlg.reg, name, &ext_workspace_manager_v1_interface, 1);
	ext_workspace_manager_v1_add_listener(ws_mgr, &wm_l, NULL);
}
void wl_ws_start(void (*fn)(WlWs* w, WlWsGroup* g, WsEvent e)) {
	ws_fn = fn;
	if (ws_mgr) ws_say(true);
	spaces_bind();
}
void wl_ws_request(WlWs* w, char what, WlWsGroup* g) {
	if (!ws_mgr || !w || !w->h) return;
	if (what == 'a') ext_workspace_handle_v1_activate(w->h);
	else if (what == 'd') ext_workspace_handle_v1_deactivate(w->h);
	else if (what == 'r') ext_workspace_handle_v1_remove(w->h);
	else if (what == 'g' && g && g->h) ext_workspace_handle_v1_assign(w->h, g->h);
	else return;
	ext_workspace_manager_v1_commit(ws_mgr);
}

// ---- hooks ----------------------------------------------------------------
void ext_bind(void) {
	tops_bind();
	spaces_bind();
}
void ext_surf_gone(WlSurf* s) { // s->wl is still valid; the WlMisc objects stay, inert, until their owner frees them
	for (int i = 0; i < tops.n; i++)
		if (tops.d[i]->rect_surf == s) tops.d[i]->rect_surf = NULL;
	for (int i = 0; i < miscs.n; i++) {
		WlMisc* m = miscs.d[i];
		if (m->kind == M_GRAB && HAS(&m->grab, s)) {
			vec_remove(&m->grab, s);
			hyprland_focus_grab_v1_remove_surface(m->obj, s->wl);
			if (m->active) hyprland_focus_grab_v1_commit(m->obj); // after `cleared` this would grab again
		}
		if (m->s != s) continue;
		m->s = NULL;
		if (m->kind == M_IDLE_INHIBIT) zwp_idle_inhibitor_v1_destroy(m->obj), m->obj = NULL;
		if (m->kind == M_KEYS && m->active) loop_defer(keys_late, &m->active);
	}
	keys_drop(s);
}
static void outs_changed(WlOut* o, bool gone) {
	for (int i = 0; i < tops.n; i++) {
		TopP* p = tops.d[i];
		if (!HAS(&p->t.outs, o)) continue;
		if (gone) vec_remove(&p->t.outs, o);
		p->dirty = true;
		top_say(p);
	}
	bool ws = false;
	for (int i = 0; i < groups.n; i++) {
		GroupP* p = groups.d[i];
		if (!HAS(&p->g.outs, o)) continue;
		if (gone) vec_remove(&p->g.outs, o);
		p->dirty = true;
		if (!p->said || p->gone) continue;
		p->dirty = false;
		ws = true;
		ws_fn(NULL, &p->g, WSG_CHANGED);
	}
	if (ws) ws_fn(NULL, NULL, WS_DONE);
}
void ext_output_gone(WlOut* o) {
	caps_end(o, NULL);
	outs_changed(o, true);
}
void ext_output_ready(WlOut* o) { outs_changed(o, false); }
