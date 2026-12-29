// platform_menu: menus shown as xdg popups (SystemTrayItem.display(), QsMenuEntry.display()) and QsMenuAnchor.
//
// A PMenu is one open menu, a Popup one surface of it: the root and, linked through `sub`, the open submenus.
// Entries can go away at any time, so rows keep the header of theirs and check that it is alive. A Guard, a
// child object, reports the end of the objects the menu depends on.
#include "engine_int.h"
#include "font.h"
#include "image.h"
#include "loop.h"
#include "modules.h"
#include "shared.h"
#include "wl_int.h"
#include <math.h>

enum { PAD = 4, SEP_H = 9, ICON = 16, GAP = 8, STRIP = 16, MIN_W = 80, MAX_TEXT_W = 600, HOVER_MS = 200 };
enum { ADJ_FLIP_X = 4, ADJ_SLIDE_Y = 2, ADJ_RESIZE_Y = 32, ADJ_ALL = 63 };
enum { K_ESC = 0x01000000, K_RETURN = 0x01000004, K_ENTER, K_HOME = 0x01000010, K_END, K_LEFT, K_UP, K_RIGHT, K_DOWN };
static const uint32_t c_window = 0xffefefef, c_border = 0xffb8b8b8, c_line = 0xffcacaca, c_text = 0xff000000, c_off = 0xff9f9f9f, c_hl = 0xff308cc6, c_hltext = 0xffffffff;

RectI anchor_rect(QObj* anchor); // window.c

// ---- Guard ----------------------------------------------------------------
typedef struct { QObj o; void (*fn)(void* ud); void* ud; } Guard;
static void guard_destroy(QObj* o) {
	Guard* g = (Guard*) o;
	void (*fn)(void*) = g->fn;
	g->fn = NULL;
	if (fn) fn(g->ud);
}
static TypeDef t_guard = {.name = "MenuGuard", .size = sizeof(Guard), .destroy = guard_destroy};
static Guard* guard_new(QObj* o, void (*fn)(void*), void* ud) {
	type_register(&t_guard);
	Guard* g = (Guard*) obj_new(&t_guard, o);
	obj_ref(&g->o);
	g->fn = fn;
	g->ud = ud;
	return g;
}
static void guard_free(Guard* g) {
	if (!g) return;
	g->fn = NULL;
	if (obj_alive(&g->o)) obj_destroy(&g->o); // does nothing when it is the one reporting
	obj_unref(&g->o);
}

// ---- Model of an open menu ------------------------------------------------
typedef struct PMenu PMenu;
typedef struct Popup Popup;
typedef struct {
	Popup* l;
	QObj* e;
	bool sep, on, sub;
	int button, check;
	float y, h;
	TextLayout* text;
	Tex* icon;
	ImgReq* req;
} Row;
struct Popup {
	PMenu* m;
	Popup *up, *sub;
	QObj *e, *model;
	Guard* guard;
	ModelWatch mw;
	Watch watch;
	WlSurf* s;
	DList *cur, *prev;
	bool drawn;
	Row* rows;
	int n, hover; // hover: -1 none
	bool checks, icons, arrows;
	int want_w, want_h, w, h;
	double scale, scroll, px, py; // px, py: the pointer; px < 0 when it is elsewhere
	int dir;                      // scrolling because the pointer rests on an arrow
	Tmr scroll_tmr;
	PopupOpts po;
};
struct PMenu {
	QObj *handle, *win, *anchor; // win or anchor
	Guard *guard, *place_guard;
	double x, y;
	Popup *root, *key; // key: the level the keyboard acts on
	bool done, pressed, held, shown;
	unsigned id; // tells it from a later one at the same address
	Tmr tmr;
	Popup* tmr_level;
	void (*opened)(void* ud);
	void (*closed)(void* ud);
	void* ud;
};
static PMenu* active;
static bool is_active(unsigned id) { return active && active->id == id; }

static void rebuild_later(Popup* l);
static void menu_finish(PMenu* m, QObj* trigger);
static void open_sub(Popup* l, int row, bool focus);

static void rows_free(Popup* l) {
	watch_clear(&l->watch);
	for (int i = 0; i < l->n; i++) {
		Row* r = &l->rows[i];
		if (r->req) img_cancel(r->req);
		if (r->icon) tex_unref(r->icon);
		if (r->text) text_layout_free(r->text);
		obj_unref(r->e);
	}
	free(l->rows);
	l->rows = NULL;
	l->n = 0;
}
// Takes down `l` and its submenus. Their entries are added to `gone`, for entries_closed once nothing here is in use.
typedef Vec(QObj*) Entries;
static void rebuild(void* ud);
static void level_free(Popup* l, Entries* gone) {
	if (l->sub) level_free(l->sub, gone);
	PMenu* m = l->m;
	if (l->up) l->up->sub = NULL;
	else m->root = NULL;
	if (m->key == l) m->key = l->up;
	if (m->tmr_level == l) timer_stop(&m->tmr), m->tmr_level = NULL;
	timer_stop(&l->scroll_tmr);
	loop_defer_cancel(rebuild, l);
	rows_free(l);
	model_unwatch(l->model, &l->mw);
	guard_free(l->guard);
	if (l->s) wl_surf_free(l->s);
	dl_free(l->cur);
	dl_free(l->prev);
	obj_unref(l->model);
	vec_push(gone, l->e);
	free(l);
}
static void entries_closed(Entries* gone) { // runs handlers
	for (int i = 0; i < gone->n; i++) {
		menu_opened(gone->d[i], false);
		obj_unref(gone->d[i]);
	}
	vec_free(gone);
}
static void level_close(Popup* l) {
	if (!l->up) {
		menu_finish(l->m, NULL);
		return;
	}
	Entries gone = {0};
	if (l->up->s) wl_surf_request_frame(l->up->s);
	level_free(l, &gone);
	entries_closed(&gone);
}

static void on_menu_changed(void* ud, QObj* o, int argc, JSValueConst* argv);
// Like QMenu: everything is hidden and reported closed before the chosen entry is triggered.
static void menu_finish(PMenu* m, QObj* trigger) {
	if (m->done) return;
	m->done = true;
	if (active == m) active = NULL;
	Entries gone = {0};
	obj_ref(trigger);
	if (m->root) level_free(m->root, &gone);
	timer_stop(&m->tmr);
	guard_free(m->guard);
	guard_free(m->place_guard);
	obj_disconnect(m->handle, -1, on_menu_changed, m);
	entries_closed(&gone);
	if (m->closed) m->closed(m->ud);
	if (trigger) {
		menu_trigger(trigger);
		obj_unref(trigger);
	}
	if (m->held) menu_ref(m->handle, false); // after the trigger, which needs the connection to the application
	obj_unref(m->handle);
	obj_unref(m->win);
	obj_unref(m->anchor);
	free(m);
}

// ---- Rows -----------------------------------------------------------------
static bool selectable(const Row* r) { return !r->sep && r->on; }
static const Val* entry_get(Popup* l, QObj* e, const char* name) {
	int s = slot_find(e, name);
	watch_add(&l->watch, e, s);
	return slot_get(e, s);
}
static char* strip_mnemonic(const char* s) { // "&Open" → "Open", "a && b" → "a & b"; '_' is the model's business
	char *t = xstrdup(s), *w = t;
	for (const char* r = t; *r; r++) {
		if (*r == '&' && r[1]) r++;
		*w++ = *r == '\n' ? ' ' : *r;
	}
	*w = 0;
	return t;
}
static void on_icon(void* ud, Tex* t, int w, int h, const char* error) {
	Row* r = ud;
	r->req = NULL;
	if (!t) return;
	r->icon = tex_ref(t);
	if (r->l->s) wl_surf_request_frame(r->l->s);
}
static int icon_px(const Popup* l) { return (int) ceil(ICON * l->scale); }
static float text_x(const Popup* l) { return PAD + GAP + (l->checks ? ICON + GAP : 0) + (l->icons ? ICON + GAP : 0); }
static double max_scroll(const Popup* l) { return MAX(0, l->want_h - l->h); }

static void rows_build(Popup* l) {
	QObj* hover = l->hover >= 0 && l->hover < l->n ? obj_ref(l->rows[l->hover].e) : NULL;
	rows_free(l);
	l->hover = -1;
	l->checks = l->icons = l->arrows = false;
	l->n = model_count(l->model);
	l->rows = xcalloc((size_t) l->n + 1, sizeof(Row));
	float y = PAD, tw = 0;
	for (int i = 0; i < l->n; i++) {
		Row* r = &l->rows[i];
		*r = (Row) {.l = l, .e = obj_ref(model_at(l->model, i)), .y = y};
		r->sep = entry_get(l, r->e, "isSeparator")->b;
		r->on = entry_get(l, r->e, "enabled")->b;
		r->sub = entry_get(l, r->e, "hasChildren")->b;
		r->button = entry_get(l, r->e, "buttonType")->i;
		r->check = entry_get(l, r->e, "checkState")->i;
		r->h = SEP_H;
		char* s = strip_mnemonic(str_c(entry_get(l, r->e, "text")->s));
		if (!r->sep) {
			TextOpts o = {.font.px = 13, .width = -1, .height = -1, .max_lines = 1, .elide = ELIDE_RIGHT, .align = ALIGN_LEFT, .line_height = 1, .color = c_text};
			r->text = text_layout(s, (int) strlen(s), &o);
			if (text_info(r->text).width > MAX_TEXT_W) {
				text_layout_free(r->text);
				o.width = MAX_TEXT_W;
				r->text = text_layout(s, (int) strlen(s), &o);
			}
			tw = MAX(tw, text_info(r->text).width);
			r->h = MAX(ICON, ceilf(font_metrics(&o.font).height)) + 8;
			l->checks |= r->button != 0;
			l->arrows |= r->sub;
		}
		free(s);
		const char* icon = str_c(entry_get(l, r->e, "icon")->s);
		if (!r->sep && *icon) {
			l->icons = true;
			r->req = img_load_as(icon, icon_px(l), icon_px(l), IMG_FIT, true, true, on_icon, r);
		}
		if (r->e == hover && selectable(r)) l->hover = i;
		y += r->h;
	}
	obj_unref(hover);
	l->want_w = MAX(MIN_W, (int) ceilf(text_x(l) + tw + GAP + PAD + (l->arrows ? ICON : 0)));
	l->want_h = (int) ceilf(y) + PAD;
}
static PopupOpts level_opts(Popup* l) {
	PopupOpts o = l->po;
	WlSurf* top = o.parent;
	while (top->parent && top->role == ROLE_POPUP) top = top->parent;
	o.w = l->want_w, o.h = l->want_h;
	for (int i = 0; i < top->outs.n; i++)
		if (top->outs.d[i]->h > 0) o.h = MIN(o.h, top->outs.d[i]->h); // for compositors that do not resize popups
	return o;
}
static void rebuild(void* ud) {
	Popup* l = ud;
	int w = l->want_w, h = l->want_h;
	rows_build(l);
	if (l->want_w != w || l->want_h != h) {
		PopupOpts o = level_opts(l);
		wl_surf_popup_move(l->s, &o);
	}
	l->scroll = CLAMP(l->scroll, 0, max_scroll(l));
	wl_surf_request_frame(l->s);
	if (!l->sub) return;
	for (int i = 0; i < l->n; i++)
		if (l->rows[i].e == l->sub->e && l->rows[i].sub && selectable(&l->rows[i])) return;
	level_close(l->sub);
}
static void rebuild_later(Popup* l) {
	loop_defer_cancel(rebuild, l);
	loop_defer(rebuild, l);
}
static void on_entry(Watch* w, QObj* o, int slot) { rebuild_later((Popup*) ((char*) w - offsetof(Popup, watch))); }
static void on_rows(void* ud, int a, int b) { rebuild_later(ud); }
static void on_reset(void* ud) { rebuild_later(ud); }

// ---- Drawing --------------------------------------------------------------
static void stroke(DList* d, const float* p, int n, uint32_t c, float width) {
	Path* q = path_new();
	path_move(q, p[0], p[1]);
	for (int i = 1; i < n; i++) path_line(q, p[i * 2], p[i * 2 + 1]);
	dl_path(d, q, c, NULL, &(StrokeOpts) {.width = width, .cap = CAP_ROUND, .join = JOIN_ROUND, .miter = 4});
	path_unref(q);
}
static void draw_mark(DList* d, const Row* r, float x, float y, uint32_t c) { // in a 16x16 box
	bool radio = r->button == 2;
	float rad = radio ? 6.5f : 2;
	dl_rrect(d, (RectF) {x + 1.5f, y + 1.5f, 13, 13}, (float[4]) {rad, rad, rad, rad}, 0, NULL, 1, c);
	if (!r->check) return;
	if (radio) dl_rrect(d, (RectF) {x + 5, y + 5, 6, 6}, (float[4]) {3, 3, 3, 3}, c, NULL, 0, 0);
	else if (r->check == 1) stroke(d, (float[]) {x + 5, y + 8, x + 11, y + 8}, 2, c, 2);
	else stroke(d, (float[]) {x + 4.5f, y + 8.2f, x + 7, y + 10.8f, x + 11.5f, y + 5.2f}, 3, c, 1.8f);
}
static bool strip_at(const Popup* l, int dir) { return dir < 0 ? l->scroll > 0 : l->scroll < max_scroll(l); }
static void draw_strip(DList* d, const Popup* l, int dir) {
	if (!strip_at(l, dir)) return;
	float y = dir < 0 ? 1 : l->h - 1 - STRIP, m = l->w / 2.f, c = y + STRIP / 2.f;
	dl_rrect(d, (RectF) {1, y, l->w - 2.f, STRIP}, NULL, c_window, NULL, 0, 0);
	stroke(d, (float[]) {m - 4, c - 2.f * dir, m, c + 2.f * dir, m + 4, c - 2.f * dir}, 3, c_text, 1.5f);
}
static void draw(Popup* l) {
	if (l->w <= 0 || l->h <= 0) return;
	DList* d = l->prev;
	l->prev = l->cur;
	l->cur = d;
	dl_clear(d);
	dl_set_matrix(d, mat_id());
	dl_rrect(d, (RectF) {0, 0, l->w, l->h}, (float[4]) {4, 4, 4, 4}, c_window, NULL, 1, c_border);
	dl_push_clip(d, (RectF) {1, 1, l->w - 2.f, l->h - 2.f}, NULL);
	for (int i = 0; i < l->n; i++) {
		const Row* r = &l->rows[i];
		float y = r->y - (float) l->scroll, x = PAD + GAP, mid = y + (r->h - ICON) / 2;
		if (y + r->h < 0 || y > l->h) continue;
		if (r->sep) {
			dl_rrect(d, (RectF) {PAD, y + SEP_H / 2, l->w - 2.f * PAD, 1}, NULL, c_line, NULL, 0, 0);
			continue;
		}
		bool hl = i == l->hover && r->on;
		uint32_t c = !r->on ? c_off : hl ? c_hltext : c_text;
		if (hl) dl_rrect(d, (RectF) {PAD, y, l->w - 2.f * PAD, r->h}, (float[4]) {3, 3, 3, 3}, c_hl, NULL, 0, 0);
		if (r->button) draw_mark(d, r, x, mid, c);
		if (l->checks) x += ICON + GAP;
		if (r->icon && r->icon->w > 0 && r->icon->h > 0) {
			float k = (float) ICON / MAX(r->icon->w, r->icon->h), w = r->icon->w * k, h = r->icon->h * k;
			dl_image(d, r->icon, (RectF) {0, 0, r->icon->w, r->icon->h}, (RectF) {x + (ICON - w) / 2, mid + (ICON - h) / 2, w, h}, r->on ? 1 : 0.4f, FILTER_LINEAR);
		}
		text_draw(r->text, d, text_x(l), roundf(y + (r->h - text_info(r->text).height) / 2), (float) l->scale, c);
		if (r->sub) {
			float ax = l->w - PAD - GAP - 4.f, ay = y + r->h / 2;
			stroke(d, (float[]) {ax, ay - 4, ax + 4, ay, ax, ay + 4}, 3, c, 1.5f);
		}
	}
	draw_strip(d, l, -1);
	draw_strip(d, l, 1);
	dl_pop_clip(d);
	wl_surf_present(l->s, l->cur, l->drawn ? l->prev : NULL, l->w, l->h, 0, false);
	l->drawn = true;
}

// ---- Pointer --------------------------------------------------------------
static int row_at(const Popup* l, double x, double y) {
	if (x < 0 || y < 0 || x >= l->w || y >= l->h) return -1;
	if ((y < STRIP && strip_at(l, -1)) || (y >= l->h - STRIP && strip_at(l, 1))) return -1;
	y += l->scroll;
	for (int i = 0; i < l->n; i++)
		if (y >= l->rows[i].y && y < l->rows[i].y + l->rows[i].h) return i;
	return -1;
}
static void set_hover(Popup* l, int i) {
	if (i >= 0 && !selectable(&l->rows[i])) i = -1;
	if (i == l->hover) return;
	l->hover = i;
	wl_surf_request_frame(l->s);
}
static void hover_fire(void* ud) { // the pointer has rested: show the submenu under it, or close the other one
	PMenu* m = ud;
	Popup* l = m->tmr_level;
	m->tmr_level = NULL;
	if (!l) return;
	Row* r = l->hover >= 0 ? &l->rows[l->hover] : NULL;
	if (l->sub && r && l->sub->e == r->e) return;
	if (r && r->sub) open_sub(l, l->hover, false);
	else if (l->sub) level_close(l->sub);
}
static void hover_later(Popup* l) {
	l->m->tmr_level = l;
	timer_start(&l->m->tmr, HOVER_MS, 0, hover_fire, l->m);
}
static void hover_at(Popup* l) { // from the pointer's position
	int old = l->hover;
	set_hover(l, l->px < 0 ? -1 : row_at(l, l->px, l->py));
	if (l->hover != old) hover_later(l);
}
static bool scroll_by(Popup* l, double d) {
	double s = CLAMP(l->scroll + d, 0, max_scroll(l));
	if (s == l->scroll) return false;
	l->scroll = s;
	wl_surf_request_frame(l->s);
	return true;
}
static void auto_scroll(void* ud) {
	Popup* l = ud;
	if (!scroll_by(l, l->dir * 6)) timer_stop(&l->scroll_tmr);
}
static void show_sub_row(Popup* l) { // a parent highlights the entry whose submenu is open
	for (int i = 0; l->sub && i < l->n; i++)
		if (l->rows[i].e == l->sub->e) set_hover(l, i);
}
static void on_motion(void* ud, double x, double y, uint32_t t) {
	Popup* l = ud;
	l->px = x, l->py = y;
	l->m->key = l;
	for (Popup* u = l->up; u; u = u->up) {
		show_sub_row(u);
		if (l->m->tmr_level == u) timer_stop(&l->m->tmr), l->m->tmr_level = NULL;
	}
	int dir = y < STRIP && strip_at(l, -1) ? -1 : y >= l->h - STRIP && strip_at(l, 1) ? 1 : 0;
	if (dir != l->dir || !dir) timer_stop(&l->scroll_tmr);
	if (dir && !timer_active(&l->scroll_tmr)) timer_start(&l->scroll_tmr, 30, 30, auto_scroll, l);
	l->dir = dir;
	hover_at(l);
}
static void on_enter(void* ud, double x, double y) { on_motion(ud, x, y, 0); }
static void on_leave(void* ud) {
	Popup* l = ud;
	l->px = -1;
	timer_stop(&l->scroll_tmr);
	if (l->m->tmr_level == l) timer_stop(&l->m->tmr), l->m->tmr_level = NULL;
	if (l->sub) show_sub_row(l);
	else set_hover(l, -1);
}
static void on_button(void* ud, double x, double y, int b, bool down, uint32_t t) {
	Popup* l = ud;
	PMenu* m = l->m;
	if (b != BTN_LEFT_ && b != BTN_RIGHT_) return;
	on_motion(l, x, y, t);
	bool click = !down && m->pressed; // not the release of the click that opened the menu
	m->pressed = down;
	int i = row_at(l, x, y);
	if (i < 0 || !selectable(&l->rows[i])) return;
	if (l->rows[i].sub) {
		if (down && !(l->sub && l->sub->e == l->rows[i].e)) open_sub(l, i, false);
	} else if (click) menu_finish(m, l->rows[i].e);
}
static void on_wheel(void* ud, double x, double y, double ax, double ay, double px, double py, bool inverted) {
	Popup* l = ud;
	if (!scroll_by(l, py ? -py : -ay / 120 * 60)) return;
	hover_at(l);
	if (l->sub) level_close(l->sub);
}
static void on_touch(void* ud, int id, int phase, double x, double y) {
	Popup* l = ud;
	if (phase == 0) on_button(l, x, y, BTN_LEFT_, true, 0);
	else if (phase == 1) on_motion(l, x, y, 0);
	else if (phase == 2) on_button(l, l->px, l->py, BTN_LEFT_, false, 0);
	else on_leave(l);
}

// ---- Keyboard -------------------------------------------------------------
static void step(Popup* l, int from, int d) { // to the next entry that can be chosen, wrapping around
	for (int k = 0, i = from; k < l->n; k++) {
		i = (i + d + l->n) % l->n;
		if (!selectable(&l->rows[i])) continue;
		const Row* r = &l->rows[i];
		double top = r->y - STRIP, end = r->y + r->h + STRIP - l->h;
		if (l->scroll > top) scroll_by(l, top - l->scroll);
		else if (l->scroll < end) scroll_by(l, end - l->scroll);
		set_hover(l, i);
		return;
	}
}
// Compositors may leave the focus on the window below, whose keys then belong to the menu. True: used up.
bool platform_menu_key(int key, bool down, bool repeat) {
	PMenu* m = active;
	Popup* l = m ? m->key : NULL;
	if (!l) return false;
	if (!down) return true;
	Row* r = l->hover >= 0 ? &l->rows[l->hover] : NULL;
	bool enter = key == K_RETURN || key == K_ENTER || key == ' ';
	if (key == K_ESC || key == K_LEFT) {
		if (l->up) level_close(l);
		else if (key == K_ESC) menu_finish(m, NULL);
	} else if (key == K_DOWN) step(l, l->hover, 1);
	else if (key == K_UP) step(l, r ? l->hover : 0, -1);
	else if (key == K_HOME) step(l, -1, 1);
	else if (key == K_END) step(l, 0, -1);
	else if (r && r->sub && (enter || key == K_RIGHT)) open_sub(l, l->hover, true);
	else if (r && enter && !repeat) menu_finish(m, r->e);
	return true;
}
static void on_key(void* ud, int key, uint32_t scan, const char* text, bool down, bool repeat) { platform_menu_key(key, down, repeat); }

// ---- Popups ---------------------------------------------------------------
static void on_configure(void* ud, int w, int h) {
	Popup* l = ud;
	l->w = w > 0 ? w : l->want_w;
	l->h = h > 0 ? h : l->want_h;
	l->scroll = CLAMP(l->scroll, 0, max_scroll(l));
	wl_surf_request_frame(l->s);
}
static void on_frame(void* ud) { draw(ud); }
static void on_scale(void* ud, double s) {
	Popup* l = ud;
	l->scale = s;
	rebuild_later(l); // icons are loaded for the scale
}
static void on_gone(void* ud) { level_close(ud); }
static const WlSurfCb level_cb = {.configure = on_configure, .closed = on_gone, .frame = on_frame, .scale = on_scale, .pointer_enter = on_enter, .pointer_leave = on_leave,
	.pointer_motion = on_motion, .pointer_button = on_button, .wheel = on_wheel, .key = on_key, .touch = on_touch};

static Popup* level_new(PMenu* m, Popup* up, QObj* e, const PopupOpts* o) {
	Popup* l = xcalloc(1, sizeof *l);
	*l = (Popup) {.m = m, .up = up, .e = obj_ref(e), .model = obj_ref(menu_children(e)), .hover = -1, .px = -1, .cur = dl_new(), .prev = dl_new(), .po = *o};
	l->watch.fn = on_entry;
	l->mw = (ModelWatch) {.inserted = on_rows, .removed = on_rows, .moved = on_rows, .reset = on_reset, .ud = l};
	model_watch(l->model, &l->mw);
	l->guard = guard_new(e, on_gone, l);
	l->scale = wl_surf_scale(o->parent);
	if (up) up->sub = l;
	else m->root = m->key = l;
	rows_build(l);
	PopupOpts p = level_opts(l);
	l->s = wl_surf_popup(&p, &level_cb, l);
	if (l->s) l->scale = wl_surf_scale(l->s);
	return l;
}
// Handlers run at the end: nothing may use `l` afterwards.
static void open_sub(Popup* l, int row, bool focus) {
	PMenu* m = l->m;
	const Row* r = &l->rows[row];
	if (!obj_alive(r->e) || !menu_children(r->e)) return;
	if (m->tmr_level) timer_stop(&m->tmr), m->tmr_level = NULL;
	Entries gone = {0};
	QObj* opened = NULL;
	if (l->sub && l->sub->e != r->e) level_free(l->sub, &gone);
	if (!l->sub) {
		// The first row lines up with the parent's.
		PopupOpts o = {.parent = l->s, .anchor = {PAD, MAX(0, (int) (r->y - l->scroll) - PAD), l->w - 2 * PAD, (int) r->h}, .edges = EDGE_TOP | EDGE_RIGHT, .gravity = EDGE_BOTTOM | EDGE_RIGHT,
		    .adjust = ADJ_FLIP_X | ADJ_SLIDE_Y | ADJ_RESIZE_Y, .grab = true};
		Popup* s = level_new(m, l, r->e, &o);
		if (s->s) opened = obj_ref(s->e);
		else {
			Entries failed = {0};
			level_free(s, &failed);
			for (int i = 0; i < failed.n; i++) obj_unref(failed.d[i]);
			vec_free(&failed);
		}
	}
	if (focus && l->sub) {
		m->key = l->sub;
		if (l->sub->hover < 0) step(l->sub, -1, 1);
	}
	entries_closed(&gone);
	if (!opened) return;
	menu_opened(opened, true);
	obj_unref(opened);
}

static int geti(QObj* o, const char* name) { return slot_get(o, slot_find(o, name))->i; }
static void menu_show(PMenu* m, QObj* root) {
	unsigned id = m->id;
	if (m->anchor) emit_name(m->anchor, "anchoring", 0, NULL); // may change it, or close the menu
	if (!is_active(id)) return;
	QObj* win = m->anchor ? anchor_window(m->anchor) : m->win;
	WlSurf* s = obj_alive(win) ? win_surf(win) : NULL;
	PopupOpts o = {.parent = s, .anchor = {(int) lround(m->x), (int) lround(m->y), 1, 1}, .edges = EDGE_TOP | EDGE_LEFT, .gravity = EDGE_BOTTOM | EDGE_RIGHT, .adjust = ADJ_ALL, .grab = true};
	if (s && m->anchor) {
		o.anchor = anchor_rect(m->anchor);
		o.edges = (unsigned) geti(m->anchor, "edges");
		o.gravity = (unsigned) geti(m->anchor, "gravity");
		o.adjust = (unsigned) geti(m->anchor, "adjustment") | ADJ_RESIZE_Y; // a cut off menu scrolls
	}
	if (s && obj_alive(root)) level_new(m, NULL, root, &o);
	else err("Cannot display a menu %s", m->anchor ? "on an anchor without a visible window" : "from a window that is not visible");
	if (!m->root || !m->root->s) {
		if (m->root) { // never announced as opened
			Entries gone = {0};
			level_free(m->root, &gone);
			for (int i = 0; i < gone.n; i++) obj_unref(gone.d[i]);
			vec_free(&gone);
		}
		menu_finish(m, NULL);
		return;
	}
	obj_ref(root);
	void (*opened)(void*) = m->opened;
	void* ud = m->ud;
	m->shown = true;
	menu_opened(root, true);
	if (is_active(id) && opened) opened(ud);
	obj_unref(root);
}
static void on_menu_changed(void* ud, QObj* o, int argc, JSValueConst* argv) {
	PMenu* m = ud;
	QObj* root = menu_root(m->handle);
	if (!m->root && root) menu_show(m, root);
	else if (m->root && m->root->e != root) menu_finish(m, NULL);
}
static void on_lost(void* ud) { menu_finish(ud, NULL); }

static void menu_start(PMenu* m, QObj* handle) {
	static unsigned last;
	unsigned id = m->id = ++last;
	PMenu* old = active;
	m->handle = obj_ref(handle);
	active = m;
	if (old) menu_finish(old, NULL); // handlers may open another menu or destroy what this one needs
	if (!is_active(id)) return;
	if (!obj_alive(handle) || !obj_alive(m->win ? m->win : m->anchor)) {
		menu_finish(m, NULL);
		return;
	}
	m->guard = guard_new(handle, on_lost, m);
	m->place_guard = guard_new(m->win ? m->win : m->anchor, on_lost, m);
	obj_connect(handle, sig_find(handle, "menuChanged"), on_menu_changed, m);
	m->held = true;
	menu_ref(handle, true);
	QObj* root = is_active(id) && !m->root ? menu_root(handle) : NULL;
	if (root) menu_show(m, root);
}
void platform_menu(QObj* handle, QObj* window, double x, double y, void (*closed)(void* ud), void* ud) {
	if (!obj_alive(handle) || !obj_alive(window)) {
		closed(ud);
		return;
	}
	PMenu* m = xcalloc(1, sizeof *m);
	*m = (PMenu) {.win = obj_ref(window), .x = x, .y = y, .closed = closed, .ud = ud};
	menu_start(m, handle);
}
// For presses on other surfaces of this process, which a popup grab does not report as "outside". True: used up.
bool platform_menu_dismiss(void) {
	if (!active || !active->root) return false;
	menu_finish(active, NULL);
	return true;
}

// ---- QsMenuAnchor ---------------------------------------------------------
enum { A_ANCHOR, A_MENU, A_VISIBLE, A_NSLOTS };
typedef struct { QObj o; Guard* guard; PMenu* m; bool telling; } MenuAnchor;

static void anchor_opened(void* ud) { emit_name(ud, "opened", 0, NULL); }
static void anchor_closed(void* ud) {
	MenuAnchor* a = ud;
	bool failed = !a->m->shown;
	a->m = NULL;
	QObj* o = obj_ref(&a->o);
	slot_store(o, A_VISIBLE, v_bool(false));
	if (a->telling && failed) { // a handler of the signals below tries to open it again, in vain: telling it would never end
		obj_unref(o);
		return;
	}
	bool outer = !a->telling;
	a->telling = true;
	emit_name(o, "closed", 0, NULL);
	if (obj_alive(o)) slot_notify(o, A_VISIBLE);
	if (outer) a->telling = false;
	obj_unref(o);
}
static JSValue anchor_open(QObj* o, int argc, JSValueConst* argv) {
	MenuAnchor* a = (MenuAnchor*) o;
	QObj* h = slot_obj(o, A_MENU);
	if (a->m || !h) {
		err("%s", a->m ? "Cannot call QsMenuAnchor.open() as it is already open." : "Cannot open QsMenuAnchor with no menu attached.");
		return JS_UNDEFINED;
	}
	a->m = xcalloc(1, sizeof *a->m);
	*a->m = (PMenu) {.anchor = obj_ref(slot_obj(o, A_ANCHOR)), .opened = anchor_opened, .closed = anchor_closed, .ud = a};
	slot_store(o, A_VISIBLE, v_bool(true));
	obj_ref(o);
	menu_start(a->m, h);
	if (obj_alive(o) && o->v[A_VISIBLE].b) slot_notify(o, A_VISIBLE);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue anchor_close(QObj* o, int argc, JSValueConst* argv) {
	MenuAnchor* a = (MenuAnchor*) o;
	if (a->m) menu_finish(a->m, NULL);
	else err("Cannot close QsMenuAnchor as it isn't open.");
	return JS_UNDEFINED;
}
static void anchor_menu_lost(void* ud) {
	MenuAnchor* a = ud;
	QObj* o = obj_ref(&a->o);
	slot_store(o, A_MENU, v_obj(NULL));
	if (a->m) menu_finish(a->m, NULL);
	if (obj_alive(o)) slot_notify(o, A_MENU);
	obj_unref(o);
}
static bool anchor_set_menu(QObj* o, int slot, const Val* v) {
	MenuAnchor* a = (MenuAnchor*) o;
	QObj* h = v && obj_alive(v->o) ? v->o : NULL;
	if (h && !obj_isa(h, type_find("Quickshell", "QsMenuHandle"))) return false;
	if (h == slot_obj(o, slot)) return true;
	guard_free(a->guard);
	a->guard = h ? guard_new(h, anchor_menu_lost, a) : NULL;
	slot_store(o, slot, v_obj(h));
	if (a->m) menu_finish(a->m, NULL);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void anchor_init(QObj* o) { slot_store(o, A_ANCHOR, v_obj(anchor_new(o))); }
static void anchor_destroy(QObj* o) {
	MenuAnchor* a = (MenuAnchor*) o;
	guard_free(a->guard);
	a->guard = NULL;
	if (!a->m) return;
	a->m->closed = NULL;
	menu_finish(a->m, NULL);
}
static const PropDef anchor_props[] = {
	{A_ANCHOR, "anchor", T_OBJ, PF_RO},
	{A_MENU, "menu", T_OBJ, PF_RESET, .set = anchor_set_menu},
	{A_VISIBLE, "visible", T_BOOL, PF_RO},
};
static const SigDef anchor_sigs[] = {{"opened", NULL}, {"closed", NULL}};
static const MethodDef anchor_methods[] = {{"open", anchor_open, 0}, {"close", anchor_close, 0}};
static TypeDef t_menuanchor = {
	.name = "QsMenuAnchor", .module = "Quickshell", .size = sizeof(MenuAnchor), .nslots = A_NSLOTS,
	PROPS(anchor_props), SIGS(anchor_sigs), METHODS(anchor_methods), .init = anchor_init, .destroy = anchor_destroy
};
void reg_platform_menu(void) { type_register(&t_menuanchor); }
