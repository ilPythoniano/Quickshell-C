// item_text: Text, FontMetrics, TextMetrics, FontLoader.
#include <math.h>
#include "font.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"

// ---- font.* group ------------------------------------------------------------------
// The point size is the only stored size (pixels * 0.75 is exact); font.pixelSize mirrors it, rounded.
// `font: other.font` assigns members in table order, hence size and weight before their aliases.
enum { F_FAMILY, F_STYLE, F_PX, F_PT, F_WEIGHT, F_BOLD, F_ITALIC, F_UNDER, F_STRIKE, F_OVER, F_LSP, F_WSP, F_CAPS, F_FEATURES, F_AXES, F_HINTING, F_KERNING, F_SHAPING, F_N };
#define FONT_SLOTS(B, FL) \
	{B + F_FAMILY, "font.family", T_STR, FL, .sdef = "Sans Serif", .changed = font_changed}, {B + F_STYLE, "font.styleName", T_STR, FL, .changed = font_changed}, \
	{B + F_PX, "font.pixelSize", T_INT, FL | PF_RESET, .def = 12, .set = set_px}, {B + F_PT, "font.pointSize", T_REAL, FL | PF_RESET, .def = 9, .set = set_pt}, \
	{B + F_WEIGHT, "font.weight", T_INT, FL, .def = 400, .set = set_weight}, {B + F_BOLD, "font.bold", T_BOOL, FL, .set = set_bold}, \
	{B + F_ITALIC, "font.italic", T_BOOL, FL, .changed = font_changed}, {B + F_UNDER, "font.underline", T_BOOL, FL, .changed = font_changed}, \
	{B + F_STRIKE, "font.strikeout", T_BOOL, FL, .changed = font_changed}, {B + F_OVER, "font.overline", T_BOOL, FL, .changed = font_changed}, \
	{B + F_LSP, "font.letterSpacing", T_REAL, FL, .changed = font_changed}, {B + F_WSP, "font.wordSpacing", T_REAL, FL, .changed = font_changed}, \
	{B + F_CAPS, "font.capitalization", T_INT, FL, .changed = font_changed}, {B + F_FEATURES, "font.features", T_VAR, FL, .changed = font_changed}, \
	{B + F_AXES, "font.variableAxes", T_VAR, FL, .changed = font_changed}, {B + F_HINTING, "font.hintingPreference", T_INT, FL}, \
	{B + F_KERNING, "font.kerning", T_BOOL, FL, .def = 1, .changed = font_changed}, {B + F_SHAPING, "font.preferShaping", T_BOOL, FL, .def = 1}

static const EnumDef font_enums[] = {{"Thin", 100}, {"ExtraLight", 200}, {"Light", 300}, {"Normal", 400}, {"Medium", 500}, {"DemiBold", 600}, {"Bold", 700}, {"ExtraBold", 800}, {"Black", 900},
    {"MixedCase", 0}, {"AllUppercase", 1}, {"AllLowercase", 2}, {"SmallCaps", 3}, {"Capitalize", 4},
    {"PreferDefaultHinting", 0}, {"PreferNoHinting", 1}, {"PreferVerticalHinting", 2}, {"PreferFullHinting", 3}};

static void font_changed(QObj* o, int slot);
static int font_base(const QObj* o);

static bool set_size(QObj* o, double pt) {
	int b = font_base(o), px = (int) lround(pt / .75);
	bool dpt = o->v[b + F_PT].d != pt, dpx = o->v[b + F_PX].i != px;
	o->v[b + F_PT].d = pt, o->v[b + F_PX].i = px;
	if (dpt) font_changed(o, b + F_PT);
	if (dpx) slot_notify(o, b + F_PX);
	if (dpt && obj_alive(o)) slot_notify(o, b + F_PT);
	return true;
}
static bool set_px(QObj* o, int slot, const Val* v) { return v && v->i <= 0 ? true : set_size(o, v ? v->i * .75 : 9); } // Qt warns and ignores sizes <= 0
static bool set_pt(QObj* o, int slot, const Val* v) { return v && !(v->d > 0) ? true : set_size(o, v ? v->d : 9); }
static bool put_weight(QObj* o, int w) {
	int b = font_base(o);
	if (o->v[b + F_WEIGHT].i == w) return true;
	bool was = o->v[b + F_BOLD].b;
	o->v[b + F_WEIGHT].i = w, o->v[b + F_BOLD].b = w > 500;
	font_changed(o, b + F_WEIGHT);
	slot_notify(o, b + F_WEIGHT);
	if (obj_alive(o) && was != (w > 500)) slot_notify(o, b + F_BOLD);
	return true;
}
static bool set_weight(QObj* o, int slot, const Val* v) { return put_weight(o, v ? CLAMP(v->i, 1, 1000) : 400); }
static bool set_bold(QObj* o, int slot, const Val* v) {
	bool b = v && v->b;
	return b == o->v[slot].b ? true : put_weight(o, b ? 700 : 400);
}

// {"tnum": 1} → "tnum=1"; tags come from user configuration and end up in a list syntax, so check them
static Str* features_str(const Val* v) {
	Buf b = {0};
	JSValue f = v[F_FEATURES].t == T_VAR ? val_js(&v[F_FEATURES]) : JS_UNDEFINED;
	JSPropertyEnum* p = NULL;
	uint32_t n = 0;
	if (JS_IsObject(f) && JS_GetOwnPropertyNames(js, &p, &n, f, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
		for (uint32_t i = 0; i < n; i++) {
			const char* k = JS_AtomToCString(js, p[i].atom);
			if (k && strlen(k) == 4 && !strpbrk(k, ",= ")) {
				JSValue x = js_prop(f, k);
				buf_printf(&b, "%s%s=%d", b.n ? "," : "", k, js_int(x));
				JS_FreeValue(js, x);
			}
			JS_FreeCString(js, k);
		}
		JS_FreePropertyEnum(js, p, n);
	}
	if (!v[F_KERNING].b) buf_printf(&b, "%skern=0", b.n ? "," : "");
	Str* s = b.n ? str_newn(b.d, b.n) : NULL;
	buf_free(&b);
	return s;
}
// The caller owns `features`; `family` is borrowed from the slot.
static FontSpec font_spec(const Val* v) {
	FontSpec f = {.family = v[F_FAMILY].s, .px = (float) MAX(1, lround(v[F_PT].d / .75)), .weight = v[F_WEIGHT].i, .italic = v[F_ITALIC].b, .underline = v[F_UNDER].b, .strikeout = v[F_STRIKE].b,
	    .overline = v[F_OVER].b, .letter_spacing = (float) v[F_LSP].d, .word_spacing = (float) v[F_WSP].d, .caps = v[F_CAPS].i, .features = features_str(v)};
	if (!strcmp(str_c(f.family), "Sans Serif")) f.family = NULL;
	const char* st = str_c(v[F_STYLE].s);
	if (*st) {
		static const struct { const char* n; int w; } names[] = {{"Thin", 100}, {"ExtraLight", 200}, {"Extra Light", 200}, {"Light", 300}, {"Medium", 500}, {"DemiBold", 600}, {"SemiBold", 600}, {"Semi Bold", 600},
		    {"ExtraBold", 800}, {"Extra Bold", 800}, {"Bold", 700}, {"Black", 900}, {"Regular", 400}};
		for (int i = 0; i < LEN(names); i++)
			if (strcasestr(st, names[i].n)) {
				f.weight = names[i].w;
				break;
			}
		if (strcasestr(st, "Italic") || strcasestr(st, "Oblique")) f.italic = true;
	}
	JSValue ax = v[F_AXES].t == T_VAR ? val_js(&v[F_AXES]) : JS_UNDEFINED;
	if (JS_IsObject(ax)) f.weight = (int) CLAMP(js_prop_num(ax, "wght", f.weight), 1, 1000);
	return f;
}

// ---- Text ----------------------------------------------------------------------------
enum {
	TX_TEXT = ITEM_NSLOTS, TX_COLOR, TX_LINKCOLOR, TX_FONT, TX_FMT = TX_FONT + F_N, TX_WRAP, TX_ELIDE, TX_MAXLINES, TX_LH, TX_LHMODE, TX_HALIGN, TX_VALIGN, TX_EHALIGN, TX_STYLE, TX_STYLECOLOR,
	TX_FIT, TX_MINPX, TX_MINPT, TX_PAD, TX_PADL, TX_PADR, TX_PADT, TX_PADB, TX_CW, TX_CH, TX_PW, TX_PH, TX_TRUNC, TX_LINES, TX_RTYPE, TX_RQUAL, TX_BASEURL, TX_HOVERED,
	TX_IFAMILY, TX_ISTYLE, TX_IBOLD, TX_IWEIGHT, TX_IITALIC, TX_IPT, TX_IPX, TX_NSLOTS
};
enum { VA_TOP = 0x20, VA_BOTTOM = 0x40, VA_CENTER = 0x80 };
enum { FIT_H = 1, FIT_V = 2 };
typedef struct Text {
	Item it;
	TextLayout *nat, *fin;       // unwrapped; as shown (may be the same)
	Str *family, *features;      // the layouts borrow these
	float lw, lh;                // available size `fin` was made for, < 0: free
	double ih_item;              // item height the baseline was computed for
	float cw, chh, iw, ih, base; // content and implicit size without padding, first baseline
	float px;                    // font size after fitting
	int lines, depth;
	bool dirty, truncated, halign_set, spans, links;
	char* pressed;
	struct Text *prev, *next;
} Text;
static Text* all_texts; // relaid out when FontLoader brings a new family
extern TypeDef t_text, t_fontmetrics, t_textmetrics;

static float pad(const Text* t, int slot) {
	const Val* v = t->it.o.v;
	double d = isnan(v[slot].d) ? v[TX_PAD].d : v[slot].d;
	return (float) d;
}
static float avail_w(const Text* t) { return t->it.wset ? MAX(0, (float) item_w(&t->it) - pad(t, TX_PADL) - pad(t, TX_PADR)) : -1; }
static float avail_h(const Text* t) { return t->it.hset ? MAX(0, (float) item_h(&t->it) - pad(t, TX_PADT) - pad(t, TX_PADB)) : -1; }
static bool stale(const Text* t) { return t->dirty || !t->fin || avail_w(t) != t->lw || avail_h(t) != t->lh || item_h(&t->it) != t->ih_item; }
static float y_offset(const Text* t) {
	float free = (float) item_h(&t->it) - pad(t, TX_PADT) - pad(t, TX_PADB) - t->chh;
	int a = t->it.o.v[TX_VALIGN].i;
	return pad(t, TX_PADT) + (a == VA_BOTTOM ? free : a == VA_CENTER ? roundf(free) / 2 : 0);
}
static bool is_doc(const Text* t) { return t->it.o.v[TX_FMT].i == FMT_RICH || t->it.o.v[TX_FMT].i == FMT_MARKDOWN; }

// Direction of the first strong character, skipping markup.
static bool starts_rtl(const char* s, int len, bool markup) {
	const char* e = s + MIN(len, 4096);
	while (s < e) {
		uint32_t c = utf8_next(&s, e);
		if (markup && c == '<') {
			while (s < e && *s != '>') s++;
			continue;
		}
		if ((c >= 0x590 && c <= 0x8ff) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfefc)) return !(c >= 0x660 && c <= 0x669) && !(c >= 0x6f0 && c <= 0x6f9);
		if ((c | 32) >= 'a' && (c | 32) <= 'z') return false;
		if (c >= 0xc0 && !(c >= 0x2000 && c <= 0x2bff) && c < 0xe000) return false;
	}
	return false;
}

typedef struct { Text* t; TextOpts o; char* dir; } Lay;
static TextLayout* lay(Lay* l, float w, float h, Elide e, Wrap wr) {
	l->o.width = w, l->o.height = h, l->o.elide = e, l->o.wrap = wr;
	const Str* s = l->t->it.o.v[TX_TEXT].s;
	return text_layout(str_c(s), str_len(s), &l->o);
}
static void drop_layouts(Text* t) {
	if (t->fin != t->nat) text_layout_free(t->fin);
	text_layout_free(t->nat);
	t->fin = t->nat = NULL;
}
static void lay_begin(Lay* l, Text* t) {
	const Val* v = t->it.o.v;
	*l = (Lay) {.t = t, .o = {.font = font_spec(v + TX_FONT), .fmt = v[TX_FMT].i, .max_lines = v[TX_MAXLINES].i == INT32_MAX || is_doc(t) ? 0 : v[TX_MAXLINES].i, .align = v[TX_EHALIGN].i,
	    .line_height = (float) v[TX_LH].d, .line_height_fixed = v[TX_LHMODE].i == 1, .color = v[TX_COLOR].c, .link_color = v[TX_LINKCOLOR].c}};
	if (t->spans) { // only markup can name files
		const char* u = str_c(v[TX_BASEURL].s);
		char* p = *u ? url_to_path(u) : NULL;
		Ctx* c = obj_ctx(&t->it.o);
		l->dir = p ? path_dir(p) : c && c->doc && c->doc->dir ? xstrdup(c->doc->dir) : NULL;
		if (p && ends_with(p, "/")) free(l->dir), l->dir = xstrdup(p);
		free(p);
		l->o.base_dir = l->dir;
	}
}
// Binary search for the largest size that fits, like QQuickTextPrivate::setupTextLayout.
static float fit_size(Lay* l, float w, float h, int mode, Wrap wr) {
	const Val* v = l->t->it.o.v;
	bool fh = mode & FIT_H && w >= 0, fv = mode & FIT_V && h >= 0;
	int large = MAX(1, (int) lroundf(l->o.font.px)), small = v[TX_MINPX].i;
	if (v[TX_FONT + F_PX].i * .75 != v[TX_FONT + F_PT].d) small = MAX(small, (int) lround(v[TX_MINPT].d / .75)); // sized in points
	small = CLAMP(small, 1, large);
	int cur = large;
	while (true) {
		l->o.font.px = (float) cur;
		TextLayout* t = lay(l, w, -1, ELIDE_NONE, wr);
		TextInfo i = text_info(t);
		int hard = 1;
		for (const char* p = str_c(v[TX_TEXT].s); *p; p++) hard += *p == '\n';
		text_layout_free(t);
		bool over = (fh && (i.width > w || (!fv && i.lines > hard))) || (fv && i.height > h);
		if (over) {
			large = cur - 1;
			if (small > large) break;
			cur = (small + large) / 2;
		} else {
			small = cur;
			if (small >= large) break;
			cur = (small + large + 1) / 2;
		}
	}
	return (float) cur;
}
static void relayout(Text* t) {
	const Val* v = t->it.o.v;
	float aw = avail_w(t), h = avail_h(t), w = aw > 0 || is_doc(t) ? aw : -1; // Qt lays out as unconstrained while the width is 0
	Wrap wr = v[TX_WRAP].i;
	int fit = is_doc(t) ? 0 : v[TX_FIT].i;
	Elide el = is_doc(t) ? ELIDE_NONE : v[TX_ELIDE].i;
	bool vary_w = wr != WRAP_NONE || el != ELIDE_NONE || v[TX_EHALIGN].i != ALIGN_LEFT || fit & FIT_H || is_doc(t);
	bool vary_h = el != ELIDE_NONE || fit & FIT_V;
	if (!t->dirty && t->fin && (aw == t->lw || !vary_w) && (h == t->lh || !vary_h)) {
		t->lw = aw, t->lh = h;
		return;
	}
	Str *of = NULL, *ox = NULL;
	Lay l;
	if (t->dirty) {
		const char* s = str_c(v[TX_TEXT].s);
		int f = v[TX_FMT].i;
		bool markup = f != FMT_PLAIN && strpbrk(s, "<[:");
		t->links = markup && (strcasestr(s, "href") || (f == FMT_MARKDOWN && (strstr(s, "](") || strstr(s, "://"))));
		t->spans = markup && (t->links || strcasestr(s, "color") || strcasestr(s, "<img") || f == FMT_MARKDOWN || f == FMT_RICH);
		t->it.wants_hover = t->links;
	}
	lay_begin(&l, t);
	if (t->dirty || !t->nat) {
		drop_layouts(t);
		of = t->family, ox = t->features;
		t->family = str_ref(l.o.font.family), t->features = str_ref(l.o.font.features);
		t->nat = lay(&l, -1, -1, ELIDE_NONE, WRAP_NONE);
	} else if (t->fin != t->nat) text_layout_free(t->fin);
	TextInfo n = text_info(t->nat);
	bool left = v[TX_EHALIGN].i == ALIGN_LEFT && !is_doc(t);
	t->iw = n.width, t->ih = n.height, t->px = l.o.font.px;
	t->fin = t->nat;
	if (wr == WRAP_NONE && n.lines > 1 && !n.truncated && (h < 0 || n.height <= h)) el = ELIDE_NONE; // several complete lines are never elided
	if (w < 0) {
		if (is_doc(t) || (!left && n.lines > 1)) t->fin = lay(&l, n.width, -1, ELIDE_NONE, WRAP_NONE);
	} else if (!left || n.width > w) {
		t->fin = lay(&l, w, -1, el, wr);
		if (wr != WRAP_NONE) t->ih = text_info(t->fin).height;
	}
	if ((fit & FIT_H && w >= 0) || (fit & FIT_V && h >= 0)) {
		t->px = fit_size(&l, w, h, fit, wr);
		l.o.font.px = t->px;
		if (t->fin != t->nat) text_layout_free(t->fin);
		t->fin = lay(&l, w, h, el, wr);
	} else if (h >= 0 && w >= 0 && el != ELIDE_NONE && text_info(t->fin).height > h) {
		if (t->fin != t->nat) text_layout_free(t->fin);
		t->fin = lay(&l, w, h, el, wr);
	}
	TextInfo i = text_info(t->fin);
	t->cw = i.width, t->chh = i.height, t->base = i.baseline;
	t->lines = is_doc(t) ? 1 : MAX(1, i.lines);
	const Str* s = v[TX_TEXT].s;
	if (is_doc(t)) t->cw = MAX(t->cw, w);
	else if (i.lines > 1 && !i.truncated && s->s[s->len - 1] == '\n') { // the empty last line counts for the implicit height only
		LineInfo last = text_line(t->fin, i.lines - 1);
		if (last.start >= last.end) t->lines--, t->chh -= last.h;
	}
	t->truncated = i.truncated && !is_doc(t);
	str_unref(of), str_unref(ox);
	str_unref(l.o.font.features);
	free(l.dir);
	t->lw = aw, t->lh = h, t->dirty = false;
}
static void lines_laid_out(Text* t) {
	QObj* o = &t->it.o;
	static int key;
	if (!key) key = sig_find(o, "lineLaidOut");
	if (!sig_connected(o, key)) return;
	for (int i = 0; obj_alive(o) && t->fin && i < t->lines; i++) {
		LineInfo l = text_line(t->fin, i);
		JSValue j = JS_NewObject(js);
		js_set(j, "number", JS_NewInt32(js, i));
		js_set(j, "x", JS_NewFloat64(js, l.x)), js_set(j, "y", JS_NewFloat64(js, l.y));
		js_set(j, "width", JS_NewFloat64(js, t->lw >= 0 ? t->lw : l.w)), js_set(j, "height", JS_NewFloat64(js, l.h));
		js_set(j, "implicitWidth", JS_NewFloat64(js, l.w)), js_set(j, "isLast", JS_NewBool(js, i == t->lines - 1));
		emit(o, key, 1, &j);
		JS_FreeValue(js, j);
	}
}
// Brings layout and slots up to date. Notifications may run QML that changes the text again or reads it
// back, so values are published from the current state, never from locals.
static void ensure(Text* t) {
	QObj* o = &t->it.o;
	if (!(o->fl & OF_COMPLETE) || o->fl & (OF_DEAD | OF_DESTROYING) || t->depth > 3 || !stale(t)) return;
	t->depth++;
	obj_ref(o);
	for (int pass = 0; pass < 4 && obj_alive(o) && stale(t); pass++) {
		bool full = t->dirty;
		TextLayout* old = t->fin;
		relayout(t);
		item_set_implicit(&t->it, t->iw + pad(t, TX_PADL) + pad(t, TX_PADR), t->ih + pad(t, TX_PADT) + pad(t, TX_PADB));
		t->ih_item = item_h(&t->it);
		#define PUB(call) if (obj_alive(o)) call
		bool sized = o->v[TX_CW].d != t->cw || o->v[TX_CH].d != t->chh;
		PUB(set_real(o, TX_CW, t->cw));
		PUB(set_real(o, TX_PW, t->cw));
		PUB(set_real(o, TX_CH, t->chh));
		PUB(set_real(o, TX_PH, t->chh));
		if (sized) PUB(emit_name(o, "contentSizeChanged", 0, NULL));
		PUB(set_int(o, TX_LINES, t->lines));
		PUB(set_bool(o, TX_TRUNC, t->truncated));
		PUB(set_real(o, IT_BASELINE, t->base + y_offset(t)));
		if (full || o->v[TX_FIT].i)
			for (int i = TX_IFAMILY; i <= TX_IPX; i++) PUB(slot_notify(o, i));
		if (full || old != t->fin) PUB(lines_laid_out(t));
		if (obj_alive(o)) item_update(&t->it);
	}
	t->depth--;
	obj_unref(o);
}
static void text_refresh(QObj* o, int slot) { ensure((Text*) o); }
static void text_dirty(QObj* o, int slot) {
	Text* t = (Text*) o;
	t->dirty = true;
	if (o->fl & OF_COMPLETE) item_polish(&t->it);
}
static void align_update(QObj* o) {
	Text* t = (Text*) o;
	const Val* v = o->v;
	set_int(o, TX_EHALIGN, t->halign_set ? v[TX_HALIGN].i : starts_rtl(str_c(v[TX_TEXT].s), str_len(v[TX_TEXT].s), v[TX_FMT].i != FMT_PLAIN) ? ALIGN_RIGHT : ALIGN_LEFT);
}
static void text_changed(QObj* o, int slot) {
	text_dirty(o, slot);
	align_update(o);
}
static bool set_halign(QObj* o, int slot, const Val* v) {
	Text* t = (Text*) o;
	t->halign_set = v != NULL;
	bool diff = v && o->v[slot].i != v->i;
	if (diff) o->v[slot].i = v->i;
	align_update(o);
	if (!v && o->v[slot].i != o->v[TX_EHALIGN].i) o->v[slot].i = o->v[TX_EHALIGN].i, diff = true;
	if (diff) text_dirty(o, slot), slot_notify(o, slot);
	return true;
}
static JSValue halign_get(QObj* o, int slot) { return JS_NewInt32(js, o->v[TX_EHALIGN].i); }
static bool set_maxlines(QObj* o, int slot, const Val* v) {
	int n = v ? v->i : INT32_MAX;
	if (o->v[slot].i != n) o->v[slot].i = n, text_dirty(o, slot), slot_notify(o, slot);
	return true;
}
static void look_changed(QObj* o, int slot) { item_update((Item*) o); }
static void valign_changed(QObj* o, int slot) {
	((Text*) o)->ih_item = -1; // baseline only
	if (o->fl & OF_COMPLETE) item_polish((Item*) o);
	item_update((Item*) o);
}
static JSValue pad_get(QObj* o, int slot) { return JS_NewNumber(js, isnan(o->v[slot].d) ? o->v[TX_PAD].d : o->v[slot].d); }
static bool set_pad(QObj* o, int slot, const Val* v) {
	double was = pad((Text*) o, slot);
	o->v[slot].d = v ? v->d : NAN;
	if (pad((Text*) o, slot) != (float) was) text_dirty(o, slot), slot_notify(o, slot);
	return true;
}
static void pad_changed(QObj* o, int slot) {
	text_dirty(o, slot);
	for (int i = TX_PADL; i <= TX_PADB && obj_alive(o); i++)
		if (isnan(o->v[i].d)) slot_notify(o, i);
}
static JSValue baseurl_get(QObj* o, int slot) {
	Ctx* c = obj_ctx(o);
	return js_str(o->v[slot].s || !c || !c->doc ? str_c(o->v[slot].s) : c->doc->url ? c->doc->url : "");
}
static void info_refresh(QObj* o, int slot) {
	Text* t = (Text*) o;
	ensure(t);
	FontSpec f = font_spec(o->v + TX_FONT);
	if (t->px > 0) f.px = t->px;
	switch (slot) {
	case TX_IFAMILY: {
		char* n = font_resolved_family(&f);
		slot_store(o, slot, v_str(str_new(n ? n : "")));
		free(n);
		break;
	}
	case TX_ISTYLE: {
		const char* w = f.weight < 350 ? "Light" : f.weight < 450 ? "" : f.weight < 550 ? "Medium" : f.weight < 650 ? "SemiBold" : f.weight < 850 ? "Bold" : "Black";
		char* n = *w || f.italic ? xasprintf("%s%s%s", w, *w && f.italic ? " " : "", f.italic ? "Italic" : "") : xstrdup("Regular");
		slot_store(o, slot, v_str(str_new(n)));
		free(n);
		break;
	}
	case TX_IBOLD: slot_store(o, slot, v_bool(f.weight > 500)); break;
	case TX_IWEIGHT: slot_store(o, slot, v_int(f.weight)); break;
	case TX_IITALIC: slot_store(o, slot, v_bool(f.italic)); break;
	case TX_IPT: slot_store(o, slot, v_real(f.px * .75)); break;
	case TX_IPX: slot_store(o, slot, v_real(f.px)); break;
	}
	str_unref(f.features);
}

static void text_paint(Item* it, Paint* p) {
	Text* t = (Text*) it;
	const Val* v = it->o.v;
	if (!t->fin || !str_len(v[TX_TEXT].s)) return;
	float x = pad(t, TX_PADL), y = y_offset(t), a = p->alpha;
	bool layer = a < 1 && t->spans; // colours named in the markup do not fade by themselves
	if (layer) {
		float w = MAX(t->cw, t->lw);
		dl_push_layer(p->l, (RectF) {x - 4, y - 4, w + 8, t->chh + 8}, a, NULL);
		a = 1;
	}
	int st = v[TX_STYLE].i;
	if (st) {
		static const float off[4][2] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}};
		int from = st == 3 ? 1 : 0, to = st == 1 ? 4 : from + 1;
		for (int i = from; i < to; i++) { // moving the matrix keeps the cached glyph runs
			dl_set_matrix(p->l, mat_mul(p->m, (Mat) {1, 0, 0, 1, off[i][0], off[i][1]}));
			text_draw(t->fin, p->l, x, y, p->scale, fade(v[TX_STYLECOLOR].c, a));
		}
		dl_set_matrix(p->l, p->m);
	}
	text_draw(t->fin, p->l, x, y, p->scale, fade(v[TX_COLOR].c, a));
	if (layer) dl_pop_layer(p->l);
}
static void text_geom(Item* it, RectF old) {
	Text* t = (Text*) it;
	if (it->o.fl & OF_COMPLETE && ((float) item_w(it) != old.w || (float) item_h(it) != old.h) && stale(t)) item_polish(it);
}
static void text_polish(Item* it) { ensure((Text*) it); }

static const char* link_at(Text* t, double x, double y) {
	return t->links && t->fin ? text_link_at(t->fin, (float) x - pad(t, TX_PADL), (float) y - y_offset(t)) : NULL;
}
static void emit_link(QObj* o, const char* sig, const char* link) {
	JSValue j = js_str(link);
	emit_name(o, sig, 1, &j);
	JS_FreeValue(js, j);
}
static bool text_press(Item* it, PtrEvent* e) {
	Text* t = (Text*) it;
	free(t->pressed), t->pressed = NULL;
	const char* l = e->button == 1 ? link_at(t, e->x, e->y) : NULL;
	if (!l || !sig_connected(&it->o, sig_find(&it->o, "linkActivated"))) return false;
	t->pressed = xstrdup(l);
	return true;
}
static void text_release(Item* it, PtrEvent* e) {
	Text* t = (Text*) it;
	char* was = t->pressed;
	t->pressed = NULL;
	const char* l = was ? link_at(t, e->x, e->y) : NULL;
	if (l && !strcmp(l, was)) emit_link(&it->o, "linkActivated", was);
	free(was);
}
static void text_cancel(Item* it) { free(((Text*) it)->pressed), ((Text*) it)->pressed = NULL; }
static void text_hover(Item* it, PtrEvent* e, int phase) {
	QObj* o = &it->o;
	const char* l = phase < 0 ? NULL : link_at((Text*) it, e->x, e->y);
	if (!strcmp(l ? l : "", str_c(o->v[TX_HOVERED].s))) return;
	char* c = xstrdup(l ? l : "");
	set_str(o, TX_HOVERED, c);
	if (obj_alive(o)) emit_link(o, "linkHovered", c);
	free(c);
}
static const ItemVt text_vt = {.paint = text_paint, .geom = text_geom, .polish = text_polish, .press = text_press, .release = text_release, .cancel = text_cancel, .hover = text_hover};

static void text_init(QObj* o) {
	Text* t = (Text*) o;
	t->it.vt = &text_vt;
	t->dirty = true;
	t->lw = t->lh = -1;
	t->next = all_texts;
	if (all_texts) all_texts->prev = t;
	all_texts = t;
}
static void text_complete(QObj* o) { item_polish((Item*) o); }
static void text_destroy(QObj* o) {
	Text* t = (Text*) o;
	drop_layouts(t);
	str_unref(t->family), str_unref(t->features);
	t->family = t->features = NULL;
	free(t->pressed), t->pressed = NULL;
	if (t->next) t->next->prev = t->prev;
	if (t->prev) t->prev->next = t->next;
	else all_texts = t->next;
}
static JSValue m_link_at(QObj* o, int argc, JSValueConst* argv) {
	ensure((Text*) o);
	const char* l = link_at((Text*) o, js_num(ARG(0)), js_num(ARG(1)));
	return js_str(l ? l : "");
}
static JSValue m_force_layout(QObj* o, int argc, JSValueConst* argv) {
	ensure((Text*) o);
	return JS_UNDEFINED;
}
static const PropDef text_props[] = {{TX_TEXT, "text", T_STR, .changed = text_changed}, {TX_COLOR, "color", T_COLOR, .def = 0xff000000, .changed = look_changed}, {TX_LINKCOLOR, "linkColor", T_COLOR, .def = 0xff0000ff, .changed = text_dirty},
    FONT_SLOTS(TX_FONT, 0),
    {TX_FMT, "textFormat", T_INT, .def = FMT_AUTO, .changed = text_changed}, {TX_WRAP, "wrapMode", T_INT, .changed = text_dirty}, {TX_ELIDE, "elide", T_INT, .def = ELIDE_NONE, .changed = text_dirty},
    {TX_MAXLINES, "maximumLineCount", T_INT, PF_RESET, .def = INT32_MAX, .set = set_maxlines}, {TX_LH, "lineHeight", T_REAL, .def = 1, .changed = text_dirty}, {TX_LHMODE, "lineHeightMode", T_INT, .changed = text_dirty},
    {TX_HALIGN, "horizontalAlignment", T_INT, PF_RESET, .def = ALIGN_LEFT, .set = set_halign, .js_get = halign_get}, {TX_VALIGN, "verticalAlignment", T_INT, .def = VA_TOP, .changed = valign_changed},
    {TX_EHALIGN, "effectiveHorizontalAlignment", T_INT, PF_RO, .def = ALIGN_LEFT, .changed = text_dirty}, {TX_STYLE, "style", T_INT, .changed = look_changed}, {TX_STYLECOLOR, "styleColor", T_COLOR, .def = 0xff000000, .changed = look_changed},
    {TX_FIT, "fontSizeMode", T_INT, .changed = text_dirty}, {TX_MINPX, "minimumPixelSize", T_INT, .def = 12, .changed = text_dirty}, {TX_MINPT, "minimumPointSize", T_INT, .def = 12, .changed = text_dirty},
    {TX_PAD, "padding", T_REAL, .changed = pad_changed}, {TX_PADL, "leftPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, {TX_PADR, "rightPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get},
    {TX_PADT, "topPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, {TX_PADB, "bottomPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get},
    {TX_CW, "contentWidth", T_REAL, PF_RO, .refresh = text_refresh}, {TX_CH, "contentHeight", T_REAL, PF_RO, .refresh = text_refresh}, {TX_PW, "paintedWidth", T_REAL, PF_RO, .refresh = text_refresh},
    {TX_PH, "paintedHeight", T_REAL, PF_RO, .refresh = text_refresh}, {TX_TRUNC, "truncated", T_BOOL, PF_RO, .refresh = text_refresh}, {TX_LINES, "lineCount", T_INT, PF_RO, .refresh = text_refresh},
    {TX_RTYPE, "renderType", T_INT}, {TX_RQUAL, "renderTypeQuality", T_INT, .def = -1}, {TX_BASEURL, "baseUrl", T_URL, .changed = text_dirty, .js_get = baseurl_get}, {TX_HOVERED, "hoveredLink", T_STR, PF_RO},
    {TX_IFAMILY, "fontInfo.family", T_STR, PF_RO, .refresh = info_refresh}, {TX_ISTYLE, "fontInfo.styleName", T_STR, PF_RO, .refresh = info_refresh}, {TX_IBOLD, "fontInfo.bold", T_BOOL, PF_RO, .refresh = info_refresh},
    {TX_IWEIGHT, "fontInfo.weight", T_INT, PF_RO, .refresh = info_refresh}, {TX_IITALIC, "fontInfo.italic", T_BOOL, PF_RO, .refresh = info_refresh}, {TX_IPT, "fontInfo.pointSize", T_REAL, PF_RO, .refresh = info_refresh},
    {TX_IPX, "fontInfo.pixelSize", T_REAL, PF_RO, .refresh = info_refresh}};
static const SigDef text_sigs[] = {{"linkActivated", "link"}, {"linkHovered", "link"}, {"lineLaidOut", "line"}, {"contentSizeChanged", NULL}};
static const MethodDef text_methods[] = {{"linkAt", m_link_at, 2}, {"forceLayout", m_force_layout, 0}};
static const EnumDef text_enums[] = {{"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignJustify", 8}, {"AlignTop", VA_TOP}, {"AlignBottom", VA_BOTTOM}, {"AlignVCenter", VA_CENTER},
    {"Normal", 0}, {"Outline", 1}, {"Raised", 2}, {"Sunken", 3}, {"PlainText", FMT_PLAIN}, {"RichText", FMT_RICH}, {"AutoText", FMT_AUTO}, {"MarkdownText", FMT_MARKDOWN}, {"StyledText", FMT_STYLED},
    {"ElideLeft", ELIDE_LEFT}, {"ElideRight", ELIDE_RIGHT}, {"ElideMiddle", ELIDE_MIDDLE}, {"ElideNone", ELIDE_NONE}, {"NoWrap", 0}, {"WordWrap", 1}, {"WrapAnywhere", 3}, {"WrapAtWordBoundaryOrAnywhere", 4}, {"Wrap", 4},
    {"QtRendering", 0}, {"NativeRendering", 1}, {"CurveRendering", 2}, {"DefaultRenderTypeQuality", -1}, {"LowRenderTypeQuality", 26}, {"NormalRenderTypeQuality", 52}, {"HighRenderTypeQuality", 104}, {"VeryHighRenderTypeQuality", 208},
    {"ProportionalHeight", 0}, {"FixedHeight", 1}, {"FixedSize", 0}, {"HorizontalFit", 1}, {"VerticalFit", 2}, {"Fit", 3}};
TypeDef t_text = {.name = "Text", .module = "QtQuick", .super = &t_item, .size = sizeof(Text), .nslots = TX_NSLOTS, PROPS(text_props), SIGS(text_sigs), METHODS(text_methods), ENUMS(text_enums),
    .init = text_init, .complete = text_complete, .destroy = text_destroy};

// Item's own size slots are computed lazily for Text: give this type its own descriptors with a refresh hook.
static void lazy_item_slots(void) {
	static const int slots[] = {IT_W, IT_H, IT_IW, IT_IH, IT_BASELINE};
	static SlotInfo si[LEN(slots)];
	static PropDef pd[LEN(slots)];
	if (si[0].def) return;
	for (int i = 0; i < LEN(slots); i++) {
		si[i] = *t_text.shape->slots.d[slots[i]];
		pd[i] = *si[i].def;
		pd[i].refresh = text_refresh;
		si[i].def = &pd[i];
		t_text.shape->slots.d[slots[i]] = &si[i];
	}
}

// ---- FontMetrics -----------------------------------------------------------------------
static JSValue rect_js(RectF r) { return js_make_rect(r.x, r.y, r.w, r.h); }
static RectF tight(const FontSpec* f, const char* s) { // ink bounds on whole pixels
	RectF r = text_tight_bounds(f, s, -1);
	if (r.w <= 0 || r.h <= 0) return (RectF) {0};
	float x = floorf(r.x);
	return (RectF) {x, r.y, ceilf(r.x + r.w) - x, r.h};
}
static RectF bounding(const FontSpec* f, const char* s) {
	FontMetrics m = font_metrics(f);
	RectF t = tight(f, s);
	return (RectF) {t.x, -m.ascent, t.w, m.ascent + m.descent};
}
static char* elided(const FontSpec* f, const char* s, int mode, double width) {
	int n = (int) strlen(s);
	if (mode == ELIDE_NONE || text_advance(f, s, n) <= width) return xstrdup(s);
	double room = width - text_advance(f, "…", -1);
	if (room < 0) return xstrdup("");
	Vec(int) at = {0}; // character boundaries
	for (int i = 0; i < n; i = utf8_fwd(s, n, i)) vec_push(&at, i);
	vec_push(&at, n);
	int lo = 0, hi = at.n - 1, a = 0, b = n;
	while (lo < hi) { // most characters kept
		int k = (lo + hi + 1) / 2, l = mode == ELIDE_RIGHT ? k : mode == ELIDE_LEFT ? 0 : (k + 1) / 2, r = k - l;
		if (text_advance(f, s, at.d[l]) + text_advance(f, s + at.d[at.n - 1 - r], -1) <= room) lo = k;
		else hi = k - 1;
	}
	int l = mode == ELIDE_RIGHT ? lo : mode == ELIDE_LEFT ? 0 : (lo + 1) / 2;
	a = at.d[l], b = at.d[at.n - 1 - (lo - l)];
	vec_free(&at);
	return xasprintf("%.*s…%s", a, s, s + b);
}

enum { FM_FONT, FM_ASCENT = FM_FONT + F_N, FM_DESCENT, FM_HEIGHT, FM_LEADING, FM_LSPACING, FM_MINLB, FM_MINRB, FM_MAXW, FM_XHEIGHT, FM_AVGW, FM_UNDER, FM_OVER, FM_STRIKE, FM_LINEW, FM_NSLOTS };
static void fm_refresh(QObj* o, int slot) {
	FontSpec f = font_spec(o->v + FM_FONT);
	FontMetrics m = font_metrics(&f);
	double d = 0;
	switch (slot) {
	case FM_ASCENT: d = m.ascent; break;
	case FM_DESCENT: d = m.descent; break;
	case FM_HEIGHT: d = m.height; break;
	case FM_LEADING: d = m.leading; break;
	case FM_LSPACING: d = m.line_spacing; break;
	case FM_MAXW: d = m.max_width; break;
	case FM_XHEIGHT: d = m.xheight; break;
	case FM_AVGW: d = m.avg_width; break;
	case FM_UNDER: d = roundf(m.underline); break;
	case FM_OVER: d = m.ascent + 1; break;
	case FM_STRIKE: d = m.ascent / 3; break;
	case FM_LINEW: d = MAX(1, roundf(f.px * .05f)); break;
	}
	slot_store(o, slot, v_real(d));
	str_unref(f.features);
}
#define FM_TEXT(o) FontSpec f = font_spec((o)->v + FM_FONT); char* s = js_cstr(ARG(0)); JSValue r
#define FM_END free(s); str_unref(f.features); return r
static JSValue fm_advance(QObj* o, int argc, JSValueConst* argv) {
	FM_TEXT(o) = JS_NewFloat64(js, text_advance(&f, s, -1));
	FM_END;
}
static JSValue fm_bounding(QObj* o, int argc, JSValueConst* argv) {
	FM_TEXT(o) = rect_js(bounding(&f, s));
	FM_END;
}
static JSValue fm_tight(QObj* o, int argc, JSValueConst* argv) {
	FM_TEXT(o) = rect_js(tight(&f, s));
	FM_END;
}
static JSValue fm_elided(QObj* o, int argc, JSValueConst* argv) {
	FM_TEXT(o);
	char* e = elided(&f, s, js_int(ARG(1)), js_num(ARG(2)));
	r = js_str(e);
	free(e);
	FM_END;
}
#define FM_PROP(s, n) {s, n, T_REAL, PF_RO, .refresh = fm_refresh}
static const PropDef fm_props[] = {FONT_SLOTS(FM_FONT, 0), FM_PROP(FM_ASCENT, "ascent"), FM_PROP(FM_DESCENT, "descent"), FM_PROP(FM_HEIGHT, "height"), FM_PROP(FM_LEADING, "leading"), FM_PROP(FM_LSPACING, "lineSpacing"),
    FM_PROP(FM_MINLB, "minimumLeftBearing"), FM_PROP(FM_MINRB, "minimumRightBearing"), FM_PROP(FM_MAXW, "maximumCharacterWidth"), FM_PROP(FM_XHEIGHT, "xHeight"), FM_PROP(FM_AVGW, "averageCharacterWidth"),
    FM_PROP(FM_UNDER, "underlinePosition"), FM_PROP(FM_OVER, "overlinePosition"), FM_PROP(FM_STRIKE, "strikeOutPosition"), FM_PROP(FM_LINEW, "lineWidth")};
static const MethodDef fm_methods[] = {{"advanceWidth", fm_advance, 1}, {"boundingRect", fm_bounding, 1}, {"tightBoundingRect", fm_tight, 1}, {"elidedText", fm_elided, 4}};
TypeDef t_fontmetrics = {.name = "FontMetrics", .module = "QtQuick", .size = sizeof(QObj), .nslots = FM_NSLOTS, PROPS(fm_props), METHODS(fm_methods)};

// ---- TextMetrics -----------------------------------------------------------------------
enum { TM_FONT, TM_TEXT = TM_FONT + F_N, TM_ELIDE, TM_ELIDEW, TM_RTYPE, TM_ADVANCE, TM_BOUNDS, TM_W, TM_H, TM_TIGHT, TM_ELIDED, TM_NSLOTS };
static void tm_refresh(QObj* o, int slot) {
	FontSpec f = font_spec(o->v + TM_FONT);
	const char* s = str_c(o->v[TM_TEXT].s);
	switch (slot) {
	case TM_ADVANCE: slot_store(o, slot, v_real(text_advance(&f, s, -1))); break;
	case TM_BOUNDS: slot_store(o, slot, v_js(rect_js(bounding(&f, s)))); break;
	case TM_W: slot_store(o, slot, v_real(bounding(&f, s).w)); break;
	case TM_H: slot_store(o, slot, v_real(bounding(&f, s).h)); break;
	case TM_TIGHT: slot_store(o, slot, v_js(rect_js(tight(&f, s)))); break;
	case TM_ELIDED: {
		char* e = elided(&f, s, o->v[TM_ELIDE].i, o->v[TM_ELIDEW].d);
		slot_store(o, slot, v_str(str_new(e)));
		free(e);
		break;
	}
	}
	str_unref(f.features);
}
static void tm_changed(QObj* o, int slot) {
	for (int i = TM_ADVANCE; i < TM_NSLOTS && obj_alive(o); i++) slot_notify(o, i);
}
static const PropDef tm_props[] = {FONT_SLOTS(TM_FONT, 0), {TM_TEXT, "text", T_STR, .changed = tm_changed}, {TM_ELIDE, "elide", T_INT, .def = ELIDE_NONE, .changed = tm_changed}, {TM_ELIDEW, "elideWidth", T_REAL, .changed = tm_changed},
    {TM_RTYPE, "renderType", T_INT}, {TM_ADVANCE, "advanceWidth", T_REAL, PF_RO, .refresh = tm_refresh}, {TM_BOUNDS, "boundingRect", T_VAR, PF_RO, .refresh = tm_refresh}, {TM_W, "width", T_REAL, PF_RO, .refresh = tm_refresh},
    {TM_H, "height", T_REAL, PF_RO, .refresh = tm_refresh}, {TM_TIGHT, "tightBoundingRect", T_VAR, PF_RO, .refresh = tm_refresh}, {TM_ELIDED, "elidedText", T_STR, PF_RO, .refresh = tm_refresh}};
TypeDef t_textmetrics = {.name = "TextMetrics", .module = "QtQuick", .size = sizeof(QObj), .nslots = TM_NSLOTS, PROPS(tm_props)};

// ---- FontLoader ------------------------------------------------------------------------
enum { FL_SOURCE, FL_NAME, FL_STATUS, FL_FONT, FL_NSLOTS = FL_FONT + F_N };
static void fl_source(QObj* o, int slot) {
	const char* u = str_c(o->v[FL_SOURCE].s);
	char *p = *u ? url_to_path(u) : NULL, *n = p ? font_load_file(p) : NULL;
	if (*u && !n) warn("FontLoader: cannot load %s", u);
	if (n) {
		for (Text* t = all_texts; t; t = t->next) text_dirty(&t->it.o, 0);
		edit_fonts_changed();
	}
	set_str(o, FL_NAME, n ? n : "");
	if (obj_alive(o)) set_str(o, FL_FONT + F_FAMILY, n ? n : "");
	if (obj_alive(o)) set_int(o, FL_STATUS, n ? 1 : *u ? 3 : 0);
	free(n), free(p);
}
static const PropDef fl_props[] = {{FL_SOURCE, "source", T_URL, .changed = fl_source}, {FL_NAME, "name", T_STR, PF_RO}, {FL_STATUS, "status", T_INT, PF_RO}, FONT_SLOTS(FL_FONT, PF_RO)};
static const EnumDef fl_enums[] = {{"Null", 0}, {"Ready", 1}, {"Loading", 2}, {"Error", 3}};
static TypeDef t_fontloader = {.name = "FontLoader", .module = "QtQuick", .size = sizeof(QObj), .nslots = FL_NSLOTS, PROPS(fl_props), ENUMS(fl_enums)};

// ---- FontInfo: the font actually used ----------------------------------------------------------
enum { FI_FONT, FI_FAMILY = FI_FONT + F_N, FI_STYLENAME, FI_PX, FI_PT, FI_ITALIC, FI_WEIGHT, FI_BOLD, FI_FIXED, FI_STYLE, FI_AXES, FI_NSLOTS };
static void fi_refresh(QObj* o, int slot) {
	const Val* v = o->v + FI_FONT;
	FontSpec f = font_spec(v);
	Val r = v_int(0);
	switch (slot) {
	case FI_FAMILY: {
		char* s = font_resolved_family(&f);
		r = v_str(str_new(s ? s : ""));
		free(s);
		break;
	}
	case FI_STYLENAME: {
		static const char* const n[] = {"Thin", "ExtraLight", "Light", "Regular", "Medium", "DemiBold", "Bold", "ExtraBold", "Black"};
		const char* w = n[CLAMP((f.weight + 50) / 100, 1, 9) - 1];
		char b[32];
		snprintf(b, sizeof b, "%s%s", f.italic && !strcmp(w, "Regular") ? "" : w, !f.italic ? "" : strcmp(w, "Regular") ? " Italic" : "Italic");
		r = v_str(str_new(b));
		break;
	}
	case FI_PX: r = v_int((int) f.px); break;
	case FI_PT: r = v_real(v[F_PT].d); break;
	case FI_ITALIC: r = v_bool(f.italic); break;
	case FI_WEIGHT: r = v_int(f.weight); break;
	case FI_BOLD: r = v_bool(f.weight > 500); break;
	case FI_FIXED: r = v_bool(fabsf(text_advance(&f, "i", -1) - text_advance(&f, "M", -1)) < .01f); break;
	case FI_STYLE: r = v_int(f.italic); break;
	}
	slot_store(o, slot, r);
	str_unref(f.features);
}
static JSValue fi_axes(QObj* o, int slot) { return js_array(); }
#define FI_PROP(s, n, t) {s, n, t, PF_RO, .refresh = fi_refresh}
static const PropDef fi_props[] = {FONT_SLOTS(FI_FONT, 0), FI_PROP(FI_FAMILY, "family", T_STR), FI_PROP(FI_STYLENAME, "styleName", T_STR), FI_PROP(FI_PX, "pixelSize", T_INT), FI_PROP(FI_PT, "pointSize", T_REAL), FI_PROP(FI_ITALIC, "italic", T_BOOL),
    FI_PROP(FI_WEIGHT, "weight", T_INT), FI_PROP(FI_BOLD, "bold", T_BOOL), FI_PROP(FI_FIXED, "fixedPitch", T_BOOL), FI_PROP(FI_STYLE, "style", T_INT), {FI_AXES, "variableAxes", T_VAR, PF_RO, .js_get = fi_axes}};
static TypeDef t_fontinfo = {.name = "FontInfo", .module = "QtQuick", .size = sizeof(QObj), .nslots = FI_NSLOTS, PROPS(fi_props)};

static int font_base(const QObj* o) { return obj_isa(o, &t_text) ? TX_FONT : obj_isa(o, &t_fontloader) ? FL_FONT : 0; }
static void font_changed(QObj* o, int slot) {
	if (obj_isa(o, &t_text)) text_dirty(o, slot);
	else if (obj_isa(o, &t_textmetrics)) tm_changed(o, slot);
	else if (obj_isa(o, &t_fontinfo))
		for (int i = FI_FAMILY; i < FI_NSLOTS && obj_alive(o); i++) slot_notify(o, i);
	else if (obj_isa(o, &t_fontmetrics))
		for (int i = FM_ASCENT; i < FM_NSLOTS && obj_alive(o); i++) slot_notify(o, i);
}

void reg_text(void) {
	type_register(&t_text);
	lazy_item_slots();
	type_register(&t_fontmetrics);
	type_register(&t_fontinfo);
	type_register(&t_textmetrics);
	type_register(&t_fontloader);
	enum_register("QtQuick", "Font", font_enums, LEN(font_enums));
	reg_edit();
}
