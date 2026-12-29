// window: PanelWindow, FloatingWindow, PopupWindow, WlSessionLock, Region, ShellScreen.
//
// Properties only record what is wanted; win_sync() reconciles the Wayland surface once per loop pass, so a
// burst of changes (or a hide followed by a show) costs a single request.
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"
#include "wl.h"
#include "xdg-activation-v1-client-protocol.h"
#include <math.h>

typedef enum { WK_PANEL, WK_FLOAT, WK_POPUP, WK_LOCK } WinKind;
// A surface and the window it currently belongs to. On reload surfaces move to the new generation's windows.
typedef struct Host { Win* w; WlSurf* s; WinKind kind; char *ns, *out; int layer; unsigned anchors; int cw, ch; /* last configured size */ bool focus; } Host;
typedef struct { int x0, y0, x1, y1; } Box;
typedef Vec(Box) Rgn; // disjoint boxes
struct Win {
	QObj o;
	WinKind kind;
	Item* root;
	struct WinInput* in;
	Host* h;
	DList *cur, *prev;
	bool ready, wants, queued, drawn, opaque_set, own_screen, resize_pending;
	Rgn mask, blur;
	int mask_n, blur_n; // -2: never sent, -1: none
	QObj* blur_region;
	Win* next;
};
enum { WN_CONTENT, WN_VISIBLE, WN_BACKING, WN_IW, WN_IH, WN_W, WN_H, WN_DPR, WN_SCREEN, WN_TRANSFORM, WN_COLOR, WN_MASK, WN_OPAQUE, WN_UPDATES, WN_DATA, WN_RELOAD, WN_NSLOTS };
enum { PN_AL = WN_NSLOTS, PN_AR, PN_AT, PN_AB, PN_ML, PN_MR, PN_MT, PN_MB, PN_ZONE, PN_MODE, PN_ABOVE, PN_FOCUSABLE, PN_LAYER, PN_NS, PN_KBD, PN_NSLOTS };
enum { FW_TITLE = WN_NSLOTS, FW_MINW, FW_MINH, FW_MAXW, FW_MAXH, FW_MINIMIZED, FW_MAXIMIZED, FW_FULLSCREEN, FW_PARENT, FW_NSLOTS };
enum { QW_WINDOW, QW_CONTENT, QW_W, QW_H, QW_ACTIVE, QW_FOCUS, QW_VISIBILITY, QW_SCREEN, QW_NSLOTS };
enum { PW_PARENT = WN_NSLOTS, PW_RX, PW_RY, PW_ANCHOR, PW_GRAB, PW_NSLOTS };
enum { PA_WINDOW, PA_ITEM, PA_RX, PA_RY, PA_RW, PA_RH, PA_ML, PA_MR, PA_MT, PA_MB, PA_EDGES, PA_GRAVITY, PA_ADJ, PA_NSLOTS };
// Screen.width and friends: the screen of the window around whatever asks.
enum { SC_NAME, SC_MODEL, SC_MAKER, SC_SERIAL, SC_W, SC_H, SC_AW, SC_AH, SC_VX, SC_VY, SC_PPD, SC_DPR, SC_ORI, SC_PORI, SC_NSLOTS };
enum { SCR_NAME, SCR_MODEL, SCR_SERIAL, SCR_X, SCR_Y, SCR_W, SCR_H, SCR_PPD, SCR_LPD, SCR_DPR, SCR_ORI, SCR_PORI, SCR_NSLOTS };
enum { RG_SHAPE, RG_OP, RG_ITEM, RG_X, RG_Y, RG_W, RG_H, RG_R, RG_TL, RG_TR, RG_BL, RG_BR, RG_REGIONS, RG_NSLOTS };

static Win* wins;
static Vec(Win*) dirty;
static Vec(Host*) spare; // surfaces waiting for a new owner during a reload
static bool reloading;
static TypeDef t_win, t_panel, t_float, t_popup, t_locksurf, t_anchor, t_region, t_screen, t_wlr, t_wlr_att, t_qswin_att, t_qtwin;
static int s_closed, s_anchoring, s_swapped;
extern __attribute__((weak)) QObj* (*hook_screen_for_output)(const char* name);
extern __attribute__((weak)) WlSurf* (*hook_surf_for_window)(QObj* window);
extern __attribute__((weak)) int (*hook_region_rects)(QObj* region, QObj* window, RectI** out);
extern __attribute__((weak)) void hypr_surface_changed(QObj* window);

static Win* as_win(QObj* o) { return o && obj_alive(o) && (obj_isa(o, &t_win) || obj_isa(o, &t_locksurf)) ? (Win*) o : NULL; }
QObj* win_obj(Win* w) { return &w->o; }
struct WinInput* win_input_of(Win* w) { return w->in; }
// For setters: set_obj() on their own slot would call them again.
static void put_obj(QObj* o, int slot, QObj* v) {
	if (o->v[slot].o == v) return;
	slot_store(o, slot, v_obj(v));
	slot_notify(o, slot);
}
double win_scale(Win* w) { return w->o.v[WN_DPR].d; }
WlSurf* win_surf(QObj* o) {
	Win* w = as_win(o);
	return w && w->h ? w->h->s : NULL;
}
void win_schedule(Win* w) {
	if (w->h) wl_surf_request_frame(w->h->s);
}
void win_set_cursor(Win* w, int shape) {
	if (w->h) wl_surf_set_cursor(w->h->s, shape);
}
void win_text_cursor(Win* w, bool on, RectF r) {
	if (w->h) wl_surf_text_input(w->h->s, on, (RectI) {(int) r.x, (int) r.y, (int) ceilf(r.w), (int) ceilf(r.h)});
}

// ---- Screens ------------------------------------------------------------------------------------
typedef struct { QObj o; WlOut* out; char* name; } Screen;
static Vec(Screen*) screens;
void (*win_screens_changed)(void);
int screen_count(void) { return screens.n; }
QObj* screen_at(int i) { return i >= 0 && i < screens.n ? &screens.d[i]->o : NULL; }
static QObj* screen_for(WlOut* out) {
	for (int i = 0; i < screens.n; i++)
		if (screens.d[i]->out == out) return &screens.d[i]->o;
	return NULL;
}
static QObj* screen_named(const char* name) {
	for (int i = 0; name && i < screens.n; i++)
		if (!strcmp(screens.d[i]->name, name)) return &screens.d[i]->o;
	return NULL;
}
static WlOut* out_of(QObj* screen) { return screen && obj_isa(screen, &t_screen) ? ((Screen*) screen)->out : NULL; }
WlOut* screen_output(QObj* screen) { return out_of(screen); }
QObj* screen_of_output(WlOut* o) { return screen_for(o); }
static void screen_fill(Screen* s) {
	const WlOut* o = s->out;
	QObj* q = obj_ref(&s->o);
	bool sideways = o->transform & 1;
	double mm = sideways ? o->phys_h : o->phys_w;
	set_str(q, SCR_NAME, o->name ? o->name : "");
	set_str(q, SCR_MODEL, o->model ? o->model : "");
	set_int(q, SCR_X, o->x);
	set_int(q, SCR_Y, o->y);
	set_int(q, SCR_W, o->w);
	set_int(q, SCR_H, o->h);
	set_real(q, SCR_PPD, mm > 0 ? o->w / mm : 96 / 25.4);
	set_real(q, SCR_DPR, MAX(o->scale, 1));
	set_int(q, SCR_ORI, o->h > o->w ? 1 : 2);
	set_int(q, SCR_PORI, o->mode_h > o->mode_w ? 1 : 2);
	obj_unref(q);
}
static void retarget_all(void);
static void lock_outputs(void);
static void on_output(WlOut* o, bool added) {
	if (added) {
		Screen* s = (Screen*) obj_new(&t_screen, NULL);
		s->out = o;
		s->name = xstrdup(o->name ? o->name : "");
		screen_fill(s);
		vec_push(&screens, s);
	} else
		for (int i = 0; i < screens.n; i++) {
			Screen* s = screens.d[i];
			if (s->out != o) continue;
			vec_del(&screens, i);
			s->out = NULL;
			obj_delete_later(&s->o);
			break;
		}
	if (win_screens_changed) win_screens_changed();
	for (Win* w = wins; w; w = w->next) slot_notify(&w->o, WN_SCREEN);
	lock_outputs();
}
static void on_output_change(WlOut* o) {
	QObj* s = screen_for(o);
	if (s) screen_fill((Screen*) s);
}
static void screen_destroy(QObj* o) { free(((Screen*) o)->name); }
static JSValue screen_str(QObj* o, int argc, JSValueConst* argv) {
	char b[256];
	snprintf(b, sizeof b, "ShellScreen(name=%s)", ((Screen*) o)->name);
	return js_str(b);
}
#define RO(s, n, t) {s, n, t, PF_RO}
static const PropDef screen_props[] = {RO(SCR_NAME, "name", T_STR), RO(SCR_MODEL, "model", T_STR), RO(SCR_SERIAL, "serialNumber", T_STR), RO(SCR_X, "x", T_INT), RO(SCR_Y, "y", T_INT), RO(SCR_W, "width", T_INT), RO(SCR_H, "height", T_INT),
    RO(SCR_PPD, "physicalPixelDensity", T_REAL), {SCR_LPD, "logicalPixelDensity", T_REAL, PF_RO, .def = 96 / 25.4}, {SCR_DPR, "devicePixelRatio", T_REAL, PF_RO, .def = 1}, RO(SCR_ORI, "orientation", T_INT), RO(SCR_PORI, "primaryOrientation", T_INT)};
static const MethodDef screen_methods[] = {{"toString", screen_str, 0}};
static TypeDef t_screen = {.name = "ShellScreen", .module = "Quickshell", .size = sizeof(Screen), .nslots = SCR_NSLOTS, PROPS(screen_props), METHODS(screen_methods), .fl = TF_UNCREATABLE, .destroy = screen_destroy};

// ---- Region -----------------------------------------------------------------------------------------
typedef struct { QObj o; uint8_t own; } Region; // own: corners set individually
static int cmp_int(const void* a, const void* b) { return *(const int*) a - *(const int*) b; }
static void rgn_op(Rgn* a, const Rgn* b, int op) { // 0 union, 1 subtract, 2 intersect, 3 xor
	if (!b->n && op != 2) return;
	int ny = 0, *ys = xmalloc(sizeof(int) * (size_t) (2 * (a->n + b->n) + 1)), *xs = xmalloc(sizeof(int) * (size_t) (2 * (a->n + b->n) + 1));
	const Rgn* in[2] = {a, b};
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < in[k]->n; i++) ys[ny++] = in[k]->d[i].y0, ys[ny++] = in[k]->d[i].y1;
	qsort(ys, (size_t) ny, sizeof(int), cmp_int);
	Rgn out = {0};
	int band = 0, band_n = 0; // the previous band's boxes, for merging equal neighbours vertically
	for (int y = 0; y + 1 < ny; y++) {
		if (ys[y] == ys[y + 1]) continue;
		int nx = 0, start = out.n;
		for (int k = 0; k < 2; k++)
			for (int i = 0; i < in[k]->n; i++)
				if (in[k]->d[i].y0 <= ys[y] && in[k]->d[i].y1 >= ys[y + 1]) xs[nx++] = in[k]->d[i].x0, xs[nx++] = in[k]->d[i].x1;
		qsort(xs, (size_t) nx, sizeof(int), cmp_int);
		for (int x = 0; x + 1 < nx; x++) {
			if (xs[x] == xs[x + 1]) continue;
			bool hit[2] = {0};
			for (int k = 0; k < 2; k++)
				for (int i = 0; i < in[k]->n && !hit[k]; i++) hit[k] = in[k]->d[i].y0 <= ys[y] && in[k]->d[i].y1 >= ys[y + 1] && in[k]->d[i].x0 <= xs[x] && in[k]->d[i].x1 >= xs[x + 1];
			if (!(op == 0 ? hit[0] || hit[1] : op == 1 ? hit[0] && !hit[1] : op == 2 ? hit[0] && hit[1] : hit[0] != hit[1])) continue;
			if (out.n > start && out.d[out.n - 1].x1 == xs[x]) out.d[out.n - 1].x1 = xs[x + 1];
			else {
				Box bx = {xs[x], ys[y], xs[x + 1], ys[y + 1]};
				vec_push(&out, bx);
			}
		}
		int n = out.n - start;
		bool same = n && n == band_n && band + band_n == start;
		for (int i = 0; i < n && same; i++) same = out.d[band + i].x0 == out.d[start + i].x0 && out.d[band + i].x1 == out.d[start + i].x1 && out.d[band + i].y1 == ys[y];
		if (same) {
			for (int i = 0; i < n; i++) out.d[band + i].y1 = ys[y + 1];
			out.n = start;
		} else band = start, band_n = n;
	}
	free(xs);
	free(ys);
	vec_free(a);
	*a = out;
}
static void rgn_ellipse(Rgn* r, int x, int y, int w, int h, Box keep) { // rows of the ellipse inside `keep`
	for (int i = MAX(0, keep.y0 - y); i < h && y + i < keep.y1; i++) {
		double t = (i + .5 - h / 2.) / (h / 2.), half = w / 2. * sqrt(MAX(0, 1 - t * t));
		Box b = {MAX(keep.x0, (int) lround(x + w / 2. - half)), y + i, MIN(keep.x1, (int) lround(x + w / 2. + half)), y + i + 1};
		if (b.x1 > b.x0) vec_push(r, b);
	}
}
static void corner(Rgn* r, Box c, int ex, int ey, int rad) {
	Rgn box = {0}, el = {0};
	vec_push(&box, c);
	rgn_ellipse(&el, ex, ey, rad * 2, rad * 2, c);
	rgn_op(&box, &el, 1);
	rgn_op(r, &box, 1);
	vec_free(&box);
	vec_free(&el);
}
static void region_apply(QObj* o, Rgn* r, int depth);
static Rgn region_build(QObj* o, int depth) {
	const Val* v = o->v;
	Rgn r = {0};
	QObj* it = slot_obj(o, RG_ITEM);
	int x = v[RG_X].i, y = v[RG_Y].i, w = v[RG_W].i, h = v[RG_H].i;
	if (it && as_item(it)) {
		double ax = 0, ay = 0, bx = item_w((Item*) it), by = item_h((Item*) it);
		item_map((Item*) it, NULL, &ax, &ay);
		item_map((Item*) it, NULL, &bx, &by);
		x = (int) ax, y = (int) ay, w = (int) ceil(bx - ax), h = (int) ceil(by - ay);
	}
	x = CLAMP(x, -32768, 32767), y = CLAMP(y, -32768, 32767), w = CLAMP(w, 0, 32767), h = CLAMP(h, 0, 32767);
	Box all = {x, y, x + w, y + h};
	if (w && h) {
		if (v[RG_SHAPE].i == 1) rgn_ellipse(&r, x, y, w, h, all);
		else {
			vec_push(&r, all);
			int c[4]; // tl tr bl br
			for (int i = 0; i < 4; i++) c[i] = MAX(0, ((Region*) o)->own & 1 << i ? v[RG_TL + i].i : v[RG_R].i);
			double top = c[0] + c[1] > w ? (double) w / (c[0] + c[1]) : 1, bot = c[2] + c[3] > w ? (double) w / (c[2] + c[3]) : 1;
			double left = c[0] + c[2] > h ? (double) h / (c[0] + c[2]) : 1, right = c[1] + c[3] > h ? (double) h / (c[1] + c[3]) : 1;
			c[0] = (int) (c[0] * MIN(top, left)), c[1] = (int) (c[1] * MIN(top, right)), c[2] = (int) (c[2] * MIN(bot, left)), c[3] = (int) (c[3] * MIN(bot, right));
			if (c[0]) corner(&r, (Box) {x, y, x + c[0], y + c[0]}, x, y, c[0]);
			if (c[1]) corner(&r, (Box) {x + w - c[1], y, x + w, y + c[1]}, x + w - 2 * c[1], y, c[1]);
			if (c[2]) corner(&r, (Box) {x, y + h - c[2], x + c[2], y + h}, x, y + h - 2 * c[2], c[2]);
			if (c[3]) corner(&r, (Box) {x + w - c[3], y + h - c[3], x + w, y + h}, x + w - 2 * c[3], y + h - 2 * c[3], c[3]);
		}
	}
	const ObjList* l = v[RG_REGIONS].l;
	for (int i = 0; l && i < l->n && depth < 32; i++)
		if (obj_alive(l->d[i]) && obj_isa(l->d[i], &t_region)) region_apply(l->d[i], &r, depth + 1);
	return r;
}
static void region_apply(QObj* o, Rgn* r, int depth) {
	Rgn b = region_build(o, depth);
	rgn_op(r, &b, o->v[RG_OP].i);
	vec_free(&b);
}
static Rgn region_for(QObj* region, Win* w) {
	if (region->v[RG_OP].i == 0) return region_build(region, 0);
	Rgn r = {0};
	Box all = {0, 0, w->o.v[WN_W].i, w->o.v[WN_H].i};
	vec_push(&r, all);
	region_apply(region, &r, 0);
	return r;
}
static RectI* rgn_rects(const Rgn* r) {
	RectI* q = xmalloc(sizeof(RectI) * (size_t) MAX(r->n, 1));
	for (int i = 0; i < r->n; i++) q[i] = (RectI) {r->d[i].x0, r->d[i].y0, r->d[i].x1 - r->d[i].x0, r->d[i].y1 - r->d[i].y0};
	return q;
}
int region_rects(QObj* region, QObj* window, RectI** out) {
	Win* w = as_win(window);
	if (!w || !obj_isa(region, &t_region)) return -1;
	Rgn r = region_for(region, w);
	*out = rgn_rects(&r);
	int n = r.n;
	vec_free(&r);
	return n;
}
static void region_changed(QObj* o, int slot) {
	for (QObj* r = o; r && obj_isa(r, &t_region); r = r->parent) emit_name(r, "changed", 0, NULL);
	for (Win* w = wins; w; w = w->next)
		if (w->o.v[WN_MASK].o || w->blur_region) win_schedule(w);
	if (slot == RG_R)
		for (int i = 0; i < 4 && obj_alive(o); i++)
			if (!(((Region*) o)->own & 1 << i)) set_int(o, RG_TL + i, o->v[RG_R].i);
}
static bool region_corner(QObj* o, int slot, const Val* v) {
	Region* r = (Region*) o;
	uint8_t bit = (uint8_t) (1 << (slot - RG_TL));
	r->own = v ? r->own | bit : r->own & (uint8_t) ~bit;
	int n = v ? v->i : o->v[RG_R].i;
	if (o->v[slot].i == n) return true;
	o->v[slot].i = n;
	slot_notify(o, slot);
	region_changed(o, slot);
	return true;
}
#define RP(s, n) {s, n, T_INT, .changed = region_changed}
#define RC(s, n) {s, n, T_INT, PF_RESET, .set = region_corner}
static const PropDef region_props[] = {RP(RG_SHAPE, "shape"), RP(RG_OP, "intersection"), {RG_ITEM, "item", T_OBJ, .changed = region_changed}, RP(RG_X, "x"), RP(RG_Y, "y"), RP(RG_W, "width"), RP(RG_H, "height"), RP(RG_R, "radius"),
    RC(RG_TL, "topLeftRadius"), RC(RG_TR, "topRightRadius"), RC(RG_BL, "bottomLeftRadius"), RC(RG_BR, "bottomRightRadius"), {RG_REGIONS, "regions", T_LIST, .changed = region_changed}};
static const SigDef region_sigs[] = {{"changed", NULL}};
static TypeDef t_region = {.name = "Region", .module = "Quickshell", .size = sizeof(Region), .nslots = RG_NSLOTS, PROPS(region_props), SIGS(region_sigs), .default_prop = "regions"};

// ---- Surfaces ------------------------------------------------------------------------------------------
static void host_free(Host* h) {
	wl_surf_free(h->s);
	free(h->ns);
	free(h->out);
	free(h);
}
static void win_drop(Win* w) { // lose the surface
	Host* h = w->h;
	if (!h) return;
	w->h = NULL;
	w->drawn = false;
	w->mask_n = w->blur_n = -2;
	h->w = NULL;
	win_pointer(w->in, 4, 0, 0, 0, 0, 0, 0, 0, false, now_ms(), false);
	win_focus(w->in, false);
	if (reloading && (h->kind == WK_PANEL || h->kind == WK_LOCK)) vec_push(&spare, h);
	else host_free(h);
	if (hypr_surface_changed && obj_alive(&w->o)) hypr_surface_changed(&w->o);
}
static void flush_dirty(void* ud);
static void win_queue(Win* w) {
	if (w->queued || !w->ready) return;
	w->queued = true;
	vec_push(&dirty, w);
	if (dirty.n == 1) loop_defer(flush_dirty, &dirty);
}
static void put_size(Win* w, int width, int height) {
	QObj* o = &w->o;
	bool ch = o->v[WN_W].i != width || o->v[WN_H].i != height;
	if (!ch) return;
	o->v[WN_W].i = width == o->v[WN_W].i ? width : (slot_store(o, WN_W, v_int(width)), width);
	slot_store(o, WN_H, v_int(height));
	item_set_size(w->root, width, height); // both known before anything reacts
	slot_notify(o, WN_W);
	if (obj_alive(o)) slot_notify(o, WN_H);
	if (obj_alive(o)) slot_notify(o, WN_TRANSFORM);
	if (obj_alive(o)) win_schedule(w);
}
static bool send_region(Win* w, QObj* region, Rgn* last, int* last_n) { // true when it changed
	if (!region) {
		bool ch = *last_n >= 0 || *last_n == -2;
		*last_n = -1;
		return ch;
	}
	Rgn r = region_for(region, w);
	bool same = *last_n == r.n && !(r.n && memcmp(r.d, last->d, sizeof(Box) * (size_t) r.n));
	vec_free(last);
	*last = r;
	*last_n = r.n;
	return !same;
}
static QObj* live_region(QObj* o) { return o && obj_alive(o) && obj_isa(o, &t_region) ? o : NULL; }
static void queue_children(Win* w);
static void on_frame(void* ud) {
	Host* h = ud;
	Win* w = h->w;
	if (!w) return;
	QObj* o = obj_ref(&w->o);
	anim_run(now_ms());
	scene_polish();
	if (!obj_alive(o) || w->h != h || !o->v[WN_UPDATES].b) {
		obj_unref(o);
		return;
	}
	if (send_region(w, live_region(slot_obj(o, WN_MASK)), &w->mask, &w->mask_n)) {
		RectI* q = rgn_rects(&w->mask);
		wl_surf_set_input_region(h->s, q, w->mask_n);
		free(q);
	}
	if (send_region(w, live_region(w->blur_region), &w->blur, &w->blur_n)) {
		RectI* q = rgn_rects(&w->blur);
		wl_surf_set_blur_region(h->s, q, w->blur_n);
		free(q);
	}
	int width = o->v[WN_W].i, height = o->v[WN_H].i;
	dl_clear(w->cur);
	Paint p = {.l = w->cur, .m = mat_id(), .alpha = 1, .scale = (float) wl_surf_scale(h->s), .clip = {0, 0, (float) width, (float) height}};
	item_paint(w->root, &p);
	uint32_t c = o->v[WN_COLOR].c;
	wl_surf_present(h->s, w->cur, w->drawn ? w->prev : NULL, width, height, c, w->opaque_set ? o->v[WN_OPAQUE].b : c >> 24 == 255);
	DList* t = w->prev;
	w->prev = w->cur;
	w->cur = t;
	win_hover_refresh(w->in);
	emit0(o, s_swapped);
	if (!obj_alive(o) || w->h != h) {
		obj_unref(o);
		return;
	}
	if (!w->drawn) {
		w->drawn = true;
		if (hypr_surface_changed) hypr_surface_changed(o);
		queue_children(w);
	}
	obj_unref(o);
}
static void on_configure(void* ud, int width, int height) {
	Host* h = ud;
	Win* w = h->w;
	h->cw = width, h->ch = height;
	if (!w) return;
	QObj* o = obj_ref(&w->o);
	put_size(w, width > 0 ? width : MAX(1, o->v[WN_IW].i), height > 0 ? height : MAX(1, o->v[WN_IH].i));
	obj_unref(o);
}
static void win_retarget(Win* w);
static void on_closed(void* ud) {
	Win* w = ((Host*) ud)->w;
	if (!w) return;
	QObj* o = obj_ref(&w->o);
	win_drop(w);
	w->wants = false;
	win_retarget(w);
	if (obj_alive(o) && w->kind != WK_LOCK) emit0(o, s_closed);
	obj_unref(o);
}
static void on_scale(void* ud, double s) {
	Win* w = ((Host*) ud)->w;
	if (!w) return;
	set_real(&w->o, WN_DPR, s);
	win_schedule(w);
}
static void on_surf_output(void* ud, WlOut* out, bool enter) {
	Win* w = ((Host*) ud)->w;
	QObj* s = enter ? screen_for(out) : NULL;
	if (!w || !s || w->own_screen || slot_obj(&w->o, WN_SCREEN) == s) return;
	slot_store(&w->o, WN_SCREEN, v_obj(s)); // set_obj would go through set_screen, which popups refuse
	slot_notify(&w->o, WN_SCREEN);
}
#define IN(ud) Win* w = ((Host*) (ud))->w; if (!w) return
static void on_enter(void* ud, double x, double y) { IN(ud); win_pointer(w->in, 1, x, y, 0, 0, 0, 0, 0, false, now_ms(), false); }
static void on_leave(void* ud) { IN(ud); win_pointer(w->in, 4, 0, 0, 0, 0, 0, 0, 0, false, now_ms(), false); }
static void on_motion(void* ud, double x, double y, uint32_t t) { IN(ud); win_pointer(w->in, 1, x, y, 0, 0, 0, 0, 0, false, now_ms(), false); }
static void on_button(void* ud, double x, double y, int b, bool down, uint32_t t) { IN(ud); if (down && platform_menu_dismiss()) return; win_pointer(w->in, down ? 0 : 2, x, y, b, 0, 0, 0, 0, false, now_ms(), false); }
static void on_wheel(void* ud, double x, double y, double ax, double ay, double px, double py, bool inv) { IN(ud); win_pointer(w->in, 3, x, y, 0, ax, ay, px, py, inv, now_ms(), false); }
static void on_key(void* ud, int key, uint32_t scan, const char* text, bool down, bool repeat) {
	IN(ud);
	if (platform_menu_key(key, down, repeat)) return;
	KeyEvent e = {.key = key, .scan = scan, .text = text ? text : "", .mods = wl_modifiers(), .down = down, .repeat = repeat};
	win_key(w->in, &e);
}
enum { QT_FLAGS = FW_NSLOTS, QT_MODALITY, QT_X, QT_Y, QT_VISIBILITY, QT_ACTIVE, QT_FOCUS, QT_OPACITY, QT_MINW, QT_MINH, QT_MAXW, QT_MAXH, QT_TRANSIENT, QT_NSLOTS };
static void tell_qt(QObj* o, int slot) {
	if (obj_alive(o) && obj_isa(o, &t_qtwin)) slot_notify(o, slot);
}
static void tell_active(Item* it, int slot) { // Window.active and Window.activeFocusItem on whatever asked for them
	QObj* a = it->o.att ? attached_get(&it->o, &t_qtwin, false) : NULL;
	if (a) slot_notify(a, slot);
	if (!obj_alive(&it->o)) return;
	for (int i = it->nch - 1; i >= 0; i--)
		if (i < it->nch) tell_active(it->ch[i], slot);
}
static void on_focus(void* ud, bool in) {
	((Host*) ud)->focus = in;
	IN(ud);
	QObj* o = obj_ref(&w->o);
	win_focus(w->in, in);
	if (obj_alive(o)) tell_active(w->root, QW_ACTIVE);
	tell_qt(o, QT_ACTIVE);
	obj_unref(o);
}
static void focus_moved(Item* root) {
	Win* w = item_win(root);
	if (!w || !obj_alive(&w->o) || !obj_alive(&root->o)) return;
	QObj* o = obj_ref(&w->o);
	tell_active(root, QW_FOCUS);
	tell_qt(o, QT_FOCUS);
	obj_unref(o);
}
static int touch_id = -1; // one finger drives the pointer
static void on_touch(void* ud, int id, int phase, double x, double y) {
	IN(ud);
	if (phase == 0 && touch_id < 0) touch_id = id;
	if (id != touch_id && phase != 3) return;
	if (phase >= 2) touch_id = -1;
	if (phase == 0 && platform_menu_dismiss()) return;
	win_pointer(w->in, phase == 0 ? 0 : phase == 1 ? 1 : 2, phase == 3 ? -1e6 : x, phase == 3 ? -1e6 : y, phase == 1 ? 0 : 1, 0, 0, 0, 0, false, now_ms(), true);
}
static void on_state(void* ud, bool max, bool full, bool active, bool resizing) {
	IN(ud);
	if (w->kind != WK_FLOAT) return;
	QObj* o = obj_ref(&w->o);
	const struct { int slot; bool v; } st[] = {{FW_MAXIMIZED, max}, {FW_FULLSCREEN, full}, {FW_MINIMIZED, active ? false : o->v[FW_MINIMIZED].b}};
	for (int i = 0; i < LEN(st) && obj_alive(o); i++) { // set_bool would go through float_state and only ask again
		if (o->v[st[i].slot].b == st[i].v) continue;
		o->v[st[i].slot].b = st[i].v;
		slot_notify(o, st[i].slot);
		tell_qt(o, QT_VISIBILITY);
	}
	obj_unref(o);
}
static void on_text(void* ud, const char* pre, const char* commit, int before, int after) { IN(ud); win_text_input(w->in, pre, commit, before, after); }
static const WlSurfCb surf_cb = {.configure = on_configure, .closed = on_closed, .frame = on_frame, .scale = on_scale, .output = on_surf_output, .pointer_enter = on_enter, .pointer_leave = on_leave, .pointer_motion = on_motion, .pointer_button = on_button,
    .wheel = on_wheel, .key = on_key, .focus = on_focus, .touch = on_touch, .toplevel_state = on_state, .text_input = on_text};

static Item* anchor_item(QObj* a) {
	QObj* i = slot_obj(a, PA_ITEM);
	return i ? as_item(i) : NULL;
}
static Win* anchor_win(QObj* a) {
	Item* i = anchor_item(a);
	if (i) return item_win(i);
	return as_win(slot_obj(a, PA_WINDOW));
}
static Win* win_parent(Win* w) {
	if (w->kind == WK_POPUP) return anchor_win(w->o.v[PW_ANCHOR].o);
	return w->kind == WK_FLOAT ? as_win(slot_obj(&w->o, FW_PARENT)) : NULL;
}
typedef struct { QObj o; bool rset, busy; } Anchor;
RectI anchor_rect(QObj* a) {
	const Val* v = a->v;
	double x = v[PA_RX].i, y = v[PA_RY].i, w = MAX(v[PA_RW].i, 1), h = MAX(v[PA_RH].i, 1);
	Item* it = anchor_item(a);
	if (it && !((Anchor*) a)->rset) x = y = 0, w = item_w(it), h = item_h(it);
	x += v[PA_ML].i, y += v[PA_MT].i, w -= v[PA_ML].i + v[PA_MR].i, h -= v[PA_MT].i + v[PA_MB].i;
	if (it) {
		RectF b = mat_bounds(item_mat(it), (RectF) {(float) x, (float) y, (float) w, (float) h});
		x = b.x, y = b.y, w = b.w, h = b.h;
	}
	return (RectI) {(int) lround(x), (int) lround(y), MAX((int) lround(w), 1), MAX((int) lround(h), 1)};
}
static unsigned panel_anchors(const Val* v) { return (v[PN_AT].b ? EDGE_TOP : 0) | (v[PN_AL].b ? EDGE_LEFT : 0) | (v[PN_AR].b ? EDGE_RIGHT : 0) | (v[PN_AB].b ? EDGE_BOTTOM : 0); }
static LayerOpts layer_opts(Win* w) {
	const Val* v = w->o.v;
	unsigned a = panel_anchors(v);
	bool hedge = v[PN_AL].b != v[PN_AR].b, vedge = v[PN_AT].b != v[PN_AB].b;
	int zone = v[PN_MODE].i == 1 ? -1 : v[PN_MODE].i == 0 ? v[PN_ZONE].i : 0;
	if (v[PN_MODE].i == 2 && vedge && !hedge) zone = v[WN_IH].i + v[v[PN_AT].b ? PN_MB : PN_MT].i;
	else if (v[PN_MODE].i == 2 && hedge && !vedge) zone = v[WN_IW].i + v[v[PN_AL].b ? PN_MR : PN_ML].i;
	return (LayerOpts) {.layer = CLAMP(v[PN_LAYER].i, 0, 3), .ns = str_c(v[PN_NS].s), .anchors = a, .exclusive_zone = zone, .keyboard = CLAMP(v[PN_KBD].i, 0, 2), .margin_l = v[PN_ML].i, .margin_r = v[PN_MR].i, .margin_t = v[PN_MT].i, .margin_b = v[PN_MB].i,
	    .output = w->own_screen ? out_of(slot_obj(&w->o, WN_SCREEN)) : NULL, .w = v[PN_AL].b && v[PN_AR].b ? 0 : MAX(v[WN_IW].i, 1), .h = v[PN_AT].b && v[PN_AB].b ? 0 : MAX(v[WN_IH].i, 1)};
}
static bool popup_opts(Win* w, Win* p, PopupOpts* out) { // false: a handler took away the popup, its parent or a surface
	QObj *a = obj_ref(w->o.v[PW_ANCHOR].o), *po = obj_ref(&p->o);
	Host *h = w->h, *ph = p->h;
	((Anchor*) a)->busy = true;
	emit0(a, s_anchoring);
	((Anchor*) a)->busy = false;
	bool ok = obj_alive(&w->o) && obj_alive(a) && obj_alive(po) && w->h == h && p->h == ph && w->o.v[WN_VISIBLE].b;
	const Val* v = a->v;
	if (ok) *out = (PopupOpts) {.parent = p->h->s, .anchor = anchor_rect(a), .edges = (unsigned) v[PA_EDGES].i, .gravity = (unsigned) v[PA_GRAVITY].i, .adjust = (unsigned) v[PA_ADJ].i, .w = MAX(w->o.v[WN_IW].i, 1), .h = MAX(w->o.v[WN_IH].i, 1), .grab = w->o.v[PW_GRAB].b};
	obj_unref(a);
	obj_unref(po);
	return ok;
}
static ToplevelOpts float_opts(Win* w) {
	const Val* v = w->o.v;
	Win* p = win_parent(w);
	ToplevelOpts t = {.title = str_c(v[FW_TITLE].s), .app_id = "org.quickshell", .w = MAX(v[WN_IW].i, 1), .h = MAX(v[WN_IH].i, 1), .parent = p && p->h ? p->h->s : NULL};
	t.min_w = v[FW_MINW].i, t.min_h = v[FW_MINH].i, t.max_w = v[FW_MAXW].i, t.max_h = v[FW_MAXH].i;
	if (t.max_w >= 16777215) t.max_w = 0;
	if (t.max_h >= 16777215) t.max_h = 0;
	return t;
}
static Host* take_spare(Win* w, const LayerOpts* l) { // a surface of the previous generation with the same place on screen
	for (int i = 0; i < spare.n; i++) {
		Host* h = spare.d[i];
		if (h->kind != w->kind || h->layer != l->layer || h->anchors != l->anchors || strcmp(h->ns, l->ns) || strcmp(h->out, l->output ? l->output->name : "")) continue;
		vec_del(&spare, i);
		h->w = w;
		return h;
	}
	return NULL;
}
static bool host_stale(Host* h, const LayerOpts* l) { return strcmp(h->ns, l->ns) || strcmp(h->out, l->output && l->output->name ? l->output->name : ""); }
static void win_sync(Win* w) {
	QObj* o = &w->o;
	if (!o->v[WN_VISIBLE].b || !wl_dpy()) {
		win_drop(w);
		return;
	}
	if (w->kind == WK_LOCK) return; // lock_show does it
	Host* h = w->h;
	LayerOpts l = {0};
	PopupOpts p = {0};
	Win* par = win_parent(w);
	if (w->kind == WK_PANEL) {
		l = layer_opts(w);
		if (h && host_stale(h, &l)) win_drop(w), h = NULL;
	} else if (w->kind == WK_POPUP) {
		if (!par || !par->h || !par->drawn) { // shown once the parent is
			win_drop(w);
			return;
		}
		if (h && h->ns && strtoull(h->ns, NULL, 16) != (uintptr_t) par->h) win_drop(w), h = NULL;
		if (!popup_opts(w, par, &p)) return;
	}
	if (h) {
		if (w->kind == WK_PANEL) {
			wl_surf_layer_update(h->s, &l);
			h->layer = l.layer, h->anchors = l.anchors;
		} else if (w->kind == WK_POPUP) wl_surf_popup_move(h->s, &p);
		else {
			ToplevelOpts t = float_opts(w);
			wl_surf_toplevel_update(h->s, &t);
		}
		win_schedule(w);
		return;
	}
	if (w->kind == WK_PANEL && (h = take_spare(w, &l))) {
		w->h = h;
		wl_surf_layer_update(h->s, &l);
		// The compositor only answers when something changed.
		put_size(w, l.w ? l.w : h->cw ? h->cw : MAX(1, o->v[WN_IW].i), l.h ? l.h : h->ch ? h->ch : MAX(1, o->v[WN_IH].i));
		on_scale(h, wl_surf_scale(h->s));
		win_schedule(w);
		return;
	}
	h = xcalloc(1, sizeof *h);
	h->w = w;
	h->kind = w->kind;
	w->h = h; // callbacks may run during creation
	if (w->kind == WK_PANEL) {
		h->ns = xstrdup(l.ns);
		h->out = xstrdup(l.output && l.output->name ? l.output->name : "");
		h->layer = l.layer, h->anchors = l.anchors;
		h->s = wl_surf_layer(&l, &surf_cb, h);
	} else if (w->kind == WK_POPUP) {
		char id[24];
		snprintf(id, sizeof id, "%llx", (unsigned long long) (uintptr_t) par->h);
		h->ns = xstrdup(id);
		h->s = wl_surf_popup(&p, &surf_cb, h);
	} else {
		ToplevelOpts t = float_opts(w);
		h->s = wl_surf_toplevel(&t, &surf_cb, h);
		if (h->s && o->v[FW_MAXIMIZED].b) wl_surf_set_maximized(h->s, true);
		if (h->s && o->v[FW_FULLSCREEN].b) wl_surf_set_fullscreen(h->s, true, NULL);
	}
	if (h->s) return;
	w->h = NULL;
	free(h->ns);
	free(h->out);
	free(h);
	warn("%s: the compositor cannot show this kind of window", o->type->name);
}
static void flush_dirty(void* ud) {
	int n = dirty.n; // what handlers add waits for the next pass
	for (int i = 0; i < n; i++) {
		Win* w = dirty.d[i];
		if (!w) continue;
		w->queued = false;
		dirty.d[i] = NULL;
		obj_ref(&w->o);
		win_sync(w);
		obj_unref(&w->o);
	}
	dirty.n -= n;
	if (!dirty.n) return;
	memmove(dirty.d, dirty.d + n, (size_t) dirty.n * sizeof *dirty.d);
	loop_defer(flush_dirty, &dirty);
}
static void queue_children(Win* w) {
	for (Win* c = wins; c; c = c->next)
		if (c != w && c->ready && win_parent(c) == w) win_queue(c);
}
static void put_visible(QObj* o, bool on) { // around the `set` hook, which records what was asked for
	if (o->v[WN_VISIBLE].b == on) return;
	slot_store(o, WN_VISIBLE, v_bool(on));
	slot_notify(o, WN_VISIBLE);
	tell_qt(o, QT_VISIBILITY);
}
// Recomputes `visible` from what was asked for and the parent's state.
static void win_retarget(Win* w) {
	QObj* o = &w->o;
	bool t = w->wants;
	Win* p = win_parent(w);
	if (w->kind == WK_POPUP) {
		if (p == w) warn("PopupWindow: anchor assigned to the window itself");
		t = t && p && p != w && p->o.v[WN_BACKING].b;
	} else if (p) t = t && p != w && p->o.v[WN_BACKING].b;
	if (!w->ready) {
		if (w->kind != WK_POPUP) put_visible(o, w->wants);
		return;
	}
	win_queue(w);
	if (o->v[WN_VISIBLE].b == t && o->v[WN_BACKING].b == t) return;
	obj_ref(o);
	if (!t) put_size(w, o->v[WN_IW].i, o->v[WN_IH].i);
	if (obj_alive(o)) set_bool(o, WN_BACKING, t);
	if (obj_alive(o)) put_visible(o, t);
	if (obj_alive(o)) slot_notify(o, WN_TRANSFORM);
	obj_unref(o);
	retarget_all();
}
static void retarget_all(void) { // children follow their parent
	static bool busy, again;
	if (busy) {
		again = true;
		return;
	}
	busy = true;
	for (int n = 0; n < 16; n++) {
		again = false;
		for (Win* w = wins; w && !again; w = w->next) {
			if (!w->ready || (w->kind != WK_POPUP && w->kind != WK_FLOAT)) continue;
			Win* p = win_parent(w);
			bool t = w->wants && (w->kind == WK_FLOAT ? !p || p->o.v[WN_BACKING].b : p && p != w && p->o.v[WN_BACKING].b);
			if (t != w->o.v[WN_VISIBLE].b) win_retarget(w), again = true;
		}
		if (!again) break;
	}
	busy = false;
}

// ---- Common window properties ------------------------------------------------------------------------------
static bool set_visible(QObj* o, int slot, const Val* v) {
	((Win*) o)->wants = v->b;
	win_retarget((Win*) o);
	return true;
}
static void implicit_changed(QObj* o, int slot) {
	Win* w = (Win*) o;
	if (!o->v[WN_BACKING].b || w->kind == WK_POPUP || (w->kind != WK_LOCK && !w->h)) put_size(w, o->v[WN_IW].i, o->v[WN_IH].i);
	if (!obj_alive(o) || w->kind == WK_FLOAT) return;
	if (w->kind == WK_POPUP && ((Anchor*) o->v[PW_ANCHOR].o)->busy) return; // popup_opts reads the size next
	win_queue(w);
}
static bool set_size(QObj* o, int slot, const Val* v) {
	bool wd = slot == WN_W;
	if (!obj_isa(o, &t_qtwin)) warn("%s: setting `%s` is deprecated, set `%s` instead", o->type->name, wd ? "width" : "height", wd ? "implicitWidth" : "implicitHeight");
	set_int(o, wd ? WN_IW : WN_IH, v->i);
	return true;
}
static bool set_screen(QObj* o, int slot, const Val* v) {
	Win* w = (Win*) o;
	if (w->kind == WK_POPUP) {
		warn("PopupWindow: the parent window decides the screen");
		return true;
	}
	QObj* s = v && v->o && obj_isa(v->o, &t_screen) ? v->o : NULL;
	w->own_screen = s != NULL;
	put_obj(o, slot, s);
	win_queue(w);
	return true;
}
static void screen_refresh(QObj* o, int slot) {
	if (slot_obj(o, slot)) return;
	Win *w = (Win*) o, *p = win_parent(w);
	QObj* s = p && p != w ? slot_obj(&p->o, WN_SCREEN) : NULL;
	slot_store(o, slot, v_obj(s ? s : screen_at(0)));
}
static void look_changed(QObj* o, int slot) { win_schedule((Win*) o); }
static bool set_opaque(QObj* o, int slot, const Val* v) {
	((Win*) o)->opaque_set = v != NULL;
	o->v[slot].b = v && v->b;
	slot_notify(o, slot);
	win_schedule((Win*) o);
	return true;
}
static void data_add(QObj* o, int slot, QObj* child) {
	Item* c = as_item(child);
	if (c) item_set_parent(c, ((Win*) o)->root, -1);
	else if (child->parent != o) obj_set_parent(child, o);
}
static JSValue data_get(QObj* o, int slot) { return obj_get(&((Win*) o)->root->o, "data"); }
static JSValue rect_js(double x, double y, double w, double h, bool rect) {
	JSValue r = JS_NewObject(js);
	js_set(r, "x", JS_NewNumber(js, x));
	js_set(r, "y", JS_NewNumber(js, y));
	if (rect) js_set(r, "width", JS_NewNumber(js, w)), js_set(r, "height", JS_NewNumber(js, h));
	return r;
}
static JSValue map_rect(Item* it, double x, double y, double w, double h, bool rect) {
	if (!rect) {
		item_map(it, NULL, &x, &y);
		return rect_js(x, y, 0, 0, false);
	}
	RectF b = mat_bounds(item_mat(it), (RectF) {(float) x, (float) y, (float) w, (float) h});
	return rect_js(b.x, b.y, b.w, b.h, true);
}
static Item* arg_item(int argc, JSValueConst* argv, bool rect, JSValue* fail) {
	QObj* q = js_obj(ARG(0));
	Item* it = q ? as_item(q) : NULL;
	if (it) return it;
	warn("cannot map the position of a null item");
	*fail = rect_js(0, 0, 0, 0, rect);
	return NULL;
}
static JSValue m_item_pos(QObj* o, int argc, JSValueConst* argv) {
	JSValue r;
	Item* it = arg_item(argc, argv, false, &r);
	return it ? map_rect(it, 0, 0, 0, 0, false) : r;
}
static JSValue m_item_rect(QObj* o, int argc, JSValueConst* argv) {
	JSValue r;
	Item* it = arg_item(argc, argv, true, &r);
	return it ? map_rect(it, 0, 0, item_w(it), item_h(it), true) : r;
}
static JSValue m_map(QObj* o, int argc, JSValueConst* argv) { // (item, point|rect) or (item, x, y[, w, h])
	JSValue r;
	bool obj = argc == 2 && JS_IsObject(argv[1]);
	double w = obj ? js_prop_num(argv[1], "width", NAN) : argc >= 5 ? js_num(argv[3]) : NAN;
	Item* it = arg_item(argc, argv, !isnan(w), &r);
	if (!it) return r;
	if (obj) return map_rect(it, js_prop_num(argv[1], "x", 0), js_prop_num(argv[1], "y", 0), w, js_prop_num(argv[1], "height", 0), !isnan(w));
	return map_rect(it, js_num(ARG(1)), js_num(ARG(2)), w, argc >= 5 ? js_num(argv[4]) : 0, !isnan(w));
}
static void win_init(QObj* o) {
	Win* w = (Win*) o;
	w->kind = obj_isa(o, &t_panel) ? WK_PANEL : obj_isa(o, &t_popup) ? WK_POPUP : obj_isa(o, &t_float) ? WK_FLOAT : WK_LOCK;
	w->wants = w->kind != WK_POPUP;
	w->mask_n = w->blur_n = -2;
	w->root = item_new(&t_item, NULL);
	obj_set_parent(&w->root->o, o);
	w->root->win = w;
	w->in = win_input_new(w, w->root);
	w->cur = dl_new();
	w->prev = dl_new();
	w->next = wins;
	wins = w;
	slot_store(o, WN_CONTENT, v_obj(&w->root->o));
	slot_store(o, WN_DPR, v_real(1));
	slot_store(o, WN_W, v_int(o->v[WN_IW].i));
	slot_store(o, WN_H, v_int(o->v[WN_IH].i));
	item_set_size(w->root, o->v[WN_IW].i, o->v[WN_IH].i);
}
static void win_complete(QObj* o) {
	Win* w = (Win*) o;
	w->ready = true;
	win_retarget(w);
	if (obj_alive(o) && o->v[WN_VISIBLE].b) tell_qt(o, QT_VISIBILITY);
}
static void win_destroy(QObj* o) {
	Win* w = (Win*) o;
	for (Win** p = &wins; *p; p = &(*p)->next)
		if (*p == w) {
			*p = w->next;
			break;
		}
	for (int i = 0; i < dirty.n; i++)
		if (dirty.d[i] == w) dirty.d[i] = NULL;
	w->ready = false;
	win_drop(w);
	slot_store(o, WN_BACKING, v_bool(false));
	win_input_free(w->in);
	dl_free(w->cur);
	dl_free(w->prev);
	vec_free(&w->mask);
	vec_free(&w->blur);
	if (w->blur_region) obj_unref(w->blur_region);
	retarget_all();
}
#define WIN_PROPS(size_set) \
	{WN_CONTENT, "contentItem", T_OBJ, PF_RO}, {WN_IW, "implicitWidth", T_INT, .def = 100, .changed = implicit_changed}, {WN_IH, "implicitHeight", T_INT, .def = 100, .changed = implicit_changed}, {WN_W, "width", T_INT, .def = 100, .set = size_set}, {WN_H, "height", T_INT, .def = 100, .set = size_set}, \
	    {WN_DPR, "devicePixelRatio", T_REAL, PF_RO, .def = 1}, {WN_SCREEN, "screen", T_OBJ, PF_RESET, .set = set_screen, .refresh = screen_refresh}, {WN_COLOR, "color", T_COLOR, .def = 0xffffffff, .changed = look_changed}, {WN_DATA, "data", T_LIST, .append = data_add, .js_get = data_get}, \
	    {WN_UPDATES, "updatesEnabled", T_BOOL, .def = 1, .changed = look_changed}, {WN_BACKING, "backingWindowVisible", T_BOOL, PF_RO}, {WN_MASK, "mask", T_OBJ, PF_RESET, .changed = look_changed}
static const PropDef win_props[] = {WIN_PROPS(set_size), {WN_RELOAD, "reloadableId", T_STR}, {WN_VISIBLE, "visible", T_BOOL, .def = 1, .set = set_visible}, {WN_TRANSFORM, "windowTransform", T_OBJ, PF_RO}, {WN_OPAQUE, "surfaceFormat.opaque", T_BOOL, PF_RESET, .set = set_opaque}};
static const SigDef win_sigs[] = {{"closed", NULL}, {"resourcesLost", NULL}, {"windowConnected", NULL}, {"frameSwapped", NULL}};
static const MethodDef win_methods[] = {{"itemPosition", m_item_pos, 1}, {"itemRect", m_item_rect, 1}, {"mapFromItem", m_map, 5}};
static TypeDef t_win = {.name = "QsWindow", .module = "Quickshell", .size = sizeof(Win), .nslots = WN_NSLOTS, PROPS(win_props), SIGS(win_sigs), METHODS(win_methods), .default_prop = "data", .fl = TF_UNCREATABLE, .init = win_init, .complete = win_complete, .destroy = win_destroy, .attached = &t_qswin_att};

// QsWindow.window on any item.
enum { QA_WINDOW, QA_CONTENT, QA_NSLOTS };
static Win* win_around(QObj* o) {
	for (; o; o = o->parent) {
		Item* it = as_item(o);
		if (it) return item_win(it);
		if (as_win(o)) return (Win*) o;
	}
	return NULL;
}
static void qa_refresh(QObj* o, int slot) {
	Win* w = win_around(o->parent);
	slot_store(o, slot, v_obj(!w ? NULL : slot == QA_WINDOW ? &w->o : &w->root->o));
}
static const PropDef qa_props[] = {{QA_WINDOW, "window", T_OBJ, PF_RO, .refresh = qa_refresh}, {QA_CONTENT, "contentItem", T_OBJ, PF_RO, .refresh = qa_refresh}};
static TypeDef t_qswin_att = {.name = "QsWindowAttached", .size = sizeof(QObj), .nslots = QA_NSLOTS, PROPS(qa_props), METHODS(win_methods), .fl = TF_ATTACHED_ONLY};
// Window.window and friends: the same for QtQuick code.
static void qw_refresh(QObj* o, int slot) {
	Win* w = win_around(o->parent);
	const Val* v = w ? w->o.v : NULL;
	switch (slot) {
	case QW_WINDOW: slot_store(o, slot, v_obj(w ? &w->o : NULL)); break;
	case QW_CONTENT: slot_store(o, slot, v_obj(w ? &w->root->o : NULL)); break;
	case QW_W: o->v[slot].i = w ? slot_get(&w->o, WN_W)->i : 0; break; // slot_get: whoever reads this follows the window
	case QW_H: o->v[slot].i = w ? slot_get(&w->o, WN_H)->i : 0; break;
	case QW_ACTIVE: o->v[slot].b = w && win_is_active(w->in); break;
	case QW_FOCUS: {
		Item* f = w ? win_focus_item(w->in) : NULL;
		slot_store(o, slot, v_obj(f ? &f->o : NULL));
		break;
	}
	case QW_VISIBILITY: o->v[slot].i = v && v[WN_BACKING].b ? 2 : 0; break;
	case QW_SCREEN: slot_store(o, slot, v_obj(w ? slot_obj(&w->o, WN_SCREEN) : NULL)); break;
	}
}
#define QW(s, n, t) {s, n, t, PF_RO, .refresh = qw_refresh}
static const PropDef qw_props[] = {QW(QW_WINDOW, "window", T_OBJ), QW(QW_CONTENT, "contentItem", T_OBJ), QW(QW_W, "width", T_INT), QW(QW_H, "height", T_INT), QW(QW_ACTIVE, "active", T_BOOL), QW(QW_FOCUS, "activeFocusItem", T_OBJ), QW(QW_VISIBILITY, "visibility", T_INT), QW(QW_SCREEN, "screen", T_OBJ)};
static void sc_refresh(QObj* o, int slot) {
	static const int8_t from[SC_NSLOTS] = {SCR_NAME, SCR_MODEL, -1, SCR_SERIAL, SCR_W, SCR_H, SCR_W, SCR_H, SCR_X, SCR_Y, SCR_PPD, SCR_DPR, SCR_ORI, SCR_PORI};
	Win* w = win_around(o->parent);
	QObj* s = w ? slot_get(&w->o, WN_SCREEN)->o : NULL;
	if (!s && screens.n) s = &screens.d[0]->o;
	if (!s || from[slot] < 0) return;
	const Val* v = slot_get(s, from[slot]);
	if (v->t == T_STR) slot_store(o, slot, v_str(str_ref(v->s)));
	else slot_store(o, slot, *v);
}
#define SC(s, n, t) {s, n, t, PF_RO, .refresh = sc_refresh}
static const PropDef sc_props[] = {SC(SC_NAME, "name", T_STR), SC(SC_MODEL, "model", T_STR), SC(SC_MAKER, "manufacturer", T_STR), SC(SC_SERIAL, "serialNumber", T_STR), SC(SC_W, "width", T_INT), SC(SC_H, "height", T_INT), SC(SC_AW, "desktopAvailableWidth", T_INT), SC(SC_AH, "desktopAvailableHeight", T_INT),
    SC(SC_VX, "virtualX", T_INT), SC(SC_VY, "virtualY", T_INT), SC(SC_PPD, "pixelDensity", T_REAL), SC(SC_DPR, "devicePixelRatio", T_REAL), SC(SC_ORI, "orientation", T_INT), SC(SC_PORI, "primaryOrientation", T_INT)};
static JSValue m_sc_angle(QObj* o, int argc, JSValueConst* argv) { // between two of Portrait 1, Landscape 2, InvertedPortrait 4, InvertedLandscape 8
	int a = js_int(ARG(0)), b = js_int(ARG(1)), d = a > 0 && b > 0 ? __builtin_ctz((unsigned) b) - __builtin_ctz((unsigned) a) : 0;
	return JS_NewInt32(js, (d + 4) % 4 * 90);
}
static const MethodDef sc_methods[] = {{"angleBetween", m_sc_angle, 2}};
static TypeDef t_sc_att = {.name = "ScreenAttached", .size = sizeof(QObj), .nslots = SC_NSLOTS, PROPS(sc_props), METHODS(sc_methods), .fl = TF_ATTACHED_ONLY};
static TypeDef t_sc = {.name = "Screen", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_sc_att};
static TypeDef t_qw_att = {.name = "WindowAttached", .size = sizeof(QObj), .nslots = QW_NSLOTS, PROPS(qw_props), .fl = TF_ATTACHED_ONLY};
static void popup_item_moved(Item* it);
static void item_window(Item* it) { // from item.c, for items that have attached objects or are popup anchors
	QObj* a = it->o.att ? attached_get(&it->o, &t_win, false) : NULL;
	if (a) {
		slot_notify(a, QA_WINDOW);
		if (obj_alive(a)) slot_notify(a, QA_CONTENT);
	}
	a = it->o.att ? attached_get(&it->o, &t_qtwin, false) : NULL;
	for (int i = 0; a && i < QW_NSLOTS && obj_alive(a); i++) slot_notify(a, i);
	popup_item_moved(it);
}

// ---- PanelWindow, WlrLayershell -------------------------------------------------------------------------------
static void panel_changed(QObj* o, int slot) {
	win_queue((Win*) o);
	if (slot == PN_LAYER) set_bool(o, PN_ABOVE, o->v[PN_LAYER].i > 1);
	else if (slot == PN_KBD) set_bool(o, PN_FOCUSABLE, o->v[PN_KBD].i != 0);
	QObj* a = obj_alive(o) ? attached_get(o, &t_wlr, false) : NULL;
	if (a) slot_notify(a, slot - PN_AL);
}
static bool set_zone(QObj* o, int slot, const Val* v) {
	bool ch = o->v[slot].i != v->i;
	slot_store(o, slot, *v);
	set_int(o, PN_MODE, 0);
	if (ch && obj_alive(o)) slot_notify(o, slot), panel_changed(o, slot);
	return true;
}
static bool set_above(QObj* o, int slot, const Val* v) {
	if (v->b != (o->v[PN_LAYER].i > 1)) set_int(o, PN_LAYER, v->b ? 2 : 1);
	return true;
}
static bool set_focusable(QObj* o, int slot, const Val* v) {
	if (v->b != (o->v[PN_KBD].i != 0)) set_int(o, PN_KBD, v->b ? 2 : 0);
	return true;
}
#define PP(s, n, t, ...) {s, n, t, .changed = panel_changed, __VA_ARGS__}
static const PropDef panel_props[] = {PP(PN_AL, "anchors.left", T_BOOL), PP(PN_AR, "anchors.right", T_BOOL), PP(PN_AT, "anchors.top", T_BOOL), PP(PN_AB, "anchors.bottom", T_BOOL), PP(PN_ML, "margins.left", T_INT), PP(PN_MR, "margins.right", T_INT), PP(PN_MT, "margins.top", T_INT), PP(PN_MB, "margins.bottom", T_INT),
    {PN_ZONE, "exclusiveZone", T_INT, .set = set_zone}, PP(PN_MODE, "exclusionMode", T_INT, .def = 2), {PN_ABOVE, "aboveWindows", T_BOOL, .def = 1, .set = set_above}, {PN_FOCUSABLE, "focusable", T_BOOL, .set = set_focusable},
    PP(PN_LAYER, "layer", T_INT, .def = 2), PP(PN_NS, "namespace", T_STR, .sdef = "quickshell"), PP(PN_KBD, "keyboardFocus", T_INT)};
static TypeDef t_panel = {.name = "PanelWindow", .module = "Quickshell", .super = &t_win, .size = sizeof(Win), .nslots = PN_NSLOTS, PROPS(panel_props)};
static TypeDef t_wlr = {.name = "WlrLayershell", .module = "Quickshell.Wayland", .super = &t_panel, .size = sizeof(Win), .nslots = PN_NSLOTS, .attached = &t_wlr_att};
// WlrLayershell.layer etc. on a PanelWindow: a view of the panel's own properties, slot for slot.
static QObj* att_panel(QObj* o) { return o->parent && obj_isa(o->parent, &t_panel) ? o->parent : NULL; }
static void att_refresh(QObj* o, int slot) {
	QObj* p = att_panel(o);
	if (p) slot_store(o, slot, val_dup(p->v[PN_AL + slot]));
}
static bool att_set(QObj* o, int slot, const Val* v) {
	QObj* p = att_panel(o);
	if (!p) {
		warn("WlrLayershell is only available on PanelWindow");
		return true;
	}
	int s = PN_AL + slot;
	if (s == PN_ZONE) set_zone(p, s, v);
	else if (s == PN_ABOVE) set_above(p, s, v);
	else if (s == PN_FOCUSABLE) set_focusable(p, s, v);
	else set_val(p, s, val_dup(*v));
	return true;
}
#define AP(s, n, t) {(s) - PN_AL, n, t, .set = att_set, .refresh = att_refresh}
static const PropDef att_props[] = {AP(PN_AL, "anchors.left", T_BOOL), AP(PN_AR, "anchors.right", T_BOOL), AP(PN_AT, "anchors.top", T_BOOL), AP(PN_AB, "anchors.bottom", T_BOOL), AP(PN_ML, "margins.left", T_INT), AP(PN_MR, "margins.right", T_INT), AP(PN_MT, "margins.top", T_INT), AP(PN_MB, "margins.bottom", T_INT),
    AP(PN_ZONE, "exclusiveZone", T_INT), AP(PN_MODE, "exclusionMode", T_INT), AP(PN_ABOVE, "aboveWindows", T_BOOL), AP(PN_FOCUSABLE, "focusable", T_BOOL), AP(PN_LAYER, "layer", T_INT), AP(PN_NS, "namespace", T_STR), AP(PN_KBD, "keyboardFocus", T_INT)};
static TypeDef t_wlr_att = {.name = "WlrLayershellAttached", .size = sizeof(QObj), .nslots = PN_NSLOTS - PN_AL, PROPS(att_props), .fl = TF_ATTACHED_ONLY};

// ---- BackgroundEffect: blur behind a window ---------------------------------------------------------------------
enum { BE_REGION, BE_NSLOTS };
static void blur_changed(QObj* o, int slot) {
	Win* w = o->parent ? as_win(o->parent) : NULL;
	if (!w) return;
	if (w->blur_region) obj_unref(w->blur_region);
	QObj* r = slot_obj(o, slot);
	w->blur_region = r ? obj_ref(r) : NULL;
	win_schedule(w);
}
static const PropDef be_props[] = {{BE_REGION, "blurRegion", T_OBJ, PF_RESET, .changed = blur_changed}};
static TypeDef t_be_att = {.name = "BackgroundEffectAttached", .size = sizeof(QObj), .nslots = BE_NSLOTS, PROPS(be_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_be = {.name = "BackgroundEffect", .module = "Quickshell.Wayland", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_be_att};

// ---- FloatingWindow ------------------------------------------------------------------------------------------------
static void float_changed(QObj* o, int slot) { win_queue((Win*) o); }
static bool float_state(QObj* o, int slot, const Val* v) {
	WlSurf* s = win_surf(o);
	if (s && slot == FW_MINIMIZED && v->b) wl_surf_set_minimized(s);
	else if (s && slot == FW_MAXIMIZED) wl_surf_set_maximized(s, v->b);
	else if (s && slot == FW_FULLSCREEN) wl_surf_set_fullscreen(s, v->b, NULL);
	if ((!s || slot == FW_MINIMIZED) && o->v[slot].b != v->b) o->v[slot].b = v->b, slot_notify(o, slot); // otherwise the compositor's answer sets it
	return true;
}
static bool float_parent(QObj* o, int slot, const Val* v) {
	Win *w = (Win*) o, *p = v ? as_win(v->o) : NULL;
	if (w->h) {
		warn("FloatingWindow: parentWindow cannot be changed after the window is visible");
		return true;
	}
	put_obj(o, slot, p ? &p->o : NULL);
	win_retarget(w);
	return true;
}
static JSValue m_move(QObj* o, int argc, JSValueConst* argv) {
	WlSurf* s = win_surf(o);
	if (s) wl_surf_move(s);
	return JS_NewBool(js, s != NULL);
}
static JSValue m_resize(QObj* o, int argc, JSValueConst* argv) {
	WlSurf* s = win_surf(o);
	if (s) wl_surf_resize(s, (unsigned) js_int(ARG(0)));
	return JS_NewBool(js, s != NULL);
}
static const PropDef float_props[] = {{FW_TITLE, "title", T_STR, .changed = float_changed}, {FW_MINW, "minimumSize.width", T_INT, .changed = float_changed}, {FW_MINH, "minimumSize.height", T_INT, .changed = float_changed}, {FW_MAXW, "maximumSize.width", T_INT, .def = 16777215, .changed = float_changed}, {FW_MAXH, "maximumSize.height", T_INT, .def = 16777215, .changed = float_changed}, {FW_MINIMIZED, "minimized", T_BOOL, .set = float_state}, {FW_MAXIMIZED, "maximized", T_BOOL, .set = float_state},
    {FW_FULLSCREEN, "fullscreen", T_BOOL, .set = float_state}, {FW_PARENT, "parentWindow", T_OBJ, PF_RESET, .set = float_parent}};
static const MethodDef float_methods[] = {{"startSystemMove", m_move, 0}, {"startSystemResize", m_resize, 1}};
static TypeDef t_float = {.name = "FloatingWindow", .module = "Quickshell", .super = &t_win, .size = sizeof(Win), .nslots = FW_NSLOTS, PROPS(float_props), METHODS(float_methods)};
// QtQuick's own Window: hidden until told otherwise, sized through width and height.
static bool qt_vis_set(QObj* o, int slot, const Val* v) {
	int m = v->i;
	if (m == 0) { set_bool(o, WN_VISIBLE, false); return true; }
	set_bool(o, WN_VISIBLE, true);
	if (m >= 3 && m <= 5 && obj_alive(o)) set_bool(o, m == 3 ? FW_MINIMIZED : m == 4 ? FW_MAXIMIZED : FW_FULLSCREEN, true);
	else if (m <= 2) {
		if (obj_alive(o) && o->v[FW_FULLSCREEN].b) set_bool(o, FW_FULLSCREEN, false);
		if (obj_alive(o) && o->v[FW_MAXIMIZED].b) set_bool(o, FW_MAXIMIZED, false);
	}
	return true;
}
static int qt_vis(const QObj* o) { return !o->v[WN_VISIBLE].b ? 0 : o->v[FW_MINIMIZED].b ? 3 : o->v[FW_FULLSCREEN].b ? 5 : o->v[FW_MAXIMIZED].b ? 4 : 2; }
static void qt_refresh(QObj* o, int slot) {
	Win* w = (Win*) o;
	if (slot == QT_VISIBILITY) o->v[slot].i = qt_vis(o);
	else if (slot == QT_ACTIVE) o->v[slot].b = win_is_active(w->in);
	else {
		Item* f = win_focus_item(w->in);
		slot_store(o, slot, v_obj(f ? &f->o : NULL));
	}
}
static void qt_opacity(QObj* o, int slot) { set_real(&((Win*) o)->root->o, IT_OPACITY, CLAMP(o->v[slot].d, 0, 1)); }
static void qt_limit(QObj* o, int slot) { set_int(o, FW_MINW + slot - QT_MINW, o->v[slot].i); }
static void qt_transient(QObj* o, int slot) { set_obj(o, FW_PARENT, slot_obj(o, slot)); }
static JSValue m_show(QObj* o, int argc, JSValueConst* argv, int vis) {
	Val v = v_int(vis);
	qt_vis_set(o, QT_VISIBILITY, &v);
	return JS_UNDEFINED;
}
static JSValue m_qshow(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, WN_VISIBLE, true), JS_UNDEFINED; }
static JSValue m_qnormal(QObj* o, int argc, JSValueConst* argv) { return m_show(o, argc, argv, 2); }
static JSValue m_qmin(QObj* o, int argc, JSValueConst* argv) { return m_show(o, argc, argv, 3); }
static JSValue m_qmax(QObj* o, int argc, JSValueConst* argv) { return m_show(o, argc, argv, 4); }
static JSValue m_qfull(QObj* o, int argc, JSValueConst* argv) { return m_show(o, argc, argv, 5); }
static JSValue m_qhide(QObj* o, int argc, JSValueConst* argv) { return m_show(o, argc, argv, 0); }
static JSValue m_qclose(QObj* o, int argc, JSValueConst* argv) { // closing({accepted}) may refuse
	JSValue e = JS_NewObject(js);
	js_set(e, "accepted", JS_TRUE);
	emit_name(o, "closing", 1, (JSValueConst*) &e);
	JSValue a = js_prop(e, "accepted");
	bool ok = JS_ToBool(js, a) > 0;
	JS_FreeValue(js, a);
	JS_FreeValue(js, e);
	if (ok && obj_alive(o)) set_bool(o, WN_VISIBLE, false);
	return JS_NewBool(js, ok);
}
static JSValue m_qnop(QObj* o, int argc, JSValueConst* argv) { return JS_UNDEFINED; } // raise and friends: a Wayland client cannot
static void qtwin_init(QObj* o) {
	((Win*) o)->wants = false;
	o->v[WN_VISIBLE].b = false;
}
static const PropDef qtwin_props[] = {{QT_FLAGS, "flags", T_INT, .def = 1}, {QT_MODALITY, "modality", T_INT}, {QT_X, "x", T_INT}, {QT_Y, "y", T_INT},
    {QT_VISIBILITY, "visibility", T_INT, .set = qt_vis_set, .refresh = qt_refresh}, {QT_ACTIVE, "active", T_BOOL, PF_RO, .refresh = qt_refresh}, {QT_FOCUS, "activeFocusItem", T_OBJ, PF_RO, .refresh = qt_refresh}, {QT_OPACITY, "opacity", T_REAL, .def = 1, .changed = qt_opacity},
    {QT_MINW, "minimumWidth", T_INT, .changed = qt_limit}, {QT_MINH, "minimumHeight", T_INT, .changed = qt_limit}, {QT_MAXW, "maximumWidth", T_INT, .def = 16777215, .changed = qt_limit}, {QT_MAXH, "maximumHeight", T_INT, .def = 16777215, .changed = qt_limit}, {QT_TRANSIENT, "transientParent", T_OBJ, .changed = qt_transient}};
static const SigDef qtwin_sigs[] = {{"closing", "close"}};
static const MethodDef qtwin_methods[] = {{"show", m_qshow, 0}, {"hide", m_qhide, 0}, {"close", m_qclose, 0}, {"showNormal", m_qnormal, 0}, {"showMinimized", m_qmin, 0}, {"showMaximized", m_qmax, 0}, {"showFullScreen", m_qfull, 0},
    {"raise", m_qnop, 0}, {"lower", m_qnop, 0}, {"requestActivate", m_qnop, 0}, {"alert", m_qnop, 1}, {"requestUpdate", m_qnop, 0}, {"update", m_qnop, 0}};
static const EnumDef qtwin_enums[] = {{"Hidden", 0}, {"AutomaticVisibility", 1}, {"Windowed", 2}, {"Minimized", 3}, {"Maximized", 4}, {"FullScreen", 5}};
static TypeDef t_qtwin = {.name = "Window", .module = "QtQuick", .super = &t_float, .size = sizeof(Win), .nslots = QT_NSLOTS, PROPS(qtwin_props), SIGS(qtwin_sigs), METHODS(qtwin_methods), ENUMS(qtwin_enums), .init = qtwin_init, .attached = &t_qw_att};

// ---- PopupAnchor, PopupWindow ------------------------------------------------------------------------------------------
void (*anchor_moved)(QObj* anchor); // for QsMenuAnchor
static void anchor_touch(QObj* a) {
	if (((Anchor*) a)->busy) return;
	Win* w = a->parent ? as_win(a->parent) : NULL;
	if (w) win_retarget(w);
	else if (anchor_moved) anchor_moved(a);
}
static bool anchor_set_win(QObj* o, int slot, const Val* v) {
	QObj* n = v ? v->o : NULL;
	if (n && !as_win(n)) {
		warn("PopupAnchor: `window` is not a window");
		n = NULL;
	}
	set_obj(o, PA_ITEM, NULL);
	put_obj(o, slot, n);
	anchor_touch(o);
	return true;
}
static void anchor_win_refresh(QObj* o, int slot) {
	Item* it = anchor_item(o);
	Win* w = it ? item_win(it) : NULL;
	if (it) slot_store(o, slot, v_obj(w ? &w->o : NULL));
}
static void anchor_changed(QObj* o, int slot) {
	if (slot == PA_ITEM) slot_notify(o, PA_WINDOW);
	if (obj_alive(o)) anchor_touch(o);
}
static bool anchor_set_rect(QObj* o, int slot, const Val* v) {
	((Anchor*) o)->rset = v != NULL;
	int n = v ? v->i : 0;
	if (o->v[slot].i == n) return true;
	o->v[slot].i = n;
	slot_notify(o, slot);
	anchor_touch(o);
	return true;
}
static bool anchor_set_edges(QObj* o, int slot, const Val* v) {
	int e = v->i;
	if ((e & 9) == 9 || (e & 6) == 6) {
		warn("PopupAnchor: %s cannot have opposing edges", slot == PA_EDGES ? "edges" : "gravity");
		return true;
	}
	if (o->v[slot].i == e) return true;
	o->v[slot].i = e;
	slot_notify(o, slot);
	anchor_touch(o);
	return true;
}
static JSValue m_update_anchor(QObj* o, int argc, JSValueConst* argv) { return anchor_touch(o), JS_UNDEFINED; }
#define AR(s, n) {s, n, T_INT, PF_RESET, .set = anchor_set_rect}
#define AM(s, n) {s, n, T_INT, .changed = anchor_changed}
static const PropDef anchor_props[] = {{PA_WINDOW, "window", T_OBJ, PF_RESET, .set = anchor_set_win, .refresh = anchor_win_refresh}, {PA_ITEM, "item", T_OBJ, PF_RESET, .changed = anchor_changed}, AR(PA_RX, "rect.x"), AR(PA_RY, "rect.y"), AR(PA_RW, "rect.width"), AR(PA_RH, "rect.height"), AR(PA_RW, "rect.w"), AR(PA_RH, "rect.h"),
    AM(PA_ML, "margins.left"), AM(PA_MR, "margins.right"), AM(PA_MT, "margins.top"), AM(PA_MB, "margins.bottom"), {PA_EDGES, "edges", T_INT, .def = 3, .set = anchor_set_edges}, {PA_GRAVITY, "gravity", T_INT, .def = 12, .set = anchor_set_edges}, {PA_ADJ, "adjustment", T_INT, .def = 3, .changed = anchor_changed}};
static const SigDef anchor_sigs[] = {{"anchoring", NULL}};
static const MethodDef anchor_methods[] = {{"updateAnchor", m_update_anchor, 0}};
static TypeDef t_anchor = {.name = "PopupAnchor", .module = "Quickshell", .size = sizeof(Anchor), .nslots = PA_NSLOTS, PROPS(anchor_props), SIGS(anchor_sigs), METHODS(anchor_methods), .fl = TF_UNCREATABLE};
QObj* anchor_new(QObj* parent) { return obj_new(&t_anchor, parent); }
QObj* anchor_window(QObj* a) {
	Win* w = anchor_win(a);
	return w ? &w->o : NULL;
}
static void popup_item_moved(Item* it) {
	for (Win* w = wins; w; w = w->next)
		if (w->kind == WK_POPUP && w->ready && anchor_item(w->o.v[PW_ANCHOR].o) == it) {
			slot_notify(w->o.v[PW_ANCHOR].o, PA_WINDOW);
			win_retarget(w);
			return;
		}
}
static bool popup_parent(QObj* o, int slot, const Val* v) {
	warn("PopupWindow.parentWindow is deprecated, use PopupWindow.anchor.window");
	return anchor_set_win(o->v[PW_ANCHOR].o, PA_WINDOW, v);
}
static bool popup_rel(QObj* o, int slot, const Val* v) {
	warn("PopupWindow.relative%c is deprecated, use PopupWindow.anchor.rect.%c", slot == PW_RX ? 'X' : 'Y', slot == PW_RX ? 'x' : 'y');
	return anchor_set_rect(o->v[PW_ANCHOR].o, slot == PW_RX ? PA_RX : PA_RY, v);
}
static void popup_refresh(QObj* o, int slot) {
	QObj* a = o->v[PW_ANCHOR].o;
	if (slot == PW_PARENT) slot_store(o, slot, v_obj(anchor_window(a)));
	else o->v[slot].i = a->v[slot == PW_RX ? PA_RX : PA_RY].i;
}
static void popup_init(QObj* o) {
	slot_store(o, PW_ANCHOR, v_obj(anchor_new(o)));
	slot_store(o, WN_VISIBLE, v_bool(false));
}
static const PropDef popup_props[] = {{PW_PARENT, "parentWindow", T_OBJ, PF_RESET, .set = popup_parent, .refresh = popup_refresh}, {PW_RX, "relativeX", T_INT, .set = popup_rel, .refresh = popup_refresh}, {PW_RY, "relativeY", T_INT, .set = popup_rel, .refresh = popup_refresh}, {PW_ANCHOR, "anchor", T_OBJ, PF_RO}, {PW_GRAB, "grabFocus", T_BOOL}};
static TypeDef t_popup = {.name = "PopupWindow", .module = "Quickshell", .super = &t_win, .size = sizeof(Win), .nslots = PW_NSLOTS, PROPS(popup_props), .init = popup_init};

// ---- Session lock --------------------------------------------------------------------------------------------------------
enum { SL_LOCKED, SL_SECURE, SL_SURFACE, SL_RELOAD, SL_NSLOTS };
typedef struct { QObj o; bool target, ready, busy; Vec(QObj*) surfs; } Lock; // target: what was asked for. busy: lock_realize is running
static struct { Lock* owner; bool active, secure; } lk;
static struct { bool owned, gave_up; char* id; int place; } was; // the lock that held the session when the reload began
static Vec(QObj*) pending; // locks that asked for something during a reload
static TypeDef t_lock;
static const PropDef locksurf_props[] = {WIN_PROPS(NULL), {WN_RELOAD, "reloadableId", T_STR}, {WN_VISIBLE, "visible", T_BOOL, PF_RO}, {WN_TRANSFORM, "windowTransform", T_OBJ, PF_RO}, {WN_OPAQUE, "surfaceFormat.opaque", T_BOOL, PF_RO}};
static TypeDef t_locksurf = {.name = "WlSessionLockSurface", .module = "Quickshell.Wayland", .size = sizeof(Win), .nslots = WN_NSLOTS, PROPS(locksurf_props), .default_prop = "data", .init = win_init, .destroy = win_destroy};
static void lock_clear(Lock* l) {
	while (l->surfs.n) {
		QObj* s = l->surfs.d[--l->surfs.n];
		if (obj_alive(s)) win_drop((Win*) s), obj_delete_later(s);
		obj_unref(s);
	}
}
static void lock_release(void) {
	lk.active = lk.secure = false;
	wl_unlock();
}
static void lock_tell(Lock* l, bool locked, bool secure) { // both known before anything reacts; `locked` has a setter, so no set_bool
	QObj* o = &l->o;
	bool a = o->v[SL_LOCKED].b != locked, b = o->v[SL_SECURE].b != secure;
	slot_store(o, SL_LOCKED, v_bool(locked));
	slot_store(o, SL_SECURE, v_bool(secure));
	if (a) slot_notify(o, SL_LOCKED);
	if (b && obj_alive(o)) slot_notify(o, SL_SECURE);
}
static void lock_end(Lock* l) {
	lock_clear(l);
	if (!obj_alive(&l->o)) return; // lock_destroy did the rest
	if (lk.owner == l) {
		lk.owner = NULL;
		if (lk.active) lock_release();
	}
	lock_tell(l, false, false);
}
static void lock_realize(Lock* l);
static void on_lock(void* ud, bool locked) {
	lk.secure = locked;
	if (!locked) lk.active = false;
	Lock* l = lk.owner;
	if (!l) return;
	if (locked) {
		set_bool(&l->o, SL_SECURE, true);
		return;
	}
	l->target = false;
	lock_realize(l);
}
static bool lock_going(Lock* l) { return obj_alive(&l->o) && l->target; }
static bool lock_surfaces(Lock* l) { // one per output; false when that fails or a handler gave up the lock
	for (int i = l->surfs.n - 1; i >= 0; i--) {
		QObj* s = l->surfs.d[i];
		if (obj_alive(s) && out_of(slot_obj(s, WN_SCREEN))) continue;
		vec_del(&l->surfs, i);
		if (obj_alive(s)) win_drop((Win*) s), obj_delete_later(s);
		obj_unref(s);
		if (!lock_going(l)) return false;
	}
	for (int i = 0; i < screens.n; i++) {
		bool have = false;
		for (int k = 0; k < l->surfs.n && !have; k++) have = obj_alive(l->surfs.d[k]) && slot_obj(l->surfs.d[k], WN_SCREEN) == &screens.d[i]->o;
		if (have) continue;
		QObj* comp = slot_obj(&l->o, SL_SURFACE);
		JSValue props = JS_NewObject(js);
		js_set(props, "screen", obj_js(&screens.d[i]->o));
		QObj* s = comp ? component_create(comp, &l->o, NULL, props) : NULL;
		JS_FreeValue(js, props);
		if (!lock_going(l)) {
			if (s) obj_delete_later(s);
			return false;
		}
		if (!s || !obj_isa(s, &t_locksurf)) {
			warn("WlSessionLock.surface does not create a WlSessionLockSurface, not locking");
			if (s) obj_delete_later(s);
			return false;
		}
		vec_push(&l->surfs, obj_ref(s));
	}
	return true;
}
static Host* lock_spare(WlOut* out) { // the compositor allows one lock surface per output: the previous generation's is reused
	for (int i = 0; i < spare.n; i++) {
		Host* h = spare.d[i];
		if (h->kind != WK_LOCK || strcmp(h->out, out->name ? out->name : "")) continue;
		vec_del(&spare, i);
		return h;
	}
	return NULL;
}
static void lock_inherit(Win* w, Host* h) { // the compositor repeats neither the size nor the focus
	if (h->cw) on_configure(h, h->cw, h->ch);
	if (w->h == h) on_scale(h, wl_surf_scale(h->s));
	if (w->h == h) win_schedule(w);
	if (w->h == h && h->focus) on_focus(h, true);
}
static void lock_show(Lock* l) {
	for (int i = 0; lock_going(l) && i < l->surfs.n; i++) {
		Win* w = (Win*) l->surfs.d[i];
		WlOut* out = obj_alive(&w->o) ? out_of(slot_obj(&w->o, WN_SCREEN)) : NULL;
		if (!out || w->h) continue;
		Host *old = lock_spare(out), *h = old ? old : xcalloc(1, sizeof *h);
		h->w = w;
		w->h = h;
		if (!old) {
			h->kind = WK_LOCK;
			h->out = xstrdup(out->name ? out->name : "");
			h->s = wl_surf_lock(out, &surf_cb, h);
		}
		if (!h->s) {
			w->h = NULL;
			free(h->out);
			free(h);
			continue;
		}
		w->ready = true;
		obj_ref(&w->o);
		if (old) lock_inherit(w, h);
		if (obj_alive(&w->o)) set_bool(&w->o, WN_BACKING, true);
		if (obj_alive(&w->o)) set_bool(&w->o, WN_VISIBLE, true);
		obj_unref(&w->o);
	}
}
static bool lock_taken(Lock* l) {
	if (!lk.owner || lk.owner == l) return false;
	warn("WlSessionLock: the session is already locked by another WlSessionLock");
	return true;
}
static bool lock_begin(Lock* l) { // false: not locked; whatever was started is left to lock_end
	if (lock_taken(l)) return false;
	if (!slot_obj(&l->o, SL_SURFACE)) {
		warn("WlSessionLock.surface is null, not locking");
		return false;
	}
	bool ok = lock_surfaces(l);
	if (lock_taken(l)) return false; // creating them may have locked another one
	if (!ok) {
		if (lk.active && obj_alive(&l->o) && !l->target) lk.owner = l; // took over a locked session and gave it up at once
		return false;
	}
	lk.owner = l;
	if (!lk.active && !(lk.active = wl_lock(on_lock, NULL))) {
		warn("WlSessionLock: the compositor cannot lock the session");
		return false;
	}
	lock_show(l);
	if (!lock_going(l)) return false;
	lock_tell(l, true, lk.secure);
	return true;
}
// Handlers run at every step. One that sets `locked` again only changes the target: the step under way stops, and
// the loop goes on until the lock is what was asked for last.
static void lock_realize(Lock* l) {
	if (!l->ready || l->busy || l->o.fl & (OF_DESTROYING | OF_DEAD)) return;
	if (reloading) { // the previous generation still holds the session: win_reload_end decides
		for (int i = 0; i < pending.n; i++)
			if (pending.d[i] == &l->o) return;
		vec_push(&pending, obj_ref(&l->o));
		return;
	}
	QObj* o = obj_ref(&l->o);
	l->busy = true;
	for (int n = 0;; n++) {
		if (n == 8) warn("WlSessionLock: the handlers of `locked` keep changing it, not locking");
		if (n >= 8) l->target = false;
		bool on = l->target;
		if (on && !lock_begin(l)) l->target = on = false;
		if (!on && obj_alive(o)) lock_end(l);
		if (!obj_alive(o) || l->target == on) break;
	}
	l->busy = false;
	obj_unref(o);
}
static void lock_outputs(void) {
	Lock* l = lk.owner;
	if (!l || !lk.active || l->busy) return;
	QObj* o = obj_ref(&l->o);
	l->busy = true;
	if (lock_surfaces(l)) lock_show(l);
	l->busy = false;
	if (!l->target) lock_realize(l);
	obj_unref(o);
}
static bool set_locked(QObj* o, int slot, const Val* v) {
	Lock* l = (Lock*) o;
	if (l->target == v->b) return true;
	l->target = v->b;
	lock_realize(l);
	return true;
}
static bool set_lock_surface(QObj* o, int slot, const Val* v) {
	if (o->v[SL_LOCKED].b) {
		warn("WlSessionLock.surface cannot be changed while locked");
		return true;
	}
	put_obj(o, slot, v ? v->o : NULL);
	return true;
}
static void lock_complete(QObj* o) {
	Lock* l = (Lock*) o;
	l->ready = true;
	lock_realize(l);
}
static void lock_destroy(QObj* o) {
	Lock* l = (Lock*) o;
	lock_clear(l);
	vec_free(&l->surfs);
	if (lk.owner != l) return;
	lk.owner = NULL;
	if (reloading) {
		was.gave_up = !l->target;
		return;
	}
	if (lk.active && !l->target) lock_release(); // given up by a handler, which then destroyed it
	if (lk.active) warn("the session lock was destroyed without unlocking; the session stays locked in case this was accidental");
}
static const PropDef lock_props[] = {{SL_RELOAD, "reloadableId", T_STR}, {SL_LOCKED, "locked", T_BOOL, .set = set_locked}, {SL_SECURE, "secure", T_BOOL, PF_RO}, {SL_SURFACE, "surface", T_OBJ, PF_COMP | PF_RESET, .set = set_lock_surface}};
static TypeDef t_lock = {.name = "WlSessionLock", .module = "Quickshell.Wayland", .size = sizeof(Lock), .nslots = SL_NSLOTS, PROPS(lock_props), .default_prop = "surface", .complete = lock_complete, .destroy = lock_destroy};

static bool lock_count(QObj* o, QObj* until, int* n) { // locks before `until` in document order
	if (o == until) return true;
	*n += obj_isa(o, &t_lock);
	for (int i = 0; i < o->nkids; i++)
		if (lock_count(o->kids[i], until, n)) return true;
	return false;
}
static int lock_place(QObj* o) {
	QObj* top = o;
	while (top->parent) top = top->parent;
	int n = 0;
	lock_count(top, o, &n);
	return n;
}
static Lock* lock_match(void) { // the counterpart of the lock that held the session
	QObj *only = NULL, *same = NULL;
	int n = 0;
	for (int i = 0; i < pending.n; i++) {
		QObj* o = pending.d[i];
		if (!obj_alive(o)) continue;
		const char* id = str_c(o->v[SL_RELOAD].s);
		if (*id && !strcmp(id, was.id)) return (Lock*) o;
		if (!*id && !*was.id && lock_place(o) == was.place) same = o;
		only = n++ ? NULL : o;
	}
	return (Lock*) (only ? only : same);
}
static void lock_late(void* ud) {
	typeof(pending) v = pending;
	pending = (typeof(pending)) {0};
	for (int i = 0; i < v.n; i++) {
		if (!(v.d[i]->fl & OF_DOOMED)) lock_realize((Lock*) v.d[i]);
		obj_unref(v.d[i]);
	}
	vec_free(&v);
}
static void lock_hand_over(void) { // only a lock that does not want the session any more unlocks it, never a missing or broken one
	Lock* m = lock_match();
	bool release = m ? !m->target : was.gave_up;
	if (m && m->target) lock_realize(m);
	for (int i = 0; i < pending.n && lk.active && !lk.owner; i++) {
		Lock* l = (Lock*) pending.d[i];
		if (l == m || !lock_going(l)) continue;
		release = false;
		lock_realize(l);
	}
	if (!lk.active || lk.owner) return;
	if (release) lock_release();
	else warn("the new configuration has no lock that takes over the locked session; it stays locked until a WlSessionLock locks and unlocks it");
}

// ---- Reload ----------------------------------------------------------------------------------------------------------------
// Between these calls destroyed panels and locks leave their surfaces to the new generation, so bars do not flicker.
void win_reload_begin(void) {
	reloading = true;
	QObj* o = lk.active && lk.owner ? &lk.owner->o : NULL;
	was.owned = o;
	was.gave_up = false;
	was.id = xstrdup(o ? str_c(o->v[SL_RELOAD].s) : "");
	was.place = o ? lock_place(o) : 0;
}
void win_reload_end(void) {
	for (int i = 0; i < 16 && dirty.n; i++) { // panels take over their surfaces now; what never settles stays deferred
		loop_defer_cancel(flush_dirty, &dirty);
		flush_dirty(NULL);
	}
	reloading = false;
	if (was.owned && lk.active && !lk.owner) lock_hand_over(); // still owned: the new configuration failed to load
	free(was.id);
	was.id = NULL;
	for (int i = 0; i < spare.n; i++) host_free(spare.d[i]);
	vec_free(&spare);
	if (pending.n) loop_defer(lock_late, NULL); // what a failed load left behind is gone by then
}

// ---- xdg-activation ----------------------------------------------------------------------------------------------------------
typedef struct { void (*fn)(void*, const char*); void* ud; struct xdg_activation_token_v1* t; Tmr tm; } Token;
static struct xdg_activation_v1* activation;
static void token_done(void* d, struct xdg_activation_token_v1* t, const char* s) {
	Token* k = d;
	timer_stop(&k->tm);
	k->fn(k->ud, s);
	xdg_activation_token_v1_destroy(k->t);
	free(k);
}
static void token_late(void* ud) { token_done(ud, NULL, NULL); }
static const struct xdg_activation_token_v1_listener token_l = {token_done};
void activation_token(void (*fn)(void* ud, const char* token), void* ud) {
	uint32_t name;
	if (!activation && wl_dpy() && wl_global("xdg_activation_v1", &name)) activation = wl_registry_bind(wl_reg(), name, &xdg_activation_v1_interface, 1);
	if (!activation) {
		fn(ud, NULL);
		return;
	}
	Token* k = xcalloc(1, sizeof *k);
	k->fn = fn;
	k->ud = ud;
	k->t = xdg_activation_v1_get_activation_token(activation);
	xdg_activation_token_v1_add_listener(k->t, &token_l, k);
	if (wl_seat_get()) xdg_activation_token_v1_set_serial(k->t, wl_last_serial(), wl_seat_get());
	xdg_activation_token_v1_set_app_id(k->t, "org.quickshell");
	xdg_activation_token_v1_commit(k->t);
	timer_start(&k->tm, 1000, 0, token_late, k);
}

void win_shutdown(void) {
	wl_lock_settle();
	if (activation) xdg_activation_v1_destroy(activation);
	activation = NULL;
	for (int i = 0; i < screens.n; i++) obj_destroy(&screens.d[i]->o);
	vec_free(&screens);
	loop_defer_cancel(flush_dirty, &dirty);
	vec_free(&dirty);
}
#define ENUM(mod, name, ...) do { static const EnumDef e[] = {__VA_ARGS__}; enum_register(mod, name, e, LEN(e)); } while (0)
void reg_window(void) {
	win_focus_moved = focus_moved;
	TypeDef* t[] = {&t_win, &t_panel, &t_float, &t_qtwin, &t_sc, &t_popup, &t_anchor, &t_region, &t_screen, &t_wlr, &t_be, &t_locksurf, &t_lock};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	ENUM("Quickshell", "Edges", {"None", 0}, {"Top", 1}, {"Left", 2}, {"Right", 4}, {"Bottom", 8});
	ENUM("Quickshell", "PopupAdjustment", {"None", 0}, {"SlideX", 1}, {"SlideY", 2}, {"Slide", 3}, {"FlipX", 4}, {"FlipY", 8}, {"Flip", 12}, {"ResizeX", 16}, {"ResizeY", 32}, {"Resize", 48}, {"All", 63});
	ENUM("Quickshell", "ExclusionMode", {"Normal", 0}, {"Ignore", 1}, {"Auto", 2});
	ENUM("Quickshell", "RegionShape", {"Rect", 0}, {"Ellipse", 1});
	ENUM("Quickshell", "Intersection", {"Combine", 0}, {"Subtract", 1}, {"Intersect", 2}, {"Xor", 3});
	ENUM("Quickshell.Wayland", "WlrLayer", {"Background", 0}, {"Bottom", 1}, {"Top", 2}, {"Overlay", 3});
	ENUM("Quickshell.Wayland", "WlrKeyboardFocus", {"None", 0}, {"Exclusive", 1}, {"OnDemand", 2});
	QObj w = {.shape = t_win.shape}, a = {.shape = t_anchor.shape};
	s_closed = sig_find(&w, "closed");
	s_swapped = sig_find(&w, "frameSwapped");
	s_anchoring = sig_find(&a, "anchoring");
	hook_item_window = item_window;
	if (&hook_screen_for_output) hook_screen_for_output = screen_named;
	if (&hook_surf_for_window) hook_surf_for_window = win_surf;
	if (&hook_region_rects) hook_region_rects = region_rects;
	wl_on_output = on_output;
	wl_on_output_change = on_output_change;
	for (int i = 0; wl_dpy() && i < wl_out_count(); i++)
		if (!screen_for(wl_out_at(i))) on_output(wl_out_at(i), true);
}
