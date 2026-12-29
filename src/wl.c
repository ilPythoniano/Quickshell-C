// wl: connection, registry, outputs, surfaces and presentation.
#include "wl_int.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <unistd.h>

#define TRIM_MS 3000
#define RETRY_MS 200
#define MAX_SIDE 32767

WlGlobals wlg;
SurfVec wl_surfs;
bool wl_use_vulkan;
void (*wl_on_output)(WlOut* o, bool added);
void (*wl_on_output_change)(WlOut* o);

typedef struct {
	WlOut o; // first: WlOut* and OutP* are interchangeable
	struct zxdg_output_v1* xdg;
	WlOut p; // pending until `done`
	bool logical;
} OutP;
static Vec(OutP*) outs;
static Vec(struct { char* iface; uint32_t name; uint32_t ver; }) globals;
static FdSrc* dpy_src;
static bool started, broken;

static void nop(void* ud) {}

// ---- connection -----------------------------------------------------------
static void fail(void) {
	if (broken) return;
	broken = true;
	int e = wl_display_get_error(wlg.dpy);
	if (e == EPROTO) {
		const struct wl_interface* i = NULL;
		uint32_t id = 0, code = wl_display_get_protocol_error(wlg.dpy, &i, &id);
		err("wayland protocol error %u on %s#%u", code, i ? i->name : "?", id);
	} else err("lost connection to the wayland compositor: %s", strerror(e ? e : EPIPE));
	loop_del_fd(dpy_src);
	dpy_src = NULL;
	loop_quit(1);
}
static void flush(void) {
	if (broken) return;
	if (wl_display_flush(wlg.dpy) >= 0) loop_mod_fd(dpy_src, EPOLLIN);
	else if (errno == EAGAIN) loop_mod_fd(dpy_src, EPOLLIN | EPOLLOUT);
	else if (errno != EPIPE) fail(); // on EPIPE the reader still has to fetch the error event
}
static void on_display(void* ud, int fd, uint32_t ev) {
	if (ev & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
		while (wl_display_prepare_read(wlg.dpy) != 0)
			if (wl_display_dispatch_pending(wlg.dpy) < 0) return fail();
		if (wl_display_read_events(wlg.dpy) < 0 && errno != EAGAIN) {
			wl_display_dispatch_pending(wlg.dpy);
			return fail();
		}
		if (wl_display_dispatch_pending(wlg.dpy) < 0) return fail();
	}
	if (ev & EPOLLOUT) flush();
}
void wl_flush(void) {
	if (!wlg.dpy || broken) return;
	// Roundtrips and Vulkan's WSI read the socket too, leaving events queued that epoll can't report.
	int n = wl_display_dispatch_pending(wlg.dpy);
	if (n < 0) return fail();
	if (n > 0) loop_defer(nop, NULL); // handlers may have scheduled work: don't sleep yet
	for (int i = 0; i < wl_surfs.n; i++) {
		WlSurf* s = wl_surfs.d[i];
		if (!s->dirty || (s->role == ROLE_LOCK && !s->has_buffer)) continue;
		s->dirty = false;
		wl_surface_commit(s->wl);
	}
	flush();
}

struct wl_display* wl_dpy(void) { return wlg.dpy; }
struct wl_registry* wl_reg(void) { return wlg.reg; }
struct wl_seat* wl_seat_get(void) { return wlg.seat; }
int wl_global(const char* iface, uint32_t* name) {
	for (int i = 0; i < globals.n; i++)
		if (!strcmp(globals.d[i].iface, iface)) {
			if (name) *name = globals.d[i].name;
			return (int) globals.d[i].ver;
		}
	return 0;
}

// ---- outputs --------------------------------------------------------------
int wl_out_count(void) {
	int n = 0;
	for (int i = 0; i < outs.n; i++) n += outs.d[i]->o.ready;
	return n;
}
WlOut* wl_out_at(int i) {
	for (int j = 0; j < outs.n; j++)
		if (outs.d[j]->o.ready && i-- == 0) return &outs.d[j]->o;
	return NULL;
}
static void set_str(char** d, const char* s) {
	free(*d);
	*d = s ? xstrdup(s) : NULL;
}
static bool take_str(char** d, const char* s) {
	if (!s || (*d && !strcmp(*d, s))) return false;
	set_str(d, s);
	return true;
}
static double out_ratio(const WlOut* o) {
	int mw = o->transform & 1 ? o->mode_h : o->mode_w;
	if (o->w <= 0 || mw <= 0) return MAX(o->scale, 1);
	return MAX(round((double) mw / o->w * 120) / 120, 0.1);
}
static void surf_rescale(WlSurf* s);
// Copy for loops that run callbacks, which may create or free surfaces (freed ones stay readable, `dead`).
static SurfVec snapshot(void) {
	SurfVec v = {0};
	for (int i = 0; i < wl_surfs.n; i++) vec_push(&v, wl_surfs.d[i]);
	return v;
}
static void out_done(OutP* p) {
	WlOut *o = &p->o, *n = &p->p;
	if (wlg.xdg_out && !p->logical) return;
	if (!wlg.xdg_out) {
		bool rot = n->transform & 1;
		n->w = (rot ? n->mode_h : n->mode_w) / MAX(n->scale, 1);
		n->h = (rot ? n->mode_w : n->mode_h) / MAX(n->scale, 1);
	}
	bool ch = false;
#define TAKE(f) (ch |= o->f != n->f, o->f = n->f)
	TAKE(x), TAKE(y), TAKE(w), TAKE(h), TAKE(phys_w), TAKE(phys_h), TAKE(mode_w), TAKE(mode_h);
	TAKE(refresh_mhz), TAKE(scale), TAKE(transform);
#undef TAKE
	ch |= take_str(&o->name, n->name);
	ch |= take_str(&o->description, n->description);
	ch |= take_str(&o->make, n->make);
	ch |= take_str(&o->model, n->model);
	if (!o->name) o->name = xasprintf("WL-%u", o->global);
	if (!o->description) o->description = xstrdup("");
	if (!o->make) o->make = xstrdup("");
	if (!o->model) o->model = xstrdup("");
	if (!o->ready) {
		o->ready = true;
		if (wl_on_output) wl_on_output(o, true);
		SurfVec v = snapshot();
		for (int i = 0; i < v.n; i++)
			for (int j = 0; j < v.d[i]->outs.n; j++)
				if (v.d[i]->outs.d[j] == o) {
					SCB(v.d[i], output, o, true);
					break;
				}
		vec_free(&v);
		ext_output_ready(o);
	} else if (ch) {
		if (wl_on_output_change) wl_on_output_change(o);
		SurfVec v = snapshot();
		for (int i = 0; i < v.n; i++)
			if (!v.d[i]->dead) surf_rescale(v.d[i]);
		vec_free(&v);
	}
}
static void out_geometry(void* d, struct wl_output* w, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char* make, const char* model, int32_t tr) {
	OutP* p = d;
	if (!wlg.xdg_out) p->p.x = x, p->p.y = y;
	p->p.phys_w = pw;
	p->p.phys_h = ph;
	p->p.transform = tr;
	set_str(&p->p.make, make);
	set_str(&p->p.model, model);
}
static void out_mode(void* d, struct wl_output* w, uint32_t flags, int32_t mw, int32_t mh, int32_t refresh) {
	OutP* p = d;
	if (!(flags & WL_OUTPUT_MODE_CURRENT)) return;
	p->p.mode_w = mw;
	p->p.mode_h = mh;
	p->p.refresh_mhz = refresh;
}
static void out_done_ev(void* d, struct wl_output* w) { out_done(d); }
static void out_scale(void* d, struct wl_output* w, int32_t s) { ((OutP*) d)->p.scale = s; }
static void out_name(void* d, struct wl_output* w, const char* s) { set_str(&((OutP*) d)->p.name, s); }
static void out_desc(void* d, struct wl_output* w, const char* s) { set_str(&((OutP*) d)->p.description, s); }
static const struct wl_output_listener out_l = {out_geometry, out_mode, out_done_ev, out_scale, out_name, out_desc};

static void xout_pos(void* d, struct zxdg_output_v1* x, int32_t px, int32_t py) {
	OutP* p = d;
	p->p.x = px;
	p->p.y = py;
}
static void xout_size(void* d, struct zxdg_output_v1* x, int32_t w, int32_t h) {
	OutP* p = d;
	p->p.w = w;
	p->p.h = h;
	p->logical = true;
}
static void xout_done(void* d, struct zxdg_output_v1* x) {
	if (zxdg_output_v1_get_version(x) < 3) out_done(d);
}
static void xout_name(void* d, struct zxdg_output_v1* x, const char* s) { set_str(&((OutP*) d)->p.name, s); }
static void xout_desc(void* d, struct zxdg_output_v1* x, const char* s) { set_str(&((OutP*) d)->p.description, s); }
static const struct zxdg_output_v1_listener xout_l = {xout_pos, xout_size, xout_done, xout_name, xout_desc};

static void outs_late(void) {
	if (!wlg.xdg_out) return;
	for (int i = 0; i < outs.n; i++) {
		OutP* p = outs.d[i];
		if (p->xdg) continue;
		p->xdg = zxdg_output_manager_v1_get_xdg_output(wlg.xdg_out, p->o.wl);
		zxdg_output_v1_add_listener(p->xdg, &xout_l, p);
	}
}
static void out_add(uint32_t name, uint32_t ver) {
	OutP* p = xcalloc(1, sizeof *p);
	p->o.global = name;
	p->o.scale = p->p.scale = 1;
	p->o.wl = wl_registry_bind(wlg.reg, name, &wl_output_interface, MIN(ver, 4));
	wl_output_add_listener(p->o.wl, &out_l, p);
	vec_push(&outs, p);
	if (started) outs_late();
}
static void out_free(void* ud) {
	OutP* p = ud;
	WlOut* both[] = {&p->o, &p->p};
	for (int i = 0; i < 2; i++) {
		free(both[i]->name);
		free(both[i]->description);
		free(both[i]->make);
		free(both[i]->model);
	}
	free(p);
}
static void out_remove(int idx) {
	OutP* p = outs.d[idx];
	WlOut* o = &p->o;
	o->gone = true;
	vec_del(&outs, idx);
	SurfVec left = {0};
	for (int i = 0; i < wl_surfs.n; i++) {
		WlSurf* s = wl_surfs.d[i];
		int before = s->outs.n;
		vec_remove(&s->outs, o);
		if (s->lo.output == o) s->lo.output = NULL;
		if (s->outs.n != before) vec_push(&left, s);
	}
	ext_output_gone(o);
	for (int i = 0; i < left.n; i++)
		if (o->ready) SCB(left.d[i], output, o, false);
	vec_free(&left);
	if (o->ready && wl_on_output) wl_on_output(o, false);
	if (p->xdg) zxdg_output_v1_destroy(p->xdg);
	if (wl_output_get_version(o->wl) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(o->wl);
	else wl_output_destroy(o->wl);
	o->wl = NULL;
	loop_defer(out_free, p);
}

// ---- registry -------------------------------------------------------------
static void wm_ping(void* d, struct xdg_wm_base* wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_l = {wm_ping};

// Versions are capped at what the listeners below implement.
#define G(f, iface, ver) {(void**) &wlg.f, &iface##_interface, ver}
static const struct { void** slot; const struct wl_interface* i; uint32_t max; } table[] = {
	G(comp, wl_compositor, 6), G(shm, wl_shm, 1), G(data, wl_data_device_manager, 3), G(wm, xdg_wm_base, 6),
	G(layer, zwlr_layer_shell_v1, 4), G(xdg_out, zxdg_output_manager_v1, 3), G(deco, zxdg_decoration_manager_v1, 1),
	G(viewporter, wp_viewporter, 1), G(frac, wp_fractional_scale_manager_v1, 1),
	G(cursor_shape, wp_cursor_shape_manager_v1, 1), G(text_input, zwp_text_input_manager_v3, 1),
	G(primary, zwp_primary_selection_device_manager_v1, 1), G(lock, ext_session_lock_manager_v1, 1),
	G(bg_effect, ext_background_effect_manager_v1, 1), G(idle, ext_idle_notifier_v1, 2),
	G(idle_inhibit, zwp_idle_inhibit_manager_v1, 1), G(sc_inhibit, zwp_keyboard_shortcuts_inhibit_manager_v1, 1),
	G(icc, ext_image_copy_capture_manager_v1, 1), G(icc_out, ext_output_image_capture_source_manager_v1, 1),
	G(icc_top, ext_foreign_toplevel_image_capture_source_manager_v1, 1),
	G(screencopy, zwlr_screencopy_manager_v1, 3), G(hypr_export, hyprland_toplevel_export_manager_v1, 2),
	G(hypr_mapping, hyprland_toplevel_mapping_manager_v1, 1), G(hypr_grab, hyprland_focus_grab_manager_v1, 1),
	G(hypr_shortcuts, hyprland_global_shortcuts_manager_v1, 1), G(hypr_surface, hyprland_surface_manager_v1, 2),
};
#undef G

static void bg_caps(void* d, struct ext_background_effect_manager_v1* m, uint32_t caps) {}
static const struct ext_background_effect_manager_v1_listener bg_l = {bg_caps};

static uint32_t bound[LEN(table)]; // the global behind each slot, 0 once it is gone
static void slot_bind(int i, uint32_t name, uint32_t ver) {
	void** slot = table[i].slot;
	struct wl_proxy* old = *slot;
	*slot = wl_registry_bind(wlg.reg, name, table[i].i, MIN(ver, table[i].max));
	bound[i] = name;
	if (slot == (void**) &wlg.wm) xdg_wm_base_add_listener(wlg.wm, &wm_l, NULL);
	else if (old) wl_proxy_destroy(old); // an old wm stays, to answer the pings for its surfaces
	if (slot == (void**) &wlg.bg_effect) ext_background_effect_manager_v1_add_listener(wlg.bg_effect, &bg_l, NULL);
	if (!started) return;
	outs_late();
	seat_late();
}

static void reg_global(void* d, struct wl_registry* r, uint32_t name, const char* iface, uint32_t ver) {
	typeof(*globals.d) g = {xstrdup(iface), name, ver};
	vec_push(&globals, g);
	if (!strcmp(iface, "wl_output")) return out_add(name, ver);
	if (!strcmp(iface, "wl_seat")) {
		if (!wlg.seat) seat_bind(name, ver);
		return;
	}
	for (int i = 0; i < LEN(table); i++) {
		if (bound[i] || strcmp(iface, table[i].i->name)) continue;
		slot_bind(i, name, ver);
		break;
	}
	if (started) ext_bind();
}
static void reg_remove(void* d, struct wl_registry* r, uint32_t name) {
	for (int i = 0; i < globals.n; i++)
		if (globals.d[i].name == name) {
			free(globals.d[i].iface);
			vec_del(&globals, i);
			break;
		}
	for (int i = 0; i < LEN(table); i++) {
		if (bound[i] != name) continue;
		bound[i] = 0; // the slot keeps the proxy, inert but valid for the code that uses it, until the global returns
		uint32_t other;
		int ver = wl_global(table[i].i->name, &other);
		if (ver) slot_bind(i, other, (uint32_t) ver);
		return;
	}
	for (int i = 0; i < outs.n; i++)
		if (outs.d[i]->o.global == name) return out_remove(i);
	if (wlg.seat && name == wlg.seat_name) {
		seat_gone();
		uint32_t other;
		int ver = wl_global("wl_seat", &other);
		if (ver) seat_bind(other, (uint32_t) ver);
	}
}
static const struct wl_registry_listener reg_l = {reg_global, reg_remove};

bool wl_init(void) {
	if (wlg.dpy) return true;
	loop_init();
	wlg.dpy = wl_display_connect(NULL);
	if (!wlg.dpy) {
		err("cannot connect to a wayland compositor: %s", strerror(errno));
		return false;
	}
	wlg.reg = wl_display_get_registry(wlg.dpy);
	wl_registry_add_listener(wlg.reg, &reg_l, NULL);
	bool ok = wl_display_roundtrip(wlg.dpy) >= 0;
	if (ok && (!wlg.comp || !wlg.shm)) {
		err("the wayland compositor lacks wl_compositor or wl_shm");
		return false;
	}
	started = true;
	outs_late();
	seat_late();
	// Two passes: seat capabilities create devices whose first events arrive in the second.
	ok = ok && wl_display_roundtrip(wlg.dpy) >= 0 && wl_display_roundtrip(wlg.dpy) >= 0;
	if (!ok) {
		err("wayland connection failed during startup: %s", strerror(wl_display_get_error(wlg.dpy)));
		return false;
	}
	dpy_src = loop_add_fd(wl_display_get_fd(wlg.dpy), EPOLLIN, on_display, NULL);
	return true;
}

// ---- shared memory --------------------------------------------------------
struct wl_buffer* shm_buffer(int w, int h, int stride, uint32_t fmt, void** px, size_t* size) {
	static bool told;
	int64_t sz = (int64_t) stride * h;
	if (w <= 0 || h <= 0 || stride / w < 3 || sz > INT32_MAX) return NULL; // no format takes less than 3 bytes: a smaller stride has wrapped
	int fd = memfd_create("quickshell-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	void* p = MAP_FAILED;
	if (fd >= 0 && ftruncate(fd, sz) == 0) p = mmap(NULL, (size_t) sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		if (!told) warn("cannot allocate a %dx%d buffer: %s", w, h, strerror(errno)); // it is tried again and again
		told = true;
		if (fd >= 0) close(fd);
		return NULL;
	}
	told = false;
	fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL);
	struct wl_shm_pool* pool = wl_shm_create_pool(wlg.shm, fd, (int32_t) sz);
	struct wl_buffer* b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, fmt);
	wl_shm_pool_destroy(pool);
	close(fd);
	*px = p;
	*size = (size_t) sz;
	return b;
}
const char* wl_text_in(const char* s, char* buf, size_t size) {
	size_t n = strnlen(s, size);
	if (n < size) return s;
	for (n--; n && ((unsigned char) s[n] & 0xc0) == 0x80; n--) {} // not inside a character
	memcpy(buf, s, n);
	buf[n] = 0;
	return buf;
}
const char* wl_text(const char* s, char buf[WL_TEXT]) { return wl_text_in(s, buf, WL_TEXT); } // a message over 4096 bytes costs the connection
struct wl_region* region_new(const RectI* r, int n) {
	struct wl_region* g = wl_compositor_create_region(wlg.comp);
	for (int i = 0; i < n; i++)
		if (!rect_empty(r[i])) wl_region_add(g, r[i].x, r[i].y, r[i].w, r[i].h);
	return g;
}
static void buf_drop(WlSurf* s, int i) {
	ShmBuf* b = s->bufs[i];
	if (!b) return;
	if (s->attached == b) s->attached = NULL;
	wl_buffer_destroy(b->wl);
	munmap(b->px, b->size);
	free(b);
	s->bufs[i] = NULL;
}

// ---- frames ---------------------------------------------------------------
static void frame_fire(WlSurf* s) {
	timer_stop(&s->frame_tmr);
	s->want_frame = false;
	s->last_frame = now_ms();
	SCB(s, frame);
}
static void on_frame_tmr(void* ud) { frame_fire(ud); }
// `now` bypasses the throttle: a configure must be answered even while the surface is hidden.
static void frame_sched(WlSurf* s, bool now) {
	s->want_frame = true;
	if (!s->configured || (s->frame_cb && !now) || (timer_active(&s->frame_tmr) && !now)) return;
	double period = s->outs.n && s->outs.d[0]->refresh_mhz > 0 ? 1e6 / s->outs.d[0]->refresh_mhz : 1000.0 / 60;
	timer_start(&s->frame_tmr, now ? 0 : s->last_frame + period - now_ms(), 0, on_frame_tmr, s);
}
// For when nothing was committed: no callback or release is going to ask for the frame again.
static void frame_retry(WlSurf* s, double ms) {
	timer_stop(&s->frame_tmr);
	s->want_frame = true;
	timer_start(&s->frame_tmr, ms, 0, on_frame_tmr, s);
}
static void frame_done(void* d, struct wl_callback* c, uint32_t t) {
	WlSurf* s = d;
	wl_callback_destroy(c);
	s->frame_cb = NULL;
	if (s->want_frame) frame_fire(s);
}
static const struct wl_callback_listener frame_l = {frame_done};
void wl_surf_request_frame(WlSurf* s) {
	if (s && !s->dead) frame_sched(s, false);
}

static void on_release(void* d, struct wl_buffer* w) {
	ShmBuf* b = d;
	b->busy = false;
	if (b->s->starved) {
		b->s->starved = false;
		frame_sched(b->s, false);
	}
}
static const struct wl_buffer_listener buf_l = {on_release};

static void on_trim(void* ud) {
	WlSurf* s = ud;
	for (int i = 0; i < LEN(s->bufs); i++)
		if (s->bufs[i] != s->attached) buf_drop(s, i);
	if (s->vk) vk_trim();
	if (s->starved) { // the releases it waits for went with the buffers
		s->starved = false;
		frame_sched(s, false);
	}
}

static ShmBuf* buf_pick(WlSurf* s, int bw, int bh) {
	ShmBuf* best = NULL;
	int slot = -1;
	for (int i = 0; i < LEN(s->bufs); i++) {
		ShmBuf* b = s->bufs[i];
		if (b && (b->w != bw || b->h != bh) && b != s->attached) {
			buf_drop(s, i);
			b = NULL;
		}
		if (!b) slot = i;
		else if (b->w == bw && b->h == bh && !b->busy
			&& (!best || (int64_t) b->stale.w * b->stale.h < (int64_t) best->stale.w * best->stale.h)) best = b;
	}
	if (best || slot < 0) return best;
	void* px;
	size_t size;
	struct wl_buffer* w = shm_buffer(bw, bh, bw * 4, WL_SHM_FORMAT_ARGB8888, &px, &size);
	if (!w) {
		frame_retry(s, RETRY_MS);
		return NULL;
	}
	ShmBuf* b = s->bufs[slot] = xcalloc(1, sizeof *b);
	*b = (ShmBuf) {w, px, size, bw, bh, false, {0, 0, bw, bh}, s};
	wl_buffer_add_listener(w, &buf_l, b);
	return b;
}

static bool vk_ready(void) {
	static int st = -1;
	if (!wl_use_vulkan) return false;
	if (st < 0 && !(st = vk_init(wlg.dpy))) warn("Vulkan is not available: drawing on the CPU");
	return st;
}
static void ack(WlSurf* s) {
	if (!s->ack_pending) return;
	s->ack_pending = false;
	if (s->layer) zwlr_layer_surface_v1_ack_configure(s->layer, s->serial);
	else if (s->xdg) xdg_surface_ack_configure(s->xdg, s->serial);
	else if (s->lock) ext_session_lock_surface_v1_ack_configure(s->lock, s->serial);
}
static void popup_create(WlSurf* s);

// Cuts a size to what one buffer can hold.
static bool fits(const WlSurf* s, int* w, int* h) {
	const int px = 1 << 26; // 256 MB
	int w0 = *w, h0 = *h;
	*w = (int) MAX(MIN(w0, floor(MAX_SIDE / s->scale)), 1);
	*h = (int) MAX(MIN(h0, floor(MAX_SIDE / s->scale)), 1);
	double bw = MAX(round(*w * s->scale), 1);
	if (bw * round(*h * s->scale) > px) *h = (int) MAX(floor((px / bw - 1) / s->scale), 1);
	return *w == w0 && *h == h0;
}
void wl_surf_present(WlSurf* s, const DList* cur, const DList* prev, int w, int h, uint32_t clear, bool opaque) {
	if (!s || s->dead) return;
	s->presented = true;
	if (s->role == ROLE_LOCK) w = s->cfg_w, h = s->cfg_h; // any other size is a protocol error
	if (!s->configured || w <= 0 || h <= 0) return;
	if (!fits(s, &w, &h)) {
		if (!s->too_big) warn("a window is too large to draw: only %dx%d of it is shown", w, h);
		s->too_big = true;
		if (s->role == ROLE_LOCK) return;
	}
	int bw = MAX((int) lround(w * s->scale), 1), bh = MAX((int) lround(h * s->scale), 1);
	RectI all = {0, 0, bw, bh};
	bool full = !prev || !s->has_buffer || bw != s->bw || bh != s->bh || w != s->w || h != s->h || clear != s->clear || opaque != s->opaque;
	RectI d = full ? all : rect_clip(dl_damage(prev, cur, (float) s->scale, bw, bh), bw, bh);
	for (int i = 0; i < LEN(s->bufs); i++)
		if (s->bufs[i] && !rect_empty(d)) s->bufs[i]->stale = rect_union(s->bufs[i]->stale, d);
	s->missed = d = rect_clip(rect_union(s->missed, d), bw, bh);
	if (rect_empty(d)) {
		if (s->ack_pending) {
			ack(s);
			s->dirty = true;
		}
		return;
	}

	ShmBuf* b = NULL;
	bool vk = !s->no_vk && vk_ready();
	if (vk && !s->vk) {
		s->vk = vk_surface_new(s->wl, bw, bh, true);
		if (!s->vk) vk = false, s->no_vk = true;
	} else if (vk && (bw != s->bw || bh != s->bh)) vk_surface_resize(s->vk, bw, bh);
	if (!vk) {
		b = buf_pick(s, bw, bh);
		if (!b) {
			s->starved = true; // resumed by on_release, on_trim or frame_retry
			return;
		}
		cpu_render(cur, b->px, bw, bh, bw, (float) s->scale, rect_clip(b->stale, bw, bh), clear);
		b->stale = (RectI) {0};
	}

	if (!s->has_buffer || w != s->w || h != s->h || opaque != s->opaque) {
		if (s->viewport) wp_viewport_set_destination(s->viewport, w, h);
		struct wl_region* r = opaque ? region_new(&(RectI) {0, 0, w, h}, 1) : NULL;
		wl_surface_set_opaque_region(s->wl, r);
		if (r) wl_region_destroy(r);
	}
	if (!s->viewport) wl_surface_set_buffer_scale(s->wl, (int) s->scale);
	ack(s);
	if (!s->frame_cb) {
		s->frame_cb = wl_surface_frame(s->wl);
		wl_callback_add_listener(s->frame_cb, &frame_l, s);
	}
	if (vk) {
		// Presenting commits the surface together with the state set above.
		if (!vk_surface_render(s->vk, cur, (float) s->scale, d, clear)) {
			s->bw = 0; // forces a full redraw and re-sends the size
			if (++s->vk_fails >= 5) {
				dbg("vulkan surface failed, using shared memory");
				vk_surface_free(s->vk);
				s->vk = NULL;
				s->no_vk = true;
			}
			frame_retry(s, 8);
			return;
		}
		s->vk_fails = 0;
	} else {
		wl_surface_attach(s->wl, b->wl, 0, 0);
		if (wl_surface_get_version(s->wl) >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION) wl_surface_damage_buffer(s->wl, d.x, d.y, d.w, d.h);
		else wl_surface_damage(s->wl, 0, 0, INT32_MAX, INT32_MAX);
		wl_surface_commit(s->wl);
		b->busy = true;
		s->attached = b;
		for (int i = 0; i < LEN(s->bufs); i++)
			if (s->bufs[i] && (s->bufs[i]->w != bw || s->bufs[i]->h != bh)) buf_drop(s, i);
	}
	timer_stop(&s->frame_tmr); // a pending request now waits for the compositor's callback
	timer_start(&s->trim_tmr, TRIM_MS, 0, on_trim, s);
	bool first = !s->has_buffer;
	s->has_buffer = true;
	s->dirty = s->starved = false;
	s->missed = (RectI) {0};
	s->w = w, s->h = h, s->bw = bw, s->bh = bh;
	s->clear = clear;
	s->opaque = opaque;
	if (first)
		for (int i = 0; i < wl_surfs.n; i++) {
			WlSurf* c = wl_surfs.d[i];
			if (c->parent != s) continue;
			if (c->role == ROLE_POPUP && !c->popup) popup_create(c);
			else if (c->top && s->top) xdg_toplevel_set_parent(c->top, s->top), c->dirty = true;
		}
}

// ---- scale ----------------------------------------------------------------
static void surf_rescale(WlSurf* s) {
	double v = s->frac;
	if (v <= 0) v = s->pref_scale;
	if (v <= 0)
		for (int i = 0; i < s->outs.n; i++) v = MAX(v, s->outs.d[i]->scale);
	if (v <= 0) return;
	if (!s->viewport) v = ceil(v);
	if (v == s->scale) return;
	s->scale = v;
	SCB(s, scale, v);
	if (!s->dead && s->has_buffer) frame_sched(s, false);
}
static double scale_guess(const WlSurf* s, const WlOut* o) {
	// A right first guess saves drawing the first frame twice.
	double v = s->parent ? s->parent->scale : 1;
	if (!s->parent && !o && wl_out_count() == 1) o = wl_out_at(0);
	if (o) v = out_ratio(o);
	return s->viewport ? v : ceil(v);
}
static void frac_scale(void* d, struct wp_fractional_scale_v1* f, uint32_t v) {
	WlSurf* s = d;
	s->frac = v / 120.0;
	surf_rescale(s);
}
static const struct wp_fractional_scale_v1_listener frac_l = {frac_scale};

static void ws_enter(void* d, struct wl_surface* w, struct wl_output* wo) {
	WlSurf* s = d; // NULL once freed
	WlOut* o = out_of(wo);
	if (!s || !o) return;
	vec_remove(&s->outs, o);
	vec_push(&s->outs, o);
	if (o->ready) SCB(s, output, o, true);
	if (!s->dead) surf_rescale(s);
}
static void ws_leave(void* d, struct wl_surface* w, struct wl_output* wo) {
	WlSurf* s = d; // NULL once freed
	WlOut* o = out_of(wo);
	if (!s || !o) return;
	vec_remove(&s->outs, o);
	if (o->ready) SCB(s, output, o, false);
	if (!s->dead) surf_rescale(s);
}
static void ws_scale(void* d, struct wl_surface* w, int32_t v) {
	WlSurf* s = d;
	if (!s) return;
	s->pref_scale = v;
	surf_rescale(s);
}
static void ws_transform(void* d, struct wl_surface* w, uint32_t t) {}
static const struct wl_surface_listener ws_l = {ws_enter, ws_leave, ws_scale, ws_transform};

// ---- surface life cycle ---------------------------------------------------
static WlSurf* surf_new(WlRole role, const WlSurfCb* cb, void* ud) {
	WlSurf* s = xcalloc(1, sizeof *s);
	s->role = role;
	s->cb = *cb;
	s->ud = ud;
	s->state = -1;
	s->scale = 1;
	s->wl = wl_compositor_create_surface(wlg.comp);
	wl_surface_add_listener(s->wl, &ws_l, s);
	if (wlg.viewporter) s->viewport = wp_viewporter_get_viewport(wlg.viewporter, s->wl);
	if (wlg.frac && s->viewport) {
		s->frac_obj = wp_fractional_scale_manager_v1_get_fractional_scale(wlg.frac, s->wl);
		wp_fractional_scale_v1_add_listener(s->frac_obj, &frac_l, s);
	}
	vec_push(&wl_surfs, s);
	return s;
}
static WlSurf* top_child(const WlSurf* s) {
	for (int i = wl_surfs.n - 1; i >= 0; i--)
		if (wl_surfs.d[i]->parent == s && wl_surfs.d[i]->role == ROLE_POPUP) return wl_surfs.d[i];
	return NULL;
}
// Destroys the role objects, popups on top first: xdg-shell forbids destroying a parent before its popups.
static void drop_role(WlSurf* s) {
	s->closing = true; // or a handler that opens its popup again would keep this going
	for (WlSurf* c; (c = top_child(s));) {
		drop_role(c);
		c->parent = NULL;
		SCB(c, closed);
	}
	for (int i = 0; i < wl_surfs.n; i++)
		if (wl_surfs.d[i]->parent == s) wl_surfs.d[i]->parent = NULL;
	s->configured = s->has_buffer = s->ack_pending = s->dirty = s->want_frame = s->starved = false;
	s->missed = (RectI) {0};
	s->bw = s->bh = 0;
	timer_stop(&s->frame_tmr);
	if (s->frame_cb) wl_callback_destroy(s->frame_cb);
	s->frame_cb = NULL;
	if (s->vk) vk_surface_free(s->vk);
	s->vk = NULL;
	if (s->deco) zxdg_toplevel_decoration_v1_destroy(s->deco);
	if (s->top) xdg_toplevel_destroy(s->top);
	if (s->popup) xdg_popup_destroy(s->popup);
	if (s->xdg) xdg_surface_destroy(s->xdg);
	if (s->layer) zwlr_layer_surface_v1_destroy(s->layer);
	if (s->lock) ext_session_lock_surface_v1_destroy(s->lock);
	s->deco = NULL, s->top = NULL, s->popup = NULL, s->xdg = NULL, s->layer = NULL, s->lock = NULL;
}
static void lost_role(WlSurf* s) {
	drop_role(s);
	SCB(s, closed);
}
// libwayland loses a proxy destroyed while queued events (a focus leave, say) still name it: drain them first.
static void surf_end(void* ud) {
	WlSurf* s = ud;
	if (!broken) wl_display_dispatch_pending(wlg.dpy);
	wl_surface_destroy(s->wl);
	free(s);
}
void wl_surf_free(WlSurf* s) {
	if (!s || s->dead) return;
	s->dead = true;
	s->cb = (WlSurfCb) {0}; // the caller may be one of our handlers: the struct outlives this pass
	surf_input_forget(s);
	ext_surf_gone(s);
	drop_role(s);
	timer_stop(&s->trim_tmr);
	if (s->bg) ext_background_effect_surface_v1_destroy(s->bg);
	if (s->hypr) hyprland_surface_v1_destroy(s->hypr);
	if (s->frac_obj) wp_fractional_scale_v1_destroy(s->frac_obj);
	if (s->viewport) wp_viewport_destroy(s->viewport);
	wl_surface_set_user_data(s->wl, NULL); // surf_of and the listeners ignore it from here on
	for (int i = 0; i < LEN(s->bufs); i++) buf_drop(s, i);
	vec_free(&s->outs);
	vec_remove(&wl_surfs, s);
	loop_defer(surf_end, s);
}

double wl_surf_scale(const WlSurf* s) { return s->scale; }

// Common tail of every role's configure.
static void configured(WlSurf* s, uint32_t serial, int w, int h) {
	s->serial = serial;
	s->ack_pending = true;
	s->configured = true;
	s->cfg_w = w;
	s->cfg_h = h;
	// The current buffer already satisfies it; otherwise the ack goes out with the matching buffer.
	bool same = s->has_buffer && (!w || w == s->w) && (!h || h == s->h);
	if (same) {
		ack(s);
		s->dirty = true;
	}
	s->presented = false;
	SCB(s, configure, w, h);
	if (!s->dead && s->configured && !s->presented && (!same || s->want_frame)) frame_sched(s, !same);
}

// ---- layer shell ----------------------------------------------------------
static uint32_t edge_bits(unsigned e) { // layer-shell anchors and xdg_toplevel resize edges share values
	return (e & EDGE_TOP ? 1u : 0) | (e & EDGE_BOTTOM ? 2u : 0) | (e & EDGE_LEFT ? 4u : 0) | (e & EDGE_RIGHT ? 8u : 0);
}
static_assert(ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP == 1 && ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM == 2
	&& ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT == 4 && ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT == 8);
static_assert(XDG_TOPLEVEL_RESIZE_EDGE_TOP == 1 && XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT == 10 && XDG_TOPLEVEL_RESIZE_EDGE_LEFT == 4);

static void layer_configure(void* d, struct zwlr_layer_surface_v1* l, uint32_t serial, uint32_t w, uint32_t h) {
	configured(d, serial, (int) w, (int) h);
}
static void layer_closed(void* d, struct zwlr_layer_surface_v1* l) { lost_role(d); }
static const struct zwlr_layer_surface_v1_listener layer_l = {layer_configure, layer_closed};

static LayerOpts layer_norm(const LayerOpts* o) {
	LayerOpts n = *o;
	const unsigned hor = EDGE_LEFT | EDGE_RIGHT, ver = EDGE_TOP | EDGE_BOTTOM;
	n.anchors &= hor | ver;
	n.w = (n.anchors & hor) == hor ? 0 : MAX(n.w, 1);
	n.h = (n.anchors & ver) == ver ? 0 : MAX(n.h, 1);
	n.layer = CLAMP(n.layer, 0, 3);
	n.keyboard = CLAMP(n.keyboard, 0, 2);
	if (n.keyboard == 2 && zwlr_layer_shell_v1_get_version(wlg.layer) < ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND_SINCE_VERSION) n.keyboard = 1;
	n.ns = NULL;
	return n;
}
static void layer_send(WlSurf* s, const LayerOpts* n, const LayerOpts* c) { // c: committed state, NULL = none
	struct zwlr_layer_surface_v1* l = s->layer;
	if (!c || n->w != c->w || n->h != c->h) zwlr_layer_surface_v1_set_size(l, (uint32_t) n->w, (uint32_t) n->h);
	if (!c || n->anchors != c->anchors) zwlr_layer_surface_v1_set_anchor(l, edge_bits(n->anchors));
	if (!c || n->exclusive_zone != c->exclusive_zone) zwlr_layer_surface_v1_set_exclusive_zone(l, n->exclusive_zone);
	if (!c || n->margin_l != c->margin_l || n->margin_r != c->margin_r || n->margin_t != c->margin_t || n->margin_b != c->margin_b)
		zwlr_layer_surface_v1_set_margin(l, n->margin_t, n->margin_r, n->margin_b, n->margin_l);
	if (!c || n->keyboard != c->keyboard) zwlr_layer_surface_v1_set_keyboard_interactivity(l, (uint32_t) n->keyboard);
	if (c && n->layer != c->layer && zwlr_layer_surface_v1_get_version(l) >= ZWLR_LAYER_SURFACE_V1_SET_LAYER_SINCE_VERSION)
		zwlr_layer_surface_v1_set_layer(l, (uint32_t) n->layer);
}
WlSurf* wl_surf_layer(const LayerOpts* o, const WlSurfCb* cb, void* ud) {
	if (!wlg.layer) return NULL;
	WlSurf* s = surf_new(ROLE_LAYER, cb, ud);
	s->lo = layer_norm(o);
	s->scale = scale_guess(s, o->output);
	char ns[WL_TEXT];
	s->layer = zwlr_layer_shell_v1_get_layer_surface(wlg.layer, s->wl, o->output ? o->output->wl : NULL, (uint32_t) s->lo.layer, o->ns ? wl_text(o->ns, ns) : "quickshell");
	zwlr_layer_surface_v1_add_listener(s->layer, &layer_l, s);
	layer_send(s, &s->lo, NULL);
	wl_surface_commit(s->wl);
	return s;
}
void wl_surf_layer_update(WlSurf* s, const LayerOpts* o) {
	if (!s || !s->layer) return;
	LayerOpts n = layer_norm(o);
	n.output = s->lo.output;
	if (!memcmp(&n, &s->lo, sizeof n)) return;
	layer_send(s, &n, &s->lo);
	s->lo = n;
	s->dirty = true;
}

// ---- xdg toplevel ---------------------------------------------------------
enum { ST_MAX = 1, ST_FULL = 2, ST_ACTIVE = 4, ST_RESIZE = 8 };
static void xdg_configure(void* d, struct xdg_surface* x, uint32_t serial) {
	WlSurf* s = d;
	if (s->top && s->pend_state != s->state) {
		int v = s->state = s->pend_state;
		SCB(s, toplevel_state, v & ST_MAX, v & ST_FULL, v & ST_ACTIVE, v & ST_RESIZE);
		if (s->dead || !s->xdg) return;
	}
	configured(s, serial, s->pend_w, s->pend_h);
}
static const struct xdg_surface_listener xdg_l = {xdg_configure};
static void top_configure(void* d, struct xdg_toplevel* t, int32_t w, int32_t h, struct wl_array* states) {
	WlSurf* s = d;
	s->pend_w = MAX(w, 0);
	s->pend_h = MAX(h, 0);
	s->pend_state = 0;
	uint32_t* v;
	wl_array_for_each(v, states) {
		if (*v == XDG_TOPLEVEL_STATE_MAXIMIZED) s->pend_state |= ST_MAX;
		if (*v == XDG_TOPLEVEL_STATE_FULLSCREEN) s->pend_state |= ST_FULL;
		if (*v == XDG_TOPLEVEL_STATE_ACTIVATED) s->pend_state |= ST_ACTIVE;
		if (*v == XDG_TOPLEVEL_STATE_RESIZING) s->pend_state |= ST_RESIZE;
	}
}
static void top_close(void* d, struct xdg_toplevel* t) {
	WlSurf* s = d;
	SCB(s, closed); // only a request: the surface stays valid until the owner frees it
}
static void top_bounds(void* d, struct xdg_toplevel* t, int32_t w, int32_t h) {}
static void top_caps(void* d, struct xdg_toplevel* t, struct wl_array* caps) {}
static const struct xdg_toplevel_listener top_l = {top_configure, top_close, top_bounds, top_caps};
static void deco_configure(void* d, struct zxdg_toplevel_decoration_v1* o, uint32_t mode) {}
static const struct zxdg_toplevel_decoration_v1_listener deco_l = {deco_configure};

static void xdg_create(WlSurf* s) {
	s->xdg = xdg_wm_base_get_xdg_surface(wlg.wm, s->wl);
	xdg_surface_add_listener(s->xdg, &xdg_l, s);
}
static void top_send(WlSurf* s, const ToplevelOpts* o) {
	char buf[WL_TEXT];
	xdg_toplevel_set_title(s->top, o->title ? wl_text(o->title, buf) : "");
	if (o->app_id) xdg_toplevel_set_app_id(s->top, wl_text(o->app_id, buf));
	int mw = MAX(o->min_w, 0), mh = MAX(o->min_h, 0);
	xdg_toplevel_set_min_size(s->top, mw, mh);
	// A maximum below the minimum is a protocol error; 0 = unlimited.
	xdg_toplevel_set_max_size(s->top, o->max_w > 0 ? MAX(o->max_w, mw) : 0, o->max_h > 0 ? MAX(o->max_h, mh) : 0);
	s->parent = o->parent && o->parent->role == ROLE_TOPLEVEL && o->parent != s ? o->parent : NULL;
	xdg_toplevel_set_parent(s->top, s->parent && s->parent->has_buffer ? s->parent->top : NULL);
}
WlSurf* wl_surf_toplevel(const ToplevelOpts* o, const WlSurfCb* cb, void* ud) {
	if (!wlg.wm) return NULL;
	WlSurf* s = surf_new(ROLE_TOPLEVEL, cb, ud);
	xdg_create(s);
	s->top = xdg_surface_get_toplevel(s->xdg);
	xdg_toplevel_add_listener(s->top, &top_l, s);
	if (wlg.deco) {
		s->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(wlg.deco, s->top);
		zxdg_toplevel_decoration_v1_add_listener(s->deco, &deco_l, s);
		zxdg_toplevel_decoration_v1_set_mode(s->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
	top_send(s, o);
	s->scale = scale_guess(s, NULL);
	wl_surface_commit(s->wl);
	return s;
}
void wl_surf_toplevel_update(WlSurf* s, const ToplevelOpts* o) {
	if (!s || !s->top) return;
	top_send(s, o);
	s->dirty = true;
}
void wl_surf_set_maximized(WlSurf* s, bool on) {
	if (!s || !s->top) return;
	if (on) xdg_toplevel_set_maximized(s->top);
	else xdg_toplevel_unset_maximized(s->top);
}
void wl_surf_set_minimized(WlSurf* s) {
	if (s && s->top) xdg_toplevel_set_minimized(s->top);
}
void wl_surf_set_fullscreen(WlSurf* s, bool on, WlOut* o) {
	if (!s || !s->top) return;
	if (on) xdg_toplevel_set_fullscreen(s->top, o ? o->wl : NULL);
	else xdg_toplevel_unset_fullscreen(s->top);
}
void wl_surf_move(WlSurf* s) {
	if (s && s->top && wlg.seat) xdg_toplevel_move(s->top, wlg.seat, press_serial());
}
void wl_surf_resize(WlSurf* s, unsigned edges) {
	if ((edges & (EDGE_TOP | EDGE_BOTTOM)) == (EDGE_TOP | EDGE_BOTTOM)) edges &= ~(unsigned) (EDGE_TOP | EDGE_BOTTOM);
	if ((edges & (EDGE_LEFT | EDGE_RIGHT)) == (EDGE_LEFT | EDGE_RIGHT)) edges &= ~(unsigned) (EDGE_LEFT | EDGE_RIGHT);
	if (s && s->top && wlg.seat && edges) xdg_toplevel_resize(s->top, wlg.seat, press_serial(), edge_bits(edges));
}

// ---- xdg popup ------------------------------------------------------------
static uint32_t corner(unsigned e) { // xdg_positioner anchor and gravity enums
	int v = !!(e & EDGE_BOTTOM) - !!(e & EDGE_TOP), h = !!(e & EDGE_RIGHT) - !!(e & EDGE_LEFT);
	static const uint8_t map[3][3] = {
		{XDG_POSITIONER_ANCHOR_TOP_LEFT, XDG_POSITIONER_ANCHOR_TOP, XDG_POSITIONER_ANCHOR_TOP_RIGHT},
		{XDG_POSITIONER_ANCHOR_LEFT, XDG_POSITIONER_ANCHOR_NONE, XDG_POSITIONER_ANCHOR_RIGHT},
		{XDG_POSITIONER_ANCHOR_BOTTOM_LEFT, XDG_POSITIONER_ANCHOR_BOTTOM, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT},
	};
	return map[v + 1][h + 1];
}
static struct xdg_positioner* positioner(const PopupOpts* o) {
	struct xdg_positioner* p = xdg_wm_base_create_positioner(wlg.wm);
	xdg_positioner_set_size(p, MAX(o->w, 1), MAX(o->h, 1));
	xdg_positioner_set_anchor_rect(p, o->anchor.x, o->anchor.y, MAX(o->anchor.w, 1), MAX(o->anchor.h, 1));
	xdg_positioner_set_anchor(p, corner(o->edges));
	xdg_positioner_set_gravity(p, corner(o->gravity));
	xdg_positioner_set_constraint_adjustment(p, o->adjust & 63); // same bits
	if (xdg_positioner_get_version(p) >= XDG_POSITIONER_SET_REACTIVE_SINCE_VERSION) xdg_positioner_set_reactive(p);
	return p;
}
static void popup_configure(void* d, struct xdg_popup* p, int32_t x, int32_t y, int32_t w, int32_t h) {
	WlSurf* s = d;
	s->pend_w = w;
	s->pend_h = h;
}
static void popup_done(void* d, struct xdg_popup* p) { lost_role(d); }
static void popup_repositioned(void* d, struct xdg_popup* p, uint32_t token) {}
static const struct xdg_popup_listener popup_l = {popup_configure, popup_done, popup_repositioned};

static void popup_create(WlSurf* s) {
	WlSurf* p = s->parent;
	if (!p->has_buffer) return; // retried when the parent maps
	xdg_create(s);
	struct xdg_positioner* pos = positioner(&s->po);
	s->popup = xdg_surface_get_popup(s->xdg, p->xdg, pos);
	xdg_popup_add_listener(s->popup, &popup_l, s);
	xdg_positioner_destroy(pos);
	if (p->layer) zwlr_layer_surface_v1_get_popup(p->layer, s->popup);
	// Grabbing above a popup that holds no grab itself is a protocol error.
	s->grabbed = s->po.grab && wlg.seat && press_serial() && (p->role != ROLE_POPUP || p->grabbed);
	if (s->grabbed) xdg_popup_grab(s->popup, wlg.seat, press_serial());
	wl_surface_commit(s->wl);
}
WlSurf* wl_surf_popup(const PopupOpts* o, const WlSurfCb* cb, void* ud) {
	WlSurf* p = o->parent;
	if (!wlg.wm || !p || p->dead || p->closing || p->role == ROLE_LOCK) return NULL;
	WlSurf* s = surf_new(ROLE_POPUP, cb, ud);
	s->parent = p;
	s->po = *o;
	s->scale = scale_guess(s, NULL);
	popup_create(s);
	return s;
}
void wl_surf_popup_move(WlSurf* s, const PopupOpts* o) {
	if (!s || s->dead || s->role != ROLE_POPUP || !s->parent) return;
	PopupOpts n = *o;
	n.parent = s->parent;
	n.grab = s->po.grab;
	bool same = !memcmp(&n.anchor, &s->po.anchor, sizeof n.anchor) && n.edges == s->po.edges && n.gravity == s->po.gravity
		&& n.adjust == s->po.adjust && n.w == s->po.w && n.h == s->po.h;
	s->po = n;
	if (same || !s->popup) return;
	if (xdg_popup_get_version(s->popup) >= XDG_POPUP_REPOSITION_SINCE_VERSION) {
		struct xdg_positioner* pos = positioner(&n);
		xdg_popup_reposition(s->popup, pos, 0);
		xdg_positioner_destroy(pos);
		return;
	}
	WlSurf* p = s->parent;
	drop_role(s);
	if (s->dead || p->dead || p->closing) return; // by a handler of the popups above it
	s->closing = false;
	wl_surface_attach(s->wl, NULL, 0, 0);
	wl_surface_commit(s->wl);
	s->attached = NULL;
	s->parent = p;
	popup_create(s);
}

// ---- session lock ---------------------------------------------------------
typedef struct {
	struct ext_session_lock_v1* obj;
	void (*state)(void* ud, bool locked);
	void* ud;
	bool locked, abandoned;
} Lock;
static Lock *lock_cur, *lock_old; // lock_old: unlocked before the compositor answered

static void unlock(struct ext_session_lock_v1* o) {
	ext_session_lock_v1_unlock_and_destroy(o);
	// Exiting before the compositor has seen the unlock would leave the session locked. Use a private
	// queue so no handlers run inside the caller.
	struct wl_event_queue* q = wl_display_create_queue(wlg.dpy);
	wl_display_roundtrip_queue(wlg.dpy, q);
	wl_event_queue_destroy(q);
}
void wl_lock_settle(void) { // at exit: a lock given up before it was granted still has to be undone, or the session stays locked
	for (double end = now_ms() + 2000; lock_old && !broken && now_ms() < end;) {
		struct timespec t = {.tv_nsec = 50000000};
		if (wl_display_flush(wlg.dpy) < 0 && errno != EAGAIN) return;
		if (wl_display_dispatch_timeout(wlg.dpy, &t) < 0) return;
	}
}
static void lock_surfs(bool locked) {
	SurfVec v = snapshot();
	for (int i = 0; i < v.n; i++) {
		WlSurf* s = v.d[i];
		if (s->dead || s->role != ROLE_LOCK) continue;
		if (!locked) drop_role(s);
		SCB(s, lock_state, locked);
	}
	vec_free(&v);
}
static void lock_locked(void* d, struct ext_session_lock_v1* o) {
	Lock* l = d;
	l->locked = true;
	if (l->abandoned) {
		lock_old = NULL;
		unlock(o);
		free(l);
		return;
	}
	if (l->state) l->state(l->ud, true);
	if (lock_cur == l) lock_surfs(true);
}
static void lock_finished(void* d, struct ext_session_lock_v1* o) {
	Lock* l = d;
	if (l->abandoned) lock_old = NULL;
	else {
		lock_cur = NULL;
		lock_surfs(false);
	}
	if (l->locked) ext_session_lock_v1_unlock_and_destroy(o);
	else ext_session_lock_v1_destroy(o);
	if (!l->abandoned && l->state) l->state(l->ud, false);
	free(l);
}
static const struct ext_session_lock_v1_listener lock_l = {lock_locked, lock_finished};

bool wl_lock(void (*state)(void* ud, bool locked), void* ud) {
	if (!wlg.lock || lock_cur || broken) return false;
	if (lock_old) { // still being granted: take it over
		lock_cur = lock_old;
		lock_old = NULL;
	} else {
		lock_cur = xcalloc(1, sizeof *lock_cur);
		lock_cur->obj = ext_session_lock_manager_v1_lock(wlg.lock);
		ext_session_lock_v1_add_listener(lock_cur->obj, &lock_l, lock_cur);
	}
	lock_cur->abandoned = false;
	lock_cur->state = state;
	lock_cur->ud = ud;
	return true;
}
void wl_unlock(void) {
	Lock* l = lock_cur;
	if (!l) return;
	lock_cur = NULL;
	if (l->locked) {
		unlock(l->obj);
		free(l);
	} else {
		// Neither destroy nor unlock is legal while the answer may be in flight: lock_locked finishes this.
		l->abandoned = true;
		lock_old = l;
	}
	lock_surfs(false);
}
static void lsurf_configure(void* d, struct ext_session_lock_surface_v1* l, uint32_t serial, uint32_t w, uint32_t h) {
	configured(d, serial, (int) w, (int) h);
}
static const struct ext_session_lock_surface_v1_listener lsurf_l = {lsurf_configure};
WlSurf* wl_surf_lock(WlOut* o, const WlSurfCb* cb, void* ud) {
	if (!lock_cur || !o || !o->wl) return NULL;
	WlSurf* s = surf_new(ROLE_LOCK, cb, ud);
	s->scale = scale_guess(s, o);
	s->lock = ext_session_lock_v1_get_lock_surface(lock_cur->obj, s->wl, o->wl);
	ext_session_lock_surface_v1_add_listener(s->lock, &lsurf_l, s);
	return s; // no initial commit: the first commit must follow the first ack
}

// ---- surface state --------------------------------------------------------
void wl_surf_set_input_region(WlSurf* s, const RectI* r, int n) {
	if (!s || s->dead) return;
	struct wl_region* g = n < 0 ? NULL : region_new(r, n);
	wl_surface_set_input_region(s->wl, g);
	if (g) wl_region_destroy(g);
	s->dirty = true;
}
void wl_surf_set_blur_region(WlSurf* s, const RectI* r, int n) {
	if (!s || s->dead || !wlg.bg_effect || (n < 0 && !s->bg)) return;
	if (!s->bg) s->bg = ext_background_effect_manager_v1_get_background_effect(wlg.bg_effect, s->wl);
	struct wl_region* g = n < 0 ? NULL : region_new(r, n);
	ext_background_effect_surface_v1_set_blur_region(s->bg, g);
	if (g) wl_region_destroy(g);
	s->dirty = true;
}
void wl_surf_set_cursor(WlSurf* s, int shape) {
	if (!s || s->dead || s->cursor == shape) return;
	s->cursor = shape;
	surf_cursor_changed(s);
}
void wl_hypr_surface(WlSurf* s, double opacity, const RectI* visible, int n) {
	if (!s || s->dead || !wlg.hypr_surface) return;
	if (!s->hypr) s->hypr = hyprland_surface_manager_v1_get_hyprland_surface(wlg.hypr_surface, s->wl);
	hyprland_surface_v1_set_opacity(s->hypr, wl_fixed_from_double(CLAMP(opacity, 0, 1)));
	if (hyprland_surface_v1_get_version(s->hypr) >= HYPRLAND_SURFACE_V1_SET_VISIBLE_REGION_SINCE_VERSION) {
		struct wl_region* g = n < 0 ? NULL : region_new(visible, n);
		hyprland_surface_v1_set_visible_region(s->hypr, g);
		if (g) wl_region_destroy(g);
	}
	s->dirty = true;
}
