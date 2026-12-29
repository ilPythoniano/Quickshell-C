// item_edit: TextInput, TextEdit and the validators.
// The text is kept as UTF-16, because QML positions count UTF-16 units; the layout sees a UTF-8 copy of what
// is displayed. Every buffer that may hold a password is wiped before it is released.
#include <math.h>
#include "font.h"
#include "libunicode.h"
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"
#include "wl.h"
bool might_be_rich(const char* s, int len); // richtext.c

// ---- Wiped UTF-16 buffers ------------------------------------------------------------
typedef struct { uint16_t* d; int n, cap; } U16;
static void zfree(void* p, size_t n) {
	if (p) explicit_bzero(p, n), free(p);
}
static void u_free(U16* u) { zfree(u->d, (size_t) u->cap * 2), *u = (U16) {0}; }
static void u_room(U16* u, int n) {
	if (n <= u->cap) return;
	int cap = MAX(n, u->cap * 2 + 8);
	uint16_t* d = xmalloc((size_t) cap * 2); // no realloc: it would leave a copy behind
	if (u->n) memcpy(d, u->d, (size_t) u->n * 2);
	zfree(u->d, (size_t) u->cap * 2);
	u->d = d, u->cap = cap;
}
static void u_splice(U16* u, int pos, int ndel, const uint16_t* ins, int nins) {
	u_room(u, u->n - ndel + nins);
	int tail = u->n - pos - ndel;
	if (tail) memmove(u->d + pos + nins, u->d + pos + ndel, (size_t) tail * 2);
	if (nins) memcpy(u->d + pos, ins, (size_t) nins * 2);
	int n = pos + nins + tail;
	if (n < u->n) explicit_bzero(u->d + n, (size_t) (u->n - n) * 2);
	u->n = n;
}
static void u_push(U16* u, uint32_t c) {
	u_room(u, u->n + 2);
	if (c >= 0x10000) u->d[u->n++] = (uint16_t) (0xd800 + ((c - 0x10000) >> 10)), c = 0xdc00 + ((c - 0x10000) & 0x3ff);
	u->d[u->n++] = (uint16_t) c;
}
static U16 u_from(const char* s, int len) {
	U16 u = {0};
	const char* e = s + (len < 0 ? (int) strlen(s) : len);
	u_room(&u, (int) (e - s) + 1);
	while (s < e) u_push(&u, utf8_next(&s, e));
	return u;
}
static bool hi_sur(uint16_t c) { return (c & 0xfc00) == 0xd800; }
static bool lo_sur(uint16_t c) { return (c & 0xfc00) == 0xdc00; }
static uint32_t cp_at(const uint16_t* d, int n, int i) {
	if (i + 1 < n && hi_sur(d[i]) && lo_sur(d[i + 1])) return 0x10000 + ((uint32_t) (d[i] & 0x3ff) << 10) + (d[i + 1] & 0x3ff);
	return hi_sur(d[i]) || lo_sur(d[i]) ? 0xfffd : d[i];
}
// UTF-8 copy, malloc'd (capacity 3n + 1); `map`, if given, gets the byte offset of every unit and of the end.
static char* to_utf8(const uint16_t* d, int n, int* len, int* map) {
	char* s = xmalloc((size_t) n * 3 + 4);
	int k = 0;
	for (int i = 0; i < n; i++) {
		uint32_t c = cp_at(d, n, i);
		if (map) map[i] = k;
		if (c >= 0x10000) {
			i++;
			if (map) map[i] = k;
		}
		k += utf8_put(s + k, c);
	}
	if (map) map[n] = k;
	s[k] = 0;
	*len = k;
	return s;
}
static Str* u_str(const uint16_t* d, int n) {
	int len;
	char* s = to_utf8(d, n, &len, NULL);
	Str* r = str_newn(s, (size_t) len);
	zfree(s, (size_t) len);
	return r;
}
static JSValue u_js(const uint16_t* d, int n) {
	int len;
	char* s = to_utf8(d, n, &len, NULL);
	JSValue r = js_strn(s, (size_t) len);
	zfree(s, (size_t) len);
	return r;
}
static U16 js_u16(JSValueConst v) {
	char* s = js_cstr(v);
	U16 u = u_from(s, -1);
	zfree(s, strlen(s));
	return u;
}

// ---- Character classes and boundaries ---------------------------------------------------
static bool is_space(uint32_t c) { return c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000; }
static bool is_letnum(uint32_t c) { return c < 0x80 ? (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') : lre_is_id_continue(c) && c != 0x200c && c != 0x200d; }
static bool is_digit(uint32_t c) { return c >= '0' && c <= '9'; }
static bool is_letter(uint32_t c) { return is_letnum(c) && !is_digit(c); }
static bool is_print(uint32_t c) { return c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0) && c != 0xad; }
static bool is_sep(uint32_t c) { return c < 0x80 && c && strchr(".,?!@#$:;-<>[](){}=/+%&^*'\"`~|\\", (int) c); }
static bool extends(uint32_t c) { // stays with the character before it
	return (c >= 0x300 && c <= 0x36f) || (c >= 0x483 && c <= 0x489) || (c >= 0x591 && c <= 0x5bd) || (c >= 0x610 && c <= 0x61a) || (c >= 0x64b && c <= 0x65f) || (c >= 0x93a && c <= 0x94f && c != 0x93d) || c == 0xe31 || (c >= 0xe34 && c <= 0xe3a)
	    || (c >= 0xe47 && c <= 0xe4e) || (c >= 0x1ab0 && c <= 0x1aff) || (c >= 0x1dc0 && c <= 0x1dff) || c == 0x200c || c == 0x200d || (c >= 0x20d0 && c <= 0x20ff) || (c >= 0x3099 && c <= 0x309a) || (c >= 0xfe00 && c <= 0xfe0f)
	    || (c >= 0xfe20 && c <= 0xfe2f) || (c >= 0x1f3fb && c <= 0x1f3ff) || (c >= 0xe0020 && c <= 0xe01ef);
}
static bool regional(uint32_t c) { return c >= 0x1f1e6 && c <= 0x1f1ff; }
static int cp_next(const U16* t, int i) { return i >= t->n ? t->n : i + (cp_at(t->d, t->n, i) >= 0x10000 ? 2 : 1); }
static int cp_prev(const U16* t, int i) { return i <= 0 ? 0 : i >= 2 && lo_sur(t->d[i - 1]) && hi_sur(t->d[i - 2]) ? i - 2 : i - 1; }
static bool grapheme_start(const U16* t, int i) {
	if (i <= 0 || i >= t->n) return true;
	if (lo_sur(t->d[i]) && hi_sur(t->d[i - 1])) return false;
	uint32_t c = cp_at(t->d, t->n, i), p = cp_at(t->d, t->n, cp_prev(t, i));
	if (extends(c) || (p == '\r' && c == '\n')) return false;
	if (p == 0x200d && c >= 0x2190 && !is_letnum(c)) return false; // joined emoji
	if (regional(c) && regional(p)) {
		int k = 0;
		for (int j = i; j > 0 && regional(cp_at(t->d, t->n, cp_prev(t, j))); j = cp_prev(t, j)) k++;
		return k % 2 == 0;
	}
	return true;
}
static int char_next(const U16* t, int i) {
	do i = cp_next(t, i); while (!grapheme_start(t, i));
	return i;
}
static int char_prev(const U16* t, int i) {
	do i = cp_prev(t, i); while (!grapheme_start(t, i));
	return i;
}
// Ctrl+arrow steps
static int word_next(const U16* t, int i) {
	if (i < t->n && is_sep(t->d[i])) while (i < t->n && is_sep(t->d[i])) i++;
	else while (i < t->n && !is_space(t->d[i]) && !is_sep(t->d[i])) i++;
	while (i < t->n && is_space(t->d[i])) i++;
	return i;
}
static int word_prev(const U16* t, int i) {
	while (i > 0 && is_space(t->d[i - 1])) i--;
	if (i > 0 && is_sep(t->d[i - 1])) while (i > 0 && is_sep(t->d[i - 1])) i--;
	else while (i > 0 && !is_space(t->d[i - 1]) && !is_sep(t->d[i - 1])) i--;
	return i;
}
// Boundaries of words and of what lies between them
static bool ideograph(uint32_t c) { return (c >= 0x3040 && c <= 0x309f) || (c >= 0x3400 && c <= 0x9fff) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0x20000 && c <= 0x3ffff); }
static bool wordish(uint32_t c) { return (c == '_' || is_letnum(c)) && !ideograph(c); }
static bool word_edge(const U16* t, int i) {
	if (i <= 0 || i >= t->n) return true;
	if (!grapheme_start(t, i)) return false;
	uint32_t a = cp_at(t->d, t->n, cp_prev(t, i)), b = cp_at(t->d, t->n, i);
	if (wordish(a) && wordish(b)) return false;
	if (a == ' ' && b == ' ') return false;
	// don't, 3.14, a.b
	#define MID(c) ((c) == '\'' || (c) == '.' || (c) == 0x2019)
	int after = cp_next(t, i), before = cp_prev(t, cp_prev(t, i));
	if (wordish(a) && MID(b) && after < t->n && wordish(cp_at(t->d, t->n, after)) && is_digit(a) == is_digit(cp_at(t->d, t->n, after))) return false;
	if (wordish(b) && MID(a) && cp_prev(t, i) > 0 && wordish(cp_at(t->d, t->n, before)) && is_digit(b) == is_digit(cp_at(t->d, t->n, before))) return false;
	return true;
}
static int edge_next(const U16* t, int i) {
	do i++; while (!word_edge(t, i));
	return MIN(i, t->n);
}
static int edge_prev(const U16* t, int i) {
	do i--; while (!word_edge(t, i));
	return MAX(i, 0);
}
static bool rtl_text(const uint16_t* d, int n) {
	for (int i = 0; i < n; i++) {
		uint32_t c = cp_at(d, n, i);
		if (c >= 0x10000) i++;
		if ((c >= 0x590 && c <= 0x8ff && !is_digit(c) && !(c >= 0x660 && c <= 0x669) && !(c >= 0x6f0 && c <= 0x6f9)) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfefc)) return true;
		if (is_letter(c)) return false;
	}
	return false;
}

// ---- Validators --------------------------------------------------------------------------
typedef enum { INVALID, INTERMEDIATE, ACCEPTABLE } Validity;
enum { IV_BOTTOM, IV_TOP, IV_LOCALE, IV_NSLOTS };
enum { DV_BOTTOM, DV_TOP, DV_DECIMALS, DV_NOTATION, DV_LOCALE, DV_NSLOTS };
enum { RV_RE, RV_NSLOTS };
typedef struct { QObj o; JSValue full, part; bool built; } ReVal;
static void validator_changed(QObj* o, int slot);

static const PropDef iv_props[] = {{IV_BOTTOM, "bottom", T_INT, .def = INT32_MIN, .changed = validator_changed}, {IV_TOP, "top", T_INT, .def = INT32_MAX, .changed = validator_changed}, {IV_LOCALE, "locale", T_STR}};
static TypeDef t_intvalidator = {.name = "IntValidator", .module = "QtQuick", .size = sizeof(QObj), .nslots = IV_NSLOTS, PROPS(iv_props)};
static const PropDef dv_props[] = {{DV_BOTTOM, "bottom", T_REAL, .def = -INFINITY, .changed = validator_changed}, {DV_TOP, "top", T_REAL, .def = INFINITY, .changed = validator_changed},
    {DV_DECIMALS, "decimals", T_INT, .def = -1, .changed = validator_changed}, {DV_NOTATION, "notation", T_INT, .def = 1, .changed = validator_changed}, {DV_LOCALE, "locale", T_STR}};
static const EnumDef dv_enums[] = {{"StandardNotation", 0}, {"ScientificNotation", 1}};
static TypeDef t_doublevalidator = {.name = "DoubleValidator", .module = "QtQuick", .size = sizeof(QObj), .nslots = DV_NSLOTS, PROPS(dv_props), ENUMS(dv_enums)};

static Validity check_int(const QObj* o, const char* s) {
	int lo = o->v[IV_BOTTOM].i, hi = o->v[IV_TOP].i;
	if (!*s) return INTERMEDIATE;
	if ((*s == '-' && lo >= 0) || (*s == '+' && hi < 0)) return INVALID;
	const char* d = s + (*s == '-' || *s == '+');
	if (!*d) return INTERMEDIATE;
	if (d[strspn(d, "0123456789")]) return INVALID;
	if (strlen(d) > 18) return INVALID;
	long long n = atoll(s);
	if (n >= lo && n <= hi) return ACCEPTABLE;
	return n >= 0 ? (n > hi && -n < lo ? INVALID : INTERMEDIATE) : n < lo ? INVALID : INTERMEDIATE;
}
static Validity check_double(const QObj* o, const char* s) {
	double lo = o->v[DV_BOTTOM].d, hi = o->v[DV_TOP].d;
	int dec = o->v[DV_DECIMALS].i, sci = o->v[DV_NOTATION].i;
	if (!*s) return INTERMEDIATE;
	if ((*s == '-' && lo >= 0) || (*s == '+' && hi < 0)) return INVALID;
	const char* d = s + (*s == '-' || *s == '+');
	int ip = (int) strspn(d, "0123456789"), fp = 0;
	const char* p = d + ip;
	bool open = false;
	if (*p == '.') fp = (int) strspn(++p, "0123456789"), p += fp;
	if (dec >= 0 && (fp > dec || (dec == 0 && p > d + ip))) return INVALID;
	if (ip + fp == 0) open = true;
	if (*p == 'e' || *p == 'E') {
		if (!sci || open) return INVALID;
		p++;
		if (*p == '-' || *p == '+') p++;
		int ep = (int) strspn(p, "0123456789");
		if (!ep) open = true;
		p += ep;
	}
	if (*p) return INVALID;
	if (open) return INTERMEDIATE;
	double n = strtod(s, NULL);
	if (n >= lo && n <= hi) return ACCEPTABLE;
	if (!sci) { // could more digits still help?
		double m = MAX(fabs(lo), fabs(hi));
		if (m < 1e18 && fabs(n) >= pow(10, floor(log10(MAX(m, 1))) + 1)) return INVALID;
	}
	return INTERMEDIATE;
}

// A pattern that matches every prefix of what `src` matches: each atom X becomes (?:X|$).
static const char* partial_alt(Buf* b, const char* p, int depth);
static const char* skip_class(const char* p) { // at '['
	for (p++; *p && *p != ']'; p++)
		if (*p == '\\' && p[1]) p++;
	return *p ? p + 1 : p;
}
static const char* skip_group(const char* p) { // at '('
	int d = 0;
	while (*p) {
		if (*p == '\\' && p[1]) p += 2;
		else if (*p == '[') p = skip_class(p);
		else if (*p == '(') d++, p++;
		else if (*p++ == ')' && --d == 0) break;
	}
	return p;
}
static const char* partial_alt(Buf* b, const char* p, int depth) {
	while (*p && *p != ')') {
		const char* s = p;
		if (*p == '|' || *p == '^' || *p == '$') {
			buf_putc(b, *p++);
			continue;
		}
		if (*p == '(' && p[1] == '?' && (p[2] == '!' || p[2] == '<') && (p[2] == '!' || p[3] == '=' || p[3] == '!')) { // lookarounds as they are
			p = skip_group(p);
			buf_add(b, s, (size_t) (p - s));
			continue;
		}
		if (*p == '\\' && (p[1] == 'b' || p[1] == 'B')) {
			buf_add(b, p, 2), p += 2;
			continue;
		}
		buf_puts(b, "(?:");
		if (*p == '(') {
			const char* q = p + 1;
			if (*q == '?') q = q[1] == '<' ? q + strcspn(q, ">") + (strchr(q, '>') != NULL) : q + (q[1] ? 2 : 1);
			buf_add(b, p, (size_t) (q - p));
			if (depth < 50) p = partial_alt(b, q, depth + 1);
			else p = skip_group(p) - 1, buf_add(b, q, (size_t) (p - q));
			if (*p == ')') p++;
			buf_putc(b, ')');
		} else {
			if (*p == '[') p = skip_class(p);
			else if (*p == '\\' && p[1]) {
				char c = p[1];
				p += 2;
				if ((c == 'u' || c == 'p' || c == 'P' || c == 'k') && (*p == '{' || *p == '<')) p += strcspn(p, "}>"), p += *p != 0;
				else for (int k = c == 'u' ? 4 : c == 'x' ? 2 : c == 'c' ? 1 : 0; k > 0 && *p; k--) p++;
				while ((unsigned char) c >= 0x80 && ((unsigned char) *p & 0xc0) == 0x80) p++;
			} else {
				p++;
				while (((unsigned char) *p & 0xc0) == 0x80) p++;
			}
			buf_add(b, s, (size_t) (p - s));
		}
		buf_puts(b, "|$)");
		s = p; // the quantifier stays outside
		if (*p == '*' || *p == '+' || *p == '?') p++;
		else if (*p == '{' && is_digit((unsigned char) p[1])) p += strcspn(p, "}"), p += *p != 0;
		if (p > s && *p == '?') p++;
		buf_add(b, s, (size_t) (p - s));
	}
	return p;
}
static JSValue new_regexp(const char* src, const char* flags) {
	JSValue g = JS_GetGlobalObject(js), c = js_prop(g, "RegExp");
	JSValue a[2] = {js_str(src), js_str(flags)};
	JSValue r = JS_CallConstructor(js, c, 2, a);
	JS_FreeValue(js, a[0]), JS_FreeValue(js, a[1]), JS_FreeValue(js, c), JS_FreeValue(js, g);
	if (JS_IsException(r)) js_report("RegularExpressionValidator"), r = JS_UNDEFINED;
	return r;
}
static bool re_test(JSValueConst re, JSValueConst s) {
	JSValue f = js_prop(re, "test"), r = js_callv(f, re, 1, &s);
	bool ok = JS_ToBool(js, r) > 0;
	JS_FreeValue(js, f), JS_FreeValue(js, r);
	return ok;
}
static void re_drop(ReVal* r) {
	if (!r->built) return;
	JS_FreeValue(js, r->full), JS_FreeValue(js, r->part);
	r->built = false;
}
static Validity check_re(QObj* o, const char* s) {
	ReVal* r = (ReVal*) o;
	JSValue re = o->v[RV_RE].t == T_VAR ? val_js(&o->v[RV_RE]) : JS_UNDEFINED;
	if (!JS_IsObject(re)) return ACCEPTABLE;
	if (!r->built) {
		char *src = js_prop_str(re, "source"), *fl = js_prop_str(re, "flags"), *k = fl;
		if (!src || !fl) return free(src), free(fl), ACCEPTABLE;
		for (char* f = fl; *f; f++)
			if (!strchr("gy", *f)) *k++ = *f; // these keep state between calls
		*k = 0;
		char* full = xasprintf("^(?:%s)$", src);
		Buf b = {0};
		buf_puts(&b, "^(?:"), partial_alt(&b, src, 0), buf_puts(&b, ")$");
		r->full = new_regexp(full, fl), r->part = new_regexp(b.d, fl), r->built = true;
		buf_free(&b), free(full), free(src), free(fl);
	}
	JSValue j = js_str(s);
	Validity v = JS_IsObject(r->full) && re_test(r->full, j) ? ACCEPTABLE : JS_IsObject(r->part) && re_test(r->part, j) ? INTERMEDIATE : INVALID;
	JS_FreeValue(js, j);
	return v;
}
static void re_changed(QObj* o, int slot) { re_drop((ReVal*) o), validator_changed(o, slot); }
static void re_destroy(QObj* o) { re_drop((ReVal*) o); }
static const PropDef rv_props[] = {{RV_RE, "regularExpression", T_VAR, .changed = re_changed}};
static TypeDef t_revalidator = {.name = "RegularExpressionValidator", .module = "QtQuick", .size = sizeof(ReVal), .nslots = RV_NSLOTS, PROPS(rv_props), .destroy = re_destroy};

// ---- Slots -------------------------------------------------------------------------------
enum { F_FAMILY, F_STYLE, F_PX, F_PT, F_WEIGHT, F_BOLD, F_ITALIC, F_UNDER, F_STRIKE, F_OVER, F_LSP, F_WSP, F_CAPS, F_FEATURES, F_AXES, F_HINTING, F_KERNING, F_SHAPING, F_N };
enum { // common to both types
	ED_TEXT = ITEM_NSLOTS, ED_PREEDIT, ED_LEN, ED_COLOR, ED_FONT, ED_HALIGN = ED_FONT + F_N, ED_EHALIGN, ED_VALIGN, ED_WRAP, ED_RO, ED_CUR, ED_CURVIS, ED_CURDEL, ED_CRECT, ED_SELS, ED_SELE, ED_SELTEXT, ED_SELC, ED_SELTC,
	ED_BYMOUSE, ED_MSM, ED_PERSIST, ED_FOP, ED_OVER, ED_CANPASTE, ED_CANUNDO, ED_CANREDO, ED_CW, ED_CH, ED_PAD, ED_PADL, ED_PADR, ED_PADT, ED_PADB, ED_RTYPE, ED_COMPOSING, ED_IMH, ED_NSLOTS,
	TI_DISP = ED_NSLOTS, TI_ECHO, TI_PCHAR, TI_PDELAY, TI_MAXLEN, TI_VALID, TI_MASK, TI_ACC, TI_AUTOSCROLL, TI_NSLOTS,
	TE_FMT = ED_NSLOTS, TE_MARGIN, TE_LINES, TE_PW, TE_PH, TE_TAB, TE_KBD, TE_BASEURL, TE_HOVERED, TE_NSLOTS
};
enum { VA_TOP = 0x20, VA_BOTTOM = 0x40, VA_CENTER = 0x80 };
enum { ECHO_NORMAL, ECHO_NONE, ECHO_PASSWORD, ECHO_ON_EDIT };
enum { K_ESC = 0x01000000, K_TAB, K_BACKTAB, K_BACKSPACE, K_RETURN, K_ENTER, K_INSERT, K_DELETE, K_HOME = 0x01000010, K_END, K_LEFT, K_UP, K_RIGHT, K_DOWN, K_PGUP, K_PGDOWN };
enum { E_INS, E_BACK, E_DEL, E_OTHER, E_APPEND }; // kinds of edits: equal neighbours are undone together

typedef struct { uint16_t c; bool sep; int8_t conv; } MaskCh; // conv: 1 upper, -1 lower
typedef struct { int pos; U16 del, ins; int cur0, anc0, cur1, anc1, grp; uint8_t kind; } Cmd;
typedef struct Edit {
	Item it;
	bool multi;               // TextEdit; the fields up to `t` are only for it
	uint8_t mode;             // FMT_PLAIN, FMT_RICH or FMT_MARKDOWN
	Str* src;                 // the markup as assigned: laid out as such until the first edit, then as plain text
	int want_cur;             // the column wanted by Up and Down, valid while the cursor is here
	unsigned want_serial;
	float want;
	bool kbd_set;             // selectByKeyboard was assigned
	char* pressed;            // link under the pressed button
	bool pressed_sel;         // the press left a selection
	U16 t, pre;               // text; input method preedit, shown at the cursor
	int cur, anc;             // cursor and the other end of the selection
	Vec(Cmd) hist;
	int undo, grp;            // hist[0, undo) is applied
	bool split;               // the next edit starts a new undo step
	unsigned serial, pserial; // text version, and the one last published
	Vec(MaskCh) mask;
	uint16_t blank;
	bool valid, acc;
	// layout
	TextLayout *nat, *lay;
	Str *family, *features;   // borrowed by the layouts
	U16 disp;                 // displayed text, with the preedit
	int* map;                 // display unit → layout byte
	int dbytes;
	float lw, lh, cw, chh, iw, ih, base, xoff, hs, vs;
	RectF cr;                 // cursor, item coordinates
	bool dirty, scroll, halign_set, echo_edit, unmasked;
	int depth;
	QObj* cursor_item;
	Tmr blink, mask_tmr;
	bool blink_on, dragging, words, blocks, probing, probed; // words, blocks: what a drag selects by
	int unit_a, unit_b;       // the word or block that the drag started with
	double dbl_time, dbl_x, dbl_y;
	struct Edit *prev, *next;
} Edit;
static Edit* all_edits;
extern TypeDef t_textinput, t_textedit;

static bool ready(const Edit* e) { return e->it.o.fl & OF_COMPLETE && !(e->it.o.fl & (OF_DEAD | OF_DESTROYING)); }
static bool by_keys(const Edit* e) { return e->kbd_set ? e->it.o.v[TE_KBD].b : !e->it.o.v[ED_RO].b; } // TextEdit.selectByKeyboard
static int echo(const Edit* e) { return e->multi ? ECHO_NORMAL : e->it.o.v[TI_ECHO].i; }
static int next_word(const Edit* e, int i) { // Qt's documents stop at both sides of a line break
	const U16* t = &e->t;
	int b = i;
	if (!e->multi) return word_next(t, i);
	while (b < t->n && t->d[b] != '\n') b++;
	return b == i ? MIN(i + 1, t->n) : MIN(word_next(t, i), b);
}
static int prev_word(const Edit* e, int i) {
	const U16* t = &e->t;
	int a = i;
	if (!e->multi) return word_prev(t, i);
	while (a > 0 && t->d[a - 1] != '\n') a--;
	return a == i ? MAX(i - 1, 0) : MAX(word_prev(t, i), a);
}
static int sel_a(const Edit* e) { return MIN(e->cur, e->anc); }
static int sel_b(const Edit* e) { return MAX(e->cur, e->anc); }
static bool has_mask(const Edit* e) { return e->mask.n > 0; }
static int max_len(const Edit* e) { return has_mask(e) ? e->mask.n : e->multi ? INT32_MAX : MAX(0, e->it.o.v[TI_MAXLEN].i); }
static void finish(Edit* e, bool edited);
static void ensure(Edit* e);

// ---- Input mask ----------------------------------------------------------------------------
static bool mask_ok(const Edit* e, uint32_t k, uint16_t m) {
	bool blank = k == e->blank, hex = is_digit(k) || ((k | 32) >= 'a' && (k | 32) <= 'f');
	switch (m) {
	case 'A': return is_letter(k);
	case 'a': return is_letter(k) || blank;
	case 'N': return is_letnum(k);
	case 'n': return is_letnum(k) || blank;
	case 'X': return is_print(k) && !blank;
	case 'x': return is_print(k) || blank;
	case '9': return is_digit(k);
	case '0': return is_digit(k) || blank;
	case 'D': return is_digit(k) && k > '0';
	case 'd': return (is_digit(k) && k > '0') || blank;
	case '#': return is_digit(k) || k == '+' || k == '-' || blank;
	case 'B': return k == '0' || k == '1';
	case 'b': return k == '0' || k == '1' || blank;
	case 'H': return hex;
	case 'h': return hex || blank;
	}
	return false;
}
static void mask_parse(Edit* e, const char* s) {
	U16 m = u_from(s, -1);
	int n = m.n;
	e->mask.n = 0, e->blank = ' ';
	for (int i = m.n - 1; i >= 0; i--)
		if (m.d[i] == ';') {
			if (i + 1 < m.n) e->blank = m.d[i + 1];
			n = i;
			break;
		}
	int conv = 0;
	bool esc = false;
	for (int i = 0; i < n && e->mask.n < 32767; i++) {
		uint16_t c = m.d[i];
		if (esc) {
			vec_push(&e->mask, ((MaskCh) {c, true, (int8_t) conv}));
			esc = false;
			continue;
		}
		if (c == '\\') esc = true;
		else if (c == '<') conv = -1;
		else if (c == '>') conv = 1;
		else if (c == '!') conv = 0;
		else if (!strchr("[]{}", c < 0x80 ? c : 'q')) vec_push(&e->mask, ((MaskCh) {c, c >= 0x80 || !strchr("AaNnXx90Dd#BbHh", c), (int8_t) conv}));
	}
	u_free(&m);
}
static int mask_find(const Edit* e, int pos, bool fwd, bool sep, uint32_t want) {
	for (int i = pos; i >= 0 && i < e->mask.n; i += fwd ? 1 : -1) {
		const MaskCh* m = &e->mask.d[i];
		if (sep ? m->sep && m->c == want : !m->sep && (!want || mask_ok(e, want, m->c))) return i;
	}
	return -1;
}
static int blank_next(const Edit* e, int pos) {
	int i = mask_find(e, pos, true, false, 0);
	return i < 0 ? e->mask.n : i;
}
static int blank_prev(const Edit* e, int pos) { return MAX(0, mask_find(e, pos, false, false, 0)); }
static uint16_t mask_clear(const Edit* e, int i) { return e->mask.d[i].sep ? e->mask.d[i].c : e->blank; }
static uint16_t mask_conv(const Edit* e, int i, uint16_t c) {
	int v = e->mask.d[i].conv;
	if (v > 0 && c >= 'a' && c <= 'z') return c - 32;
	if (v < 0 && c >= 'A' && c <= 'Z') return c + 32;
	uint32_t r[3];
	return v && c >= 0x80 && lre_case_conv(r, c, v < 0) == 1 && r[0] < 0x10000 ? (uint16_t) r[0] : c;
}
// The text that typing `s` at `pos` puts there; `clear`: over an empty mask, else over the current text.
static U16 mask_string(const Edit* e, int pos, const uint16_t* s, int n, bool clear) {
	U16 r = {0};
	#define FILL(k) u_push(&r, clear || (k) >= e->t.n ? mask_clear(e, k) : e->t.d[k])
	for (int i = pos, k = 0; i < e->mask.n && k < n;) {
		const MaskCh* m = &e->mask.d[i];
		if (m->sep) {
			u_push(&r, m->c);
			if (s[k] == m->c) k++;
			i++;
			continue;
		}
		if (mask_ok(e, s[k], m->c)) u_push(&r, mask_conv(e, i, s[k])), i++;
		else {
			int f = mask_find(e, i, true, true, s[k]);
			if (f >= 0) {
				if (n != 1 || i == 0 || !e->mask.d[i - 1].sep || e->mask.d[i - 1].c != s[k])
					for (; i <= f; i++) FILL(i);
			} else if ((f = mask_find(e, i, true, false, s[k])) >= 0) {
				for (; i < f; i++) FILL(i);
				u_push(&r, mask_conv(e, i, s[k])), i++;
			}
		}
		k++;
	}
	return r;
}

// ---- Validation ----------------------------------------------------------------------------
static Validity validate(Edit* e) {
	QObj* val = e->multi ? NULL : slot_obj(&e->it.o, TI_VALID);
	Validity r = ACCEPTABLE;
	if (val) {
		U16 plain = {0};
		for (int i = 0; i < e->t.n; i++)
			if (!has_mask(e) || e->mask.d[i].sep || e->t.d[i] != e->blank) u_push(&plain, e->t.d[i]);
		int n;
		char* s = to_utf8(plain.d, plain.n, &n, NULL);
		r = obj_isa(val, &t_intvalidator) ? check_int(val, s) : obj_isa(val, &t_doublevalidator) ? check_double(val, s) : obj_isa(val, &t_revalidator) ? check_re(val, s) : ACCEPTABLE;
		zfree(s, (size_t) n), u_free(&plain);
	}
	e->valid = r != INVALID, e->acc = r == ACCEPTABLE;
	for (int i = 0; e->acc && i < e->mask.n; i++) e->acc = i < e->t.n && (e->mask.d[i].sep ? e->t.d[i] == e->mask.d[i].c : mask_ok(e, e->t.d[i], e->mask.d[i].c));
	return r;
}
static void validator_changed(QObj* o, int slot) {
	for (Edit *e = all_edits, *n; e; e = n) {
		n = e->next;
		if (e->multi || slot_obj(&e->it.o, TI_VALID) != o || !ready(e)) continue;
		obj_ref(&e->it.o);
		if (n) obj_ref(&n->it.o);
		validate(e), finish(e, false);
		bool alive = !n || obj_alive(&n->it.o);
		if (n) obj_unref(&n->it.o);
		obj_unref(&e->it.o);
		if (!alive) break;
	}
}

// ---- Editing and undo ------------------------------------------------------------------------
static void cmd_free(Cmd* c) { u_free(&c->del), u_free(&c->ins); }
static void hist_cut(Edit* e, int n) {
	while (e->hist.n > n) cmd_free(&e->hist.d[--e->hist.n]);
	e->undo = MIN(e->undo, n);
}
static bool has_nl(const U16* u) {
	for (int i = 0; i < u->n; i++)
		if (u->d[i] == '\n') return true;
	return false;
}
// What Qt's documents undo together: touching insertions, or touching deletions, without line breaks.
static bool merges(const Cmd* a, const Cmd* b) {
	if (has_nl(&a->ins) || has_nl(&a->del) || has_nl(&b->ins) || has_nl(&b->del)) return false;
	if (b->ins.n) return !b->del.n && a->ins.n && b->pos == a->pos + a->ins.n;
	return !a->ins.n && (a->kind == E_BACK || a->kind == E_DEL) && (b->kind == E_BACK || b->kind == E_DEL) && (b->pos == a->pos || b->pos + b->del.n == a->pos);
}
static int shifted(int p, int pos, int ndel, int nins) {
	if (p > pos) p = p >= pos + ndel ? p - ndel : pos;
	return p >= pos ? p + nins : p;
}
// Replaces [pos, pos + ndel). cur < 0: cursor and selection move along with the text. False if the validator refuses.
static bool edit(Edit* e, int kind, int pos, int ndel, const uint16_t* ins, int nins, int cur, int anc) {
	if (!ndel && !nins) return true;
	Cmd c = {.pos = pos, .cur0 = e->cur, .anc0 = e->anc, .kind = kind};
	u_splice(&c.del, 0, 0, e->t.d + pos, ndel);
	u_splice(&c.ins, 0, 0, ins, nins);
	u_splice(&e->t, pos, ndel, c.ins.d, nins);
	e->cur = cur >= 0 ? cur : shifted(e->cur, pos, ndel, nins);
	e->anc = cur >= 0 ? anc : shifted(e->anc, pos, ndel, nins);
	bool was = e->valid, acc = e->acc;
	if (validate(e) == INVALID && was) {
		u_splice(&e->t, pos, nins, c.del.d, ndel);
		e->cur = c.cur0, e->anc = c.anc0, e->valid = was, e->acc = acc;
		cmd_free(&c);
		return false;
	}
	hist_cut(e, e->undo);
	Cmd* last = e->undo ? &e->hist.d[e->undo - 1] : NULL;
	if (e->multi) c.grp = last && merges(last, &c) ? last->grp : ++e->grp;
	else c.grp = last && !e->split && kind != E_OTHER && last->kind == kind && last->cur1 == c.cur0 && c.cur0 == c.anc0 ? last->grp : ++e->grp;
	c.cur1 = e->cur, c.anc1 = e->anc;
	vec_grow(&e->hist, 1); // commands hold pointers only, a plain realloc is fine
	e->hist.d[e->hist.n++] = c;
	e->undo = e->hist.n;
	e->split = kind == E_OTHER;
	e->serial++;
	return true;
}
static bool do_undo(Edit* e, bool redo) {
	if (redo ? e->undo >= e->hist.n : !e->undo) return false;
	int g = e->hist.d[redo ? e->undo : e->undo - 1].grp, back = 0, lo = INT32_MAX;
	const Cmd* c = NULL;
	while (redo ? e->undo < e->hist.n && e->hist.d[e->undo].grp == g : e->undo && e->hist.d[e->undo - 1].grp == g) {
		c = &e->hist.d[redo ? e->undo++ : --e->undo];
		back += c->del.n, lo = MIN(lo, c->pos);
		if (redo) u_splice(&e->t, c->pos, c->del.n, c->ins.d, c->ins.n), e->cur = c->cur1, e->anc = c->anc1;
		else u_splice(&e->t, c->pos, c->ins.n, c->del.d, c->del.n), e->cur = c->cur0, e->anc = c->anc0;
	}
	if (e->multi) e->cur = e->anc = redo ? c->pos + c->ins.n : c->kind == E_APPEND ? 0 : lo + back; // no selection
	e->split = true;
	e->serial++;
	validate(e);
	return true;
}
static int fit(const uint16_t* s, int n, int room) { // not half a surrogate pair
	n = MIN(n, MAX(0, room));
	return n > 0 && hi_sur(s[n - 1]) ? n - 1 : n;
}
static uint16_t* cleared(const Edit* e, int a, int b) {
	uint16_t* s = xmalloc((size_t) (b - a) * 2 + 2);
	for (int i = a; i < b; i++) s[i - a] = mask_clear(e, i);
	return s;
}
// Replaces the selection, or inserts at the cursor.
static bool type_text(Edit* e, int kind, const uint16_t* s, int n) {
	int a = sel_a(e), b = sel_b(e);
	if (has_mask(e)) {
		U16 m = mask_string(e, a, s, n, false);
		int end = a + m.n, cur = n && m.n ? blank_next(e, end) : a;
		for (int i = end; i < b; i++) u_push(&m, mask_clear(e, i));
		bool ok = edit(e, kind, a, m.n, m.d, m.n, cur, cur);
		u_free(&m);
		return ok;
	}
	n = fit(s, n, max_len(e) - (e->t.n - (b - a)));
	return edit(e, kind, a, b - a, s, n, a + n, a + n);
}
static bool delete_range(Edit* e, int kind, int a, int b, int cur) {
	if (a >= b) return true;
	if (!has_mask(e)) return edit(e, kind, a, b - a, NULL, 0, cur, cur);
	uint16_t* s = cleared(e, a, b);
	bool ok = edit(e, kind, a, b - a, s, b - a, cur < 0 ? e->cur : cur, cur < 0 ? e->anc : cur);
	free(s);
	return ok;
}
static void set_cursor(Edit* e, int cur, bool mark) {
	if (cur != e->cur || (!mark && e->anc != cur)) e->split = true;
	e->cur = cur;
	if (!mark) e->anc = cur;
	e->scroll = true;
}
static void drop_preedit(Edit* e, bool commit) {
	if (!e->pre.n) return;
	U16 p = e->pre;
	e->pre = (U16) {0};
	if (commit) type_text(e, E_INS, p.d, p.n);
	u_free(&p);
	e->dirty = true;
}
static FontSpec font_spec(const Edit* e);
static bool styled(const Edit* e) { return e->src && !e->undo && !e->pre.n; } // laid out from the markup
static TextOpts edit_opts(const Edit* e, FontSpec f) {
	const Val* v = e->it.o.v;
	TextOpts o = {.font = f, .fmt = styled(e) ? (TextFmt) e->mode : FMT_PLAIN, .width = -1, .height = -1, .elide = ELIDE_NONE, .wrap = WRAP_NONE, .align = ALIGN_LEFT, .line_height = 1, .color = v[ED_COLOR].c, .link_color = 0xff0000ff};
	if (e->multi) o.tab = (float) v[TE_TAB].d, o.editor = true;
	return o;
}
// Text coming into a TextEdit: '\n' between blocks, U+2028 for <br>.
static U16 incoming(const Edit* e, const char* s, int len, TextFmt fmt) {
	U16 u;
	if (fmt == FMT_PLAIN) {
		u = u_from(s, len);
		int n = 0;
		for (int i = 0; i < u.n; i++) {
			uint16_t c = u.d[i];
			if (c == '\r' && i + 1 < u.n && u.d[i + 1] == '\n') continue;
			u.d[n++] = c == '\r' || c == 0x2028 || c == 0x2029 ? '\n' : c;
		}
		u.n = n;
		return u;
	}
	TextOpts o = edit_opts(e, font_spec(e));
	o.fmt = fmt;
	TextLayout* t = text_layout(s, len, &o);
	const char* p = text_plain(t, &len);
	u = u_from(p, len);
	for (int i = 0, b = 0; i < u.n; i++) { // b: byte offset of unit i
		uint32_t c = u.d[i];
		if (c == '\n' && text_is_br(t, b)) u.d[i] = 0x2028;
		b += c < 0x80 ? 1 : c < 0x800 ? 2 : hi_sur((uint16_t) c) ? 4 : lo_sur((uint16_t) c) ? 0 : 3;
	}
	text_layout_free(t), str_unref(o.font.features);
	return u;
}
// Text going out: a rich document has U+2029 and U+2028 where a plain one has '\n'.
static U16 outgoing(const Edit* e, int a, int b, bool plain) {
	U16 u = {0};
	u_splice(&u, 0, 0, e->t.d + a, b - a);
	for (int i = 0; i < u.n; i++) {
		uint16_t* c = &u.d[i];
		if (plain) *c = *c == 0x2028 ? '\n' : *c == 0xa0 ? ' ' : *c;
		else if (*c == '\n') *c = 0x2029;
	}
	return u;
}
static void load_multi(Edit* e, const char* s, int len) {
	int f = e->it.o.v[TE_FMT].i;
	if (len < 0) len = (int) strlen(s);
	Str* src = NULL;
	drop_preedit(e, false);
	hist_cut(e, 0);
	if (f == FMT_AUTO) f = might_be_rich(s, len) ? FMT_RICH : FMT_PLAIN;
	if (f != FMT_PLAIN) {
		U16 u = u_from(s, len);
		src = u_str(u.d, u.n);
		u_free(&u);
	}
	U16 n = incoming(e, s, len, (TextFmt) f);
	str_unref(e->src), e->src = src, e->mode = (uint8_t) f;
	u_free(&e->t), e->t = n;
	e->cur = e->anc = 0;
	e->serial++, e->split = true, e->scroll = true;
}
static void load_text(Edit* e, const char* s, int len) { // assignment from outside: no undo
	if (e->multi) return load_multi(e, s, len);
	U16 n = u_from(s, len);
	drop_preedit(e, false);
	hist_cut(e, 0);
	if (has_mask(e)) {
		U16 m = mask_string(e, 0, n.d, n.n, true);
		for (int i = m.n; i < e->mask.n; i++) u_push(&m, mask_clear(e, i));
		u_free(&n), n = m;
	} else if (n.n > max_len(e)) u_splice(&n, fit(n.d, n.n, max_len(e)), n.n - fit(n.d, n.n, max_len(e)), NULL, 0);
	u_free(&e->t);
	e->t = n;
	e->cur = e->anc = n.n;
	e->serial++, e->split = true, e->scroll = true;
	validate(e);
}

// ---- Publishing ------------------------------------------------------------------------------
static bool put_int(QObj* o, int slot, int x) { return o->v[slot].i != x ? o->v[slot].i = x, true : false; }
static bool put_bool(QObj* o, int slot, bool x) { return o->v[slot].b != x ? o->v[slot].b = x, true : false; }
static void store_str(QObj* o, int slot, Str* s) { // wipes the previous value if nobody else holds it
	Str* old = o->v[slot].s;
	if (old && old->refs == 1) explicit_bzero(old->s, (size_t) old->len);
	slot_store(o, slot, v_str(s));
}
static void restart_blink(Edit* e);
// All slots are stored first, then signalled: handlers see a consistent object and may change it again.
static void finish(Edit* e, bool edited) {
	QObj* o = &e->it.o;
	if (o->fl & (OF_DEAD | OF_DESTROYING)) return;
	static int s_edited[2];
	if (!s_edited[e->multi]) s_edited[e->multi] = sig_find(o, "textEdited");
	bool multi = e->multi, text = e->serial != e->pserial, was_sel = o->v[ED_SELS].i != o->v[ED_SELE].i;
	int note[16], n = 0;
	if (text) {
		e->pserial = e->serial, e->dirty = e->scroll = true;
		U16 p = multi ? outgoing(e, 0, e->t.n, true) : (U16) {0};
		if (has_mask(e))
			for (int i = 0; i < e->t.n; i++)
				if (e->mask.d[i].sep || e->t.d[i] != e->blank) u_push(&p, e->t.d[i]);
		store_str(o, ED_TEXT, multi && e->src && !e->undo ? str_ref(e->src) : has_mask(e) || multi ? u_str(p.d, p.n) : u_str(e->t.d, e->t.n));
		u_free(&p);
		note[n++] = ED_TEXT;
		if (put_int(o, ED_LEN, e->t.n)) note[n++] = ED_LEN;
		if (!e->multi) note[n++] = TI_DISP;
	}
	if (!e->multi && put_bool(o, TI_ACC, e->acc)) note[n++] = TI_ACC;
	bool ss = put_int(o, ED_SELS, sel_a(e)), se = put_int(o, ED_SELE, sel_b(e));
	if (ss) note[n++] = ED_SELS;
	if (se) note[n++] = ED_SELE;
	if ((was_sel || e->cur != e->anc) && (ss || se || text)) note[n++] = ED_SELTEXT;
	if (put_int(o, ED_CUR, e->cur)) note[n++] = ED_CUR, e->scroll = true, restart_blink(e);
	bool ro = o->v[ED_RO].b && !multi;
	if (put_bool(o, ED_CANUNDO, !ro && e->undo > 0)) note[n++] = ED_CANUNDO;
	if (put_bool(o, ED_CANREDO, !ro && e->undo < e->hist.n)) note[n++] = ED_CANREDO;
	if (put_bool(o, ED_COMPOSING, e->pre.n > 0)) note[n++] = ED_COMPOSING;
	if (!ready(e)) return;
	obj_ref(o);
	if (text || e->scroll || n) item_polish(&e->it), item_update(&e->it);
	if (multi && text) ensure(e); // the size is announced before the text
	if (!multi && text && edited) emit0(o, s_edited[0]);
	for (int i = 0; i < n && obj_alive(o); i++) slot_notify(o, note[i]);
	if (multi && text && edited && obj_alive(o)) emit0(o, s_edited[1]);
	obj_unref(o);
}

// ---- Fonts: same properties as Text (item_text.c) ----------------------------------------------
static void mark_dirty(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	e->dirty = e->scroll = true;
	if (ready(e)) item_polish(&e->it), item_update(&e->it);
}
static bool set_size(QObj* o, double pt) {
	int px = (int) lround(pt / .75);
	Val* v = o->v + ED_FONT;
	bool dpt = v[F_PT].d != pt, dpx = v[F_PX].i != px;
	v[F_PT].d = pt, v[F_PX].i = px;
	if (dpt) mark_dirty(o, 0);
	if (dpx) slot_notify(o, ED_FONT + F_PX);
	if (dpt && obj_alive(o)) slot_notify(o, ED_FONT + F_PT);
	return true;
}
static bool set_px(QObj* o, int slot, const Val* v) { return v && v->i <= 0 ? true : set_size(o, v ? v->i * .75 : 9); }
static bool set_pt(QObj* o, int slot, const Val* v) { return v && !(v->d > 0) ? true : set_size(o, v ? v->d : 9); }
static bool put_weight(QObj* o, int w) {
	Val* v = o->v + ED_FONT;
	if (v[F_WEIGHT].i == w) return true;
	bool was = v[F_BOLD].b;
	v[F_WEIGHT].i = w, v[F_BOLD].b = w > 500;
	mark_dirty(o, 0);
	slot_notify(o, ED_FONT + F_WEIGHT);
	if (obj_alive(o) && was != (w > 500)) slot_notify(o, ED_FONT + F_BOLD);
	return true;
}
static bool set_weight(QObj* o, int slot, const Val* v) { return put_weight(o, v ? CLAMP(v->i, 1, 1000) : 400); }
static bool set_bold(QObj* o, int slot, const Val* v) {
	bool b = v && v->b;
	return b == o->v[slot].b ? true : put_weight(o, b ? 700 : 400);
}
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
static FontSpec font_spec(const Edit* e) { // the caller owns `features`
	const Val* v = e->it.o.v + ED_FONT;
	FontSpec f = {.family = v[F_FAMILY].s, .px = (float) MAX(1, lround(v[F_PT].d / .75)), .weight = v[F_WEIGHT].i, .italic = v[F_ITALIC].b, .underline = v[F_UNDER].b, .strikeout = v[F_STRIKE].b,
	    .overline = v[F_OVER].b, .letter_spacing = (float) v[F_LSP].d, .word_spacing = (float) v[F_WSP].d, .caps = v[F_CAPS].i, .features = features_str(v)};
	if (!strcmp(str_c(f.family), "Sans Serif")) f.family = NULL;
	return f;
}

// ---- Layout -------------------------------------------------------------------------------------
static float pad(const Edit* e, int slot) {
	const Val* v = e->it.o.v;
	return (float) ((isnan(v[slot].d) ? v[ED_PAD].d : v[slot].d) + (e->multi ? v[TE_MARGIN].d : 0));
}
static float avail_w(const Edit* e) { return e->it.wset ? MAX(0, (float) item_w(&e->it) - pad(e, ED_PADL) - pad(e, ED_PADR)) : -1; }
static float avail_h(const Edit* e) { return e->it.hset ? MAX(0, (float) item_h(&e->it) - pad(e, ED_PADT) - pad(e, ED_PADB)) : -1; }
static bool stale(const Edit* e) { return e->dirty || !e->lay || avail_w(e) != e->lw || avail_h(e) != e->lh; }

static void build_disp(Edit* e) {
	u_free(&e->disp);
	int m = echo(e);
	bool hide = m == ECHO_PASSWORD || (m == ECHO_ON_EDIT && !e->echo_edit);
	U16 pc = hide ? u_from(str_c(e->it.o.v[TI_PCHAR].s), -1) : (U16) {0};
	uint16_t dot = pc.n ? pc.d[0] : 0x25cf;
	if (m != ECHO_NONE) {
		u_splice(&e->disp, 0, 0, e->t.d, e->t.n);
		if (e->pre.n) u_splice(&e->disp, e->cur, 0, e->pre.d, e->pre.n);
		int show = hide && e->unmasked && e->cur > 0 ? cp_prev(&e->t, e->cur) : -1; // the character just typed
		for (int i = 0; i < e->disp.n; i++) {
			uint16_t* c = &e->disp.d[i];
			if (hide && !(show >= 0 && i >= show && i < e->cur)) *c = dot;
			else if ((*c < 0x20 && *c != '\n' && *c != '\t') || *c == 0x2028 || *c == 0x2029 || *c == 0xfffc) *c = *c == 0x2028 && e->multi ? '\n' : ' ';
		}
	}
	u_free(&pc);
}
static int to_byte(const Edit* e, int pos) {
	int d = echo(e) == ECHO_NONE ? 0 : pos > e->cur ? pos + e->pre.n : pos;
	return e->map ? e->map[CLAMP(d, 0, e->disp.n)] : 0;
}
static int cursor_byte(const Edit* e) { return e->map ? e->map[MIN(echo(e) == ECHO_NONE ? 0 : e->cur + e->pre.n, e->disp.n)] : 0; }
static int from_byte(const Edit* e, int b) {
	int lo = 0, hi = e->disp.n;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (e->map[mid] < b) lo = mid + 1;
		else hi = mid;
	}
	return lo > e->cur ? MAX(e->cur, lo - e->pre.n) : MIN(lo, e->t.n);
}
static void drop_layouts(Edit* e) {
	if (e->lay != e->nat) text_layout_free(e->lay);
	text_layout_free(e->nat);
	e->lay = e->nat = NULL;
}
static void relayout(Edit* e) {
	const Val* v = e->it.o.v;
	float w = avail_w(e);
	int al = v[ED_EHALIGN].i;
	Str *of = NULL, *ox = NULL;
	bool rich = styled(e);
	TextOpts o = edit_opts(e, font_spec(e));
	char* dir = rich ? url_to_path(str_c(v[TE_BASEURL].s)) : NULL;
	if (dir && strrchr(dir, '/')) strrchr(dir, '/')[1] = 0, o.base_dir = dir;
	int n;
	if (e->dirty || !e->nat) {
		drop_layouts(e);
		build_disp(e);
		free(e->map);
		e->map = xmalloc(((size_t) e->disp.n + 1) * sizeof *e->map);
	} else if (e->lay != e->nat) text_layout_free(e->lay);
	e->lay = NULL;
	const char* in_text;
	char* s = to_utf8(e->disp.d, e->disp.n, &n, e->map);
	int sn = rich ? str_len(e->src) : n;
	in_text = rich ? str_c(e->src) : s;
	if (!e->nat) {
		of = e->family, ox = e->features;
		e->family = str_ref(o.font.family), e->features = str_ref(o.font.features);
		e->nat = text_layout(in_text, sn, &o);
	}
	if (rich) { // `disp` has the same units as the layout's text, but not always the same bytes: "\u2028" is "\n" there
		int len;
		const char* p = text_plain(e->nat, &len);
		U16 u = u_from(p, len);
		zfree(s, (size_t) n);
		s = to_utf8(u.d, u.n, &n, u.n == e->disp.n ? e->map : NULL);
		u_free(&u);
	}
	TextInfo i = text_info(e->nat);
	e->iw = e->multi ? i.width : ceilf(i.width), e->ih = ceilf(i.height);
	e->lay = e->nat, e->xoff = 0;
	float in = w >= 0 ? w : e->iw;
	if (rich || (e->multi && w >= 0) || (w >= 0 && v[ED_WRAP].i != WRAP_NONE) ? rich || i.width > w || al != ALIGN_LEFT : al != ALIGN_LEFT && i.lines > 1) {
		o.width = in, o.wrap = v[ED_WRAP].i, o.align = al;
		e->lay = text_layout(in_text, sn, &o);
		i = text_info(e->lay);
		e->ih = ceilf(i.height);
	} else e->xoff = al == ALIGN_RIGHT ? in - i.width : al == ALIGN_HCENTER ? (in - i.width) / 2 : 0;
	if (e->multi) e->xoff = floorf(e->xoff * 64) / 64; // as Qt places lines
	e->cw = i.width, e->chh = i.height, e->base = i.baseline;
	zfree(s, (size_t) n);
	free(dir);
	str_unref(of), str_unref(ox), str_unref(o.font.features);
	e->lw = w, e->lh = avail_h(e), e->dirty = false, e->scroll = true;
}
static RectF rect_at(const Edit* e, int byte) {
	RectF r = text_cursor_rect(e->lay, byte);
	return (RectF) {pad(e, ED_PADL) + e->xoff + r.x - e->hs, pad(e, ED_PADT) + r.y - e->vs, 1, r.h};
}
// Keeps [byte] in view; the conditions and their order are Qt's.
static void scroll_to(Edit* e, int byte) {
	RectF r = text_cursor_rect(e->lay, byte);
	const Val* v = e->it.o.v;
	float w = e->lw >= 0 ? e->lw : e->iw, h = e->lh >= 0 ? e->lh : e->chh, x = r.x + e->xoff, used = MAX(e->cw, x);
	int va = v[ED_VALIGN].i;
	bool on = !e->multi && v[TI_AUTOSCROLL].b;
	if (!on || used <= w) e->hs = 0;
	else if (x - e->hs >= w) e->hs = x - w;
	else if (x - e->hs < 0 && e->hs < used) e->hs = x;
	else if (used - e->hs < w) e->hs = used - w + 1;
	if (!on || e->chh <= h) e->vs = va == VA_BOTTOM ? e->chh - h : va == VA_CENTER ? (e->chh - h) / 2 : 0;
	else if (r.y < e->vs || e->vs < 0) e->vs = r.y;
	else if (r.y + r.h > e->vs + h) e->vs = r.y + r.h - h;
	else if (e->chh - e->vs < h) e->vs = e->chh - h;
	e->scroll = false;
}
static bool has_window_cursor(const Edit* e) { return e->it.o.v[IT_ACTIVEFOCUS].b && !e->it.o.v[ED_RO].b; }
static void tell_ime(Edit* e) {
	Win* w = item_win(&e->it);
	if (!w || !e->it.o.v[IT_ACTIVEFOCUS].b) return;
	double x = e->cr.x, y = e->cr.y;
	item_map(&e->it, NULL, &x, &y);
	win_text_cursor(w, has_window_cursor(e) && echo(e) == ECHO_NORMAL, (RectF) {(float) x, (float) y, e->cr.w, e->cr.h}); // passwords stay out of input methods
}
static void sync_cursor(Edit* e) {
	QObj* o = &e->it.o;
	if (e->scroll) scroll_to(e, cursor_byte(e));
	RectF r = rect_at(e, cursor_byte(e));
	if (r.x == e->cr.x && r.y == e->cr.y && r.h == e->cr.h) return;
	e->cr = r;
	Item* c = e->cursor_item && obj_alive(e->cursor_item) ? as_item(e->cursor_item) : NULL;
	if (c) item_set_pos(c, r.x, r.y), item_set_size(c, item_w(c), r.h);
	if (!obj_alive(o)) return;
	tell_ime(e);
	item_update(&e->it);
	slot_notify(o, ED_CRECT);
}
static void ensure(Edit* e) {
	QObj* o = &e->it.o;
	if (!ready(e) || e->depth > 3 || (!stale(e) && !e->scroll)) return;
	e->depth++;
	obj_ref(o);
	for (int pass = 0; pass < 4 && obj_alive(o) && stale(e); pass++) {
		relayout(e);
		float mw = e->multi ? 2 * (float) o->v[TE_MARGIN].d : 0, mh = e->t.n ? mw : 0; // as in Qt, nothing above and below an empty text
		item_set_implicit(&e->it, e->iw + pad(e, ED_PADL) + pad(e, ED_PADR), e->ih + pad(e, ED_PADT) + pad(e, ED_PADB) - mw + mh);
		bool resized = o->v[ED_CW].d != e->cw + mw || o->v[ED_CH].d != e->chh + mh;
		if (obj_alive(o)) set_real(o, ED_CW, e->cw + mw);
		if (obj_alive(o)) set_real(o, ED_CH, e->chh + mh);
		if (e->multi && obj_alive(o)) {
			set_real(o, TE_PW, o->v[ED_CW].d);
			if (obj_alive(o)) set_real(o, TE_PH, o->v[ED_CH].d);
			if (resized && obj_alive(o)) emit_name(o, "contentSizeChanged", 0, NULL);
			if (obj_alive(o) && e->lay) set_int(o, TE_LINES, MAX(1, text_info(e->lay).lines));
		}
		if (obj_alive(o)) item_update(&e->it);
	}
	if (obj_alive(o) && e->lay) {
		sync_cursor(e);
		if (obj_alive(o)) set_real(o, IT_BASELINE, e->base + pad(e, ED_PADT) - (e->multi ? e->vs : MIN(e->vs, 0)));
	}
	e->depth--;
	obj_unref(o);
}
static void edit_refresh(QObj* o, int slot) { ensure((Edit*) o); }
static int pos_at(Edit* e, double x, double y) {
	ensure(e);
	if (!e->lay) return 0;
	if (e->multi) { // above and below the text
		float ty = (float) y - pad(e, ED_PADT) + e->vs;
		if (ty < 0 || ty >= e->chh) return ty < 0 ? 0 : e->t.n;
	}
	return from_byte(e, text_hit(e->lay, (float) x - pad(e, ED_PADL) - e->xoff + e->hs, (float) y - pad(e, ED_PADT) + e->vs));
}
static JSValue rect_js(RectF r) { return js_make_rect(r.x, r.y, r.w, r.h); }

// ---- Cursor: blinking and delegate -----------------------------------------------------------------
static void blink_tick(void* ud) {
	Edit* e = ud;
	e->blink_on = !e->blink_on;
	item_update(&e->it);
}
static void restart_blink(Edit* e) {
	const Val* v = e->it.o.v;
	bool run = ready(e) && v[ED_CURVIS].b && v[IT_ACTIVEFOCUS].b && !v[ED_RO].b && item_visible(&e->it) && item_win(&e->it) && !e->cursor_item;
	e->blink_on = true;
	if (run) timer_start(&e->blink, 500, 500, blink_tick, e);
	else timer_stop(&e->blink);
}
static void make_delegate(Edit* e) {
	QObj *o = &e->it.o, *d = slot_obj(o, ED_CURDEL);
	if (e->cursor_item && obj_alive(e->cursor_item)) obj_destroy(e->cursor_item);
	if (e->cursor_item) obj_unref(e->cursor_item), e->cursor_item = NULL;
	if (!d || !o->v[ED_CURVIS].b || !ready(e)) return;
	QObj* c = component_create(d, o, NULL, JS_UNDEFINED);
	if (!c || !obj_alive(o)) return;
	e->cursor_item = obj_ref(c);
	Item* i = as_item(c);
	if (i) item_set_parent(i, &e->it, -1), item_set_pos(i, e->cr.x, e->cr.y), item_set_size(i, item_w(i), e->cr.h);
}
static void curvis_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (slot == ED_CURDEL || !e->cursor_item) make_delegate(e);
	restart_blink(e);
	item_update(&e->it);
}

// ---- Clipboard ---------------------------------------------------------------------------------------
typedef struct { Edit* e; bool primary, probe; } Paste;
static void clip_answer(void* ud, const char* text) {
	Paste p = *(Paste*) ud;
	free(ud);
	QObj* o = &p.e->it.o;
	if (obj_alive(o) && !(o->fl & OF_DESTROYING)) {
		if (p.probe) p.e->probing = false, set_bool(o, ED_CANPASTE, text && *text && !o->v[ED_RO].b);
		else if (!o->v[ED_RO].b && text && *text) {
			U16 u = p.e->multi ? incoming(p.e, text, -1, FMT_PLAIN) : u_from(text, -1);
			drop_preedit(p.e, true);
			p.e->split = true;
			type_text(p.e, E_OTHER, u.d, u.n);
			u_free(&u);
			finish(p.e, true);
		}
	}
	obj_unref(o);
}
static void clip_ask(Edit* e, bool primary, bool probe) {
	if (probe) {
		if (e->probing) return;
		e->probing = true;
	}
	Paste* p = xmalloc(sizeof *p);
	*p = (Paste) {e, primary, probe};
	obj_ref(&e->it.o);
	wl_clipboard_get(primary, clip_answer, p);
}
static void copy_sel(Edit* e, bool primary) {
	if (echo(e) != ECHO_NORMAL || e->cur == e->anc) return;
	int n;
	U16 u = e->multi ? outgoing(e, sel_a(e), sel_b(e), true) : (U16) {0};
	char* s = e->multi ? to_utf8(u.d, u.n, &n, NULL) : to_utf8(e->t.d + sel_a(e), sel_b(e) - sel_a(e), &n, NULL);
	wl_clipboard_set(s, primary);
	free(s), u_free(&u);
	if (!primary && e->probed) clip_ask(e, false, true);
}

// ---- Moving and selecting --------------------------------------------------------------------------------
enum { SELECT_CHARS, SELECT_WORDS };
static void extend_sel(Edit* e, int pos, int mode) {
	if (mode != SELECT_WORDS) {
		set_cursor(e, pos, true);
		return;
	}
	const U16* t = &e->t;
	int a = e->anc;
	if (echo(e) != ECHO_NORMAL) a = pos < a ? t->n : 0, pos = pos < a ? 0 : t->n; // word boundaries would tell about the text
	else if (a < pos || (a == pos && e->cur < pos)) {
		if (a < t->n && (!word_edge(t, a) || (a > 0 && is_space(t->d[a]) && !is_space(t->d[a - 1])))) a = edge_prev(t, a);
		if (!word_edge(t, pos)) pos = edge_next(t, pos);
	} else if (a > pos || e->cur > pos) {
		if (a > 0 && (!word_edge(t, a) || (a < t->n && !is_space(t->d[a]) && is_space(t->d[a - 1])))) a = edge_next(t, a);
		if (!word_edge(t, pos)) pos = edge_prev(t, pos);
	}
	e->anc = a;
	set_cursor(e, pos, true);
}
static void word_at(const U16* t, int pos, int* a, int* b) {
	*a = *b = pos;
	if (pos < t->n && !is_space(t->d[pos])) *a = word_edge(t, pos) ? pos : edge_prev(t, pos), *b = edge_next(t, pos);
	else if (pos > 0 && !is_space(t->d[pos - 1])) *a = edge_prev(t, pos);
}
static void select_word(Edit* e, int pos) {
	const U16* t = &e->t;
	int a, b;
	if (echo(e) != ECHO_NORMAL) a = 0, b = t->n;
	else if (e->multi) word_at(t, pos, &a, &b);
	else {
		a = word_prev(t, MIN(pos + 1, t->n)), b = word_next(t, a);
		while (b > a && is_space(t->d[b - 1])) b--;
	}
	e->anc = a;
	set_cursor(e, b, true);
}
static int line_edge(Edit* e, bool end) {
	ensure(e);
	if (!e->multi || !e->lay) return end ? e->t.n : 0;
	RectF r = text_cursor_rect(e->lay, cursor_byte(e));
	return from_byte(e, text_hit(e->lay, end ? 1e6f : -1e6f, r.y + r.h / 2));
}

static int line_move(Edit* e, int dir) { // the position one line away at the wanted column, -1: no such line
	ensure(e);
	if (!e->lay) return -1;
	int byte = cursor_byte(e), li = 0, n = text_info(e->lay).lines;
	if (e->want_cur != e->cur || e->want_serial != e->serial) e->want = text_cursor_rect(e->lay, byte).x;
	while (li + 1 < n && text_line(e->lay, li + 1).start <= byte) li++;
	li += dir;
	if (li < 0 || li >= n) return -1;
	LineInfo l = text_line(e->lay, li);
	int to = from_byte(e, text_hit(e->lay, e->want, l.y + l.h / 2));
	e->want_cur = to, e->want_serial = e->serial;
	return to;
}
static void block_at(const U16* t, int pos, int* a, int* b) { // with its line break
	for (*a = pos; *a > 0 && t->d[*a - 1] != '\n';) --*a;
	for (*b = pos; *b < t->n && t->d[*b] != '\n';) ++*b;
	*b = MIN(*b + 1, t->n);
}
// TextEdit, dragging after a double or triple click: grows from what the click selected by whole words or lines.
static void drag_units(Edit* e, int pos, double x) {
	const U16* t = &e->t;
	int a, b;
	if (pos >= e->unit_a && pos <= e->unit_b) a = e->unit_a, b = e->unit_b;
	else if (e->blocks) block_at(t, pos, &a, &b);
	else {
		if (!pos || t->d[pos - 1] == '\n') return; // as in Qt, nothing happens at the start of a line
		word_at(t, pos, &a, &b);
		if (a == b || !e->lay) return;
		RectF ra = rect_at(e, to_byte(e, a)), rb = rect_at(e, to_byte(e, b));
		if (ra.y != rb.y || x < ra.x || x > rb.x) return; // nor beside the word
	}
	bool back = pos < e->unit_a;
	e->anc = back ? e->unit_b : e->unit_a;
	set_cursor(e, back ? a : b, true);
}

// ---- Keys --------------------------------------------------------------------------------------------------
static void begin_echo_edit(Edit* e) { // PasswordEchoOnEdit: typing starts over, visibly
	if (echo(e) != ECHO_ON_EDIT || e->echo_edit) return;
	e->echo_edit = true, e->dirty = true;
	delete_range(e, E_OTHER, 0, e->t.n, 0);
}
static void mask_again(void* ud) {
	Edit* e = ud;
	e->unmasked = false;
	mark_dirty(&e->it.o, 0);
	slot_notify(&e->it.o, TI_DISP);
}
static void typed(Edit* e, const uint16_t* s, int n) {
	const Val* v = e->it.o.v;
	if (v[ED_OVER].b && e->cur == e->anc && e->cur < e->t.n && !has_mask(e) && e->t.d[e->cur] != '\n') {
		int to = char_next(&e->t, e->cur);
		n = fit(s, n, max_len(e) - (e->t.n - (to - e->cur)));
		if (n) edit(e, E_INS, e->cur, to - e->cur, s, n, e->cur + n, e->cur + n);
	} else type_text(e, E_INS, s, n);
	if (echo(e) == ECHO_PASSWORD && v[TI_PDELAY].i > 0) {
		e->unmasked = true;
		timer_start(&e->mask_tmr, v[TI_PDELAY].i, 0, mask_again, e);
	}
}
static void backspace(Edit* e) {
	if (e->cur != e->anc) delete_range(e, E_OTHER, sel_a(e), sel_b(e), sel_a(e));
	else if (e->cur > 0) {
		int a = has_mask(e) ? blank_prev(e, e->cur - 1) : cp_prev(&e->t, e->cur);
		delete_range(e, E_BACK, a, has_mask(e) ? a + 1 : e->cur, a);
	}
}
static void do_cut(Edit* e) {
	if (e->it.o.v[ED_RO].b || echo(e) != ECHO_NORMAL || e->cur == e->anc) return;
	copy_sel(e, false);
	delete_range(e, E_OTHER, sel_a(e), sel_b(e), sel_a(e));
}
static bool edit_key(Item* it, KeyEvent* k) {
	Edit* e = (Edit*) it;
	QObj* o = &it->o;
	if (!k->down) return false;
	int m = k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT | MOD_META);
	bool sh = m & MOD_SHIFT, ct = m & MOD_CTRL, ro = o->v[ED_RO].b, sel = e->cur != e->anc, plain = echo(e) == ECHO_NORMAL;
	if (m & (MOD_ALT | MOD_META) && !(k->text && (unsigned char) *k->text >= 0x20)) return false;
	int c = -1, n = e->t.n;
	bool nav = k->key == K_LEFT || k->key == K_RIGHT || k->key == K_HOME || k->key == K_END || k->key == K_UP || k->key == K_DOWN;
	if (nav && e->multi && !by_keys(e)) return false;
	switch (k->key) {
	case K_UP:
	case K_DOWN:
		if (!e->multi || ct) break;
		c = line_move(e, k->key == K_UP ? -1 : 1);
		if (c < 0 && sh && k->key == K_DOWN) c = n;
		if (c < 0) return false;
		break;
	case K_LEFT:
		if (!e->multi && e->cur == 0 && !sel) return false;
		if (sel && !sh && !ct) c = sel_a(e);
		else c = ct ? plain ? prev_word(e, e->cur) : 0 : has_mask(e) && e->cur ? blank_prev(e, e->cur - 1) : char_prev(&e->t, e->cur);
		break;
	case K_RIGHT:
		if (!e->multi && e->cur == n && !sel) return false;
		if (sel && !sh && !ct) c = sel_b(e);
		else c = ct ? plain ? next_word(e, e->cur) : n : has_mask(e) ? blank_next(e, e->cur + 1) : char_next(&e->t, e->cur);
		break;
	case K_HOME: c = ct ? 0 : line_edge(e, false); break;
	case K_END: c = ct ? n : line_edge(e, true); break;
	}
	if (c >= 0) {
		drop_preedit(e, true);
		set_cursor(e, MIN(c, e->t.n), sh);
		finish(e, true);
		return true;
	}
	if ((k->key == K_RETURN || k->key == K_ENTER) && !e->multi) {
		if (!e->acc) return false;
		obj_ref(o);
		drop_preedit(e, true);
		if (e->echo_edit) e->echo_edit = false, mark_dirty(o, 0);
		finish(e, true);
		if (obj_alive(o)) emit_name(o, "accepted", 0, NULL);
		if (obj_alive(o)) emit_name(o, "editingFinished", 0, NULL);
		obj_unref(o);
		return false; // as in Qt, the key goes on to the parents
	}
	bool ins_key = k->key == K_INSERT;
	if ((ct && !sh && k->key == 'C') || (ins_key && ct && !sh)) return copy_sel(e, false), true;
	if (ct && k->key == 'A') {
		if (sh) set_cursor(e, e->cur, false);
		else e->anc = 0, set_cursor(e, n, true);
		finish(e, false);
		return true;
	}
	if (ro) return false;
	if ((ct && !sh && k->key == 'V') || (ins_key && sh)) return clip_ask(e, ins_key && ct, false), true;
	bool cut = (ct && !sh && k->key == 'X') || (k->key == K_DELETE && sh && !ct);
	bool edits = true;
	obj_ref(o);
	if (cut) do_cut(e);
	else if (ct && k->key == 'Z') drop_preedit(e, false), do_undo(e, sh);
	else if (ct && k->key == 'Y') drop_preedit(e, false), do_undo(e, true);
	else if (k->key == K_BACKSPACE) {
		if (echo(e) == ECHO_ON_EDIT && !e->echo_edit) begin_echo_edit(e);
		else if (ct && !sel) delete_range(e, E_OTHER, plain ? prev_word(e, e->cur) : 0, e->cur, plain ? prev_word(e, e->cur) : 0);
		else backspace(e);
	} else if (k->key == K_DELETE) {
		if (sel) backspace(e);
		else delete_range(e, ct ? E_OTHER : E_DEL, e->cur, ct ? plain ? next_word(e, e->cur) : n : has_mask(e) ? MIN(e->cur + 1, n) : char_next(&e->t, e->cur), e->cur);
	} else if (ct && !sh && k->key == 'K') delete_range(e, E_OTHER, e->cur, e->multi && e->cur < n && line_edge(e, true) == e->cur ? e->cur + 1 : line_edge(e, true), e->cur);
	else if (ct && !sh && k->key == 'U' && !e->multi) delete_range(e, E_OTHER, 0, n, 0);
	else if (e->multi && !ct && (k->key == K_RETURN || k->key == K_ENTER || (k->key == K_TAB && !sh))) {
		drop_preedit(e, true);
		type_text(e, E_INS, (uint16_t[]) {k->key == K_TAB ? '\t' : '\n'}, 1);
	} else if (k->text && (unsigned char) *k->text >= 0x20 && *k->text != 0x7f && (!ct || m & MOD_ALT)) { // Ctrl+Alt is AltGr on some layouts
		U16 u = u_from(k->text, -1);
		begin_echo_edit(e);
		drop_preedit(e, true);
		typed(e, u.d, u.n);
		u_free(&u);
	} else edits = false;
	if (edits) {
		restart_blink(e);
		finish(e, true);
	}
	obj_unref(o);
	return edits;
}
// `before` and `after` are bytes around the cursor to delete first.
static void edit_text_input(Item* it, const char* preedit, const char* commit, int before, int after) {
	Edit* e = (Edit*) it;
	QObj* o = &it->o;
	if (o->v[ED_RO].b) return;
	U16 old = e->pre;
	e->pre = (U16) {0};
	bool had = old.n > 0;
	if (before > 0 || after > 0) {
		int a = sel_a(e), b = sel_b(e);
		#define BYTES(c) ((c) < 0x80 ? 1 : (c) < 0x800 ? 2 : (c) < 0x10000 ? 3 : 4)
		for (int p; before > 0 && a > 0; a = p) p = cp_prev(&e->t, a), before -= BYTES(cp_at(e->t.d, e->t.n, p));
		for (; after > 0 && b < e->t.n; b = cp_next(&e->t, b)) after -= BYTES(cp_at(e->t.d, e->t.n, b));
		delete_range(e, E_OTHER, a, b, a);
	}
	if (commit && *commit) {
		U16 u = u_from(commit, -1);
		begin_echo_edit(e);
		typed(e, u.d, u.n);
		u_free(&u);
	}
	if (preedit && *preedit) {
		if (e->cur != e->anc) delete_range(e, E_OTHER, sel_a(e), sel_b(e), sel_a(e));
		e->pre = u_from(preedit, -1);
	}
	bool diff = had != (e->pre.n > 0) || old.n != e->pre.n || (old.n && memcmp(old.d, e->pre.d, (size_t) old.n * 2));
	u_free(&old);
	obj_ref(o);
	if (diff) mark_dirty(o, 0), store_str(o, ED_PREEDIT, u_str(e->pre.d, e->pre.n));
	restart_blink(e);
	bool text = e->serial != e->pserial;
	finish(e, true);
	if (diff && obj_alive(o)) slot_notify(o, ED_PREEDIT);
	if (diff && !text && !e->multi && obj_alive(o)) slot_notify(o, TI_DISP);
	obj_unref(o);
}

// ---- Mouse and focus -----------------------------------------------------------------------------------------
static bool edit_press(Item* it, PtrEvent* p) {
	Edit* e = (Edit*) it;
	QObj* o = &it->o;
	if (p->button != 1 && p->button != 4) return e->dragging || (o->type->super && o->type != &t_textinput && o->type != &t_textedit); // the fields of Controls keep every press to themselves
	obj_ref(o);
	if (o->v[ED_FOP].b) item_force_focus(it, 0);
	if (obj_alive(o)) {
		bool mouse = o->v[ED_BYMOUSE].b, left = p->button == 1;
		drop_preedit(e, true);
		int pos = pos_at(e, p->x, p->y);
		e->dragging = left && mouse && !p->touch, e->words = e->blocks = false;
		if (left && mouse && p->clicks == 2 && e->multi) { // Qt announces the second press by itself
			set_cursor(e, pos, false), finish(e, true);
			if (!obj_alive(o)) return obj_unref(o), true;
			pos = MIN(pos, e->t.n);
		}
		if (left && mouse && p->clicks == 2) {
			select_word(e, pos), e->unit_a = sel_a(e), e->unit_b = sel_b(e);
			e->words = true, e->dbl_time = p->time, e->dbl_x = p->wx, e->dbl_y = p->wy;
		} else if (left && mouse && e->dbl_time && p->time - e->dbl_time < 400 && fabs(p->wx - e->dbl_x) < 10 && fabs(p->wy - e->dbl_y) < 10) {
			e->dbl_time = 0, e->dragging = false;
			if (e->multi) {
				block_at(&e->t, pos, &e->unit_a, &e->unit_b);
				e->anc = e->unit_a, set_cursor(e, e->unit_b, true);
				e->dragging = e->blocks = true;
			} else e->anc = 0, set_cursor(e, e->t.n, true);
		} else {
			e->dbl_time = 0;
			if (!e->multi || mouse || !o->v[ED_RO].b) set_cursor(e, pos, left && mouse && p->mods & MOD_SHIFT);
		}
		restart_blink(e);
		finish(e, true);
	}
	obj_unref(o);
	return true;
}
static void edit_move(Item* it, PtrEvent* p) {
	Edit* e = (Edit*) it;
	if (e->dragging && e->multi && (e->words || e->blocks)) {
		drag_units(e, pos_at(e, p->x, p->y), p->x);
		finish(e, false);
		return;
	}
	if (!e->dragging || (e->words && fabs(p->wx - e->dbl_x) < 5 && fabs(p->wy - e->dbl_y) < 5)) return;
	extend_sel(e, pos_at(e, p->x, p->y), e->words ? SELECT_WORDS : it->o.v[ED_MSM].i);
	finish(e, false);
}
static void edit_release(Item* it, PtrEvent* p) {
	Edit* e = (Edit*) it;
	if (p->button == 1) {
		if (e->dragging || e->cur != e->anc) copy_sel(e, true);
		e->dragging = false;
	} else if (p->button == 4 && !it->o.v[ED_RO].b) clip_ask(e, true, false);
}
static void edit_cancel(Item* it) { ((Edit*) it)->dragging = false; }
static int edit_cursor(Item* it) { return 4; } // Qt.IBeamCursor

static void edit_focus(Item* it, bool on) {
	Edit* e = (Edit*) it;
	QObj* o = &it->o;
	obj_ref(o);
	if (on) {
		if (!o->v[ED_RO].b) set_bool(o, ED_CURVIS, true);
		if (obj_alive(o)) {
			restart_blink(e), ensure(e), tell_ime(e);
			if (e->probed) clip_ask(e, false, true);
		}
	} else {
		Win* w = item_win(it);
		if (w) win_text_cursor(w, false, (RectF) {0});
		drop_preedit(e, true);
		if (e->echo_edit || e->unmasked) e->echo_edit = e->unmasked = false, timer_stop(&e->mask_tmr), mark_dirty(o, 0);
		if (!o->v[ED_PERSIST].b && !o->v[IT_FOCUS].b) set_cursor(e, e->cur, false); // not when only the window lost it
		e->dragging = false;
		set_bool(o, ED_CURVIS, false);
		if (obj_alive(o)) restart_blink(e), finish(e, true);
		if (obj_alive(o) && e->acc) emit_name(o, "editingFinished", 0, NULL);
	}
	obj_unref(o);
}
static void edit_visible(Item* it) { restart_blink((Edit*) it); }

// ---- Links and markup (TextEdit) ---------------------------------------------------------------------------------
static const char* edit_link(Edit* e, double x, double y) {
	ensure(e);
	return e->lay && e->src ? text_link_at(e->lay, (float) x - pad(e, ED_PADL) - e->xoff + e->hs, (float) y - pad(e, ED_PADT) + e->vs) : NULL;
}
static void emit_link(QObj* o, const char* sig, const char* link) {
	JSValue j = js_str(link);
	emit_name(o, sig, 1, &j);
	JS_FreeValue(js, j);
}
static bool link_char(Edit* e, int i, const char* link) { // is the character at i part of this link?
	if (i < 0 || i >= e->t.n) return false;
	RectF a = rect_at(e, to_byte(e, i)), b = rect_at(e, to_byte(e, char_next(&e->t, i)));
	const char* l = edit_link(e, a.y == b.y ? (a.x + b.x) / 2 : a.x + 1, a.y + a.h / 2);
	return l && !strcmp(l, link);
}
static void select_link(Edit* e, double x, double y, const char* link) {
	int a = pos_at(e, x, y), b;
	if (!link_char(e, a, link)) a = char_prev(&e->t, a); // the right half of a character
	if (!link_char(e, a, link)) return;
	b = char_next(&e->t, a);
	while (a > 0 && link_char(e, char_prev(&e->t, a), link)) a = char_prev(&e->t, a);
	while (link_char(e, b, link)) b = char_next(&e->t, b);
	e->anc = a, set_cursor(e, b, true);
	QObj* o = &e->it.o; // Qt does not announce this selection
	put_int(o, ED_CUR, b), put_int(o, ED_SELS, a), put_int(o, ED_SELE, b);
	item_polish(&e->it), item_update(&e->it);
}
static bool te_press(Item* it, PtrEvent* p) {
	Edit* e = (Edit*) it;
	const char* l = p->button == 1 ? edit_link(e, p->x, p->y) : NULL;
	free(e->pressed), e->pressed = l ? xstrdup(l) : NULL;
	obj_ref(&it->o);
	bool r = edit_press(it, p);
	if (p->button == 1) e->pressed_sel = e->cur != e->anc;
	obj_unref(&it->o);
	return r;
}
static void te_release(Item* it, PtrEvent* p) {
	Edit* e = (Edit*) it;
	obj_ref(&it->o);
	edit_release(it, p);
	if (p->button == 1) {
		char* was = e->pressed;
		e->pressed = NULL;
		const char* l = obj_alive(&it->o) ? edit_link(e, p->x, p->y) : NULL;
		if (l && (e->cur == e->anc || (was && !strcmp(l, was) && e->pressed_sel && !e->words && !e->blocks))) {
			char* c = xstrdup(l);
			select_link(e, p->x, p->y, c);
			emit_link(&it->o, "linkActivated", c);
			free(c);
		}
		free(was);
	}
	obj_unref(&it->o);
}
static void te_hover(Item* it, PtrEvent* p, int phase) {
	QObj* o = &it->o;
	const char* l = phase < 0 ? NULL : edit_link((Edit*) it, p->x, p->y);
	if (!strcmp(l ? l : "", str_c(o->v[TE_HOVERED].s))) return;
	char* c = xstrdup(l ? l : "");
	obj_ref(o);
	set_str(o, TE_HOVERED, c);
	if (obj_alive(o)) emit_link(o, "linkHovered", c);
	obj_unref(o);
	free(c);
}
static int te_cursor(Item* it) { return str_len(it->o.v[TE_HOVERED].s) ? 13 : 4; } // Qt.PointingHandCursor
static JSValue markup(Edit* e, int a, int b, bool part) {
	if (e->mode == FMT_MARKDOWN) { // as assigned; after an edit, the blocks without their markup
		Buf m = {0};
		if (styled(e) && !a && b == e->t.n) buf_puts(&m, str_c(e->src));
		else
			for (int i = a, from = a; i <= b; i++)
				if (i == b || e->t.d[i] == '\n') {
					int n;
					char* s = to_utf8(e->t.d + from, i - from, &n, NULL);
					buf_add(&m, s, (size_t) n), free(s);
					if (i < b) buf_puts(&m, "\n\n");
					from = i + 1;
				}
		while (m.n && m.d[m.n - 1] == '\n') m.n--;
		if (m.n) buf_puts(&m, "\n\n");
		buf_putc(&m, 0);
		JSValue v = js_str(m.d);
		buf_free(&m);
		return v;
	}
	FontSpec f = font_spec(e);
	TextOpts o = edit_opts(e, f);
	int n, *map = xmalloc(((size_t) e->t.n + 1) * sizeof *map);
	U16 u = {0};
	u_splice(&u, 0, 0, e->t.d, e->t.n);
	for (int i = 0; i < u.n; i++)
		if (u.d[i] == 0x2028) u.d[i] = '\n';
	char* s = to_utf8(u.d, u.n, &n, map);
	TextLayout* t = styled(e) ? text_layout(str_c(e->src), str_len(e->src), &o) : text_layout(s, n, &o);
	char* h = text_html(t, &f, map[a], map[b], part);
	JSValue v = js_str(h);
	free(h), free(s), free(map), u_free(&u), text_layout_free(t), str_unref(f.features);
	return v;
}
static JSValue te_text_get(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	return e->mode == FMT_PLAIN ? js_str(str_c(o->v[ED_TEXT].s)) : markup(e, 0, e->t.n, false);
}

// ---- Painting ---------------------------------------------------------------------------------------------------
typedef struct { DList* l; float x, y; uint32_t c; Edit* e; float scale; bool text; float bottom; } SelPaint;
static void paint_sel(void* ud, RectF r) {
	SelPaint* s = ud;
	r.x += s->x, r.y += s->y;
	if (!s->text) {
		if (s->bottom) r.y += r.h - 1, r.h = 1; // preedit underline
		dl_rrect(s->l, r, NULL, s->c, NULL, 0, 0);
		return;
	}
	dl_push_clip(s->l, r, NULL);
	text_draw(s->e->lay, s->l, s->x, s->y, s->scale, s->c);
	dl_pop_clip(s->l);
}
static void edit_paint(Item* it, Paint* p) {
	Edit* e = (Edit*) it;
	const Val* v = it->o.v;
	if (!e->lay) return;
	float x = pad(e, ED_PADL) + e->xoff - e->hs, y = pad(e, ED_PADT) - e->vs;
	int a = to_byte(e, sel_a(e)), b = to_byte(e, sel_b(e));
	SelPaint s = {.l = p->l, .x = x, .y = y, .e = e, .scale = p->scale, .c = fade(v[ED_SELC].c, p->alpha)};
	if (a < b) text_selection_rects(e->lay, a, b, paint_sel, &s);
	text_draw(e->lay, p->l, x, y, p->scale, fade(v[ED_COLOR].c, p->alpha));
	if (a < b) s.text = true, s.c = fade(v[ED_SELTC].c, p->alpha), text_selection_rects(e->lay, a, b, paint_sel, &s);
	if (e->pre.n && e->map && echo(e) != ECHO_NONE)
		s.text = false, s.bottom = 1, s.c = fade(v[ED_COLOR].c, p->alpha), text_selection_rects(e->lay, e->map[MIN(e->cur, e->disp.n)], cursor_byte(e), paint_sel, &s);
	if (v[ED_CURVIS].b && !v[ED_RO].b && !e->cursor_item && (e->blink_on || !timer_active(&e->blink))) dl_rrect(p->l, snap_rect(p, e->cr), NULL, fade(v[ED_COLOR].c, p->alpha), NULL, 0, 0);
}
static void edit_geom(Item* it, RectF old) {
	Edit* e = (Edit*) it;
	if (ready(e) && ((float) item_w(it) != old.w || (float) item_h(it) != old.h) && stale(e)) item_polish(it);
}
static void edit_polish(Item* it) { ensure((Edit*) it); }
static const ItemVt edit_vt = {.paint = edit_paint, .geom = edit_geom, .polish = edit_polish, .visible = edit_visible, .window = edit_visible, .press = edit_press, .move = edit_move, .release = edit_release, .cancel = edit_cancel,
    .key = edit_key, .focus = edit_focus, .wants_text = true, .text_input = edit_text_input, .cursor = edit_cursor};

static const ItemVt te_vt = {.paint = edit_paint, .geom = edit_geom, .polish = edit_polish, .visible = edit_visible, .window = edit_visible, .press = te_press, .move = edit_move, .release = te_release, .cancel = edit_cancel,
    .key = edit_key, .focus = edit_focus, .wants_text = true, .text_input = edit_text_input, .hover = te_hover, .cursor = te_cursor};

// ---- Property hooks ------------------------------------------------------------------------------------------------
static void align_update(Edit* e) {
	QObj* o = &e->it.o;
	int a = e->halign_set ? o->v[ED_HALIGN].i : rtl_text(e->t.d, e->t.n) ? ALIGN_RIGHT : ALIGN_LEFT;
	if (a != o->v[ED_EHALIGN].i) mark_dirty(o, 0), set_int(o, ED_EHALIGN, a);
}
static bool set_text(QObj* o, int slot, const Val* v) {
	Edit* e = (Edit*) o;
	if (str_eq(v->s, o->v[ED_TEXT].s) && !e->pre.n && !(e->src && e->undo)) return true;
	load_text(e, str_c(v->s), str_len(v->s));
	align_update(e);
	if (obj_alive(o)) finish(e, false);
	return true;
}
static bool set_curpos(QObj* o, int slot, const Val* v) {
	Edit* e = (Edit*) o;
	if (!ready(e) || v->i < 0 || v->i > e->t.n) return true;
	if (v->i == e->cur && e->cur == e->anc) return true;
	drop_preedit(e, true);
	set_cursor(e, MIN(v->i, e->t.n), false);
	finish(e, true);
	return true;
}
static bool set_halign(QObj* o, int slot, const Val* v) {
	Edit* e = (Edit*) o;
	e->halign_set = v != NULL;
	bool diff = v && put_int(o, slot, v->i);
	align_update(e);
	if (diff && obj_alive(o)) mark_dirty(o, 0), slot_notify(o, slot);
	return true;
}
static JSValue halign_get(QObj* o, int slot) { return JS_NewInt32(js, o->v[ED_EHALIGN].i); }
static JSValue pad_get(QObj* o, int slot) { return JS_NewNumber(js, isnan(o->v[slot].d) ? o->v[ED_PAD].d : o->v[slot].d); }
static bool set_pad(QObj* o, int slot, const Val* v) {
	double was = pad((Edit*) o, slot);
	o->v[slot].d = v ? v->d : NAN;
	if (pad((Edit*) o, slot) != (float) was) mark_dirty(o, slot), slot_notify(o, slot);
	return true;
}
static void pad_changed(QObj* o, int slot) {
	mark_dirty(o, slot);
	for (int i = ED_PADL; i <= ED_PADB && obj_alive(o); i++)
		if (isnan(o->v[i].d)) slot_notify(o, i);
}
static void look_changed(QObj* o, int slot) { item_update((Item*) o); }
static JSValue crect_get(QObj* o, int slot) {
	ensure((Edit*) o);
	return rect_js(((Edit*) o)->cr);
}
static JSValue text_js(Edit* e, int a, int b) {
	if (!e->multi) return u_js(e->t.d + a, b - a);
	U16 u = outgoing(e, a, b, e->mode == FMT_PLAIN);
	JSValue v = u_js(u.d, u.n);
	u_free(&u);
	return v;
}
static JSValue seltext_get(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	return text_js(e, sel_a(e), sel_b(e));
}
static JSValue canpaste_get(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (!e->probed && ready(e)) e->probed = true, clip_ask(e, false, true);
	return JS_NewBool(js, o->v[slot].b);
}
static void ro_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (o->v[ED_RO].b) drop_preedit(e, false);
	else if (e->multi) set_cursor(e, e->t.n, false); // as in Qt
	set_bool(o, ED_CURVIS, !o->v[ED_RO].b && o->v[IT_ACTIVEFOCUS].b);
	if (!obj_alive(o)) return;
	tell_ime(e), restart_blink(e), finish(e, false);
}
static JSValue disp_get(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (ready(e)) ensure(e);
	else build_disp(e);
	return u_js(e->disp.d, e->disp.n);
}
static void echo_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	e->echo_edit = e->unmasked = false;
	timer_stop(&e->mask_tmr);
	mark_dirty(o, slot);
	if (ready(e)) tell_ime(e);
	slot_notify(o, TI_DISP);
}
static void maxlen_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (has_mask(e) || e->t.n <= max_len(e)) return;
	U16 t = {0};
	u_splice(&t, 0, 0, e->t.d, max_len(e));
	int n;
	char* s = to_utf8(t.d, fit(t.d, t.n, t.n), &n, NULL);
	load_text(e, s, n);
	zfree(s, (size_t) n), u_free(&t);
	finish(e, false);
}
static JSValue maxlen_get(QObj* o, int slot) { return JS_NewInt32(js, max_len((Edit*) o)); }
static void mask_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	Str* t = str_ref(o->v[ED_TEXT].s);
	mask_parse(e, str_c(o->v[TI_MASK].s));
	load_text(e, str_c(t), str_len(t));
	str_unref(t);
	if (has_mask(e)) e->cur = e->anc = blank_next(e, 0);
	finish(e, false);
}
static void valid_changed(QObj* o, int slot) { validate((Edit*) o), finish((Edit*) o, false); }

// ---- Methods ----------------------------------------------------------------------------------------------------------
#define M(name) static JSValue name(QObj* o, int argc, JSValueConst* argv)
#define EDIT_DONE(edited) return finish(e, edited), JS_UNDEFINED
M(m_select) {
	Edit* e = (Edit*) o;
	int a = js_int(ARG(0)), b = js_int(ARG(1));
	if (a < 0 || b < 0 || a > e->t.n || b > e->t.n) return JS_UNDEFINED;
	drop_preedit(e, true);
	e->anc = MIN(a, e->t.n), set_cursor(e, MIN(b, e->t.n), true);
	EDIT_DONE(false);
}
M(m_select_all) {
	Edit* e = (Edit*) o;
	drop_preedit(e, true);
	e->anc = 0, set_cursor(e, e->t.n, true);
	EDIT_DONE(false);
}
M(m_select_word) {
	Edit* e = (Edit*) o;
	drop_preedit(e, true);
	select_word(e, e->cur);
	EDIT_DONE(false);
}
M(m_deselect) {
	Edit* e = (Edit*) o;
	set_cursor(e, e->cur, false);
	EDIT_DONE(false);
}
M(m_copy) { return copy_sel((Edit*) o, false), JS_UNDEFINED; }
M(m_cut) {
	Edit* e = (Edit*) o;
	do_cut(e);
	EDIT_DONE(true);
}
M(m_paste) {
	if (!o->v[ED_RO].b) clip_ask((Edit*) o, false, false);
	return JS_UNDEFINED;
}
static JSValue undo_redo(Edit* e, bool redo) {
	if (e->it.o.v[ED_RO].b && !e->multi) return JS_UNDEFINED;
	drop_preedit(e, false);
	do_undo(e, redo);
	EDIT_DONE(!e->multi);
}
M(m_undo) { return undo_redo((Edit*) o, false); }
M(m_redo) { return undo_redo((Edit*) o, true); }
static U16 incoming_js(Edit* e, JSValueConst v, bool markup) {
	char* s = js_cstr(v);
	int f = e->it.o.v[TE_FMT].i;
	U16 u = incoming(e, s ? s : "", -1, markup || (f == FMT_AUTO && s && might_be_rich(s, (int) strlen(s))) ? e->mode == FMT_MARKDOWN ? FMT_MARKDOWN : FMT_RICH : FMT_PLAIN);
	free(s);
	return u;
}
M(m_insert) {
	Edit* e = (Edit*) o;
	int pos = js_int(ARG(0));
	if (pos < 0 || pos > e->t.n) return JS_UNDEFINED;
	U16 u = e->multi ? incoming_js(e, ARG(1), e->mode != FMT_PLAIN) : js_u16(ARG(1));
	drop_preedit(e, false);
	if (has_mask(e)) {
		U16 m = mask_string(e, pos, u.d, u.n, false);
		edit(e, E_OTHER, pos, m.n, m.d, m.n, e->cur, e->anc);
		u_free(&m);
	} else edit(e, E_OTHER, pos, 0, u.d, fit(u.d, u.n, max_len(e) - e->t.n), -1, -1);
	u_free(&u);
	EDIT_DONE(!e->multi);
}
M(m_remove) {
	Edit* e = (Edit*) o;
	int a = CLAMP(js_int(ARG(0)), 0, e->t.n), b = CLAMP(js_int(ARG(1)), 0, e->t.n);
	drop_preedit(e, false);
	delete_range(e, E_OTHER, MIN(a, b), MAX(a, b), -1);
	EDIT_DONE(!e->multi);
}
M(m_clear) {
	Edit* e = (Edit*) o;
	drop_preedit(e, false);
	delete_range(e, E_OTHER, 0, e->t.n, 0);
	EDIT_DONE(!e->multi);
}
M(m_get_text) {
	Edit* e = (Edit*) o;
	int a = CLAMP(js_int(ARG(0)), 0, e->t.n), b = CLAMP(js_int(ARG(1)), 0, e->t.n);
	return text_js(e, MIN(a, b), MAX(a, b));
}
M(m_rtl) {
	Edit* e = (Edit*) o;
	int a = CLAMP(js_int(ARG(0)), 0, e->t.n), b = CLAMP(js_int(ARG(1)), a, e->t.n);
	return JS_NewBool(js, rtl_text(e->t.d + a, b - a));
}
M(m_move_sel) {
	Edit* e = (Edit*) o;
	int pos = CLAMP(js_int(ARG(0)), 0, e->t.n);
	extend_sel(e, pos, argc > 1 ? js_int(argv[1]) : SELECT_CHARS);
	EDIT_DONE(false);
}
M(m_position_at) {
	Edit* e = (Edit*) o;
	double x = js_num(ARG(0)), y = argc > 1 ? js_num(argv[1]) : 0;
	if (isnan(x) || isnan(y)) return JS_NewInt32(js, 0);
	int p = pos_at(e, x, y);
	if (argc > 2 && js_int(argv[2]) == 1 && p > 0 && e->lay && rect_at(e, to_byte(e, p)).x > x) p = char_prev(&e->t, p); // CursorOnCharacter
	return JS_NewInt32(js, p);
}
M(m_position_rect) {
	Edit* e = (Edit*) o;
	ensure(e);
	return rect_js(e->lay ? rect_at(e, to_byte(e, CLAMP(js_int(ARG(0)), 0, e->t.n))) : (RectF) {0});
}
M(m_ensure_visible) {
	Edit* e = (Edit*) o;
	ensure(e);
	if (e->lay) scroll_to(e, to_byte(e, CLAMP(js_int(ARG(0)), 0, e->t.n))), sync_cursor(e);
	if (obj_alive(o)) item_update(&e->it);
	return JS_UNDEFINED;
}

M(m_append) {
	Edit* e = (Edit*) o;
	U16 u = incoming_js(e, ARG(0), e->mode != FMT_PLAIN);
	drop_preedit(e, false);
	if (e->t.n) u_splice(&u, 0, 0, (uint16_t[]) {'\n'}, 1);
	edit(e, E_APPEND, e->t.n, 0, u.d, u.n, -1, -1);
	u_free(&u);
	EDIT_DONE(false);
}
M(m_formatted) {
	Edit* e = (Edit*) o;
	int a = CLAMP(js_int(ARG(0)), 0, e->t.n), b = CLAMP(js_int(ARG(1)), 0, e->t.n);
	return e->mode == FMT_PLAIN ? text_js(e, MIN(a, b), MAX(a, b)) : markup(e, MIN(a, b), MAX(a, b), true);
}
M(m_link_at) {
	const char* l = edit_link((Edit*) o, js_num(ARG(0)), js_num(ARG(1)));
	return js_str(l ? l : "");
}

// ---- Types ---------------------------------------------------------------------------------------------------------------
static void edit_init(QObj* o) {
	Edit* e = (Edit*) o;
	e->it.vt = &edit_vt;
	e->dirty = e->scroll = e->valid = e->acc = e->split = e->blink_on = true;
	e->lw = e->lh = -1;
	e->next = all_edits;
	if (all_edits) all_edits->prev = e;
	all_edits = e;
}
static void edit_complete(QObj* o) {
	Edit* e = (Edit*) o;
	e->cur = e->anc = e->multi ? 0 : has_mask(e) ? blank_next(e, 0) : e->t.n;
	validate(e);
	finish(e, false);
	item_polish(&e->it);
	if (!(o->fl & (OF_DEAD | OF_DESTROYING)) && !e->cursor_item) make_delegate(e); // `cursorVisible: true` was assigned
}
static void edit_destroy(QObj* o) {
	Edit* e = (Edit*) o;
	timer_stop(&e->blink), timer_stop(&e->mask_tmr);
	hist_cut(e, 0);
	vec_free(&e->hist);
	free(e->pressed), e->pressed = NULL;
	str_unref(e->src), e->src = NULL;
	vec_free(&e->mask);
	u_free(&e->t), u_free(&e->pre), u_free(&e->disp);
	drop_layouts(e);
	free(e->map), e->map = NULL;
	str_unref(e->family), str_unref(e->features);
	e->family = e->features = NULL;
	store_str(o, ED_TEXT, NULL), store_str(o, ED_PREEDIT, NULL);
	if (e->cursor_item) obj_unref(e->cursor_item), e->cursor_item = NULL;
	if (e->next) e->next->prev = e->prev;
	if (e->prev) e->prev->next = e->next;
	else all_edits = e->next;
}

#define FT(s) {ED_FONT + s
#define ED_PROPS \
	{ED_TEXT, "text", T_STR, .set = set_text}, {ED_PREEDIT, "preeditText", T_STR, PF_RO}, {ED_LEN, "length", T_INT, PF_RO}, {ED_COLOR, "color", T_COLOR, .def = 0xff000000, .changed = look_changed}, \
	FT(F_FAMILY), "font.family", T_STR, .sdef = "Sans Serif", .changed = mark_dirty}, FT(F_STYLE), "font.styleName", T_STR, .changed = mark_dirty}, \
	FT(F_PX), "font.pixelSize", T_INT, PF_RESET, .def = 12, .set = set_px}, FT(F_PT), "font.pointSize", T_REAL, PF_RESET, .def = 9, .set = set_pt}, \
	FT(F_WEIGHT), "font.weight", T_INT, .def = 400, .set = set_weight}, FT(F_BOLD), "font.bold", T_BOOL, .set = set_bold}, \
	FT(F_ITALIC), "font.italic", T_BOOL, .changed = mark_dirty}, FT(F_UNDER), "font.underline", T_BOOL, .changed = mark_dirty}, \
	FT(F_STRIKE), "font.strikeout", T_BOOL, .changed = mark_dirty}, FT(F_OVER), "font.overline", T_BOOL, .changed = mark_dirty}, \
	FT(F_LSP), "font.letterSpacing", T_REAL, .changed = mark_dirty}, FT(F_WSP), "font.wordSpacing", T_REAL, .changed = mark_dirty}, \
	FT(F_CAPS), "font.capitalization", T_INT, .changed = mark_dirty}, FT(F_FEATURES), "font.features", T_VAR, .changed = mark_dirty}, \
	FT(F_AXES), "font.variableAxes", T_VAR, .changed = mark_dirty}, FT(F_HINTING), "font.hintingPreference", T_INT}, \
	FT(F_KERNING), "font.kerning", T_BOOL, .def = 1, .changed = mark_dirty}, FT(F_SHAPING), "font.preferShaping", T_BOOL, .def = 1}, \
	{ED_HALIGN, "horizontalAlignment", T_INT, PF_RESET, .def = ALIGN_LEFT, .set = set_halign, .js_get = halign_get}, {ED_EHALIGN, "effectiveHorizontalAlignment", T_INT, PF_RO, .def = ALIGN_LEFT}, \
	{ED_VALIGN, "verticalAlignment", T_INT, .def = VA_TOP, .changed = mark_dirty}, {ED_WRAP, "wrapMode", T_INT, .changed = mark_dirty}, {ED_RO, "readOnly", T_BOOL, .changed = ro_changed}, \
	{ED_CUR, "cursorPosition", T_INT, .set = set_curpos}, {ED_CURVIS, "cursorVisible", T_BOOL, .changed = curvis_changed}, {ED_CURDEL, "cursorDelegate", T_OBJ, PF_COMP, .changed = curvis_changed}, \
	{ED_CRECT, "cursorRectangle", T_VAR, PF_RO, .js_get = crect_get}, {ED_SELS, "selectionStart", T_INT, PF_RO}, {ED_SELE, "selectionEnd", T_INT, PF_RO}, {ED_SELTEXT, "selectedText", T_STR, PF_RO, .js_get = seltext_get}, \
	{ED_SELC, "selectionColor", T_COLOR, .def = 0xff000080, .changed = look_changed}, {ED_SELTC, "selectedTextColor", T_COLOR, .def = 0xffffffff, .changed = look_changed}, \
	{ED_BYMOUSE, "selectByMouse", T_BOOL, .def = 1}, {ED_MSM, "mouseSelectionMode", T_INT}, {ED_PERSIST, "persistentSelection", T_BOOL}, {ED_FOP, "activeFocusOnPress", T_BOOL, .def = 1}, {ED_OVER, "overwriteMode", T_BOOL}, \
	{ED_CANPASTE, "canPaste", T_BOOL, PF_RO, .js_get = canpaste_get}, {ED_CANUNDO, "canUndo", T_BOOL, PF_RO}, {ED_CANREDO, "canRedo", T_BOOL, PF_RO}, \
	{ED_CW, "contentWidth", T_REAL, PF_RO, .refresh = edit_refresh}, {ED_CH, "contentHeight", T_REAL, PF_RO, .refresh = edit_refresh}, {ED_PAD, "padding", T_REAL, .changed = pad_changed}, \
	{ED_PADL, "leftPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, {ED_PADR, "rightPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, \
	{ED_PADT, "topPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, {ED_PADB, "bottomPadding", T_REAL, PF_RESET, .def = NAN, .set = set_pad, .js_get = pad_get}, \
	{ED_RTYPE, "renderType", T_INT}, {ED_COMPOSING, "inputMethodComposing", T_BOOL, PF_RO}, {ED_IMH, "inputMethodHints", T_INT}
#define ED_METHODS \
	{"select", m_select, 2}, {"selectAll", m_select_all, 0}, {"selectWord", m_select_word, 0}, {"deselect", m_deselect, 0}, {"copy", m_copy, 0}, {"cut", m_cut, 0}, {"paste", m_paste, 0}, {"undo", m_undo, 0}, {"redo", m_redo, 0}, \
	{"insert", m_insert, 2}, {"remove", m_remove, 2}, {"clear", m_clear, 0}, {"getText", m_get_text, 2}, {"isRightToLeft", m_rtl, 2}, {"moveCursorSelection", m_move_sel, 2}, {"positionAt", m_position_at, 3}, \
	{"positionToRectangle", m_position_rect, 1}
#define ED_ENUMS \
	{"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignJustify", 8}, {"AlignTop", VA_TOP}, {"AlignBottom", VA_BOTTOM}, {"AlignVCenter", VA_CENTER}, {"NoWrap", 0}, {"WordWrap", 1}, {"WrapAnywhere", 3}, \
	{"WrapAtWordBoundaryOrAnywhere", 4}, {"Wrap", 4}, {"SelectCharacters", 0}, {"SelectWords", 1}, {"QtRendering", 0}, {"NativeRendering", 1}, {"CurveRendering", 2}

static const PropDef ti_props[] = {ED_PROPS, {TI_DISP, "displayText", T_STR, PF_RO, .js_get = disp_get}, {TI_ECHO, "echoMode", T_INT, .changed = echo_changed}, {TI_PCHAR, "passwordCharacter", T_STR, .sdef = "●", .changed = echo_changed},
    {TI_PDELAY, "passwordMaskDelay", T_INT, PF_RESET}, {TI_MAXLEN, "maximumLength", T_INT, .def = 32767, .changed = maxlen_changed, .js_get = maxlen_get}, {TI_VALID, "validator", T_OBJ, .changed = valid_changed},
    {TI_MASK, "inputMask", T_STR, .changed = mask_changed}, {TI_ACC, "acceptableInput", T_BOOL, PF_RO, .def = 1}, {TI_AUTOSCROLL, "autoScroll", T_BOOL, .def = 1, .changed = mark_dirty}};
static const SigDef ti_sigs[] = {{"accepted", NULL}, {"editingFinished", NULL}, {"textEdited", NULL}};
static const MethodDef ti_methods[] = {ED_METHODS, {"ensureVisible", m_ensure_visible, 1}};
static const EnumDef ti_enums[] = {ED_ENUMS, {"Normal", 0}, {"NoEcho", 1}, {"Password", 2}, {"PasswordEchoOnEdit", 3}, {"CursorBetweenCharacters", 0}, {"CursorOnCharacter", 1}};
TypeDef t_textinput = {.name = "TextInput", .module = "QtQuick", .super = &t_item, .size = sizeof(Edit), .nslots = TI_NSLOTS, PROPS(ti_props), SIGS(ti_sigs), METHODS(ti_methods), ENUMS(ti_enums),
    .init = edit_init, .complete = edit_complete, .destroy = edit_destroy};

static void fmt_changed(QObj* o, int slot) {
	Edit* e = (Edit*) o;
	if (ready(e)) {
		JSValue v = te_text_get(o, ED_TEXT);
		char* s = js_cstr(v);
		JS_FreeValue(js, v);
		load_text(e, s ? s : "", -1), free(s);
	} else { // still being created: from what was assigned
		int n;
		char* s = e->src ? xstrdup(str_c(e->src)) : to_utf8(e->t.d, e->t.n, &n, NULL);
		load_text(e, s, e->src ? -1 : n), free(s);
	}
	finish(e, false);
}
static JSValue kbd_get(QObj* o, int slot) { return JS_NewBool(js, by_keys((Edit*) o)); }
static bool set_kbd(QObj* o, int slot, const Val* v) {
	((Edit*) o)->kbd_set = v != NULL;
	if (put_bool(o, slot, v && v->b)) slot_notify(o, slot);
	return true;
}
static PropDef te_props[] = {ED_PROPS, {TE_FMT, "textFormat", T_INT, .changed = fmt_changed}, {TE_MARGIN, "textMargin", T_REAL, .changed = pad_changed}, {TE_LINES, "lineCount", T_INT, PF_RO, .def = 1, .refresh = edit_refresh},
    {TE_PW, "paintedWidth", T_REAL, PF_RO, .refresh = edit_refresh}, {TE_PH, "paintedHeight", T_REAL, PF_RO, .refresh = edit_refresh}, {TE_TAB, "tabStopDistance", T_REAL, .def = 80, .changed = mark_dirty},
    {TE_KBD, "selectByKeyboard", T_BOOL, .set = set_kbd, .js_get = kbd_get}, {TE_BASEURL, "baseUrl", T_URL, .changed = mark_dirty}, {TE_HOVERED, "hoveredLink", T_STR, PF_RO}};
static const SigDef te_sigs[] = {{"editingFinished", NULL}, {"textEdited", NULL}, {"linkActivated", "link"}, {"linkHovered", "link"}, {"contentSizeChanged", NULL}};
static const MethodDef te_methods[] = {ED_METHODS, {"append", m_append, 1}, {"getFormattedText", m_formatted, 2}, {"linkAt", m_link_at, 2}};
static const EnumDef te_enums[] = {ED_ENUMS, {"PlainText", FMT_PLAIN}, {"RichText", FMT_RICH}, {"AutoText", FMT_AUTO}, {"MarkdownText", FMT_MARKDOWN}};
static void te_init(QObj* o) {
	edit_init(o);
	((Edit*) o)->multi = true, ((Edit*) o)->it.vt = &te_vt;
}
TypeDef t_textedit = {.name = "TextEdit", .module = "QtQuick", .super = &t_item, .size = sizeof(Edit), .nslots = TE_NSLOTS, PROPS(te_props), SIGS(te_sigs), METHODS(te_methods), ENUMS(te_enums),
    .init = te_init, .complete = edit_complete, .destroy = edit_destroy};
void edit_fonts_changed(void) {
	for (Edit* e = all_edits; e; e = e->next) mark_dirty(&e->it.o, 0);
}

// The item's own size slots are computed on demand: descriptors with a refresh hook for one type.
enum { NLAZY = 5 };
static void lazy_slots(TypeDef* t, SlotInfo si[NLAZY], PropDef pd[NLAZY]) {
	static const int slots[NLAZY] = {IT_W, IT_H, IT_IW, IT_IH, IT_BASELINE};
	if (si[0].def) return;
	for (int i = 0; i < NLAZY; i++) {
		si[i] = *t->shape->slots.d[slots[i]];
		pd[i] = *si[i].def;
		pd[i].refresh = edit_refresh;
		si[i].def = &pd[i];
		t->shape->slots.d[slots[i]] = &si[i];
	}
}
void reg_edit(void) {
	static SlotInfo si[2][NLAZY];
	static PropDef pd[2][NLAZY];
	te_props[0].js_get = te_text_get;
	TypeDef* t[] = {&t_intvalidator, &t_doublevalidator, &t_revalidator, &t_textinput, &t_textedit};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	lazy_slots(&t_textinput, si[0], pd[0]);
	lazy_slots(&t_textedit, si[1], pd[1]);
}
