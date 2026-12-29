// js_qt: the JS environment QML code expects: `Qt`, `console`, colours, locale-aware dates, String.arg.
#include "engine_int.h"
#include "locale_data.h"
#include "loop.h"
#include "qt_enums.h"
#include <ctype.h>
#include <fontconfig/fontconfig.h>
#include <langinfo.h>
#include <locale.h>
#include <math.h>
#include <time.h>

// ---- Colours ------------------------------------------------------------------
// Colour objects are interned while alive, so `a == b` compares by value as it does in QML.
static struct { uint32_t c; void* p; }* ctab;
static int ccap, ccount;
static int chash(uint32_t c) { return (int) (c * 2654435761u >> 12) & (ccap - 1); }
static int cfind(uint32_t c) {
	int i = chash(c);
	while (ctab[i].p && ctab[i].c != c) i = (i + 1) & (ccap - 1);
	return i;
}
static void cadd(uint32_t c, void* p) {
	if (ccount * 2 >= ccap) {
		typeof(ctab) old = ctab;
		int oc = ccap;
		ccap = oc ? oc * 2 : 256;
		ctab = xcalloc((size_t) ccap, sizeof *ctab);
		for (int i = 0; i < oc; i++)
			if (old[i].p) ctab[cfind(old[i].c)] = old[i];
		free(old);
	}
	int i = cfind(c);
	if (!ctab[i].p) ccount++;
	ctab[i].c = c;
	ctab[i].p = p;
}
static void cdel(uint32_t c, void* p) {
	if (!ccap) return;
	int i = cfind(c);
	if (ctab[i].p != p) return;
	ctab[i].p = NULL;
	ccount--;
	for (int j = (i + 1) & (ccap - 1); ctab[j].p; j = (j + 1) & (ccap - 1)) { // close the gap
		typeof(*ctab) e = ctab[j];
		ctab[j].p = NULL;
		ctab[cfind(e.c)] = e;
	}
}
#define COLOR_TAG (1ull << 32) // opaque data must not be NULL for transparent black
static bool color_of(JSValueConst v, uint32_t* c) {
	uintptr_t p = (uintptr_t) JS_GetOpaque(v, cls_color);
	*c = (uint32_t) p;
	return p != 0;
}
JSValue js_make_color(uint32_t c) {
	if (ccap) {
		int i = cfind(c);
		if (ctab[i].p) return JS_DupValue(js, JS_MKPTR(JS_TAG_OBJECT, ctab[i].p));
	}
	JSValue v = JS_NewObjectClass(js, cls_color);
	JS_SetOpaque(v, (void*) (uintptr_t) (COLOR_TAG | c));
	cadd(c, JS_VALUE_GET_PTR(v));
	return v;
}
static void color_fin(JSRuntime* r, JSValueConst v) {
	uint32_t c;
	if (color_of(v, &c)) cdel(c, JS_VALUE_GET_PTR(v));
}

static double sat(double d) { return isnan(d) ? 0 : CLAMP(d, 0, 1); }
uint32_t color_rgba(double r, double g, double b, double a) {
	return (uint32_t) lround(sat(a) * 255) << 24 | (uint32_t) lround(sat(r) * 255) << 16 | (uint32_t) lround(sat(g) * 255) << 8 | (uint32_t) lround(sat(b) * 255);
}
typedef struct { double r, g, b, a; } Rgba;
static Rgba unpack(uint32_t c) { return (Rgba) {(c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0, (c >> 24) / 255.0}; }
static double hue_of(Rgba c, double mx, double d) { // -1 for greys, like QColor
	if (d <= 0) return -1;
	double h = mx == c.r ? (c.g - c.b) / d : mx == c.g ? 2 + (c.b - c.r) / d : 4 + (c.r - c.g) / d;
	return (h < 0 ? h + 6 : h) / 6;
}
static uint32_t from_hsv(double h, double s, double v, double a) {
	h = h < 0 ? 0 : fmod(h, 1.0) * 6;
	s = sat(s), v = sat(v);
	int i = (int) h;
	double f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
	double m[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
	return color_rgba(m[i % 6][0], m[i % 6][1], m[i % 6][2], a);
}
static uint32_t from_hsl(double h, double s, double l, double a) {
	s = sat(s), l = sat(l);
	double v = l + s * MIN(l, 1 - l);
	return from_hsv(h, v > 0 ? 2 * (1 - l / v) : 0, v, a);
}
static const struct { const char* n; uint32_t c; } color_names[] = {
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff}, {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc},
    {"bisque", 0xffe4c4}, {"black", 0x000000}, {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff}, {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
    {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e}, {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed},
    {"cornsilk", 0xfff8dc}, {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f},
    {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc}, {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f}, {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff},
    {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22},
    {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520}, {"gray", 0x808080},
    {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"grey", 0x808080}, {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c},
    {"indigo", 0x4b0082}, {"ivory", 0xfffff0}, {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00},
    {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6}, {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff}, {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3},
    {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3}, {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa}, {"lightskyblue", 0x87cefa},
    {"lightslategray", 0x778899}, {"lightslategrey", 0x778899}, {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"lime", 0x00ff00}, {"limegreen", 0x32cd32},
    {"linen", 0xfaf0e6}, {"magenta", 0xff00ff}, {"maroon", 0x800000}, {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee}, {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc}, {"mediumvioletred", 0xc71585},
    {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead}, {"navy", 0x000080},
    {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23}, {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee}, {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9},
    {"peru", 0xcd853f}, {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6}, {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072}, {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee}, {"sienna", 0xa0522d}, {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd}, {"slategray", 0x708090},
    {"slategrey", 0x708090}, {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c}, {"teal", 0x008080},
    {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0}, {"violet", 0xee82ee}, {"wheat", 0xf5deb3}, {"white", 0xffffff},
    {"whitesmoke", 0xf5f5f5}, {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32}};
bool color_parse(const char* s, uint32_t* out) {
	if (*s == '#') {
		size_t n = strspn(s + 1, "0123456789abcdefABCDEF");
		if (s[n + 1]) return false;
		uint32_t v = (uint32_t) strtoul(s + 1, NULL, 16);
		if (n == 3) *out = 0xff000000 | (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
		else if (n == 4) *out = (v >> 12 & 15) * 0x11000000u | (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
		else if (n == 6) *out = 0xff000000 | v;
		else if (n == 8) *out = v;
		else return false;
		return true;
	}
	if (!strcasecmp(s, "transparent")) return *out = 0, true;
	int lo = 0, hi = LEN(color_names) - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2, c = strcasecmp(s, color_names[m].n);
		if (!c) return *out = 0xff000000 | color_names[m].c, true;
		if (c < 0) hi = m - 1;
		else lo = m + 1;
	}
	return false;
}
bool js_to_color(JSValueConst v, uint32_t* out) {
	if (color_of(v, out)) return true;
	if (JS_IsString(v)) {
		char* s = js_cstr(v);
		bool ok = color_parse(s, out);
		free(s);
		return ok;
	}
	if (JS_IsNumber(v)) return *out = (uint32_t) (int64_t) js_num(v), true;
	if (!JS_IsObject(v)) return false;
	double r = js_prop_num(v, "r", NAN);
	if (isnan(r)) return false;
	*out = color_rgba(r, js_prop_num(v, "g", 0), js_prop_num(v, "b", 0), js_prop_num(v, "a", 1));
	return true;
}
enum { C_R, C_G, C_B, C_A, C_HSVH, C_HSVS, C_HSVV, C_HSLH, C_HSLS, C_HSLL, C_VALID };
static JSValue color_get(JSContext* c, JSValueConst self, int which) {
	uint32_t u;
	if (!color_of(self, &u)) return JS_UNDEFINED;
	Rgba k = unpack(u);
	double mx = MAX(k.r, MAX(k.g, k.b)), mn = MIN(k.r, MIN(k.g, k.b)), d = mx - mn, l = (mx + mn) / 2, r = 0;
	switch (which) {
	case C_R: r = k.r; break;
	case C_G: r = k.g; break;
	case C_B: r = k.b; break;
	case C_A: r = k.a; break;
	case C_HSVH: case C_HSLH: r = hue_of(k, mx, d); break;
	case C_HSVS: r = mx > 0 ? d / mx : 0; break;
	case C_HSVV: r = mx; break;
	case C_HSLS: r = d > 0 ? d / (1 - fabs(2 * l - 1)) : 0; break;
	case C_HSLL: r = l; break;
	case C_VALID: return JS_TRUE;
	}
	return JS_NewNumber(js, r);
}
static JSValue color_set(JSContext* c, JSValueConst self, JSValueConst v, int which) {
	uint32_t u;
	if (!color_of(self, &u) || which == C_VALID) return JS_UNDEFINED;
	Rgba k = unpack(u);
	double x = js_num(v), mx = MAX(k.r, MAX(k.g, k.b)), mn = MIN(k.r, MIN(k.g, k.b)), d = mx - mn, l = (mx + mn) / 2, h = hue_of(k, mx, d);
	double sv = mx > 0 ? d / mx : 0, sl = d > 0 ? d / (1 - fabs(2 * l - 1)) : 0;
	uint32_t n = u;
	switch (which) {
	case C_R: n = color_rgba(x, k.g, k.b, k.a); break;
	case C_G: n = color_rgba(k.r, x, k.b, k.a); break;
	case C_B: n = color_rgba(k.r, k.g, x, k.a); break;
	case C_A: n = color_rgba(k.r, k.g, k.b, x); break;
	case C_HSVH: n = from_hsv(x, sv, mx, k.a); break;
	case C_HSVS: n = from_hsv(h, x, mx, k.a); break;
	case C_HSVV: n = from_hsv(h, sv, x, k.a); break;
	case C_HSLH: n = from_hsl(x, sl, l, k.a); break;
	case C_HSLS: n = from_hsl(h, x, l, k.a); break;
	case C_HSLL: n = from_hsl(h, sl, x, k.a); break;
	}
	cdel(u, JS_VALUE_GET_PTR(self)); // a mutated colour leaves the intern table
	JS_SetOpaque(self, (void*) (uintptr_t) (COLOR_TAG | n));
	return JS_UNDEFINED;
}
static JSValue color_str(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	uint32_t u;
	char b[16];
	if (!color_of(self, &u)) return js_str("#000000");
	if (u >> 24 == 255) snprintf(b, sizeof b, "#%06x", u & 0xffffff);
	else snprintf(b, sizeof b, "#%08x", u);
	return js_str(b);
}

// ---- Locale data ------------------------------------------------------------------
static const LocaleData loc_c = {"C", "", "", "", "dddd, d MMMM yyyy", "d MM yyyy", "HH:mm:ss t", "HH:mm", ", ", ", ", ", ", ".", ",", "-", "e", "AM", "PM", "", "", "", "", "$", 99, 1, 0, 62,
    {"Sunday|Monday|Tuesday|Wednesday|Thursday|Friday|Saturday", "Sun|Mon|Tue|Wed|Thu|Fri|Sat", "7|1|2|3|4|5|6", NULL, NULL, "S|M|T|W|T|F|S",
     "January|February|March|April|May|June|July|August|September|October|November|December", "Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec", "1|2|3|4|5|6|7|8|9|10|11|12", NULL, NULL, "J|F|M|A|M|J|J|A|S|O|N|D"}};
static Vec(struct { char* key; locale_t l; LocaleData d; }*) libc_locs; // asked of the C library so far; l is 0 when it has none
static LocaleData loc_def;                                              // the one of the environment
static const char* libc_names(locale_t l, nl_item first, int n) {
	Buf b = {0};
	for (int i = 0; i < n; i++) buf_printf(&b, "%s%s", i ? "|" : "", nl_langinfo_l(first + i, l));
	char* r = xstrndup(b.d, b.n);
	buf_free(&b);
	return r;
}
static const LocaleData* loc_libc(const char* key) {
	for (int i = 0; i < libc_locs.n; i++)
		if (!strcmp(libc_locs.d[i]->key, key)) return libc_locs.d[i]->l ? &libc_locs.d[i]->d : &loc_c;
	typeof(*libc_locs.d) e = xcalloc(1, sizeof *e);
	char* full = xasprintf("%s.UTF-8", key);
	e->key = xstrdup(key);
	e->l = newlocale(LC_ALL_MASK, full, (locale_t) 0);
	free(full);
	vec_push(&libc_locs, e);
	if (!e->l) return &loc_c;
	LocaleData* d = &e->d;
	*d = loc_c; // its date formats stay: the C library has no such patterns
	d->name = e->key;
	d->script = "Latn";
	d->lang = nl_langinfo_l(_NL_ADDRESS_LANG_NAME, e->l);
	d->territory = nl_langinfo_l(_NL_ADDRESS_COUNTRY_NAME, e->l);
	d->dec = nl_langinfo_l(RADIXCHAR, e->l);
	d->group = nl_langinfo_l(THOUSEP, e->l);
	if (*nl_langinfo_l(AM_STR, e->l)) d->am = nl_langinfo_l(AM_STR, e->l), d->pm = nl_langinfo_l(PM_STR, e->l);
	const char* cur = nl_langinfo_l(CRNCYSTR, e->l); // "-$": the sign says where the symbol goes
	d->symbol = *cur ? cur + 1 : "";
	d->before = *cur == '-' ? "$" : "";
	d->after = *cur == '-' ? "" : " $";
	d->exp = "E";
	d->mingroup = 1;
	d->first = (*nl_langinfo_l(_NL_TIME_FIRST_WEEKDAY, e->l) + 6) % 7;
	d->measure = *nl_langinfo_l(_NL_MEASUREMENT_MEASUREMENT, e->l) == 2;
	const char* names[LN_N] = {libc_names(e->l, DAY_1, 7), libc_names(e->l, ABDAY_1, 7), libc_names(e->l, ABDAY_1, 7), NULL, NULL, NULL,
	    libc_names(e->l, MON_1, 12), libc_names(e->l, ABMON_1, 12), libc_names(e->l, ABMON_1, 12), libc_names(e->l, ALTMON_1, 12), NULL, NULL};
	memcpy(d->names, names, sizeof names);
	return d;
}
static void locs_free(void) {
	for (int i = 0; i < libc_locs.n; i++) {
		if (libc_locs.d[i]->l) {
			for (int k = 0; k < LN_N; k++) free((char*) libc_locs.d[i]->d.names[k]);
			freelocale(libc_locs.d[i]->l);
		}
		free(libc_locs.d[i]->key);
		free(libc_locs.d[i]);
	}
	vec_free(&libc_locs);
	loc_def = (LocaleData) {0};
}
static const char* env_locale(const char* category) {
	const char* const v[] = {getenv("LC_ALL"), getenv(category), getenv("LANG")};
	for (int i = 0; i < LEN(v); i++)
		if (v[i] && *v[i]) return v[i];
	return "C";
}
static const LocaleData* loc_get(const char* want) { // "": the default. Unknown names give C, like Qt
	if (!*want) {
		if (!loc_def.name) {
			loc_def = *loc_get(env_locale("LC_TIME"));
			const LocaleData* n = loc_get(env_locale("LC_NUMERIC"));
			loc_def.dec = n->dec, loc_def.group = n->group, loc_def.minus = n->minus, loc_def.exp = n->exp, loc_def.mingroup = n->mingroup;
		}
		return &loc_def;
	}
	char key[32];
	snprintf(key, sizeof key, "%.*s", (int) strcspn(want, ".@"), want);
	for (char* p = key; *p; p++)
		if (*p == '-') *p = '_';
	if (!*key || !strcmp(key, "C") || !strcmp(key, "POSIX")) return &loc_c;
	size_t n = strlen(key);
	for (int i = 0; i < LEN(locale_data); i++) {
		const char* s = locale_data[i].name;
		if (!strcmp(s, key) || (!strchr(key, '_') && !strncmp(s, key, n) && s[n] == '_')) return &locale_data[i];
	}
	return loc_libc(key);
}
static const LocaleData* loc_of(JSValueConst v) { // a Locale object, a name or nothing
	char* n = JS_IsObject(v) ? js_prop_str(v, "name") : JS_IsString(v) ? js_cstr(v) : NULL;
	const LocaleData *def = loc_get(""), *l = !n || !strcmp(n, def->name) ? def : loc_get(n);
	free(n);
	return l;
}
static void put_name(Buf* b, const LocaleData* l, int list, int i) {
	const char* s = l->names[list] ? l->names[list] : l->names[list - 3];
	for (; s && i > 0; i--) s = (s = strchr(s, '|')) ? s + 1 : NULL;
	if (s) buf_add(b, s, strcspn(s, "|"));
}
static JSValue buf_js(Buf* b) {
	JSValue r = js_strn(b->n ? b->d : "", b->n);
	buf_free(b);
	return r;
}

// ---- Dates ------------------------------------------------------------------------
static JSValue date_ctor;
static bool js_date(JSValueConst v, struct tm* tm, int* ms) {
	double t = NAN;
	JSValue d = JS_UNDEFINED;
	if (JS_IsDate(v)) d = JS_DupValue(js, v);
	else if (JS_IsString(v) || JS_IsNumber(v)) d = JS_CallConstructor(js, date_ctor, 1, &v);
	if (JS_IsObject(d)) {
		JSValue f = js_prop(d, "getTime"), r = js_callv(f, d, 0, NULL);
		t = js_num(r);
		JS_FreeValue(js, r);
		JS_FreeValue(js, f);
	}
	JS_FreeValue(js, d);
	if (isnan(t)) return false;
	time_t s = (time_t) floor(t / 1000);
	*ms = (int) (t - (double) s * 1000);
	return localtime_r(&s, tm) != NULL;
}
// Qt's date format language, with the names of locale `l`.
static void qt_format(Buf* b, const struct tm* t, int ms, const char* f, const LocaleData* l) {
	bool ampm = false;
	for (const char* p = f; *p; p++) {
		if (*p == '\'') {
			const char* e = strchr(p + 1, '\'');
			if (!e) break;
			p = e;
		} else if (*p == 'a' || *p == 'A') ampm = true;
	}
	for (const char* p = f; *p;) {
		if (*p == '\'') {
			if (p[1] == '\'') {
				buf_putc(b, '\'');
				p += 2;
				continue;
			}
			for (p++; *p && *p != '\''; p++) buf_putc(b, *p);
			if (*p) p++;
			continue;
		}
		int n = 1;
		while (p[n] == *p) n++;
		int h12 = t->tm_hour % 12 ? t->tm_hour % 12 : 12, use = 1;
		switch (*p) {
		case 'd':
			use = MIN(n, 4);
			if (use > 2) put_name(b, l, LN_DAYS + (use == 3), t->tm_wday);
			else buf_printf(b, "%0*d", use, t->tm_mday);
			break;
		case 'M':
			use = MIN(n, 4);
			if (use > 2) put_name(b, l, LN_MONTHS + (use == 3), t->tm_mon);
			else buf_printf(b, "%0*d", use, t->tm_mon + 1);
			break;
		case 'y':
			use = n >= 4 ? 4 : n >= 2 ? 2 : 1;
			if (use == 4) buf_printf(b, "%04d", t->tm_year + 1900);
			else if (use == 2) buf_printf(b, "%02d", t->tm_year % 100);
			else buf_putc(b, 'y');
			break;
		case 'h': use = MIN(n, 2); buf_printf(b, "%0*d", use, ampm ? h12 : t->tm_hour); break;
		case 'H': use = MIN(n, 2); buf_printf(b, "%0*d", use, t->tm_hour); break;
		case 'm': use = MIN(n, 2); buf_printf(b, "%0*d", use, t->tm_min); break;
		case 's': use = MIN(n, 2); buf_printf(b, "%0*d", use, t->tm_sec); break;
		case 'z': {
			use = n >= 3 ? 3 : 1;
			char z[8];
			snprintf(z, sizeof z, "%03d", ms);
			for (int i = 2; use == 1 && i > 0 && z[i] == '0'; i--) z[i] = 0;
			buf_puts(b, z);
			break;
		}
		case 'a': case 'A': {
			use = p[1] == 'p' || p[1] == 'P' ? 2 : 1;
			for (const char* s = t->tm_hour < 12 ? l->am : l->pm; *s; s++) buf_putc(b, *p == 'a' ? (char) tolower((unsigned char) *s) : *s);
			break;
		}
		case 't': { // abbreviation, +0100, +01:00, name (not known to the C library: the abbreviation)
			char z[16];
			use = MIN(n, 4);
			if (use != 3) strftime(z, sizeof z, use == 2 ? "%z" : "%Z", t);
			else snprintf(z, sizeof z, "%c%02ld:%02ld", t->tm_gmtoff < 0 ? '-' : '+', labs(t->tm_gmtoff) / 3600 % 100, labs(t->tm_gmtoff) / 60 % 60);
			buf_puts(b, z);
			break;
		}
		default: buf_putc(b, *p);
		}
		p += use;
	}
}
enum { F_DATE = 1, F_TIME = 2 };
static void locale_format(Buf* b, const struct tm* t, int ms, int what, bool longf, const LocaleData* l) {
	if (what & F_DATE) qt_format(b, t, ms, longf ? l->dlong : l->dshort, l);
	if (what == (F_DATE | F_TIME)) buf_putc(b, ' ');
	if (what & F_TIME) qt_format(b, t, ms, longf ? l->tlong : l->tshort, l);
}
static JSValue format_date(JSValueConst d, JSValueConst f, int what, const LocaleData* l, bool longf) { // longf: when f does not say
	struct tm t;
	int ms;
	if (!js_date(d, &t, &ms)) return js_str("");
	Buf b = {0};
	if (JS_IsString(f)) {
		char* s = js_cstr(f);
		qt_format(&b, &t, ms, s, l);
		free(s);
	} else locale_format(&b, &t, ms, what, JS_IsNumber(f) ? js_int(f) == 0 : longf, l);
	return buf_js(&b);
}
// Qt.formatDate(date, "format" | Qt.ISODate | locale, format of the locale)
static JSValue qt_formatdate(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int what) {
	static const struct { int v; const char* f[3]; } std[] = {{0, {"ddd MMM d yyyy", "HH:mm:ss", "ddd MMM d HH:mm:ss yyyy"}}, {1, {"yyyy-MM-dd", "HH:mm:ss", "yyyy-MM-ddTHH:mm:ss"}},
	    {8, {"dd MMM yyyy", "HH:mm:ss", "dd MMM yyyy HH:mm:ss tt"}}, {9, {"yyyy-MM-dd", "HH:mm:ss.zzz", "yyyy-MM-ddTHH:mm:ss.zzz"}}};
	JSValueConst f = ARG(1);
	if (JS_IsObject(f)) return format_date(ARG(0), ARG(2), what, loc_of(f), false);
	for (int i = 0; JS_IsNumber(f) && i < LEN(std); i++) {
		if (std[i].v != js_int(f)) continue;
		JSValue s = js_str(std[i].f[what - 1]), r = format_date(ARG(0), s, what, &loc_c, false);
		JS_FreeValue(js, s);
		return r;
	}
	return format_date(ARG(0), f, what, JS_IsString(f) ? &loc_c : loc_get(""), false);
}
// date.toLocaleString(locale, format) and friends
static JSValue date_tolocale(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int what) { return format_date(self, ARG(1), what, loc_of(ARG(0)), argc > 0); }

// ---- Locale ------------------------------------------------------------------------
static void put_number(Buf* b, const char* raw, const LocaleData* l) { // raw: as printf writes it
	if (*raw == '-') {
		buf_puts(b, l->minus);
		raw++;
	}
	int n = (int) strspn(raw, "0123456789"), g2 = !strcmp(l->name, "en_IN") || !strcmp(l->name, "hi_IN") ? 2 : 3;
	bool split = n >= 3 + l->mingroup;
	for (int i = 0; i < n; i++) {
		int left = n - 1 - i;
		buf_putc(b, raw[i]);
		if (split && left >= 3 && (left - 3) % g2 == 0) buf_puts(b, l->group);
	}
	raw += n;
	if (*raw == '.') {
		buf_puts(b, l->dec);
		raw++;
	}
	buf_puts(b, raw);
}
static void put_double(Buf* b, double d, char f, int prec, const LocaleData* l) {
	char raw[400], fmt[] = {'%', '.', '*', strchr("eEfgG", f) && f ? f : 'f', 0};
	if (isnan(d)) return buf_puts(b, "nan");
	snprintf(raw, sizeof raw, fmt, CLAMP(prec, 0, 50), d);
	put_number(b, raw, l);
}
static JSValue number_text(double d, JSValueConst f, JSValueConst prec, int def, const LocaleData* l) {
	char* s = JS_IsString(f) ? js_cstr(f) : NULL;
	Buf b = {0};
	put_double(&b, d, s ? *s : 'f', JS_IsNumber(prec) ? js_int(prec) : def, l);
	free(s);
	return buf_js(&b);
}
static JSValue number_locale(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // n.toLocaleString(locale, 'f', decimals)
	double d;
	if (JS_ToFloat64(js, &d, self) < 0) return JS_EXCEPTION;
	if (argc) return number_text(d, ARG(1), ARG(2), 2, loc_of(ARG(0)));
	Buf b = {0};
	put_double(&b, d, 'g', 6, loc_get(""));
	return buf_js(&b);
}
static JSValue number_currency(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // n.toLocaleCurrencyString(locale, symbol)
	double d;
	if (JS_ToFloat64(js, &d, self) < 0) return JS_EXCEPTION;
	const LocaleData* l = loc_of(ARG(0));
	char* sym = JS_IsString(ARG(1)) ? js_cstr(ARG(1)) : xstrdup(l->symbol);
	bool paren = d < 0 && starts_with(l->name, "en"); // accounting style
	Buf b = {0};
	if (d < 0) buf_puts(&b, paren ? "(" : l->minus);
	for (const char* p = l->before; *p; p++) *p == '$' ? buf_puts(&b, sym) : buf_putc(&b, *p);
	put_double(&b, fabs(d), 'f', 2, l);
	for (const char* p = l->after; *p; p++) *p == '$' ? buf_puts(&b, sym) : buf_putc(&b, *p);
	if (paren) buf_putc(&b, ')');
	free(sym);
	return buf_js(&b);
}
static JSValue number_parse(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // Number.fromLocaleString([locale,] text)
	const LocaleData* l = argc > 1 ? loc_of(argv[0]) : loc_get("");
	char *s = js_cstr(ARG(argc > 1)), *end;
	Buf b = {0};
	for (const char* p = s; *p;) {
		if (*l->group && starts_with(p, l->group)) p += strlen(l->group);
		else if (starts_with(p, l->dec)) buf_putc(&b, '.'), p += strlen(l->dec);
		else buf_putc(&b, *p++);
	}
	buf_putc(&b, 0);
	double d = strtod(b.d, &end);
	bool ok = end != b.d && !*end;
	buf_free(&b);
	free(s);
	return ok ? JS_NewNumber(js, d) : js_throw("Locale: Number.fromLocaleString(): Invalid format");
}
static JSValue loc_name(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int list) {
	int i = js_int(ARG(0)), n = list < LN_MONTHS ? 7 : 12;
	Buf b = {0};
	if (i >= 0 && i < n + (n == 7)) put_name(&b, loc_of(self), list + CLAMP(js_int(ARG(1)), 0, 2), i % n);
	return buf_js(&b);
}
static JSValue loc_tostring(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // toString(date, format), toString(number, 'f', decimals)
	const LocaleData* l = loc_of(self);
	Buf b = {0};
	if (!argc) {
		buf_printf(&b, "QLocale(%s)", l->name);
		return buf_js(&b);
	}
	if (JS_IsDate(argv[0])) return format_date(argv[0], ARG(1), F_DATE | F_TIME, l, true);
	double d;
	if (JS_ToFloat64(js, &d, argv[0]) < 0) return JS_EXCEPTION;
	if (argc > 1) return number_text(d, argv[1], ARG(2), 6, l);
	if (!isfinite(d)) put_double(&b, d, 'f', 0, l);
	else {
		JSValue n = JS_NewNumber(js, d);
		char* s = js_cstr(n); // the shortest digits
		put_number(&b, s, l);
		free(s);
		JS_FreeValue(js, n);
	}
	return buf_js(&b);
}
static JSValue loc_size(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // bytes, decimals, Locale.DataSize*Format
	static const char* const u[][7] = {{"bytes", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"}, {"bytes", "kB", "MB", "GB", "TB", "PB", "EB"}};
	double d = js_num(ARG(0));
	int i = 0, fmt = js_int(ARG(2)), base = fmt == 3 ? 1000 : 1024;
	while (d >= base && i < LEN(u[0]) - 1) d /= base, i++;
	Buf b = {0};
	put_double(&b, d, 'f', !i ? 0 : JS_IsUndefined(ARG(1)) ? 2 : js_int(ARG(1)), loc_of(self));
	buf_printf(&b, " %s", u[fmt != 0][i]);
	return buf_js(&b);
}
static JSValue loc_format(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int what) { // dateFormat(Locale.ShortFormat) and friends
	const LocaleData* l = loc_of(self);
	bool sh = js_int(ARG(0)) != 0;
	Buf b = {0};
	if (what & F_DATE) buf_puts(&b, sh ? l->dshort : l->dlong);
	if (what == (F_DATE | F_TIME)) buf_putc(&b, ' ');
	if (what & F_TIME) buf_puts(&b, sh ? l->tshort : l->tlong);
	return buf_js(&b);
}
static JSValue loc_currency(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	const LocaleData* l = loc_of(self);
	int f = JS_IsUndefined(ARG(0)) ? 1 : js_int(ARG(0));
	return js_str(f == 0 ? l->iso : f == 1 ? l->symbol : l->currency);
}
static JSValue loc_list(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // createSeparatedList(strings)
	const LocaleData* l = loc_of(self);
	int n = JS_IsArray(ARG(0)) ? js_len(ARG(0)) : 0;
	Buf b = {0};
	for (int i = 0; i < n; i++) {
		JSValue e = js_at(ARG(0), i);
		char* s = js_cstr(e);
		if (i) buf_puts(&b, i < n - 1 ? l->comma : n == 2 ? l->and2 : l->and3);
		buf_puts(&b, s);
		free(s);
		JS_FreeValue(js, e);
	}
	return buf_js(&b);
}
static void fn(JSValueConst o, const char* n, JSCFunction* f, int len) { js_set(o, n, JS_NewCFunction(js, f, n, len)); }
static void fnm(JSValueConst o, const char* n, JSCFunctionMagic* f, int len, int m) { js_set(o, n, JS_NewCFunctionMagic(js, f, n, len, JS_CFUNC_generic_magic, m)); }
static JSValue locale_proto = JS_UNDEFINED;
static JSValue qt_locale(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	if (JS_IsUndefined(locale_proto)) {
		JSValue p = locale_proto = JS_NewObject(js);
		fnm(p, "dayName", loc_name, 2, LN_DAYS);
		fnm(p, "standaloneDayName", loc_name, 2, LN_DAYS + 3);
		fnm(p, "monthName", loc_name, 2, LN_MONTHS);
		fnm(p, "standaloneMonthName", loc_name, 2, LN_MONTHS + 3);
		fnm(p, "dateFormat", loc_format, 1, F_DATE);
		fnm(p, "timeFormat", loc_format, 1, F_TIME);
		fnm(p, "dateTimeFormat", loc_format, 1, F_DATE | F_TIME);
		fn(p, "toString", loc_tostring, 3);
		fn(p, "formattedDataSize", loc_size, 3);
		fn(p, "currencySymbol", loc_currency, 1);
		fn(p, "createSeparatedList", loc_list, 1);
	}
	const LocaleData* l = loc_of(ARG(0));
	JSValue o = JS_NewObjectProto(js, locale_proto);
	const struct { const char *k, *v; } str[] = {{"name", l->name}, {"decimalPoint", l->dec}, {"groupSeparator", l->group}, {"amText", l->am}, {"pmText", l->pm}, {"percent", "%"}, {"negativeSign", l->minus}, {"positiveSign", starts_with(l->minus, "\u200e") ? "\u200e+" : "+"},
	    {"zeroDigit", "0"}, {"exponential", l->exp}, {"nativeLanguageName", l->lang}, {"nativeTerritoryName", l->territory}, {"nativeCountryName", l->territory}};
	for (int i = 0; i < LEN(str); i++) js_set(o, str[i].k, js_str(str[i].v));
	js_set(o, "firstDayOfWeek", JS_NewInt32(js, l->first));
	js_set(o, "measurementSystem", JS_NewInt32(js, l->measure));
	js_set(o, "textDirection", JS_NewInt32(js, !strcmp(l->script, "Hebr") || !strcmp(l->script, "Arab")));
	js_set(o, "numberOptions", JS_NewInt32(js, l->mingroup == 99)); // C omits the separators
	JSValue days = js_array(), ui = js_array();
	for (int d = 1; d <= 7; d++)
		if (l->workdays >> d % 7 & 1) js_push(days, JS_NewInt32(js, d % 7));
	const char* terr = strchr(l->name, '_');
	int n = terr ? (int) (terr - l->name) : (int) strlen(l->name);
	for (int i = terr ? 0 : 3; i < 4; i++) { // en-Latn-US, en-US, en-Latn, en
		Buf b = {0};
		buf_add(&b, l->name, (size_t) n);
		if (i % 2 == 0) buf_printf(&b, "-%s", l->script);
		if (i < 2) buf_printf(&b, "-%s", terr + 1);
		js_push(ui, buf_js(&b));
	}
	js_set(o, "weekDays", days);
	js_set(o, "uiLanguages", ui);
	return o;
}

// ---- console -----------------------------------------------------------------------
static void inspect(Buf* b, JSValueConst v, int depth) {
	if (JS_IsArray(v)) {
		buf_putc(b, '[');
		int n = js_len(v);
		for (int i = 0; i < n && depth < 4; i++) {
			if (i) buf_putc(b, ',');
			JSValue e = js_at(v, i);
			inspect(b, e, depth + 1);
			JS_FreeValue(js, e);
		}
		buf_putc(b, ']');
		return;
	}
	if (JS_IsError(v)) {
		char *m = js_cstr(v);
		buf_puts(b, m);
		free(m);
		return;
	}
	char* s = js_cstr(v);
	buf_puts(b, s);
	free(s);
}
static JSValue con_log(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int lvl) {
	Buf b = {0};
	int i = 0;
	QObj* cat = argc ? js_obj(argv[0]) : NULL; // LoggingCategory
	char* name = NULL;
	if (cat && !strcmp(cat->type->name, "LoggingCategory")) {
		JSValue n = obj_get(cat, "name");
		name = js_cstr(n);
		JS_FreeValue(js, n);
		i = 1;
	}
	for (int k = i; k < argc; k++) {
		if (k > i) buf_putc(&b, ' ');
		inspect(&b, argv[k], 0);
	}
	log_raw((LogLevel) lvl, name ? name : "qml", b.d ? b.d : "");
	free(name);
	buf_free(&b);
	return JS_UNDEFINED;
}
static JSValue con_trace(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	JSValue e = JS_NewError(js), s = js_prop(e, "stack");
	char* t = js_cstr(s);
	log_raw(LOG_DEBUG, "qml", t);
	free(t);
	JS_FreeValue(js, s);
	JS_FreeValue(js, e);
	return JS_UNDEFINED;
}
static JSValue con_assert(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	if (!argc || JS_ToBool(js, argv[0]) > 0) return JS_UNDEFINED;
	return con_log(c, self, argc - 1, argv + 1, LOG_ERROR);
}
static struct { char name[32]; double t; int n; } marks[16];
static JSValue con_time(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int what) { // 0 time, 1 timeEnd, 2 count
	char* s = argc ? js_cstr(argv[0]) : xstrdup("default");
	int k = -1;
	for (int i = 0; i < LEN(marks); i++)
		if (!strncmp(marks[i].name, s, sizeof marks[i].name - 1)) k = i;
	for (int i = 0; i < LEN(marks) && k < 0; i++)
		if (!*marks[i].name) k = i;
	char m[96];
	if (k >= 0) {
		snprintf(marks[k].name, sizeof marks[k].name, "%s", s);
		if (what == 0) marks[k].t = now_ms();
		else if (what == 1) {
			snprintf(m, sizeof m, "%s: %.0fms", marks[k].name, now_ms() - marks[k].t);
			log_raw(LOG_DEBUG, "qml", m);
			*marks[k].name = 0;
		} else {
			snprintf(m, sizeof m, "%s: %d", marks[k].name, ++marks[k].n);
			log_raw(LOG_DEBUG, "qml", m);
		}
	}
	free(s);
	return JS_UNDEFINED;
}

// ---- Qt.* --------------------------------------------------------------------------
static JSValue qt_rgba(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int kind) {
	double v[4] = {js_num(ARG(0)), js_num(ARG(1)), js_num(ARG(2)), argc > 3 ? js_num(argv[3]) : 1};
	return js_make_color(kind == 0 ? color_rgba(v[0], v[1], v[2], v[3]) : kind == 1 ? from_hsv(v[0], v[1], v[2], v[3]) : from_hsl(v[0], v[1], v[2], v[3]));
}
static JSValue qt_color(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	uint32_t u;
	return js_to_color(ARG(0), &u) ? js_make_color(u) : js_throw("\"%s\" is not a valid color name", "value");
}
static JSValue qt_alpha(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	uint32_t u;
	if (!js_to_color(ARG(0), &u)) return JS_NULL;
	return js_make_color((u & 0xffffff) | (uint32_t) lround(sat(js_num(ARG(1))) * 255) << 24);
}
static JSValue qt_lighter(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int darker) {
	uint32_t u;
	if (!js_to_color(ARG(0), &u)) return JS_NULL;
	double f = argc > 1 ? js_num(argv[1]) : darker ? 2.0 : 1.5;
	if (!(f > 0)) return js_make_color(u);
	// QColor works on 16-bit HSV and a percentage
	int pct = (int) lround(f * 100);
	Rgba k = unpack(u);
	double mx = MAX(k.r, MAX(k.g, k.b)), mn = MIN(k.r, MIN(k.g, k.b)), d = mx - mn, h = hue_of(k, mx, d);
	long s = lround(mx > 0 ? d / mx * 65535 : 0), v = lround(mx * 65535);
	v = darker ? pct ? v * 100 / pct : v : v * pct / 100;
	if (v > 65535) { // overflow of value desaturates
		s = MAX(0, s - (v - 65535));
		v = 65535;
	}
	return js_make_color(from_hsv(h, (double) s / 65535, (double) v / 65535, k.a));
}
static JSValue qt_tint(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	uint32_t base, tint;
	if (!js_to_color(ARG(0), &base) || !js_to_color(ARG(1), &tint)) return JS_NULL;
	Rgba b = unpack(base), t = unpack(tint);
	if (t.a >= 1) return js_make_color(tint);
	if (t.a <= 0) return js_make_color(base);
	double i = 1 - t.a;
	return js_make_color(color_rgba(t.r * t.a + b.r * i, t.g * t.a + b.g * i, t.b * t.a + b.b * i, t.a + i * b.a));
}
static JSValue qt_colorequal(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	uint32_t a, b;
	return JS_NewBool(js, js_to_color(ARG(0), &a) && js_to_color(ARG(1), &b) && a == b);
}
enum { CM_ALPHA, CM_LIGHTER, CM_DARKER, CM_TINT };
static JSValue color_method(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int m) {
	JSValueConst a[2] = {self, ARG(0)};
	return m == CM_ALPHA ? qt_alpha(c, self, 2, a) : m == CM_TINT ? qt_tint(c, self, 2, a) : qt_lighter(c, self, argc ? 2 : 1, a, m == CM_DARKER);
}
static JSValue color_argb(JSContext* c, JSValueConst self, int magic) {
	uint32_t u;
	return color_of(self, &u) ? JS_NewInt32(js, (int32_t) u) : JS_UNDEFINED;
}
// Qt's text form and vector maths for the values of values.c; N(kind, numbers) makes one
static const char struct_src[] =
    "(N=>{\n"
    "const R=Math.fround,P={},K={QPointF:['x','y'],QSizeF:['width','height'],QRectF:['x','y','width','height'],QVector2D:['x','y'],QVector3D:['x','y','z'],QVector4D:['x','y','z','w'],QQuaternion:['scalar','x','y','z'],QMatrix4x4:[]};\n"
    "for(let i=1;i<5;i++)for(let j=1;j<5;j++)K.QMatrix4x4.push('m'+i+j);\n"
    "const I=Object.keys(K),mk=(n,v)=>N(I.indexOf(n),v),V=(...v)=>mk('QVector'+v.length+'D',v);\n"
    "const add=(n,o)=>{for(const m in o)Object.defineProperty(P[n],m,{value:o[m],configurable:true,writable:true})};\n"
    "for(const n in K){P[n]={};add(n,{toString(){return n+'('+K[n].map(x=>+(+this[x]).toPrecision(6)).join(', ')+')'}})}\n"
    "for(const n of ['QVector2D','QVector3D','QVector4D','QQuaternion','QMatrix4x4']){const k=K[n],z=(a,g)=>mk(n,k.map(x=>g(a[x],x)));add(n,{\n"
    "plus(o){return z(this,(v,x)=>v+o[x])},minus(o){return z(this,(v,x)=>v-o[x])},\n"
    "fuzzyEquals(o,e){return k.every(x=>{const a=this[x],b=o[x],d=Math.abs(a-b);return e===undefined?d*1e5<=Math.min(Math.abs(a),Math.abs(b)):d<=Math.abs(e)})}});\n"
    "if(n!='QMatrix4x4')add(n,{times(o){return z(this,(v,x)=>v*(typeof o==='object'?o[x]:o))},\n"
    "dotProduct(o){return k.reduce((s,x)=>s+this[x]*o[x],0)},length(){return R(Math.sqrt(this.dotProduct(this)))},\n"
    "normalized(){const l=this.length();return z(this,v=>l?v/l:0)}})}\n"
    "const A=m=>K.QMatrix4x4.map(x=>m[x]),M=a=>mk('QMatrix4x4',a.map(R)),put=(m,a)=>{K.QMatrix4x4.forEach((x,i)=>{m[x]=R(a[i])})};\n"
    "const mul=(a,b)=>a.map((_,n)=>{let s=0;for(let k=0;k<4;k++)s+=a[(n&~3)+k]*b[k*4+n%4];return s});\n"
    "const ap=(a,v)=>[0,4,8,12].map(i=>a[i]*v[0]+a[i+1]*v[1]+a[i+2]*v[2]+a[i+3]*v[3]),tr=a=>a.map((_,i)=>a[i%4*4+(i>>2)]);\n"
    "const cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],unit=a=>{const l=Math.hypot(...a);return l?a.map(x=>x/l):a};\n"
    "const pt=(m,x,y)=>{const r=ap(A(m),[x,y,0,1]);return[r[0]/(r[3]||1),r[1]/(r[3]||1)]};\n"
    "const solve=a=>{let d=1;const w=[0,1,2,3].map(i=>[...a.slice(i*4,i*4+4),+(i==0),+(i==1),+(i==2),+(i==3)]);\n"
    "for(let c=0;c<4;c++){let p=c;for(let r=c;r<4;r++)if(Math.abs(w[r][c])>Math.abs(w[p][c]))p=r;if(!w[p][c])return{d:0};\n"
    "if(p!=c){[w[p],w[c]]=[w[c],w[p]];d=-d}const q=w[c][c];d*=q;w[c]=w[c].map(x=>x/q);for(let r=0;r<4;r++)if(r!=c){const f=w[r][c];w[r]=w[r].map((x,i)=>x-f*w[c][i])}}\n"
    "return{d,inv:w.flatMap(r=>r.slice(4))}};\n"
    "add('QVector2D',{toVector3d(){return V(this.x,this.y,0)},toVector4d(){return V(this.x,this.y,0,0)}});\n"
    "const t3=P.QVector3D.times,t4=P.QVector4D.times;\n"
    "add('QVector3D',{toVector2d(){return V(this.x,this.y)},toVector4d(){return V(this.x,this.y,this.z,0)},crossProduct(o){return V(...cross([this.x,this.y,this.z],[o.x,o.y,o.z]))},\n"
    "times(o){if(!o||o.m11===undefined)return t3.call(this,o);const r=ap(tr(A(o)),[this.x,this.y,this.z,1]),w=r[3]||1;return V(r[0]/w,r[1]/w,r[2]/w)}});\n"
    "add('QVector4D',{toVector2d(){return V(this.x,this.y)},toVector3d(){return V(this.x,this.y,this.z)},\n"
    "times(o){return!o||o.m11===undefined?t4.call(this,o):V(...ap(tr(A(o)),[this.x,this.y,this.z,this.w]))}});\n"
    "const Q=(...v)=>mk('QQuaternion',v),H=(a,b)=>Q(a.scalar*b.scalar-a.x*b.x-a.y*b.y-a.z*b.z,a.scalar*b.x+a.x*b.scalar+a.y*b.z-a.z*b.y,a.scalar*b.y+a.y*b.scalar+a.z*b.x-a.x*b.z,a.scalar*b.z+a.z*b.scalar+a.x*b.y-a.y*b.x);\n"
    "add('QQuaternion',{conjugated(){return Q(this.scalar,-this.x,-this.y,-this.z)},inverted(){const l=this.dotProduct(this);return l?this.conjugated().times(1/l):Q(0,0,0,0)},\n"
    "times(o){if(typeof o!=='object')return Q(this.scalar*o,this.x*o,this.y*o,this.z*o);if(o.scalar!==undefined)return H(this,o);const r=H(H(this,Q(0,o.x,o.y,o.z)),this.conjugated());return V(r.x,r.y,r.z)},\n"
    "toVector4d(){return V(this.x,this.y,this.z,this.scalar)},\n"
    "toEulerAngles(){const l=this.dotProduct(this)||1,{x,y,z,scalar:w}=this,D=180/Math.PI,s=-2*(y*z-x*w)/l,xx=x*x/l,yy=y*y/l,zz=z*z/l;\n"
    "if(Math.abs(s)>=1)return V(Math.sign(s)*90,Math.sign(s)*Math.atan2(-2*(x*y-z*w)/l,1-2*(yy+zz))*D,0);\n"
    "return V(Math.asin(s)*D,Math.atan2(2*(x*z+y*w)/l,1-2*(xx+yy))*D,Math.atan2(2*(x*y+z*w)/l,1-2*(xx+zz))*D)}});\n"
    "add('QMatrix4x4',{toString(){return'QMatrix4x4('+A(this).map(R).join(', ')+')'},row(i){return V(...A(this).slice(i*4,i*4+4))},column(i){return V(...tr(A(this)).slice(i*4,i*4+4))},\n"
    "determinant(){return R(solve(A(this)).d)},inverted(){return M(solve(A(this)).inv||A(this).map((_,i)=>+(i%5==0)))},transposed(){return M(tr(A(this)))},\n"
    "times(o){const a=A(this);if(typeof o!=='object')return M(a.map(x=>x*o));if(o.m11!==undefined)return M(mul(a,A(o)));if(o.w!==undefined)return V(...ap(a,[o.x,o.y,o.z,o.w]));\n"
    "if(o.z===undefined)return mk('QPointF',pt(this,o.x,o.y));const r=ap(a,[o.x,o.y,o.z,1]),w=r[3]||1;return V(r[0]/w,r[1]/w,r[2]/w)},\n"
    "map(o){return o.w===undefined?mk('QPointF',pt(this,o.x,o.y)):this.times(o)},\n"
    "mapRect(r){const c=[[r.x,r.y],[r.x+r.width,r.y],[r.x,r.y+r.height],[r.x+r.width,r.y+r.height]].map(p=>pt(this,...p)),X=c.map(p=>p[0]),Y=c.map(p=>p[1]),x=Math.min(...X),y=Math.min(...Y);return mk('QRectF',[x,y,Math.max(...X)-x,Math.max(...Y)-y])},\n"
    "translate(v){put(this,mul(A(this),[1,0,0,v.x,0,1,0,v.y,0,0,1,v.z,0,0,0,1]))},\n"
    "scale(x,y,z){if(typeof x==='object')({x,y,z}=x);else if(y===undefined)y=z=x;else if(z===undefined)z=1;put(this,mul(A(this),[x,0,0,0,0,y,0,0,0,0,z,0,0,0,0,1]))},\n"
    "rotate(q,v){let r;if(typeof q==='object'){const{x,y,z,scalar:w}=q;r=[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0,2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0,2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0,0,0,0,1]}\n"
    "else{const t=(q%360+360)%360,s=t%180?t==90?1:t==270?-1:Math.sin(t*Math.PI/180):0,c=t%180==90?0:t==180?-1:Math.cos(t*Math.PI/180),[S,C,i]=[s,c,1-c].map(R),[x,y,z]=unit([v.x,v.y,v.z]).map(R);\n"
    "r=[x*x*i+C,x*y*i-z*S,x*z*i+y*S,0,x*y*i+z*S,y*y*i+C,y*z*i-x*S,0,x*z*i-y*S,y*z*i+x*S,z*z*i+C,0,0,0,0,1]}put(this,mul(A(this),r))},\n"
    "lookAt(e,c,u){const f=unit([c.x-e.x,c.y-e.y,c.z-e.z]);if(!f.some(x=>x))return;const s=unit(cross(f,[u.x,u.y,u.z])),p=cross(s,f);\n"
    "put(this,mul(A(this),[...s,0,...p,0,-f[0],-f[1],-f[2],0,0,0,0,1]));this.translate({x:-e.x,y:-e.y,z:-e.z})}});\n"
    "return I.map(n=>P[n])})\n";
JSValue js_make_point(double x, double y) { return value_new(0, (double[]) {x, y}); }
JSValue js_make_size(double w, double h) { return value_new(1, (double[]) {w, h}); }
JSValue js_make_rect(double x, double y, double w, double h) { return value_new(2, (double[]) {x, y, w, h}); }
static JSValue qt_struct(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int kind) {
	double d[4];
	for (int i = 0; i < 4; i++) d[i] = js_num(ARG(i)), d[i] = isnan(d[i]) ? 0 : d[i];
	return value_new(kind, d);
}
static JSValue qt_matrix(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	bool arr = argc == 1 && JS_IsArray(argv[0]);
	double d[16];
	for (int i = 0; i < 16; i++) {
		JSValue e = arr ? js_at(argv[0], i) : JS_UNDEFINED;
		d[i] = arr ? js_num(e) : js_num(ARG(i));
		if (isnan(d[i])) d[i] = i % 5 == 0;
		JS_FreeValue(js, e);
	}
	return value_new(7, d);
}
static JSValue app_font(JSContext* c, JSValueConst self);
static JSValue qt_font(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // only what was given: the rest is up to the text it is given to
	JSValue f = font_new();
	JSPropertyEnum* p;
	uint32_t n;
	if (!JS_IsObject(ARG(0)) || JS_GetOwnPropertyNames(c, &p, &n, argv[0], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return f;
	for (uint32_t i = 0; i < n; i++) JS_SetProperty(c, f, p[i].atom, JS_GetProperty(c, argv[0], p[i].atom));
	JS_FreePropertyEnum(c, p, n);
	return f;
}
JSValue js_blank(bool date) { return date ? JS_NewDate(js, NAN) : app_font(js, JS_UNDEFINED); }
static JSValue qt_binding(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	if (!JS_IsFunction(js, ARG(0))) return js_throw("binding(): argument (binding expression) must be a function");
	JSValue* p = xmalloc(sizeof *p);
	*p = JS_DupValue(js, argv[0]);
	JSValue v = JS_NewObjectClass(js, cls_bind);
	JS_SetOpaque(v, p);
	return v;
}
static Vec(struct { JSValue fn, args; }) later;
static void run_later(void* ud) {
	typeof(later) q = later;
	memset(&later, 0, sizeof later);
	for (int i = 0; i < q.n; i++) {
		JSValue a[16];
		int n = MIN(js_len(q.d[i].args), 16);
		for (int k = 0; k < n; k++) a[k] = js_at(q.d[i].args, k);
		JS_FreeValue(js, js_callv(q.d[i].fn, JS_UNDEFINED, n, (JSValueConst*) a));
		for (int k = 0; k < n; k++) JS_FreeValue(js, a[k]);
		JS_FreeValue(js, q.d[i].fn);
		JS_FreeValue(js, q.d[i].args);
	}
	vec_free(&q);
}
static bool same_callable(JSValueConst a, JSValueConst b) { // methods are wrapped anew on each read
	if (JS_IsStrictEqual(js, a, b)) return true;
	JSClassID k = JS_GetClassID(a);
	return k == JS_GetClassID(b) && (k == cls_method || k == cls_signal) && !memcmp(JS_GetOpaque(a, k), JS_GetOpaque(b, k), 2 * sizeof(void*));
}
static JSValue qt_calllater(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	JSClassID k = JS_GetClassID(ARG(0));
	if (!JS_IsFunction(js, ARG(0)) && k != cls_method && k != cls_signal) return js_throw("Qt.callLater: first argument not a function or signal");
	JSValue args = JS_NewArray(js);
	for (int i = 1; i < argc; i++) js_push(args, JS_DupValue(js, argv[i]));
	for (int i = 0; i < later.n; i++)
		if (same_callable(later.d[i].fn, argv[0])) { // one pending call per function, with the latest arguments
			JS_FreeValue(js, later.d[i].args);
			later.d[i].args = args;
			return JS_UNDEFINED;
		}
	if (!later.n) loop_defer(run_later, &later);
	typeof(*later.d) e = {JS_DupValue(js, argv[0]), args};
	vec_push(&later, e);
	return JS_UNDEFINED;
}
static JSValue qt_quit(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	loop_quit(argc ? js_int(argv[0]) : 0);
	return JS_UNDEFINED;
}
// The document calling a global function: the innermost frame with a file name.
static char* caller_dir(void) {
	JSValue e = JS_NewError(js), s = js_prop(e, "stack");
	char *t = js_cstr(s), *r = NULL;
	for (char* p = t; (p = strchr(p, '/')); p++) {
		char* end = p + strcspn(p, "\n)");
		char* path = xstrndup(p, (size_t) (end - p));
		for (int i = 0; i < 2; i++) { // :line:column
			char* k = strrchr(path, ':');
			if (k && isdigit((unsigned char) k[1])) *k = 0;
		}
		r = path_dir(path);
		free(path);
		break;
	}
	free(t);
	JS_FreeValue(js, s);
	JS_FreeValue(js, e);
	return r;
}
static JSValue qt_resolved(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char* u = js_cstr(ARG(0));
	JSValue r;
	if (u[0] == '/' || strstr(u, ":")) r = u[0] == '/' ? JS_UNDEFINED : js_str(u);
	else r = JS_UNDEFINED;
	if (JS_IsUndefined(r)) {
		char* d = u[0] == '/' ? NULL : caller_dir();
		char* p = d ? path_join(d, u) : xstrdup(u);
		char* n = path_norm(p);
		size_t pl = strlen(p); // a trailing slash is kept, as in Qt
		char* f = xasprintf("file://%s%s", n, pl && p[pl - 1] == '/' && strcmp(n, "/") ? "/" : "");
		r = js_str(f);
		free(f);
		free(n);
		free(p);
		free(d);
	}
	free(u);
	return r;
}
extern QObj* create_from_source(const char* src, const char* name, QObj* parent);
static Vec(QObj*) comps; // made by Qt.createComponent, which nothing else owns
static JSValue qt_component(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	QObj* o = NULL;
	char* s;
	if (JS_IsString(ARG(1))) { // module and type name
		char *m = js_cstr(argv[0]), *t = js_cstr(argv[1]);
		static const char ok[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.";
		s = xasprintf("import QtQml\nimport %s\nComponent { %s {} }", m, t);
		if (*m && *t && !m[strspn(m, ok)] && !t[strspn(t, ok)]) o = create_from_source(s, "/component.qml", NULL);
		if (!o && JS_HasException(js)) JS_FreeValue(js, JS_GetException(js));
		free(m);
		free(t);
	} else {
		JSValue u = qt_resolved(c, self, 1, argv);
		s = js_cstr(u);
		JS_FreeValue(js, u);
		o = component_from_url(s, NULL, NULL);
	}
	if (!o) { // a component in the Error state, as Qt returns
		o = component_new(NULL, NULL, NULL);
		set_int(o, COMPONENT_STATUS, 3);
	}
	free(s);
	vec_push(&comps, obj_ref(o));
	return obj_js(o);
}
static JSValue qt_createqml(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char *s = js_cstr(ARG(0)), *d = caller_dir();
	char* name = path_join(d ? d : "/", "inline.qml");
	QObj* o = create_from_source(s, name, js_obj(ARG(1)));
	free(s);
	free(d);
	free(name);
	return o ? obj_js(o) : JS_HasException(js) ? JS_EXCEPTION : JS_NULL;
}
static JSValue qt_openurl(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char* u = js_cstr(ARG(0));
	const char* av[] = {"xdg-open", u, NULL};
	bool ok = *u && *u != '-' && spawn(&(SpawnOpts) {.argv = av, .detach = true}) >= 0;
	free(u);
	return JS_NewBool(js, ok);
}
static JSValue qt_md5(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	char h[33];
	md5_hex(s, strlen(s), h);
	free(s);
	return js_str(h);
}
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static JSValue qt_btoa(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	size_t n = 0;
	uint8_t* ab = JS_IsObject(ARG(0)) ? JS_GetArrayBuffer(js, &n, ARG(0)) : NULL;
	if (JS_HasException(js)) JS_FreeValue(js, JS_GetException(js));
	char* s = ab ? NULL : js_cstr(ARG(0));
	const uint8_t* p = ab ? ab : (const uint8_t*) s;
	if (!ab) n = strlen(s);
	Buf b = {0};
	for (size_t i = 0; i < n; i += 3) {
		uint32_t v = (uint32_t) p[i] << 16 | (i + 1 < n ? (uint32_t) p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
		buf_putc(&b, b64[v >> 18]);
		buf_putc(&b, b64[v >> 12 & 63]);
		buf_putc(&b, i + 1 < n ? b64[v >> 6 & 63] : '=');
		buf_putc(&b, i + 2 < n ? b64[v & 63] : '=');
	}
	free(s);
	JSValue r = js_strn(b.d, b.n);
	buf_free(&b);
	return r;
}
static JSValue qt_atob(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	Buf b = {0};
	uint32_t v = 0;
	int k = 0;
	for (const char* p = s; *p && *p != '='; p++) {
		const char* q = strchr(b64, *p == '-' ? '+' : *p == '_' ? '/' : *p);
		if (!q) continue;
		v = v << 6 | (uint32_t) (q - b64);
		if (++k % 4 != 1) buf_putc(&b, (char) (v >> (k % 4 == 2 ? 4 : k % 4 == 3 ? 2 : 0)));
	}
	free(s);
	JSValue r = js_strn(b.d, b.n);
	buf_free(&b);
	return r;
}
static JSValue qt_isobj(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return JS_NewBool(js, js_obj(ARG(0)) != NULL); }

// "%1 of %2".arg(a).arg(b): replaces the lowest-numbered marker
static JSValue str_arg(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char *s = js_cstr(self), *a = js_cstr(ARG(0));
	int lo = 100;
	for (char* p = s; *p; p++)
		if (*p == '%' && isdigit((unsigned char) p[1])) {
			int n = p[1] - '0';
			if (isdigit((unsigned char) p[2])) n = n * 10 + p[2] - '0';
			if (n && n < lo) lo = n;
		}
	Buf b = {0};
	for (char* p = s; *p;) {
		if (*p == '%' && isdigit((unsigned char) p[1])) {
			int n = p[1] - '0', l = 2;
			if (isdigit((unsigned char) p[2])) n = n * 10 + p[2] - '0', l = 3;
			if (n == lo) {
				buf_puts(&b, a);
				p += l;
				continue;
			}
		}
		buf_putc(&b, *p++);
	}
	free(s);
	free(a);
	JSValue r = js_strn(b.d, b.n);
	buf_free(&b);
	return r;
}
static JSValue tr(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int at) { // qsTr(text, comment, n); no catalogues
	JSValueConst n = ARG(at + 2);
	if (!JS_IsNumber(n)) return JS_DupValue(js, ARG(at));
	char* s = js_cstr(ARG(at));
	Buf b = {0};
	for (char* p = s; *p; p++)
		if (p[0] == '%' && p[1] == 'n') {
			buf_printf(&b, "%d", js_int(n));
			p++;
		} else buf_putc(&b, *p);
	free(s);
	JSValue r = js_strn(b.d, b.n);
	buf_free(&b);
	return r;
}
static JSValue js_gc(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	JS_RunGC(rt);
	return JS_UNDEFINED;
}

static const EnumDef qt_enums[] = {
    {"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignJustify", 8}, {"AlignTop", 0x20}, {"AlignBottom", 0x40}, {"AlignVCenter", 0x80}, {"AlignBaseline", 0x100}, {"AlignCenter", 0x84},
    {"MatchExactly", 0}, {"MatchContains", 1}, {"MatchStartsWith", 2}, {"MatchEndsWith", 3}, {"MatchRegularExpression", 4}, {"MatchWildcard", 5}, {"MatchFixedString", 8}, {"MatchCaseSensitive", 16}, {"MatchWrap", 32}, {"MatchRecursive", 64},
    {"Horizontal", 1}, {"Vertical", 2}, {"LeftToRight", 0}, {"RightToLeft", 1},
    {"NoButton", 0}, {"LeftButton", 1}, {"RightButton", 2}, {"MiddleButton", 4}, {"BackButton", 8}, {"XButton1", 8}, {"ForwardButton", 16}, {"XButton2", 16}, {"ExtraButton1", 8}, {"ExtraButton2", 16}, {"ExtraButton3", 32}, {"TaskButton", 32}, {"AllButtons", 0x7ffffff}, {"MouseButtonMask", -1},
    {"NoModifier", 0}, {"ShiftModifier", 0x02000000}, {"ControlModifier", 0x04000000}, {"AltModifier", 0x08000000}, {"MetaModifier", 0x10000000}, {"KeypadModifier", 0x20000000}, {"GroupSwitchModifier", 0x40000000}, {"KeyboardModifierMask", (int) 0xfe000000},
    {"ArrowCursor", 0}, {"UpArrowCursor", 1}, {"CrossCursor", 2}, {"WaitCursor", 3}, {"IBeamCursor", 4}, {"SizeVerCursor", 5}, {"SizeHorCursor", 6}, {"SizeBDiagCursor", 7}, {"SizeFDiagCursor", 8}, {"SizeAllCursor", 9}, {"BlankCursor", 10}, {"SplitVCursor", 11}, {"SplitHCursor", 12}, {"PointingHandCursor", 13}, {"ForbiddenCursor", 14}, {"WhatsThisCursor", 15}, {"BusyCursor", 16}, {"OpenHandCursor", 17}, {"ClosedHandCursor", 18}, {"DragCopyCursor", 19}, {"DragMoveCursor", 20}, {"DragLinkCursor", 21},
    {"ElideLeft", 0}, {"ElideRight", 1}, {"ElideMiddle", 2}, {"ElideNone", 3},
    {"PlainText", 0}, {"RichText", 1}, {"AutoText", 2}, {"MarkdownText", 3},
    {"NoFocus", 0}, {"TabFocus", 1}, {"ClickFocus", 2}, {"StrongFocus", 11}, {"WheelFocus", 15}, {"MouseFocusReason", 0}, {"TabFocusReason", 1}, {"BacktabFocusReason", 2}, {"ActiveWindowFocusReason", 3}, {"PopupFocusReason", 4}, {"ShortcutFocusReason", 5}, {"MenuBarFocusReason", 6}, {"OtherFocusReason", 7},
    {"TextDate", 0}, {"ISODate", 1},
    {"KeepAspectRatio", 1}, {"IgnoreAspectRatio", 0}, {"KeepAspectRatioByExpanding", 2},
    {"WindowShortcut", 1}, {"WidgetShortcut", 0}, {"ApplicationShortcut", 2},
    {"NoPen", 0}, {"SolidLine", 1}, {"DashLine", 2}, {"FlatCap", 0}, {"SquareCap", 0x10}, {"RoundCap", 0x20}, {"MiterJoin", 0}, {"BevelJoin", 0x40}, {"RoundJoin", 0x80}, {"OddEvenFill", 0}, {"WindingFill", 1},
    {"TopEdge", 1}, {"LeftEdge", 2}, {"RightEdge", 4}, {"BottomEdge", 8},
    {"Unchecked", 0}, {"PartiallyChecked", 1}, {"Checked", 2},
    {"CopyAction", 1}, {"MoveAction", 2}, {"LinkAction", 4}, {"IgnoreAction", 0},
    {"NonModal", 0}, {"WindowModal", 1}, {"ApplicationModal", 2},
    {"ApplicationActive", 4}, {"ApplicationInactive", 2}, {"ApplicationHidden", 1}, {"ApplicationSuspended", 0},
    {"Unknown", 0}, {"Light", 1}, {"Dark", 2},
    {"DisplayRole", 0}, {"EditRole", 2}, {"UserRole", 256}, {"AscendingOrder", 0}, {"DescendingOrder", 1},
    {"ImhNone", 0}, {"ImhHiddenText", 1}, {"ImhSensitiveData", 2}, {"ImhNoAutoUppercase", 4}, {"ImhPreferNumbers", 8}, {"ImhNoPredictiveText", 0x40}, {"ImhDigitsOnly", 0x10000}, {"ImhFormattedNumbersOnly", 0x20000},
    {"Window", 1}, {"FramelessWindowHint", 0x800}, {"WindowStaysOnTopHint", 0x40000}, {"Popup", 9}, {"Tool", 11}, {"Dialog", 3}, {"ToolTip", 13},
    {"ScrollBarAsNeeded", 0}, {"ScrollBarAlwaysOff", 1}, {"ScrollBarAlwaysOn", 2},
    {"NoScrollPhase", 0}, {"ScrollBegin", 1}, {"ScrollUpdate", 2}, {"ScrollEnd", 3}, {"ScrollMomentum", 4}, {"MouseEventNotSynthesized", 0},
    {"Key_Escape", 0x01000000}, {"Key_Tab", 0x01000001}, {"Key_Backtab", 0x01000002}, {"Key_Backspace", 0x01000003}, {"Key_Return", 0x01000004}, {"Key_Enter", 0x01000005}, {"Key_Insert", 0x01000006}, {"Key_Delete", 0x01000007}, {"Key_Pause", 0x01000008}, {"Key_Print", 0x01000009}, {"Key_SysReq", 0x0100000a}, {"Key_Clear", 0x0100000b},
    {"Key_Home", 0x01000010}, {"Key_End", 0x01000011}, {"Key_Left", 0x01000012}, {"Key_Up", 0x01000013}, {"Key_Right", 0x01000014}, {"Key_Down", 0x01000015}, {"Key_PageUp", 0x01000016}, {"Key_PageDown", 0x01000017},
    {"Key_Shift", 0x01000020}, {"Key_Control", 0x01000021}, {"Key_Meta", 0x01000022}, {"Key_Alt", 0x01000023}, {"Key_CapsLock", 0x01000024}, {"Key_NumLock", 0x01000025}, {"Key_ScrollLock", 0x01000026}, {"Key_Super_L", 0x01000053}, {"Key_Super_R", 0x01000054}, {"Key_Menu", 0x01000055}, {"Key_AltGr", 0x01001103},
    {"Key_VolumeDown", 0x01000070}, {"Key_VolumeMute", 0x01000071}, {"Key_VolumeUp", 0x01000072}, {"Key_MediaPlay", 0x01000080}, {"Key_MediaStop", 0x01000081}, {"Key_MediaPrevious", 0x01000082}, {"Key_MediaNext", 0x01000083}, {"Key_MediaPause", 0x01000085}, {"Key_MediaTogglePlayPause", 0x01000086}, {"Key_Back", 0x01000061}, {"Key_Forward", 0x01000062},
    {"Key_Space", 0x20}, {"Key_Any", 0x20}, {"Key_Exclam", 0x21}, {"Key_QuoteDbl", 0x22}, {"Key_NumberSign", 0x23}, {"Key_Dollar", 0x24}, {"Key_Percent", 0x25}, {"Key_Ampersand", 0x26}, {"Key_Apostrophe", 0x27}, {"Key_ParenLeft", 0x28}, {"Key_ParenRight", 0x29}, {"Key_Asterisk", 0x2a}, {"Key_Plus", 0x2b}, {"Key_Comma", 0x2c}, {"Key_Minus", 0x2d}, {"Key_Period", 0x2e}, {"Key_Slash", 0x2f}, {"Key_Colon", 0x3a}, {"Key_Semicolon", 0x3b}, {"Key_Less", 0x3c}, {"Key_Equal", 0x3d}, {"Key_Greater", 0x3e}, {"Key_Question", 0x3f}, {"Key_At", 0x40}, {"Key_BracketLeft", 0x5b}, {"Key_Backslash", 0x5c}, {"Key_BracketRight", 0x5d}, {"Key_AsciiCircum", 0x5e}, {"Key_Underscore", 0x5f}, {"Key_QuoteLeft", 0x60}, {"Key_BraceLeft", 0x7b}, {"Key_Bar", 0x7c}, {"Key_BraceRight", 0x7d}, {"Key_AsciiTilde", 0x7e}};

static JSValue locale_more(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	if (!JS_IsString(ARG(0))) return JS_UNDEFINED; // symbols
	char* s = js_cstr(argv[0]);
	int v;
	bool ok = enum_extra("Locale", s, &v);
	free(s);
	return ok ? JS_NewInt32(js, v) : JS_UNDEFINED;
}
static const EnumDef loc_enums[] = {{"LongFormat", 0}, {"ShortFormat", 1}, {"NarrowFormat", 2}, {"MetricSystem", 0}, {"ImperialSystem", 1}, {"ImperialUSSystem", 1}, {"ImperialUKSystem", 2},
    {"Sunday", 0}, {"Monday", 1}, {"Tuesday", 2}, {"Wednesday", 3}, {"Thursday", 4}, {"Friday", 5}, {"Saturday", 6}, {"CurrencyIsoCode", 0}, {"CurrencySymbol", 1}, {"CurrencyDisplayName", 2},
    {"DataSizeIecFormat", 0}, {"DataSizeTraditionalFormat", 2}, {"DataSizeSIFormat", 3}, {"DefaultNumberOptions", 0}, {"OmitGroupSeparator", 1}, {"RejectGroupSeparator", 2}};
static char* file_url(const char* path) {
	char *e = url_encode_path(path), *u = xasprintf("file://%s", e);
	free(e);
	return u;
}
static JSValue error_place(JSContext* c, JSValueConst self, int file) { // from the first "(file:line:column)" of the stack
	char* st = js_prop_str(self, "stack");
	JSValue r = JS_UNDEFINED;
	for (char* l = st; l && *l;) {
		char* n = strchr(l, '\n');
		if (n) *n = 0;
		char *p = strrchr(l, '('), *e = strrchr(l, ')');
		if (p && e) {
			*e = 0;
			char* col = strrchr(p, ':');
			if (col) *col = 0;
			char* ln = strrchr(p, ':');
			if (ln && ln[1]) {
				*ln = 0;
				if (file) {
					char* u = p[1] == '/' ? file_url(p + 1) : xstrdup(p + 1);
					r = js_str(u);
					free(u);
				} else r = JS_NewInt32(js, atoi(ln + 1));
				break;
			}
		}
		l = n ? n + 1 : NULL;
	}
	free(st);
	return r;
}
extern char* app_font_family(void) __attribute__((weak));
static JSValue app_font(JSContext* c, JSValueConst self) { // looked up when asked for: it needs fontconfig
	JSValue f = font_new();
	char* n = app_font_family ? app_font_family() : NULL;
	js_set(f, "family", js_str(n ? n : "Sans Serif"));
	free(n);
	js_set(f, "pixelSize", JS_NewInt32(js, 13));
	js_set(f, "pointSize", JS_NewFloat64(js, 10));
	js_set(f, "weight", JS_NewInt32(js, 400));
	js_set(f, "bold", JS_FALSE);
	js_set(f, "italic", JS_FALSE);
	return f;
}
static JSValue qt_escape(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	Buf b = {0};
	for (const char* p = s; *p; p++) *p == '<' ? buf_puts(&b, "&lt;") : *p == '>' ? buf_puts(&b, "&gt;") : *p == '&' ? buf_puts(&b, "&amp;") : *p == '"' ? buf_puts(&b, "&quot;") : buf_putc(&b, *p);
	free(s);
	return buf_js(&b);
}
#pragma weak FcPatternCreate // small test programs do not link fontconfig
#pragma weak FcObjectSetBuild
#pragma weak FcFontList
#pragma weak FcPatternGetString
#pragma weak FcFontSetDestroy
#pragma weak FcObjectSetDestroy
#pragma weak FcPatternDestroy
static int by_name(const void* a, const void* b) { return strcmp(*(char* const*) a, *(char* const*) b); }
static JSValue qt_families(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	JSValue r = js_array();
	if (!FcFontList) return r;
	FcPattern* pat = FcPatternCreate();
	FcObjectSet* os = FcObjectSetBuild(FC_FAMILY, NULL);
	FcFontSet* fs = FcFontList(NULL, pat, os);
	Vec(char*) names = {0};
	FcChar8* s;
	for (int i = 0; fs && i < fs->nfont; i++)
		if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &s) == FcResultMatch) vec_push(&names, (char*) s);
	if (names.n) qsort(names.d, (size_t) names.n, sizeof *names.d, by_name);
	for (int i = 0; i < names.n; i++)
		if (!i || strcmp(names.d[i], names.d[i - 1])) js_push(r, js_str(names.d[i]));
	vec_free(&names);
	if (fs) FcFontSetDestroy(fs);
	FcObjectSetDestroy(os);
	FcPatternDestroy(pat);
	return r;
}
static const char hints_src[] =
    "({colorScheme:0,contextMenuTrigger:0,cursorFlashTime:1000,fontSmoothingGamma:1.7,keyboardAutoRepeatRate:30,keyboardAutoRepeatRateF:30,keyboardInputInterval:400,menuSelectionWraps:true,"
    "mouseDoubleClickDistance:5,mouseDoubleClickInterval:400,mousePressAndHoldInterval:800,mouseQuickSelectionThreshold:10,passwordMaskCharacter:'\\u25cf',passwordMaskDelay:0,setFocusOnTouchRelease:false,"
    "showIsFullScreen:false,showIsMaximized:false,showShortcutsInContextMenus:true,singleClickActivation:false,startDragDistance:10,startDragTime:500,startDragVelocity:0,tabFocusBehavior:255,"
    "touchDoubleTapDistance:10,useHoverEffects:false,useRtlExtensions:false,wheelScrollLines:3})";
static const char im_src[] = // there is no virtual keyboard: always hidden
    "({visible:false,animating:false,inputDirection:0,get locale(){return Qt.locale()},anchorRectangle:Qt.rect(0,0,0,0),cursorRectangle:Qt.rect(0,0,0,0),inputItemClipRectangle:Qt.rect(0,0,0,0),keyboardRectangle:Qt.rect(0,0,0,0),"
    "show(){},hide(){},commit(){},reset(){},update(){},invokeAction(){}})";
static void fn_get(JSValueConst o, const char* name, JSValue (*get)(JSContext*, JSValueConst)) {
	JSCFunctionType t = {.getter = get};
	JSAtom a = JS_NewAtom(js, name);
	JS_DefinePropertyGetSet(js, o, a, JS_NewCFunction2(js, t.generic, name, 0, JS_CFUNC_getter, 0), JS_UNDEFINED, JS_PROP_C_W_E & ~JS_PROP_WRITABLE);
	JS_FreeAtom(js, a);
}
void js_qt_init(void) {
	setlocale(LC_ALL, "");
	setlocale(LC_NUMERIC, "C"); // strtod/printf stay locale-independent; formatting asks nl_langinfo
	JSClassDef cd = {"Color", .finalizer = color_fin};
	JS_NewClassID(rt, &cls_color);
	JS_NewClass(rt, cls_color, &cd);
	values_init(struct_src, sizeof struct_src - 1);
	static const JSCFunctionListEntry cp[] = {
	    JS_CGETSET_MAGIC_DEF("r", color_get, color_set, C_R), JS_CGETSET_MAGIC_DEF("g", color_get, color_set, C_G), JS_CGETSET_MAGIC_DEF("b", color_get, color_set, C_B), JS_CGETSET_MAGIC_DEF("a", color_get, color_set, C_A),
	    JS_CGETSET_MAGIC_DEF("hsvHue", color_get, color_set, C_HSVH), JS_CGETSET_MAGIC_DEF("hsvSaturation", color_get, color_set, C_HSVS), JS_CGETSET_MAGIC_DEF("hsvValue", color_get, color_set, C_HSVV),
	    JS_CGETSET_MAGIC_DEF("hslHue", color_get, color_set, C_HSLH), JS_CGETSET_MAGIC_DEF("hslSaturation", color_get, color_set, C_HSLS), JS_CGETSET_MAGIC_DEF("hslLightness", color_get, color_set, C_HSLL), JS_CGETSET_MAGIC_DEF("valid", color_get, color_set, C_VALID),
	    JS_CGETSET_MAGIC_DEF("rgba", color_argb, NULL, 0), JS_CFUNC_MAGIC_DEF("alpha", 1, color_method, CM_ALPHA), JS_CFUNC_MAGIC_DEF("lighter", 1, color_method, CM_LIGHTER),
	    JS_CFUNC_MAGIC_DEF("darker", 1, color_method, CM_DARKER), JS_CFUNC_MAGIC_DEF("tint", 1, color_method, CM_TINT), JS_CFUNC_DEF("toString", 0, color_str), JS_CFUNC_DEF("toJSON", 0, color_str)};
	JSValue p = JS_NewObject(js);
	JS_SetPropertyFunctionList(js, p, cp, LEN(cp));
	JS_SetClassProto(js, cls_color, p);

	JSValue g = JS_GetGlobalObject(js);
	date_ctor = js_prop(g, "Date");
	JSValue dp = js_prop(date_ctor, "prototype");
	fnm(dp, "toLocaleString", date_tolocale, 2, F_DATE | F_TIME);
	fnm(dp, "toLocaleDateString", date_tolocale, 2, F_DATE);
	fnm(dp, "toLocaleTimeString", date_tolocale, 2, F_TIME);
	JS_FreeValue(js, dp);
	JSValue N = js_prop(g, "Number"), np = js_prop(N, "prototype");
	fn(np, "toLocaleString", number_locale, 3);
	fn(np, "toLocaleCurrencyString", number_currency, 2);
	fn(N, "fromLocaleString", number_parse, 2);
	JS_FreeValue(js, np);
	JS_FreeValue(js, N);
	JSValue E = js_prop(g, "Error"), ep = js_prop(E, "prototype");
	static const JSCFunctionListEntry el[] = {JS_CGETSET_MAGIC_DEF("lineNumber", error_place, NULL, 0), JS_CGETSET_MAGIC_DEF("fileName", error_place, NULL, 1)};
	JS_SetPropertyFunctionList(js, ep, el, LEN(el));
	JS_FreeValue(js, ep);
	JS_FreeValue(js, E);
	JSValue S = js_prop(g, "String"), sp = js_prop(S, "prototype");
	fn(sp, "arg", str_arg, 1);
	JS_FreeValue(js, sp);
	JS_FreeValue(js, S);
	JSValue L = JS_NewObject(js);
	for (int i = 0; i < LEN(loc_enums); i++) js_set(L, loc_enums[i].name, JS_NewInt32(js, loc_enums[i].v));
	fn(L, "$more", locale_more, 1); // the languages, scripts and territories
	static const char more[] = "(function(o) { const m = o.$more; delete o.$more; return new Proxy(o, { get: (o, k) => k in o ? o[k] : m(k), has: (o, k) => k in o || m(k) !== undefined }) })";
	JSValue wrap = JS_Eval(js, more, sizeof more - 1, "<Locale>", JS_EVAL_TYPE_GLOBAL);
	js_set(g, "Locale", js_callv(wrap, JS_UNDEFINED, 1, (JSValueConst*) &L));
	JS_FreeValue(js, wrap);
	JS_FreeValue(js, L);

	JSValue con = JS_NewObject(js);
	fnm(con, "log", con_log, 1, LOG_DEBUG);
	fnm(con, "debug", con_log, 1, LOG_DEBUG);
	fnm(con, "info", con_log, 1, LOG_INFO);
	fnm(con, "warn", con_log, 1, LOG_WARN);
	fnm(con, "error", con_log, 1, LOG_ERROR);
	fn(con, "trace", con_trace, 0);
	fn(con, "assert", con_assert, 2);
	fnm(con, "time", con_time, 1, 0);
	fnm(con, "timeEnd", con_time, 1, 1);
	fnm(con, "count", con_time, 1, 2);
	js_set(g, "console", con);
	fnm(g, "print", con_log, 1, LOG_DEBUG);
	fn(g, "gc", js_gc, 0);
	fnm(g, "qsTr", tr, 1, 0);
	fnm(g, "qsTrId", tr, 1, 0);
	fnm(g, "qsTranslate", tr, 2, 1);
	fnm(g, "QT_TR_NOOP", tr, 1, 0);
	fnm(g, "QT_TRANSLATE_NOOP", tr, 2, 1);

	JSValue q = JS_NewObject(js);
	for (int i = 0; i < LEN(qt_enums); i++) js_set(q, qt_enums[i].name, JS_NewInt32(js, qt_enums[i].v));
	for (int i = 0; i < LEN(qt_enums_more); i++) js_set(q, qt_enums_more[i].name, JS_NewInt32(js, qt_enums_more[i].v));
	for (int i = 0; i < 26; i++) js_set(q, (char[]) {'K', 'e', 'y', '_', (char) ('A' + i), 0}, JS_NewInt32(js, 'A' + i));
	for (int i = 0; i < 10; i++) js_set(q, (char[]) {'K', 'e', 'y', '_', (char) ('0' + i), 0}, JS_NewInt32(js, '0' + i));
	for (int i = 1; i <= 35; i++) {
		char n[12];
		snprintf(n, sizeof n, "Key_F%d", i);
		js_set(q, n, JS_NewInt32(js, 0x01000030 + i - 1));
	}
	fnm(q, "rgba", qt_rgba, 4, 0);
	fnm(q, "hsva", qt_rgba, 4, 1);
	fnm(q, "hsla", qt_rgba, 4, 2);
	fn(q, "color", qt_color, 1);
	fn(q, "alpha", qt_alpha, 2);
	fnm(q, "lighter", qt_lighter, 2, 0);
	fnm(q, "darker", qt_lighter, 2, 1);
	fn(q, "tint", qt_tint, 2);
	fn(q, "colorEqual", qt_colorequal, 2);
	static const char* const structs[] = {"point", "size", "rect", "vector2d", "vector3d", "vector4d", "quaternion"};
	for (int i = 0; i < LEN(structs); i++) fnm(q, structs[i], qt_struct, 4, i);
	fn(q, "matrix4x4", qt_matrix, 16);
	fn(q, "font", qt_font, 1);
	fn(q, "binding", qt_binding, 1);
	fn(q, "callLater", qt_calllater, 1);
	fn(q, "quit", qt_quit, 0);
	fn(q, "exit", qt_quit, 1);
	fn(q, "resolvedUrl", qt_resolved, 1);
	fn(q, "url", qt_resolved, 1);
	fn(q, "createComponent", qt_component, 1);
	fn(q, "createQmlObject", qt_createqml, 2);
	fn(q, "openUrlExternally", qt_openurl, 1);
	fn(q, "md5", qt_md5, 1);
	fn(q, "btoa", qt_btoa, 1);
	fn(q, "atob", qt_atob, 1);
	fn(q, "isQtObject", qt_isobj, 1);
	fn(q, "locale", qt_locale, 1);
	fn(q, "escapeHtml", qt_escape, 1);
	fn(q, "fontFamilies", qt_families, 0);
	fnm(q, "formatDate", qt_formatdate, 2, F_DATE);
	fnm(q, "formatTime", qt_formatdate, 2, F_TIME);
	fnm(q, "formatDateTime", qt_formatdate, 2, F_DATE | F_TIME);
	JSValue pl = JS_NewObject(js);
	js_set(pl, "os", js_str("linux"));
	js_set(pl, "pluginName", js_str("wayland"));
	js_set(q, "platform", pl);
	JSValue ap = JS_NewObject(js);
	js_set(ap, "name", js_str("quickshell"));
	js_set(ap, "organization", js_str(""));
	js_set(ap, "domain", js_str(""));
	js_set(ap, "version", js_str(""));
	js_set(ap, "arguments", JS_NewArray(js));
	js_set(ap, "state", JS_NewInt32(js, 4));
	js_set(ap, "active", JS_TRUE);
	js_set(ap, "layoutDirection", JS_NewInt32(js, 0));
	fn_get(ap, "font", app_font);
	js_set(q, "application", ap);
	js_set(q, "uiLanguage", js_str(""));
	js_set(q, "styleHints", JS_Eval(js, hints_src, sizeof hints_src - 1, "<styleHints>", JS_EVAL_TYPE_GLOBAL));
	js_set(g, "Qt", JS_DupValue(js, q));
	js_set(q, "inputMethod", JS_Eval(js, im_src, sizeof im_src - 1, "<inputMethod>", JS_EVAL_TYPE_GLOBAL));
	JS_FreeValue(js, q);
	JS_FreeValue(js, g);
}
void js_qt_free(void) {
	values_free();
	JS_FreeValue(js, locale_proto);
	locale_proto = JS_UNDEFINED;
	locs_free();
	for (int i = 0; i < comps.n; i++) {
		if (obj_alive(comps.d[i])) obj_destroy(comps.d[i]);
		obj_unref(comps.d[i]);
	}
	vec_free(&comps);
	for (int i = 0; i < later.n; i++) {
		JS_FreeValue(js, later.d[i].fn);
		JS_FreeValue(js, later.d[i].args);
	}
	vec_free(&later);
	loop_defer_cancel(run_later, &later);
	JS_FreeValue(js, date_ctor);
	date_ctor = JS_UNDEFINED;
}
