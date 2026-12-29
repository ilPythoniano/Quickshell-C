// item_image: Image, AnimatedImage, BorderImage. Size rules follow QQuickImage.
#include "image.h"
#include "loop.h"
#include "modules.h"
#include "net.h"
#include "scene.h"
#include <math.h>
#pragma weak net_start
#pragma weak net_cancel

enum { IM_SOURCE = ITEM_NSLOTS, IM_STATUS, IM_PROGRESS, IM_ASYNC, IM_CACHE, IM_MIRROR, IM_VMIRROR, IM_SSW, IM_SSH, IM_AUTO, IM_FRAME, IM_FRAMES, IM_RETAIN, IM_FILL, IM_PW, IM_PH, IM_HALIGN, IM_VALIGN, IM_MIPMAP, IM_CLIPRECT, IMAGE_NSLOTS };
enum { AI_PLAYING = IMAGE_NSLOTS, AI_PAUSED, AI_SPEED, AI_LOOPS, AI_FINISH, ANIMATED_NSLOTS };
enum { BI_L = IMAGE_NSLOTS, BI_R, BI_T, BI_B, BI_HTILE, BI_VTILE, BORDER_NSLOTS };
enum { ST_NULL, ST_READY, ST_LOADING, ST_ERROR };
enum { FM_STRETCH, FM_FIT, FM_CROP, FM_TILE, FM_VTILE, FM_HTILE, FM_PAD };
typedef struct Image {
	Item it;
	Tex* t;
	double pw, ph;    // logical size of the picture
	int ssw, ssh;     // requested sourceSize, -1: unset
	double dpr;       // scale the texture was requested for
	ImgReq* req;
	NetReq* net;
	ImgFrames* fr;    // AnimatedImage
	Tmr tmr;
	int loops_left;
	Tex* small;       // mipmap: copy at the painted size
	Tex* small_of;
	bool ready, busy, resize;
} Image;
static TypeDef t_image, t_animimg, t_borderimg;

// ---- Size ------------------------------------------------------------------------------------
static void metrics(Image* m) {
	if (m->busy) return;
	m->busy = true;
	QObj* o = &m->it.o;
	int mode = o->v[IM_FILL].i;
	double pw = m->pw, ph = m->ph, iw = pw, ih = ph, w, h;
	bool has = pw > 0 && ph > 0;
	if (mode == FM_FIT && has) {
		double ww = m->it.wset ? item_w(&m->it) : pw, hh = m->it.hset ? item_h(&m->it) : ph, ws = ww / pw, hs = hh / ph;
		if (ws <= hs) w = ww, h = ws * ph;
		else w = hs * pw, h = hh;
		if (m->it.wset && !m->it.hset) ih = h;
		if (m->it.hset && !m->it.wset) iw = w;
	}
	item_set_implicit(&m->it, iw, ih);
	if (obj_alive(o)) {
		if (mode == FM_FIT && has) (void) 0;
		else if (mode == FM_CROP && has) {
			double k = MAX(item_w(&m->it) / pw, item_h(&m->it) / ph);
			w = k * pw, h = k * ph;
		} else if (mode == FM_PAD) w = pw, h = ph;
		else if (mode == FM_FIT || mode == FM_CROP) w = h = 0;
		else w = item_w(&m->it), h = item_h(&m->it);
		if (o->type != &t_borderimg) {
			set_real(o, IM_PW, w);
			if (obj_alive(o)) set_real(o, IM_PH, h);
		}
	}
	m->busy = false;
	if (obj_alive(o)) item_update(&m->it);
}
static void ss_put(QObj* o, int slot, int v) { // past ss_set()
	if (!obj_alive(o) || o->v[slot].i == v) return;
	slot_store(o, slot, v_int(v));
	slot_notify(o, slot);
}
static void report_source_size(Image* m, int w, int h) { // the picture's own size, unless either dimension was requested
	bool set = m->ssw >= 0 || m->ssh >= 0;
	ss_put(&m->it.o, IM_SSW, set ? MAX(m->ssw, 0) : w);
	ss_put(&m->it.o, IM_SSH, set ? MAX(m->ssh, 0) : h);
}
static double scale_of(Image* m) {
	Win* w = item_win(&m->it);
	double s = w ? win_scale(w) : 1;
	return s > 0 ? s : 1;
}

// ---- Loading ------------------------------------------------------------------------------------
static void drop_small(Image* m) {
	tex_unref(m->small);
	m->small = m->small_of = NULL;
}
static void stop_loading(Image* m) {
	if (m->req) img_cancel(m->req);
	if (m->net) net_cancel(m->net);
	m->req = NULL;
	m->net = NULL;
}
static void finish(Image* m, int status) {
	QObj* o = &m->it.o;
	obj_ref(o);
	report_source_size(m, (int) lround(m->pw), (int) lround(m->ph));
	if (obj_alive(o)) set_real(o, IM_PROGRESS, status == ST_READY);
	if (obj_alive(o)) metrics(m);
	if (obj_alive(o)) set_int(o, IM_STATUS, status);
	obj_unref(o);
}
static void take(Image* m, Tex* t, int iw, int ih, const char* error) { // iw, ih: size of the original
	QObj* o = &m->it.o;
	drop_small(m);
	Tex* old = m->t;
	m->t = t ? tex_ref(t) : NULL;
	tex_unref(old);
	m->pw = m->ph = 0;
	if (!t) {
		warn("%s: Cannot open: %s%s%s", o->type->name, str_c(o->v[IM_SOURCE].s), error ? ": " : "", error ? error : "");
		finish(m, ST_ERROR);
		return;
	}
	// The logical size is what a scale of 1 would have produced, whatever was decoded.
	const char* url = str_c(o->v[IM_SOURCE].s);
	double w = MAX(m->ssw, 0), h = MAX(m->ssh, 0);
	int mode = o->v[IM_FILL].i;
	size_t n = strlen(url);
	bool vector = (n > 4 && !strcasecmp(url + n - 4, ".svg")) || (n > 5 && !strcasecmp(url + n - 5, ".svgz")) || starts_with(url, "data:image/svg");
	if ((!w && !h) || iw <= 0 || ih <= 0) m->pw = w || h ? t->w / m->dpr : t->w, m->ph = w || h ? t->h / m->dpr : t->h;
	else if (starts_with(url, "image://")) m->pw = t->w / m->dpr, m->ph = t->h / m->dpr;
	else if (vector && w && h && mode != FM_FIT && mode != FM_CROP) m->pw = w, m->ph = h;
	else {
		bool any = vector || mode == FM_FIT || mode == FM_CROP; // these may enlarge
		double k = 0, kh = h / ih;
		if (w && (any || w < iw)) k = w / iw;
		if (h && (any || h < ih) && (!k || (mode == FM_FIT || mode == FM_CROP ? kh > k : kh < k))) k = kh;
		m->pw = k ? round(iw * k) : iw;
		m->ph = k ? round(ih * k) : ih;
	}
	finish(m, ST_READY);
}
static void loaded(void* ud, Tex* t, int iw, int ih, const char* error) {
	Image* m = ud;
	m->req = NULL;
	take(m, t, iw, ih, error);
}
static void anim_next(void* ud);
static void anim_sync(Image* m) { // (re)starts or stops the frame timer
	QObj* o = &m->it.o;
	timer_stop(&m->tmr);
	if (o->type != &t_animimg && !obj_isa(o, &t_animimg)) return;
	double sp = o->v[AI_SPEED].d;
	if (!m->fr || m->fr->n < 2 || !o->v[AI_PLAYING].b || o->v[AI_PAUSED].b || !item_visible(&m->it) || !item_win(&m->it) || sp <= 0) return;
	int ms = m->fr->delay_ms[o->v[IM_FRAME].i];
	timer_start(&m->tmr, MAX(ms / sp, 10), 0, anim_next, m);
}
static void show_frame(Image* m, int i) {
	Tex* old = m->t;
	m->t = tex_ref(m->fr->f[i]);
	tex_unref(old);
	drop_small(m);
	item_update(&m->it);
}
static void anim_next(void* ud) {
	Image* m = ud;
	QObj* o = &m->it.o;
	int i = o->v[IM_FRAME].i + 1;
	if (i >= m->fr->n) {
		if (m->loops_left > 0 && !--m->loops_left) {
			set_bool(o, AI_PLAYING, false);
			if (obj_alive(o) && o->v[AI_LOOPS].i > 0 && !o->v[AI_FINISH].i) set_int(o, IM_FRAME, 0);
			if (obj_alive(o)) emit_name(o, "finished", 0, NULL);
			return;
		}
		i = 0;
	}
	set_int(o, IM_FRAME, i); // frame_changed() shows it and restarts the timer
}
static void frames_drop(Image* m) {
	timer_stop(&m->tmr);
	if (m->fr) img_frames_free(m->fr);
	m->fr = NULL;
}
static void take_frames(Image* m, ImgFrames* f, char* e) {
	QObj* o = &m->it.o;
	m->fr = f;
	m->loops_left = !f ? 0 : obj_isa(&m->it.o, &t_animimg) && m->it.o.v[AI_LOOPS].i > 0 ? m->it.o.v[AI_LOOPS].i : f->loops;
	slot_store(o, IM_FRAME, v_int(0));
	take(m, f ? f->f[0] : NULL, f ? f->w : 0, f ? f->h : 0, e);
	free(e);
	if (obj_alive(o)) set_int(o, IM_FRAMES, f ? f->n : 0);
	if (obj_alive(o)) anim_sync(m);
}
static void fetched(void* ud, const NetReply* r) {
	Image* m = ud;
	QObj* o = &m->it.o;
	m->net = NULL;
	bool ok = !r->error && r->status >= 200 && r->status < 300, anim = obj_isa(o, &t_animimg);
	char* e = ok ? NULL : r->error ? xstrdup(r->error) : xasprintf("HTTP status %d", r->status);
	ImgFrames* f = ok ? img_decode(r->data, r->len, (int) lround(MAX(m->ssw, 0) * m->dpr), (int) lround(MAX(m->ssh, 0) * m->dpr), anim, &e) : NULL;
	if (anim) {
		take_frames(m, f, e);
		return;
	}
	take(m, f ? f->f[0] : NULL, f ? f->w : 0, f ? f->h : 0, e);
	free(e);
	if (f) img_frames_free(f);
}
static void waiting(Image* m) {
	QObj* o = &m->it.o;
	if (!o->v[IM_RETAIN].b && m->t) {
		tex_unref(m->t);
		m->t = NULL;
		drop_small(m);
		item_update(&m->it);
	}
	obj_ref(o);
	set_real(o, IM_PROGRESS, 0);
	if (obj_alive(o) && (m->req || m->net)) set_int(o, IM_STATUS, ST_LOADING);
	obj_unref(o);
}
static void load(Image* m) {
	QObj* o = &m->it.o;
	if (!m->ready || !obj_alive(o)) return;
	const char* url = str_c(o->v[IM_SOURCE].s);
	m->resize = false;
	stop_loading(m);
	frames_drop(m);
	m->dpr = scale_of(m);
	if (!*url) {
		tex_unref(m->t);
		m->t = NULL;
		drop_small(m);
		m->pw = m->ph = 0;
		finish(m, ST_NULL);
		return;
	}
	int w = (int) lround(MAX(m->ssw, 0) * m->dpr), h = (int) lround(MAX(m->ssh, 0) * m->dpr);
	bool web = starts_with(url, "http://") || starts_with(url, "https://"), async = web || o->v[IM_ASYNC].b;
	if (web) {
		m->net = net_start ? net_start("GET", url, NULL, NULL, 0, 0, fetched, m) : NULL;
		if (!m->net) take(m, NULL, 0, 0, "no network support");
		else waiting(m);
	} else if (obj_isa(o, &t_animimg)) {
		char *p = url_to_path(url), *e = NULL;
		ImgFrames* f = p ? img_decode_file(p, w, h, true, &e) : NULL;
		free(p);
		take_frames(m, f, e);
	} else {
		int mode = o->v[IM_FILL].i;
		ImgReq* r = img_load_as(url, w, h, mode == FM_FIT || mode == FM_CROP ? IMG_COVER : IMG_EXACT, async, o->v[IM_CACHE].b, loaded, m);
		if (r) m->req = r, waiting(m); // else: already delivered, from the cache
	}
}
static void im_polish(Item* it) {
	if (((Image*) it)->resize) load((Image*) it);
}
static void source_changed(QObj* o, int slot) { load((Image*) o); }
static bool ss_set(QObj* o, int slot, const Val* v) { // both dimensions usually change together: one reload
	Image* m = (Image*) o;
	int *want = slot == IM_SSW ? &m->ssw : &m->ssh, n = v && v->i > 0 ? v->i : v && !v->i ? 0 : -1;
	if (*want == n) return true;
	*want = n;
	if (n >= 0) ss_put(o, slot, n);
	if (!m->ready || !obj_alive(o) || !*str_c(o->v[IM_SOURCE].s)) return true;
	m->resize = true;
	item_polish(&m->it);
	return true;
}
static void fill_changed(QObj* o, int slot) {
	Image* m = (Image*) o;
	if (m->ready && m->ssw > 0 && m->ssh > 0) m->resize = true, item_polish(&m->it);
	if (m->ready) metrics(m);
}
static void look_changed(QObj* o, int slot) { item_update((Item*) o); }
static void im_window(Item* it) {
	Image* m = (Image*) it;
	if (m->ready && m->t && item_win(it) && scale_of(m) != m->dpr && (m->ssw > 0 || m->ssh > 0)) m->resize = true, item_polish(it);
	anim_sync(m);
}
static void im_visible(Item* it) { anim_sync((Image*) it); }
static void im_geom(Item* it, RectF old) {
	Image* m = (Image*) it;
	if (m->ready && (old.w != (float) item_w(it) || old.h != (float) item_h(it))) metrics(m);
}

// ---- Painting ----------------------------------------------------------------------------------------
static double aligned(double space, int align, int far, int center) { return align & center ? space / 2 : align & far ? space : 0; }
static double device_scale(const Paint* p) { return sqrt(fabs((double) p->m.a * p->m.d - (double) p->m.b * p->m.c)) * p->scale; }
static void draw(Image* m, Paint* p, RectF src, RectF dst) { // src in logical picture units
	if (dst.w <= 0 || dst.h <= 0 || src.w <= 0 || src.h <= 0) return;
	Tex* t = m->t;
	double k = device_scale(p), fx = t->w / m->pw, fy = t->h / m->ph;
	bool smooth = m->it.o.v[IT_SMOOTH].b;
	if (m->it.o.v[IM_MIPMAP].b && smooth) {
		int w = (int) lround(m->pw * dst.w / src.w * k), h = (int) lround(m->ph * dst.h / src.h * k);
		if (w > 0 && h > 0 && w * 2 <= t->w && h * 2 <= t->h) {
			if (m->small_of != t || m->small->w != w || m->small->h != h) {
				drop_small(m);
				m->small = tex_scaled(t, w, h);
				m->small_of = m->small ? t : NULL;
			}
			if (m->small) t = m->small, fx = w / m->pw, fy = h / m->ph;
		}
	}
	RectF s = {(float) (src.x * fx), (float) (src.y * fy), (float) (src.w * fx), (float) (src.h * fy)};
	if (fabs(dst.w * k - s.w) < .51 && fabs(dst.h * k - s.h) < .51) dst = snap_rect(p, dst); // 1:1: keep it sharp
	dl_image(p->l, t, s, dst, p->alpha, smooth ? FILTER_LINEAR : FILTER_NEAREST);
}
static Tex* pattern(Tex* t, int nx, int ny) { // small tiles are first joined into a larger one
	Tex* r = tex_new(t->w * nx, t->h * ny, t->fmt);
	if (!r) return NULL;
	size_t px = t->fmt == TEX_A8 ? 1 : 4;
	for (int y = 0; y < r->h; y++)
		for (int x = 0; x < nx; x++) memcpy(r->px + (size_t) y * (size_t) r->stride + (size_t) (x * t->w) * px, t->px + (size_t) (y % t->h) * (size_t) t->stride, (size_t) t->w * px);
	r->opaque = t->opaque;
	return r;
}
static void draw_tiled(Image* m, Paint* p, double w, double h, bool tx, bool ty) {
	const Val* v = m->it.o.v;
	double pw = m->pw, ph = m->ph, ox = tx ? aligned(w - pw, v[IM_HALIGN].i, 2, 4) : 0, oy = ty ? aligned(h - ph, v[IM_VALIGN].i, 64, 128) : 0;
	double sw = tx ? pw : w, sh = ty ? ph : h; // size of one tile on screen
	Tex* joined = NULL;
	int nx = 1, ny = 1;
	if (w / sw * (h / sh) > 256) {
		nx = tx ? MAX(1, 256 / m->t->w) : 1, ny = ty ? MAX(1, 256 / m->t->h) : 1;
		if (nx * ny > 1) joined = pattern(m->t, nx, ny);
		if (!joined) nx = ny = 1;
	}
	Tex* keep = m->t;
	if (joined) m->t = joined, m->pw *= nx, m->ph *= ny, sw *= nx, sh *= ny;
	double x0 = tx ? fmod(ox, sw) - (fmod(ox, sw) > 0 ? sw : 0) : 0, y0 = ty ? fmod(oy, sh) - (fmod(oy, sh) > 0 ? sh : 0) : 0;
	for (double y = y0; y < h - 1e-6; y += sh)
		for (double x = x0; x < w - 1e-6; x += sw) {
			double l = MAX(x, 0), t = MAX(y, 0), r = MIN(x + sw, w), b = MIN(y + sh, h), kx = m->pw / sw, ky = m->ph / sh;
			draw(m, p, (RectF) {(float) ((l - x) * kx), (float) ((t - y) * ky), (float) ((r - l) * kx), (float) ((b - t) * ky)}, (RectF) {(float) l, (float) t, (float) (r - l), (float) (b - t)});
		}
	m->t = keep;
	if (joined) m->pw = pw, m->ph = ph, tex_unref(joined);
}
static void flip(Image* m, Paint* p) {
	const Val* v = m->it.o.v;
	bool h = v[IM_MIRROR].b, f = v[IM_VMIRROR].b;
	if (!h && !f) return;
	p->m = mat_mul(p->m, (Mat) {h ? -1 : 1, 0, 0, f ? -1 : 1, h ? (float) item_w(&m->it) : 0, f ? (float) item_h(&m->it) : 0});
	dl_set_matrix(p->l, p->m);
}
static void im_paint(Item* it, Paint* pp) {
	Image* m = (Image*) it;
	const Val* v = it->o.v;
	double w = item_w(it), h = item_h(it), pw = m->pw, ph = m->ph;
	if (!m->t || w <= 0 || h <= 0 || pw <= 0 || ph <= 0) return;
	Paint q = *pp, *p = &q;
	flip(m, p);
	int ha = v[IM_HALIGN].i, va = v[IM_VALIGN].i;
	RectF src = {0, 0, (float) pw, (float) ph}, dst = {0, 0, (float) w, (float) h};
	switch (v[IM_FILL].i) {
	case FM_FIT:
		dst.w = (float) v[IM_PW].d, dst.h = (float) v[IM_PH].d;
		dst.x = (float) aligned(w - dst.w, ha, 2, 4), dst.y = (float) aligned(h - dst.h, va, 64, 128);
		break;
	case FM_CROP: {
		double k = MAX(w / pw, h / ph);
		src.w = (float) (w / k), src.h = (float) (h / k);
		src.x = (float) aligned(pw - src.w, ha, 2, 4), src.y = (float) aligned(ph - src.h, va, 64, 128);
		break;
	}
	case FM_TILE: draw_tiled(m, p, w, h, true, true); goto end;
	case FM_VTILE: draw_tiled(m, p, w, h, false, true); goto end;
	case FM_HTILE: draw_tiled(m, p, w, h, true, false); goto end;
	case FM_PAD: {
		double x = aligned(w - pw, ha, 2, 4), y = aligned(h - ph, va, 64, 128), l = MAX(x, 0), t = MAX(y, 0), r = MIN(x + pw, w), b = MIN(y + ph, h);
		dst = (RectF) {(float) l, (float) t, (float) (r - l), (float) (b - t)};
		src = (RectF) {(float) (l - x), (float) (t - y), dst.w, dst.h};
		break;
	}
	}
	draw(m, p, src, dst);
end:
	dl_set_matrix(pp->l, pp->m);
}
static void bi_paint(Item* it, Paint* pp) { // nine patches
	Image* m = (Image*) it;
	const Val* v = it->o.v;
	double w = item_w(it), h = item_h(it), pw = m->pw, ph = m->ph;
	if (!m->t || w <= 0 || h <= 0 || pw <= 0 || ph <= 0) return;
	Paint q = *pp, *p = &q;
	flip(m, p);
	double l = CLAMP(v[BI_L].i, 0, pw), r = CLAMP(v[BI_R].i, 0, pw - l), t = CLAMP(v[BI_T].i, 0, ph), b = CLAMP(v[BI_B].i, 0, ph - t);
	double kx = l + r > w ? w / (l + r) : 1, ky = t + b > h ? h / (t + b) : 1;
	double sx[] = {0, l, pw - r, pw}, sy[] = {0, t, ph - b, ph}, dx[] = {0, l * kx, w - r * kx, w}, dy[] = {0, t * ky, h - b * ky, h};
	for (int j = 0; j < 3; j++)
		for (int i = 0; i < 3; i++) {
			double cw = sx[i + 1] - sx[i], chh = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
			if (cw <= 0 || chh <= 0 || dw <= 0 || dh <= 0) continue;
			int xm = i == 1 ? v[BI_HTILE].i : 0, ym = j == 1 ? v[BI_VTILE].i : 0; // 0 stretch, 1 repeat, 2 round
			double tw = !xm ? dw : xm == 2 ? dw / MAX(1, round(dw / cw)) : cw, th = !ym ? dh : ym == 2 ? dh / MAX(1, round(dh / chh)) : chh;
			if (dw / tw * (dh / th) > 4096) tw = dw, th = dh;
			for (double y = 0; y < dh - 1e-6; y += th)
				for (double x = 0; x < dw - 1e-6; x += tw) {
					double ww = MIN(tw, dw - x), hh = MIN(th, dh - y);
					draw(m, p, (RectF) {(float) sx[i], (float) sy[j], (float) (cw * ww / tw), (float) (chh * hh / th)}, (RectF) {(float) (dx[i] + x), (float) (dy[j] + y), (float) ww, (float) hh});
				}
		}
	dl_set_matrix(pp->l, pp->m);
}

// ---- Types -----------------------------------------------------------------------------------------------
static const ItemVt im_vt = {.paint = im_paint, .geom = im_geom, .polish = im_polish, .window = im_window, .visible = im_visible}, bi_vt = {.paint = bi_paint, .geom = im_geom, .polish = im_polish, .window = im_window};
static void im_init(QObj* o) {
	Image* m = (Image*) o;
	m->it.vt = &im_vt;
	m->ssw = m->ssh = -1;
	m->dpr = 1;
}
static void bi_init(QObj* o) { ((Item*) o)->vt = &bi_vt; }
static void im_complete(QObj* o) {
	Image* m = (Image*) o;
	m->ready = true;
	if (*str_c(o->v[IM_SOURCE].s)) load(m);
	else metrics(m);
}
static void im_destroy(QObj* o) {
	Image* m = (Image*) o;
	stop_loading(m);
	frames_drop(m);
	drop_small(m);
	tex_unref(m->t);
	m->t = NULL;
}
static void frame_changed(QObj* o, int slot) {
	Image* m = (Image*) o;
	if (!m->fr) return;
	int i = o->v[slot].i, n = CLAMP(i, 0, m->fr->n - 1);
	if (i != n) o->v[slot].i = n;
	show_frame(m, n);
	anim_sync(m);
	if (obj_isa(o, &t_animimg)) emit_name(o, "frameChanged", 0, NULL);
}
static int loop_count(Image* m) { return m->it.o.v[AI_LOOPS].i > 0 ? m->it.o.v[AI_LOOPS].i : m->fr->loops; } // `loops` wins over the file
static void loops_changed(QObj* o, int slot) {
	if (((Image*) o)->fr) ((Image*) o)->loops_left = loop_count((Image*) o);
}
static void play_changed(QObj* o, int slot) {
	Image* m = (Image*) o;
	if (slot == AI_PLAYING && o->v[slot].b && m->fr) {
		if (!m->loops_left) m->loops_left = loop_count(m);
		if (o->v[IM_FRAME].i == m->fr->n - 1) {
			set_int(o, IM_FRAME, 0);
			return;
		}
	}
	anim_sync(m);
}
static const PropDef im_props[] = {{IM_SOURCE, "source", T_URL, .changed = source_changed}, {IM_STATUS, "status", T_INT, PF_RO}, {IM_PROGRESS, "progress", T_REAL, PF_RO}, {IM_ASYNC, "asynchronous", T_BOOL}, {IM_CACHE, "cache", T_BOOL, .def = 1}, {IM_MIRROR, "mirror", T_BOOL, .changed = look_changed}, {IM_VMIRROR, "mirrorVertically", T_BOOL, .changed = look_changed},
    {IM_SSW, "sourceSize.width", T_INT, PF_RESET, .set = ss_set}, {IM_SSH, "sourceSize.height", T_INT, PF_RESET, .set = ss_set}, {IM_AUTO, "autoTransform", T_BOOL}, {IM_FRAME, "currentFrame", T_INT, .changed = frame_changed}, {IM_FRAMES, "frameCount", T_INT, PF_RO}, {IM_RETAIN, "retainWhileLoading", T_BOOL},
    {IM_FILL, "fillMode", T_INT, .changed = fill_changed}, {IM_PW, "paintedWidth", T_REAL, PF_RO}, {IM_PH, "paintedHeight", T_REAL, PF_RO}, {IM_HALIGN, "horizontalAlignment", T_INT, .def = 4, .changed = look_changed}, {IM_VALIGN, "verticalAlignment", T_INT, .def = 128, .changed = look_changed}, {IM_MIPMAP, "mipmap", T_BOOL, .changed = look_changed}, {IM_CLIPRECT, "sourceClipRect", T_VAR}};
static const PropDef ai_props[] = {{AI_PLAYING, "playing", T_BOOL, .def = 1, .changed = play_changed}, {AI_PAUSED, "paused", T_BOOL, .changed = play_changed}, {AI_SPEED, "speed", T_REAL, .def = 1, .changed = play_changed}, {AI_LOOPS, "loops", T_INT, .def = -1, .changed = loops_changed}, {AI_FINISH, "finishBehavior", T_INT}};
static const SigDef ai_sigs[] = {{"finished", NULL}, {"frameChanged", NULL}};
static const EnumDef ai_enums[] = {{"Infinite", -1}, {"FinishAtInitialFrame", 0}, {"FinishAtFinalFrame", 1}};
static const PropDef bi_props[] = {{BI_L, "border.left", T_INT, .changed = look_changed}, {BI_R, "border.right", T_INT, .changed = look_changed}, {BI_T, "border.top", T_INT, .changed = look_changed}, {BI_B, "border.bottom", T_INT, .changed = look_changed}, {BI_HTILE, "horizontalTileMode", T_INT, .changed = look_changed}, {BI_VTILE, "verticalTileMode", T_INT, .changed = look_changed}};
static const EnumDef im_enums[] = {{"Null", 0}, {"Ready", 1}, {"Loading", 2}, {"Error", 3}, {"Stretch", 0}, {"PreserveAspectFit", 1}, {"PreserveAspectCrop", 2}, {"Tile", 3}, {"TileVertically", 4}, {"TileHorizontally", 5}, {"Pad", 6}, {"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignTop", 32}, {"AlignBottom", 64}, {"AlignVCenter", 128}};
static const EnumDef bi_enums[] = {{"Stretch", 0}, {"Repeat", 1}, {"Round", 2}};
static TypeDef t_image = {.name = "Image", .module = "QtQuick", .super = &t_item, .size = sizeof(Image), .nslots = IMAGE_NSLOTS, PROPS(im_props), ENUMS(im_enums), .init = im_init, .complete = im_complete, .destroy = im_destroy};
static TypeDef t_animimg = {.name = "AnimatedImage", .module = "QtQuick", .super = &t_image, .size = sizeof(Image), .nslots = ANIMATED_NSLOTS, PROPS(ai_props), SIGS(ai_sigs), ENUMS(ai_enums)};
static TypeDef t_borderimg = {.name = "BorderImage", .module = "QtQuick", .super = &t_image, .size = sizeof(Image), .nslots = BORDER_NSLOTS, PROPS(bi_props), ENUMS(bi_enums), .init = bi_init};
void reg_image(void) {
	TypeDef* t[] = {&t_image, &t_animimg, &t_borderimg};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
