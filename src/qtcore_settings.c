// qtcore_settings: QtCore's Settings and StandardPaths, also as Qt.labs.settings and Qt.labs.platform.
// Files are QSettings' INI dialect. A value is kept as its text in the file; values set by the program also keep
// a binary form (Qt's QVariant stream), because until the file is read again they have their original type.
#include "engine_int.h"
#include "loop.h"
#include <sys/utsname.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { MAX_FILE = 4 << 20, MAX_DEPTH = 32, STORE_DELAY = 500, FLUSH_DELAY = 50 };

// ---- Text --------------------------------------------------------------------------------
static char* to_url(const char* path) { // as QUrl prints it: spaces and other alphabets stay readable
	Buf b = {0};
	buf_puts(&b, "file://");
	for (const char* s = path; *s; s++) {
		unsigned char c = (unsigned char) *s;
		if (c < 0x20 || c == 0x7f || strchr("%#?[]\"<>\\^`{|}", c)) buf_printf(&b, "%%%02X", c);
		else buf_putc(&b, *s);
	}
	return b.d;
}
static int cmp16(const char* x, const char* y) { // UTF-16 order: beyond the BMP sorts before U+E000
	const unsigned char *a = (const void*) x, *b = (const void*) y;
	while (*a && *a == *b) a++, b++;
	if (*a >= 0xF0 && (*b == 0xEE || *b == 0xEF)) return -1;
	if (*b >= 0xF0 && (*a == 0xEE || *a == 0xEF)) return 1;
	return (*a > *b) - (*a < *b);
}
static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void put_cp(Buf* b, uint32_t c) { // joins surrogate halves that arrive one by one
	char t[8];
	if (c >= 0xDC00 && c < 0xE000 && b->n >= 3) {
		const unsigned char* p = (const unsigned char*) b->d + b->n - 3;
		if (p[0] == 0xED && p[1] >= 0xA0 && p[1] < 0xB0) {
			uint32_t hi = 0xD000u | (p[1] & 0x3fu) << 6 | (p[2] & 0x3fu);
			b->n -= 3;
			c = 0x10000 + ((hi - 0xD800) << 10) + (c - 0xDC00);
		}
	}
	buf_add(b, t, (size_t) utf8_put(t, c));
}
typedef struct { Buf b; bool digit; bool quote; } Esc;
static void esc_unit(Esc* e, uint32_t c, bool bin) {
	static const char named[] = "abtnvfr"; // 7 to 13
	if (c == ';' || c == ',' || c == '=') e->quote = true;
	if (e->digit && c < 128 && hexval((int) c) >= 0) {
		buf_printf(&e->b, "\\x%x", c);
		return;
	}
	e->digit = false;
	if (!c) buf_puts(&e->b, "\\0"), e->digit = true;
	else if (c >= 7 && c <= 13) buf_putc(&e->b, '\\'), buf_putc(&e->b, named[c - 7]);
	else if (c == '"' || c == '\\') buf_putc(&e->b, '\\'), buf_putc(&e->b, (char) c);
	else if (c < 0x20 || (bin && c >= 0x7f) || (c >= 0xD800 && c < 0xE000)) buf_printf(&e->b, "\\x%x", c), e->digit = true;
	else {
		char t[8];
		buf_add(&e->b, t, (size_t) utf8_put(t, c));
	}
}
static void esc_end(Buf* out, Esc* e) {
	bool q = e->quote || (e->b.n && (e->b.d[0] == ' ' || e->b.d[e->b.n - 1] == ' '));
	if (q) buf_putc(out, '"');
	if (e->b.n) buf_add(out, e->b.d, e->b.n);
	if (q) buf_putc(out, '"');
	buf_free(&e->b);
}
static void put_text(Buf* out, const char* s, size_t n) { // a string value
	Esc e = {0};
	bool nul = memchr(s, 0, n) != NULL;
	if (nul) for (const char* p = "@String("; *p; p++) esc_unit(&e, (unsigned char) *p, false);
	else if (n && *s == '@') esc_unit(&e, '@', false);
	for (const char* p = s; p < s + n;) esc_unit(&e, utf8_next(&p, s + n), false);
	if (nul) esc_unit(&e, ')', false);
	esc_end(out, &e);
}
static void put_bin(Buf* out, const char* prefix, const Buf* b) {
	Esc e = {0};
	for (const char* p = prefix; *p; p++) esc_unit(&e, (unsigned char) *p, true);
	for (size_t i = 0; i < b->n; i++) esc_unit(&e, (unsigned char) b->d[i], true);
	esc_unit(&e, ')', true);
	esc_end(out, &e);
}
typedef Vec(Buf) Items;
static void items_free(Items* v) {
	for (int i = 0; i < v->n; i++) buf_free(&v->d[i]);
	vec_free(v);
}
static void chop(Buf* b, size_t lim) {
	while (b->n > lim && (b->d[b->n - 1] == ' ' || b->d[b->n - 1] == '\t')) b->n--;
}
static bool unescape(const char* s, size_t n, Items* out) { // true: a list
	static const char codes[] = "a\ab\bf\fn\nr\rt\tv\v\"\"?\?''\\\\";
	bool list = false, in = false, quoted = false, skip = true;
	Buf b = {0};
	buf_add(&b, "", 0);
	size_t lim = 0; // spaces written as escapes are not trimmed
	for (size_t i = 0; i < n;) {
		char c = s[i];
		if (skip && (c == ' ' || c == '\t')) {
			i++;
			continue;
		}
		skip = false;
		if (c == '\\') {
			if (++i >= n) break;
			c = s[i++];
			const char* k = NULL;
			for (const char* q = codes; *q && !k; q += 2)
				if (*q == c) k = q + 1;
			if (k) buf_putc(&b, *k);
			else if (c == 'x' && i < n && hexval(s[i]) >= 0) {
				uint32_t v = 0;
				while (i < n && hexval(s[i]) >= 0) v = (v << 4 | (uint32_t) hexval(s[i++])) & 0xFFFF;
				put_cp(&b, v);
			} else if (c >= '0' && c <= '7') {
				uint32_t v = (uint32_t) (c - '0');
				while (i < n && s[i] >= '0' && s[i] <= '7') v = (v << 3 | (uint32_t) (s[i++] - '0')) & 0xFFFF;
				put_cp(&b, v);
			} else if ((c == '\n' || c == '\r') && i < n && (s[i] == '\n' || s[i] == '\r') && s[i] != c) i++;
			lim = b.n;
		} else if (c == '"') {
			i++;
			quoted = true;
			in = !in;
			skip = !in;
		} else if (c == ',' && !in) {
			if (!quoted) chop(&b, lim);
			list = true;
			vec_push(out, b);
			b = (Buf) {0};
			buf_add(&b, "", 0);
			lim = 0;
			quoted = false;
			skip = true;
			i++;
		} else {
			const char* p = s + i;
			put_cp(&b, utf8_next(&p, s + n));
			i = (size_t) (p - s);
		}
	}
	if (!quoted) chop(&b, lim);
	vec_push(out, b);
	return list;
}
static void fmt_real(char out[40], double d) { // QString::number, shortest form
	if (isnan(d) || isinf(d)) {
		strcpy(out, isnan(d) ? "nan" : d < 0 ? "-inf" : "inf");
		return;
	}
	char t[40];
	int p = 0;
	do snprintf(t, sizeof t, "%.*e", p, d);
	while (strtod(t, NULL) != d && ++p < 17);
	int digits = p + 1, point = atoi(strchr(t, 'e') + 1) + 1, bias = digits == 1 ? (point <= 0 ? 3 : 4) : digits <= point ? 5 : 4;
	bool dec = d == 0 || (point <= 0 ? 1 - point <= bias : point <= digits + bias);
	if (dec && point > digits) { // the shortest digits, then zeros
		char* o = out;
		for (const char* c = t; *c != 'e'; c++)
			if (*c != '.') *o++ = *c;
		for (int i = digits; i < point; i++) *o++ = '0';
		*o = 0;
	} else if (dec) snprintf(out, 40, "%.*f", digits - point, d);
	else strcpy(out, t);
}

// ---- Values ------------------------------------------------------------------------------
// The stream is Qt 4.0's: that is what @Variant() holds. K_EXACT is ours, for dates kept in memory only.
enum { Q_NONE, Q_BOOL, Q_INT, Q_UINT, Q_LL, Q_ULL, Q_DOUBLE, Q_MAP = 8, Q_LIST, Q_STR, Q_STRLIST, Q_BYTES, Q_DATETIME = 16, Q_URL, Q_RECT = 19, Q_RECTF, Q_SIZE, Q_SIZEF, Q_POINT = 25, Q_POINTF, Q_HASH = 28,
	Q_COLOR = 0x43, Q_VEC2 = 0x53, Q_VEC3, Q_VEC4, Q_QUAT, Q_USER = 0x7f, Q_NULL = 0x94, K_EXACT = 0x7fff0001 };
static const struct { const char *name, *ctor, *k[4]; int n, type; } structs[] = {{"QPointF(", "point", {"x", "y"}, 2, Q_POINTF}, {"QSizeF(", "size", {"width", "height"}, 2, Q_SIZEF},
    {"QRectF(", "rect", {"x", "y", "width", "height"}, 4, Q_RECTF}, {"QVector2D(", "vector2d", {"x", "y"}, 2, Q_VEC2}, {"QVector3D(", "vector3d", {"x", "y", "z"}, 3, Q_VEC3},
    {"QVector4D(", "vector4d", {"x", "y", "z", "w"}, 4, Q_VEC4}, {"QQuaternion(", "quaternion", {"scalar", "x", "y", "z"}, 4, Q_QUAT}};
static int struct_kind(JSValueConst v) { // -1: not one of Qt's value types
	JSValue f = js_prop(v, "toString");
	int r = -1;
	if (JS_IsFunction(js, f)) {
		JSValue s = JS_Call(js, f, v, 0, NULL);
		if (JS_IsException(s)) JS_FreeValue(js, JS_GetException(js));
		else if (JS_IsString(s)) {
			char* t = js_cstr(s);
			for (int i = 0; i < LEN(structs) && r < 0; i++)
				if (starts_with(t, structs[i].name)) r = i;
			free(t);
		}
		JS_FreeValue(js, s);
	}
	JS_FreeValue(js, f);
	return r;
}
static JSValue struct_make(int kind, const double* d) {
	JSValue g = JS_GetGlobalObject(js), q = js_prop(g, "Qt"), f = js_prop(q, structs[kind].ctor), a[4];
	for (int i = 0; i < 4; i++) a[i] = JS_NewFloat64(js, i < structs[kind].n ? d[i] : 0);
	JSValue r = js_callv(f, q, structs[kind].n, a);
	JS_FreeValue(js, f);
	JS_FreeValue(js, q);
	JS_FreeValue(js, g);
	return r;
}
static void w32(Buf* b, uint32_t v) { buf_add(b, (uint8_t[]) {(uint8_t) (v >> 24), (uint8_t) (v >> 16), (uint8_t) (v >> 8), (uint8_t) v}, 4); }
static void w64(Buf* b, uint64_t v) { w32(b, (uint32_t) (v >> 32)), w32(b, (uint32_t) v); }
static void wdbl(Buf* b, double d) {
	uint64_t u;
	memcpy(&u, &d, 8);
	w64(b, u);
}
static void wstr(Buf* b, const char* s, size_t n) {
	size_t at = b->n;
	w32(b, 0);
	for (const char* p = s; p < s + n;) {
		uint32_t c = utf8_next(&p, s + n);
		if (c > 0xFFFF) {
			c -= 0x10000;
			w32(b, (0xD800 | c >> 10) << 16 | 0xDC00 | (c & 0x3FF));
		} else buf_putc(b, (char) (c >> 8)), buf_putc(b, (char) c);
	}
	uint32_t len = (uint32_t) (b->n - at - 4);
	for (int i = 0; i < 4; i++) b->d[at + (size_t) i] = (char) (len >> (24 - 8 * i));
}
static double date_num(JSValueConst v) {
	double d = NAN;
	if (JS_ToFloat64(js, &d, v)) JS_FreeValue(js, JS_GetException(js)), d = NAN;
	return d;
}
static bool local_date(double ms, int64_t* day, uint32_t* of_day) { // Julian day and milliseconds, local time
	if (!isfinite(ms)) return false;
	time_t t = (time_t) floor(ms / 1000);
	struct tm tm;
	if (!localtime_r(&t, &tm)) return false;
	tm.tm_isdst = 0;
	uint32_t s = (uint32_t) (tm.tm_hour * 3600 + tm.tm_min * 60 + MIN(tm.tm_sec, 59));
	*of_day = s * 1000 + (uint32_t) (ms - (double) t * 1000);
	*day = (timegm(&tm) - s) / 86400 + 2440588;
	return true;
}
static double date_ms(int64_t day, uint32_t of_day, bool utc) {
	if (day < 0 || day > 200000000 || of_day >= 86400000) return NAN;
	time_t t = (time_t) (day - 2440588) * 86400 + of_day / 1000;
	if (utc) return (double) t * 1000 + of_day % 1000;
	struct tm tm;
	if (!gmtime_r(&t, &tm)) return NAN;
	tm.tm_isdst = -1;
	return (double) mktime(&tm) * 1000 + of_day % 1000;
}
static bool js_int32(JSValueConst v, int* out) {
	double d = js_num(v);
	if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) return *out = JS_VALUE_GET_INT(v), true;
	if (!(d >= INT_MIN && d <= INT_MAX) || d != floor(d) || (d == 0 && signbit(d))) return false;
	return *out = (int) d, true;
}
static int by_key16(const void* a, const void* b) { return cmp16(*(char* const*) a, *(char* const*) b); }
// Appends a type and its data. False: nothing that can be stored (functions, QML objects, too deep).
static bool enc(Buf* b, JSValueConst v, bool mem, int depth) {
	int i;
	if (depth > MAX_DEPTH || b->n > MAX_FILE) return false;
	if (JS_IsUndefined(v)) w32(b, Q_NONE), w32(b, UINT32_MAX);
	else if (JS_IsNull(v)) w32(b, Q_NULL);
	else if (JS_IsBool(v)) w32(b, Q_BOOL), buf_putc(b, (char) (JS_ToBool(js, v) > 0));
	else if (JS_IsNumber(v)) {
		if (js_int32(v, &i)) w32(b, Q_INT), w32(b, (uint32_t) i);
		else w32(b, Q_DOUBLE), wdbl(b, js_num(v));
	} else if (JS_IsString(v)) {
		size_t n;
		const char* s = JS_ToCStringLen(js, &n, v);
		if (!s) return JS_FreeValue(js, JS_GetException(js)), false;
		w32(b, Q_STR);
		wstr(b, s, n);
		JS_FreeCString(js, s);
	} else if (!JS_IsObject(v) || JS_IsFunction(js, v) || JS_GetClassID(v) == cls_obj || JS_GetClassID(v) == cls_type) return false;
	else if (JS_IsDate(v)) {
		double d = date_num(v);
		int64_t day;
		uint32_t of;
		if (mem) w32(b, K_EXACT), wdbl(b, d);
		else {
			bool ok = local_date(d, &day, &of) && day > 0;
			w32(b, Q_DATETIME), w32(b, ok ? (uint32_t) day : 0), w32(b, ok ? of : UINT32_MAX), buf_putc(b, (char) 0xff);
		}
	} else if (JS_GetClassID(v) == cls_color) {
		uint32_t c;
		if (!js_to_color(v, &c)) return false;
		w32(b, Q_COLOR), buf_putc(b, 1);
		for (int k = 24; k >= 0; k -= 8) buf_putc(b, (char) (c >> k)), buf_putc(b, (char) (c >> k)); // argb, 16 bits each
		buf_add(b, "\0", 2);
	} else if (JS_IsArray(v)) {
		int n = js_len(v);
		w32(b, Q_LIST), w32(b, (uint32_t) n);
		for (i = 0; i < n; i++) {
			JSValue x = js_at(v, i);
			size_t at = b->n;
			bool ok = enc(b, x, mem, depth + 1);
			JS_FreeValue(js, x);
			if (!ok) {
				if (b->n > MAX_FILE || depth >= MAX_DEPTH) return false;
				b->n = at, w32(b, Q_NONE), w32(b, UINT32_MAX);
			}
		}
	} else if ((i = struct_kind(v)) >= 0) {
		w32(b, (uint32_t) structs[i].type);
		for (int k = 0; k < structs[i].n; k++) {
			double d = js_prop_num(v, structs[i].k[k], 0);
			float f = (float) d;
			uint32_t u;
			memcpy(&u, &f, 4);
			if (structs[i].type >= Q_VEC2) w32(b, u);
			else wdbl(b, d);
		}
	} else {
		size_t n;
		const uint8_t* p = JS_GetArrayBuffer(js, &n, v);
		if (p) {
			if (n > MAX_FILE) return false;
			w32(b, Q_BYTES), w32(b, (uint32_t) n), buf_add(b, p, n);
			return true;
		}
		JS_FreeValue(js, JS_GetException(js));
		JSPropertyEnum* pe = NULL;
		uint32_t cnt = 0;
		if (JS_GetOwnPropertyNames(js, &pe, &cnt, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) return JS_FreeValue(js, JS_GetException(js)), false;
		Vec(char*) ks = {0};
		for (uint32_t k = 0; k < cnt; k++) {
			const char* s = JS_AtomToCString(js, pe[k].atom);
			vec_push(&ks, xstrdup(s ? s : ""));
			JS_FreeCString(js, s);
		}
		JS_FreePropertyEnum(js, pe, cnt);
		if (ks.n) qsort(ks.d, (size_t) ks.n, sizeof *ks.d, by_key16);
		w32(b, Q_MAP), w32(b, (uint32_t) ks.n);
		bool ok = true;
		for (int k = 0; k < ks.n; k++) {
			if (ok) {
				wstr(b, ks.d[k], strlen(ks.d[k]));
				JSValue x = js_prop(v, ks.d[k]);
				size_t at = b->n;
				if (!enc(b, x, mem, depth + 1)) {
					ok = b->n <= MAX_FILE && depth < MAX_DEPTH;
					b->n = at, w32(b, Q_NONE), w32(b, UINT32_MAX);
				}
				JS_FreeValue(js, x);
			}
			free(ks.d[k]);
		}
		vec_free(&ks);
		return ok;
	}
	return true;
}
typedef struct { const uint8_t *p, *e; bool bad; } Rd;
static uint32_t rn(Rd* r, int n) {
	uint32_t v = 0;
	if (r->e - r->p < n) return r->bad = true, 0;
	while (n--) v = v << 8 | *r->p++;
	return v;
}
static uint64_t r64(Rd* r) {
	uint64_t h = rn(r, 4);
	return h << 32 | rn(r, 4);
}
static double rdbl(Rd* r) {
	uint64_t u = r64(r);
	double d;
	memcpy(&d, &u, 8);
	return d;
}
static char* rbytes(Rd* r, uint32_t* n) {
	*n = rn(r, 4);
	if (*n == UINT32_MAX) *n = 0;
	if (r->bad || (size_t) (r->e - r->p) < *n) return r->bad = true, *n = 0, xstrdup("");
	char* s = xmalloc((size_t) *n + 1);
	memcpy(s, r->p, *n);
	s[*n] = 0;
	r->p += *n;
	return s;
}
static Buf rstr(Rd* r) {
	uint32_t n;
	char* s = rbytes(r, &n);
	Buf b = {0};
	buf_add(&b, "", 0);
	for (uint32_t i = 0; i + 1 < n; i += 2) put_cp(&b, (uint32_t) (uint8_t) s[i] << 8 | (uint8_t) s[i + 1]);
	free(s);
	return b;
}
static JSValue dec(Rd* r, int depth) {
	JSValue v = JS_UNDEFINED;
	uint32_t t = rn(r, 4), n;
	double d[4] = {0};
	if (r->bad || depth > MAX_DEPTH) return r->bad = true, v;
	switch (t) {
	case Q_NONE: rn(r, 4); return v;
	case Q_NULL: return JS_NULL;
	case Q_BOOL: return JS_NewBool(js, rn(r, 1) != 0);
	case Q_INT: return JS_NewInt32(js, (int32_t) rn(r, 4));
	case Q_UINT: return JS_NewNumber(js, rn(r, 4));
	case Q_LL: return JS_NewNumber(js, (double) (int64_t) r64(r));
	case Q_ULL: return JS_NewNumber(js, (double) r64(r));
	case Q_DOUBLE: return JS_NewNumber(js, rdbl(r));
	case K_EXACT: return JS_NewDate(js, rdbl(r));
	case Q_STR: {
		Buf b = rstr(r);
		v = js_strn(b.d, b.n);
		buf_free(&b);
		return v;
	}
	case Q_URL: case Q_BYTES: {
		char* s = rbytes(r, &n);
		v = t == Q_URL ? js_strn(s, n) : js_bytes(s, n);
		free(s);
		return v;
	}
	case Q_DATETIME: {
		uint32_t day = rn(r, 4), of = rn(r, 4), spec = rn(r, 1);
		return JS_NewDate(js, day ? date_ms(day, of, spec == 2) : NAN);
	}
	case Q_COLOR: {
		uint32_t spec = rn(r, 1), c = 0;
		for (int i = 0; i < 4; i++) c = c << 8 | rn(r, 2) >> 8;
		rn(r, 2);
		if (spec > 1) r->bad = true; // HSV and others: left alone
		return r->bad ? v : js_make_color(spec ? c : 0xff000000);
	}
	case Q_POINT: case Q_SIZE: case Q_RECT:
		for (int i = 0; i < (t == Q_RECT ? 4 : 2); i++) d[i] = (int32_t) rn(r, 4);
		if (t == Q_RECT) d[2] += 1 - d[0], d[3] += 1 - d[1]; // corners, inclusive
		return struct_make(t == Q_POINT ? 0 : t == Q_SIZE ? 1 : 2, d);
	case Q_LIST: case Q_STRLIST:
		n = rn(r, 4);
		v = js_array();
		for (uint32_t i = 0; i < n && !r->bad; i++) {
			Buf b = {0};
			if (t == Q_STRLIST) b = rstr(r);
			js_push(v, t == Q_LIST ? dec(r, depth + 1) : js_strn(b.d, b.n));
			buf_free(&b);
		}
		return v;
	case Q_MAP: case Q_HASH:
		n = rn(r, 4);
		v = JS_NewObject(js);
		for (uint32_t i = 0; i < n && !r->bad; i++) {
			Buf k = rstr(r);
			JSValue x = dec(r, depth + 1);
			JS_DefinePropertyValueStr(js, v, k.d, x, JS_PROP_C_W_E); // "__proto__" is only a name here
			buf_free(&k);
		}
		return v;
	case Q_USER: { // list<int> and list<real>
		char* s = rbytes(r, &n);
		bool ints = !strcmp(s, "QList<int>"), reals = !strcmp(s, "QList<double>");
		free(s);
		if (!ints && !reals) break;
		n = rn(r, 4);
		v = js_array();
		for (uint32_t i = 0; i < n && !r->bad; i++) js_push(v, ints ? JS_NewInt32(js, (int32_t) rn(r, 4)) : JS_NewNumber(js, rdbl(r)));
		return v;
	}
	default:
		for (int i = 0; i < LEN(structs); i++) {
			if ((int) t != structs[i].type) continue;
			for (int k = 0; k < structs[i].n; k++) {
				if (t < Q_VEC2) d[k] = rdbl(r);
				else {
					uint32_t u = rn(r, 4);
					float f;
					memcpy(&f, &u, 4);
					d[k] = f;
				}
			}
			return struct_make(i, d);
		}
	}
	r->bad = true;
	return v;
}
static JSValue dec_all(const void* p, size_t n) {
	Rd r = {p, (const uint8_t*) p + n, false};
	JSValue v = dec(&r, 0);
	if (!r.bad) return v;
	JS_FreeValue(js, v);
	return JS_UNDEFINED;
}
static JSValue item_js(const Buf* b) {
	const char* s = b->d;
	size_t n = b->n;
	double d[4];
	if (!n || *s != '@') return js_strn(s, n);
	if (n > 1 && s[1] == '@') return js_strn(s + 1, n - 1);
	if (s[n - 1] != ')') return js_strn(s, n);
	if (!strcmp(s, "@Invalid()")) return JS_UNDEFINED;
	if (starts_with(s, "@String(")) return js_strn(s + 8, n - 9);
	if (sscanf(s, "@Point(%lf %lf)", d, d + 1) == 2) return struct_make(0, d);
	if (sscanf(s, "@Size(%lf %lf)", d, d + 1) == 2) return struct_make(1, d);
	if (sscanf(s, "@Rect(%lf %lf %lf %lf)", d, d + 1, d + 2, d + 3) == 4) return struct_make(2, d);
	int k = starts_with(s, "@Variant(") ? 9 : starts_with(s, "@DateTime(") ? 10 : starts_with(s, "@ByteArray(") ? 11 : 0;
	if (!k) return js_strn(s, n);
	Buf r = {0};
	buf_add(&r, "", 0);
	for (const char *p = s + k, *e = s + n - 1; p < e;) {
		uint32_t c = utf8_next(&p, e);
		buf_putc(&r, c < 256 ? (char) c : 0);
	}
	JSValue v = JS_UNDEFINED;
	if (k == 9) v = dec_all(r.d, r.n);
	else if (k == 11) v = js_bytes(r.d, r.n);
	else {
		Rd x = {(uint8_t*) r.d, (uint8_t*) r.d + r.n, false};
		uint32_t t = rn(&x, 4);
		rn(&x, 1);
		int64_t day = (int64_t) r64(&x);
		uint32_t of = rn(&x, 4), spec = rn(&x, 1);
		int off = spec == 2 ? (int32_t) rn(&x, 4) : 0;
		if (!x.bad && t == Q_DATETIME && spec <= 2) v = JS_NewDate(js, date_ms(day, of, spec != 0) - off * 1000.0);
	}
	buf_free(&r);
	return v;
}
static JSValue text_js(const char* s, size_t n) {
	Items it = {0};
	JSValue v;
	if (unescape(s, n, &it)) {
		v = js_array();
		for (int i = 0; i < it.n; i++) js_push(v, item_js(&it.d[i]));
	} else v = item_js(&it.d[0]);
	items_free(&it);
	return v;
}

typedef struct { Buf text, bin; } Value; // bin empty: as read from a file
static void value_free(Value* v) { buf_free(&v->text), buf_free(&v->bin); }
static JSValue value_js(const Value* v) { return v->bin.n ? dec_all(v->bin.d, v->bin.n) : text_js(v->text.d, v->text.n); }
static bool item_text(Buf* out, JSValueConst v) {
	char num[40];
	int i;
	size_t n;
	if (JS_IsUndefined(v)) buf_puts(out, "@Invalid()");
	else if (JS_IsBool(v)) buf_puts(out, JS_ToBool(js, v) > 0 ? "true" : "false");
	else if (JS_IsNumber(v)) {
		if (js_int32(v, &i)) buf_printf(out, "%d", i);
		else fmt_real(num, js_num(v)), buf_puts(out, num);
	} else if (JS_IsString(v)) {
		const char* s = JS_ToCStringLen(js, &n, v);
		if (!s) return JS_FreeValue(js, JS_GetException(js)), false;
		put_text(out, s, n);
		JS_FreeCString(js, s);
	} else {
		Buf b = {0};
		bool ok = true;
		if (JS_IsDate(v)) {
			int64_t day;
			uint32_t of;
			bool valid = local_date(date_num(v), &day, &of);
			w32(&b, Q_DATETIME), buf_putc(&b, 0), w64(&b, valid ? (uint64_t) day : 1ull << 63), w32(&b, valid ? of : UINT32_MAX), buf_putc(&b, 0);
			put_bin(out, "@DateTime(", &b);
		} else if ((ok = enc(&b, v, false, 0))) {
			bool bytes = (uint8_t) b.d[3] == Q_BYTES && !b.d[2];
			Buf rest = {bytes ? b.d + 8 : b.d, bytes ? b.n - 8 : b.n, 0};
			put_bin(out, bytes ? "@ByteArray(" : "@Variant(", &rest);
		}
		buf_free(&b);
		return ok;
	}
	return true;
}
enum { AS_PLAIN, AS_URL, AS_REAL, AS_STRINGS };
static bool value_make(Value* out, JSValueConst v, int as) { // false: cannot be stored
	*out = (Value) {0};
	if (!enc(&out->bin, v, true, 0)) return value_free(out), false;
	int n = JS_IsArray(v) ? js_len(v) : 1;
	bool ok = true;
	if (!n) buf_puts(&out->text, "@Invalid()");
	else if (as == AS_URL) {
		Buf b = {0}, u = {0};
		char* s = js_cstr(v);
		buf_add(&u, "", 0);
		for (const char* p = s; *p; p++) {
			unsigned char c = (unsigned char) *p;
			if (c <= 0x20 || c >= 0x7f || strchr("\"<>\\^`{|}", c)) buf_printf(&u, "%%%02X", c);
			else buf_putc(&u, *p);
		}
		w32(&b, Q_URL), w32(&b, (uint32_t) u.n), buf_add(&b, u.d, u.n);
		put_bin(&out->text, "@Variant(", &b);
		buf_free(&b);
		buf_free(&u);
		free(s);
	} else if (as == AS_REAL && JS_IsNumber(v)) {
		char num[40];
		fmt_real(num, js_num(v));
		buf_puts(&out->text, num);
	} else if (JS_IsArray(v) && (n > 1 || as == AS_STRINGS)) {
		for (int i = 0; i < n && ok; i++) {
			JSValue x = js_at(v, i);
			if (i) buf_puts(&out->text, ", ");
			if (!item_text(&out->text, x)) buf_puts(&out->text, "@Invalid()");
			ok = out->text.n <= MAX_FILE;
			JS_FreeValue(js, x);
		}
	} else ok = item_text(&out->text, v);
	if (ok && !out->text.d) buf_add(&out->text, "", 0);
	if (!ok) value_free(out);
	return ok;
}

// ---- Files -------------------------------------------------------------------------------
typedef struct { char* key; Value v; bool dirty; } Entry; // key: "section/rest" or "rest", UTF-8
typedef Vec(Entry) Entries;
typedef struct Store {
	struct Store* next;
	char* path;
	int refs;
	Entries e;           // sorted by section, then key
	struct stat seen;    // st_ino 0: no file
	bool blocked;        // there is a file that could not be read: never replace it
	int warned;          // last error reported
	bool dirty;
	Tmr t;
} Store;
static Store* stores;

static void entries_free(Entries* v) {
	for (int i = 0; i < v->n; i++) free(v->d[i].key), value_free(&v->d[i].v);
	vec_free(v);
}
static int key_cmp(const char* a, const char* b) {
	const char *x = strchr(a, '/'), *y = strchr(b, '/');
	if (!x || !y) return x ? 1 : y ? -1 : cmp16(a, b);
	size_t n = (size_t) (x - a), m = (size_t) (y - b);
	if (n == m && !memcmp(a, b, n)) return cmp16(x, y);
	char *s = xstrndup(a, n), *t = xstrndup(b, m);
	int r = cmp16(s, t);
	free(s);
	free(t);
	return r;
}
static int find(const Entries* v, const char* key, bool* hit) {
	int lo = 0, hi = v->n;
	*hit = false;
	while (lo < hi) {
		int mid = (lo + hi) / 2, c = key_cmp(v->d[mid].key, key);
		if (!c) return *hit = true, mid;
		if (c < 0) lo = mid + 1;
		else hi = mid;
	}
	return lo;
}
static void put(Entries* v, Entry e) { // takes it
	bool hit;
	int i = !v->n || key_cmp(v->d[v->n - 1].key, e.key) < 0 ? (hit = false, v->n) : find(v, e.key, &hit); // files are sorted
	if (hit) {
		free(v->d[i].key);
		value_free(&v->d[i].v);
		v->d[i] = e;
	} else vec_ins(v, i, e);
}
static char* key_unescape(const char* s, size_t n) { // NULL: not a key
	Buf b = {0};
	buf_add(&b, "", 0);
	for (const char *p = s, *e = s + n; p < e;) {
		uint32_t c = 0;
		if (*p == '%') {
			int len = e - p > 5 && p[1] == 'U' ? 4 : 2, at = len == 4 ? 2 : 1, k = 0;
			for (; k < len && p + at + k < e && hexval(p[at + k]) >= 0; k++) c = c << 4 | (uint32_t) hexval(p[at + k]);
			if (k == len) p += at + len;
			else c = '%', p++;
		} else if (*p == '\\') c = '/', p++;
		else c = utf8_next(&p, e);
		if (!c) return buf_free(&b), NULL;
		put_cp(&b, c);
	}
	return b.d;
}
static void key_escape(Buf* b, const char* s, size_t n) {
	for (const char *p = s, *e = s + n; p < e;) {
		uint32_t c = utf8_next(&p, e);
		if (c == '/') buf_putc(b, '\\');
		else if (c < 128 && (isalnum((int) c) || c == '_' || c == '-' || c == '.')) buf_putc(b, (char) c);
		else if (c < 256) buf_printf(b, "%%%02X", c);
		else if (c < 0x10000) buf_printf(b, "%%U%04X", c);
		else buf_printf(b, "%%U%04X%%U%04X", 0xD800 | (c - 0x10000) >> 10, 0xDC00 | ((c - 0x10000) & 0x3FF));
	}
}
static char* key_norm(const char* pre, const char* s) { // no empty segments
	Buf b = {0};
	buf_puts(&b, pre ? pre : "");
	for (const char* p = s; *p;) {
		size_t n = strcspn(p, "/");
		if (n) {
			if (b.n) buf_putc(&b, '/');
			buf_add(&b, p, n);
		}
		p += n + (p[n] != 0);
	}
	return b.d;
}
static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static void trim(const char** s, size_t* n) {
	while (*n && blank(**s)) ++*s, --*n;
	while (*n && blank((*s)[*n - 1])) --*n;
}
// One line starting at i: finds its end and the first `=`. A quoted string may span lines, but one that never ends only takes its own.
static size_t line_end(const char* d, size_t n, size_t i, size_t* eq, bool* open, size_t* no_close) {
	bool in = false;
	size_t nl = 0;
	*eq = SIZE_MAX;
	for (size_t k = i; k < n; k++) {
		char c = d[k];
		if (c == '\\') {
			if (k + 2 < n && ((d[k + 1] == '\r' && d[k + 2] == '\n') || (d[k + 1] == '\n' && d[k + 2] == '\r'))) k++;
			k++;
		} else if (c == '"') {
			if (!in && k >= *no_close) in = false;
			else in = !in;
		} else if (c == '=' && *eq == SIZE_MAX && !nl) *eq = k;
		else if (c == '\n' || c == '\r') {
			if (!in) return k;
			if (!nl) nl = k;
		} else if (c == ';' && !in) return k;
	}
	if (!in) return n;
	*open = true;
	*no_close = MIN(*no_close, i); // no need to look for the end of file again
	return nl ? nl : n;
}
static void parse(Entries* out, const char* d, size_t n) {
	char* sec = xstrdup("");
	size_t no_close = SIZE_MAX;
	if (n >= 3 && !memcmp(d, "\xEF\xBB\xBF", 3)) d += 3, n -= 3;
	for (size_t i = 0; i < n;) {
		if (blank(d[i])) {
			i++;
			continue;
		}
		if (d[i] == ';') {
			while (i < n && d[i] != '\n' && d[i] != '\r') i++;
			continue;
		}
		size_t eq, end;
		if (d[i] == '[') {
			for (end = i; end < n && d[end] != '\n' && d[end] != '\r';) end++;
			const char *s = d + i + 1, *c = memchr(s, ']', end - i - 1);
			size_t len = c ? (size_t) (c - s) : end - i - 1;
			trim(&s, &len);
			char* name = len == 7 && !strncasecmp(s, "general", 7) ? xstrdup("") : len == 8 && !strncasecmp(s, "%general", 8) ? xstrndup(s + 1, 7) : key_unescape(s, len);
			free(sec);
			sec = key_norm(NULL, name ? name : "");
			free(name);
			i = end;
			continue;
		}
		bool open = false;
		end = line_end(d, n, i, &eq, &open, &no_close);
		if (eq < end) {
			const char *ks = d + i, *vs = d + eq + 1;
			size_t kn = eq - i, vn = end - eq - 1;
			trim(&ks, &kn);
			while (vn && (*vs == ' ' || *vs == '\t')) vs++, vn--;
			char* k = key_unescape(ks, kn);
			char* key = k ? key_norm(sec, k) : NULL;
			if (key && strlen(key) > strlen(sec)) {
				Entry e = {.key = key};
				bool odd = open || memchr(vs, '\n', vn) || memchr(vs, '\r', vn) || (vn && vs[vn - 1] == '\\');
				if (odd) { // would not survive being copied as it is
					Items it = {0};
					unescape(vs, vn, &it);
					for (int j = 0; j < it.n; j++) {
						Esc x = {0};
						if (j) buf_puts(&e.v.text, ", ");
						for (const char *p = it.d[j].d, *q = p + it.d[j].n; p < q;) esc_unit(&x, utf8_next(&p, q), false);
						esc_end(&e.v.text, &x);
					}
					items_free(&it);
				} else buf_add(&e.v.text, vs, vn);
				if (!e.v.text.d) buf_add(&e.v.text, "", 0);
				put(out, e);
			} else free(key);
			free(k);
		}
		i = end;
	}
	free(sec);
}
static char* follow(const char* path) { // where a symlink leads, even when nothing is there yet
	char* p = xstrdup(path);
	for (int i = 0; i < 40; i++) {
		char b[PATH_MAX];
		ssize_t n = readlink(p, b, sizeof b - 1);
		if (n <= 0) return p;
		b[n] = 0;
		char *d = path_dir(p), *q = b[0] == '/' ? xstrdup(b) : path_join(d, b);
		free(d);
		free(p);
		p = q;
	}
	free(p);
	return NULL;
}
static void complain(Store* s, const char* what, int e) {
	if (s->warned == e) return;
	s->warned = e;
	warn("Settings: cannot %s %s: %s", what, s->path, strerror(e));
}
// Takes in what others wrote since the last time; our unwritten changes stay on top.
static void refresh(Store* s) {
	struct stat st;
	int fd = open(s->path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY), e = 0;
	if (fd < 0 && (errno == ENOENT || errno == ENOTDIR)) {
		memset(&st, 0, sizeof st);
		if (!s->seen.st_ino) {
			s->blocked = false;
			return;
		}
	} else if (fd < 0 || fstat(fd, &st) < 0) e = errno;
	else if (!S_ISREG(st.st_mode)) e = EINVAL;
	else if (st.st_size > MAX_FILE) e = EFBIG;
	else if (st.st_ino == s->seen.st_ino && st.st_dev == s->seen.st_dev && st.st_size == s->seen.st_size && !memcmp(&st.st_mtim, &s->seen.st_mtim, sizeof st.st_mtim)) {
		close(fd);
		s->blocked = false;
		return;
	}
	Buf b = {0};
	while (!e && fd >= 0) {
		char t[16384];
		ssize_t n = read(fd, t, sizeof t);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) e = errno;
		if (n <= 0) break;
		buf_add(&b, t, (size_t) n);
		if (b.n > MAX_FILE) e = EFBIG;
	}
	if (fd >= 0) close(fd);
	s->blocked = e != 0;
	if (e) complain(s, "read", e);
	else {
		Entries old = s->e;
		s->e = (Entries) {0};
		if (b.n) parse(&s->e, b.d, b.n);
		for (int i = 0; i < old.n; i++) {
			if (!old.d[i].dirty) continue;
			put(&s->e, old.d[i]);
			old.d[i] = (Entry) {0};
		}
		entries_free(&old);
		s->seen = st;
	}
	buf_free(&b);
}
static int write_out(const char* path, const Buf* b, struct stat* seen) { // 0 or an errno
	char* dst = follow(path);
	if (!dst) return ELOOP;
	struct stat st;
	bool had = stat(dst, &st) == 0;
	int e = had && !S_ISREG(st.st_mode) ? EINVAL : had && access(dst, W_OK) ? errno : 0;
	char *dir = path_dir(dst), *tmp = xasprintf("%s.XXXXXX", dst);
	if (!e && !is_dir(dir)) mkdirs(dir, 0700);
	int fd = e ? -1 : mkostemp(tmp, O_CLOEXEC); // 0600
	if (!e && fd < 0) e = errno;
	if (fd >= 0) {
		for (size_t i = 0; i < b->n && !e;) {
			ssize_t n = write(fd, b->d + i, b->n - i);
			if (n >= 0) i += (size_t) n;
			else if (errno != EINTR) e = errno;
		}
		if (!e && had && fchmod(fd, st.st_mode & 0777)) e = errno;
		if (!e && (fsync(fd) || fstat(fd, seen))) e = errno;
		if (close(fd) && !e) e = errno;
		if (!e && rename(tmp, dst)) e = errno;
		if (e) unlink(tmp);
		else if ((fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) >= 0) fsync(fd), close(fd);
	}
	free(tmp);
	free(dir);
	free(dst);
	return e;
}
static void flush(Store* s) {
	if (!s->dirty) return;
	refresh(s);
	if (s->blocked) return;
	Buf b = {0};
	const char* cur = NULL;
	size_t cn = 0;
	for (int i = 0; i < s->e.n; i++) {
		const Entry* e = &s->e.d[i];
		const char* sl = strchr(e->key, '/');
		size_t n = sl ? (size_t) (sl - e->key) : 0;
		if (!cur || n != cn || memcmp(cur, e->key, n)) {
			if (cur) buf_putc(&b, '\n');
			cur = e->key;
			cn = n;
			buf_putc(&b, '[');
			if (!n) buf_puts(&b, "General");
			else if (n == 7 && !strncasecmp(cur, "general", 7)) buf_puts(&b, "%General"); // the only spelling there is for it
			else key_escape(&b, cur, n);
			buf_puts(&b, "]\n");
		}
		const char* rest = sl ? sl + 1 : e->key;
		key_escape(&b, rest, strlen(rest));
		buf_putc(&b, '=');
		buf_add(&b, e->v.text.d, e->v.text.n);
		buf_putc(&b, '\n');
	}
	int e = b.n > MAX_FILE ? EFBIG : write_out(s->path, &b, &s->seen);
	buf_free(&b);
	if (e) return complain(s, "write", e); // kept, and tried again with the next change
	s->warned = 0;
	s->dirty = false;
	for (int i = 0; i < s->e.n; i++) s->e.d[i].dirty = false;
}
static void on_flush(void* ud) { flush(ud); }
static void store_put(Store* s, const char* key, Value v) { // takes v
	bool hit;
	int i = find(&s->e, key, &hit);
	bool same = hit && s->e.d[i].v.text.n == v.text.n && !memcmp(s->e.d[i].v.text.d, v.text.d, v.text.n);
	if (hit) {
		value_free(&s->e.d[i].v);
		s->e.d[i].v = v;
	} else vec_ins(&s->e, i, ((Entry) {.key = xstrdup(key), .v = v}));
	if (same) return;
	s->e.d[i].dirty = s->dirty = true;
	if (!timer_active(&s->t)) timer_start(&s->t, FLUSH_DELAY, 0, on_flush, s);
}
static void at_exit(void);
static pid_t owner;
static Store* store_open(char* path) { // takes path
	Store* s = stores;
	while (s && strcmp(s->path, path)) s = s->next;
	if (s) free(path);
	else {
		if (!owner) atexit(at_exit);
		owner = getpid();
		s = xcalloc(1, sizeof *s);
		s->path = path;
		s->next = stores;
		stores = s;
	}
	s->refs++;
	refresh(s);
	return s;
}
static void store_close(Store* s) {
	if (--s->refs) return;
	flush(s);
	timer_stop(&s->t);
	for (Store** p = &stores; *p; p = &(*p)->next)
		if (*p == s) {
			*p = s->next;
			break;
		}
	entries_free(&s->e);
	free(s->path);
	free(s);
}

// ---- Settings ----------------------------------------------------------------------------
enum { SE_CATEGORY, SE_LOCATION, SE_NSLOTS };
typedef struct Settings Settings;
typedef struct { Settings* s; const char* name; int slot; bool pending; Value v; } Prop;
struct Settings {
	QObj o;
	Store* st;
	char* pre;       // the normalized category
	Prop* props;     // what the document declared
	int nprops;
	Tmr t;
	Settings* next;
};
static Settings* all;

static void save(Settings* s) { // declared properties → shared store
	timer_stop(&s->t);
	for (int i = 0; i < s->nprops && s->st; i++) {
		Prop* p = &s->props[i];
		if (!p->pending) continue;
		p->pending = false;
		char* k = key_norm(s->pre, p->name);
		store_put(s->st, k, p->v);
		p->v = (Value) {0};
		free(k);
	}
}
static void on_save(void* ud) { save(ud); }
static void at_exit(void) { // exit() with objects still alive; the JS engine may be gone
	if (getpid() != owner) return;
	for (Settings* s = all; s; s = s->next) save(s);
	for (Store* s = stores; s; s = s->next) flush(s);
}
static bool prop_target(Prop* p, Target* t) {
	*t = (Target) {.o = &p->s->o};
	return target_path(t, p->name) && target_settle(t) && t->m && t->m->k == K_PROP && obj_alive(t->o);
}
static const char* decl_name(const Target* t) {
	const SlotInfo* si = slot_info(t->o, t->m->idx);
	return si->decl && si->decl->type ? si->decl->type : "var";
}
static void capture(Prop* p) {
	Target t;
	Value v;
	if (!prop_target(p, &t)) return;
	VType ty = slot_type(t.o, t.m->idx);
	if (ty == T_OBJ || ty == T_LIST || ty == T_ANCHOR) return;
	const SlotInfo* si = slot_info(t.o, t.m->idx);
	JSValue j = target_read(&t);
	bool ok = value_make(&v, j, ty == T_URL ? AS_URL : ty == T_REAL ? AS_REAL : si->js_list && strstr(decl_name(&t), "string") ? AS_STRINGS : AS_PLAIN);
	JS_FreeValue(js, j);
	if (!ok) return;
	value_free(&p->v);
	p->v = v;
	p->pending = true;
	timer_start(&p->s->t, STORE_DELAY, 0, on_save, p->s);
}
static void on_change(void* ud, QObj* o, int argc, JSValueConst* argv) {
	Prop* p = ud;
	if (p->s->st) capture(p);
}
static bool num_of(JSValueConst v, double* d) { // a number or a string that is one
	if (JS_IsNumber(v) || JS_IsBool(v)) return *d = JS_IsBool(v) ? JS_ToBool(js, v) > 0 : js_num(v), true;
	if (!JS_IsString(v)) return false;
	char *s = js_cstr(v), *e;
	*d = strtod(s, &e);
	bool ok = e != s && !strpbrk(s, "xXpP");
	while (blank(*e)) e++;
	ok &= !*e;
	free(s);
	return ok;
}
static bool elem_fit(JSValueConst v, const char* t, JSValue* out) { // elements of list<T>
	double d;
	if (strstr(t, "string")) return *out = JS_ToString(js, v), !JS_IsException(*out);
	if (strstr(t, "bool")) {
		char* s = js_cstr(v);
		*out = JS_NewBool(js, *s && strcmp(s, "0") && strcasecmp(s, "false"));
		free(s);
		return true;
	}
	if (strstr(t, "int") || strstr(t, "real") || strstr(t, "double")) return num_of(v, &d) && (*out = JS_NewNumber(js, d), true);
	*out = JS_DupValue(js, v);
	return true;
}
enum { V_UNDEF, V_NIL, V_SCALAR, V_STRING, V_ARRAY, V_MAP, V_DATE, V_COLOR, V_STRUCT };
static int kind_of(JSValueConst v) {
	if (JS_IsUndefined(v)) return V_UNDEF;
	if (JS_IsNull(v)) return V_NIL;
	if (JS_IsString(v)) return V_STRING;
	if (!JS_IsObject(v)) return V_SCALAR;
	if (JS_IsArray(v)) return V_ARRAY;
	if (JS_IsDate(v)) return V_DATE;
	if (JS_GetClassID(v) == cls_color) return V_COLOR;
	int k = struct_kind(v);
	return k < 0 ? V_MAP : V_STRUCT + k;
}
// What QVariant would convert to the property's type. False: the property keeps its default.
static bool fit(const Target* t, JSValueConst v, JSValue* out) {
	const SlotInfo* si = slot_info(t->o, t->m->idx);
	int k = kind_of(v);
	double d;
	uint32_t c;
	bool ok = false;
	if (k <= V_NIL) return false;
	*out = JS_UNDEFINED;
	switch (si->t) {
	case T_BOOL:
		if (k != V_SCALAR && k != V_STRING) return false;
		return elem_fit(v, "bool", out);
	case T_INT:
		if (!num_of(v, &d) || !(d >= INT_MIN && d <= INT_MAX) || (k == V_STRING && d != floor(d))) return false;
		return *out = JS_NewInt32(js, (int) round(d)), true;
	case T_REAL: return num_of(v, &d) && (*out = JS_NewFloat64(js, d), true);
	case T_STR: case T_URL: return (k == V_SCALAR || k == V_STRING) && elem_fit(v, "string", out);
	case T_COLOR: return (k == V_COLOR || k == V_STRING) && js_to_color(v, &c) && (*out = JS_DupValue(js, v), true);
	case T_VAR: break;
	default: return false;
	}
	const char* ty = decl_name(t);
	if (si->js_list) {
		if (k != V_ARRAY && k != V_STRING && k != V_SCALAR) return false;
		*out = js_array();
		ok = true;
		for (int i = 0, n = k == V_ARRAY ? js_len(v) : 1; i < n && ok; i++) {
			JSValue x = k == V_ARRAY ? js_at(v, i) : JS_DupValue(js, v), y;
			if ((ok = elem_fit(x, ty, &y))) js_push(*out, y);
			JS_FreeValue(js, x);
		}
		if (!ok) JS_FreeValue(js, *out);
		return ok;
	}
	if (!strcmp(ty, "var") || !strcmp(ty, "variant")) {
		JSValue old = target_read(t);
		int o = kind_of(old);
		JS_FreeValue(js, old);
		bool plain = k == V_STRING || k == V_SCALAR;
		ok = o == V_UNDEF || o == k || (o == V_SCALAR && k == V_STRING) || (o == V_STRING && (plain || k == V_ARRAY || k == V_DATE || k == V_COLOR)) || (o == V_ARRAY && k == V_STRING);
	} else if (!strcmp(ty, "date")) {
		if (k == V_STRING) {
			JSValue g = JS_GetGlobalObject(js), D = js_prop(g, "Date");
			*out = JS_CallConstructor(js, D, 1, &v);
			JS_FreeValue(js, D);
			JS_FreeValue(js, g);
			if (JS_IsException(*out)) return JS_FreeValue(js, JS_GetException(js)), false;
			if (!isnan(date_num(*out))) return true;
			JS_FreeValue(js, *out);
			return false;
		}
		ok = k == V_DATE;
	} else {
		ok = k == V_MAP;
		for (int i = 0; i < LEN(structs); i++)
			if (!strcmp(ty, structs[i].ctor)) ok = k == V_STRUCT + i;
	}
	if (ok) *out = JS_DupValue(js, v);
	return ok;
}
static void load(Settings* s) {
	QObj* o = obj_ref(&s->o);
	Store* st = s->st;
	for (int i = 0; i < s->nprops; i++) {
		Prop* p = &s->props[i];
		Target t;
		if (!prop_target(p, &t)) continue;
		char* k = key_norm(s->pre, p->name);
		bool hit;
		int at = find(&st->e, k, &hit);
		free(k);
		if (!hit) {
			capture(p);
			continue;
		}
		JSValue v = value_js(&st->e.d[at].v), x;
		if (fit(&t, v, &x)) {
			JSValue old = target_read(&t);
			Value a, b;
			bool ha = value_make(&a, old, 0), hb = value_make(&b, x, 0);
			if (!ha || !hb || a.text.n != b.text.n || memcmp(a.text.d, b.text.d, a.text.n)) set_slot_js(t.o, t.m->idx, x, true);
			if (ha) value_free(&a);
			if (hb) value_free(&b);
			JS_FreeValue(js, old);
			JS_FreeValue(js, x);
		}
		JS_FreeValue(js, v);
		if (!obj_alive(o) || s->st != st) break; // a handler destroyed or moved it
	}
	obj_unref(o);
}
static char* file_of(Settings* s) {
	const char* loc = str_c(s->o.v[SE_LOCATION].s);
	char *p = *loc ? url_to_path(loc) : NULL, *n = NULL;
	if (p && *p == '/') n = path_norm(p);
	else if (*loc && s->o.v[SE_LOCATION].t == T_STR) { // Qt.labs.settings: a path from the working directory
		char* cwd = getcwd(NULL, 0);
		char* q = path_join(cwd ? cwd : "/", loc);
		n = path_norm(q);
		free(q);
		free(cwd);
	}
	if (!n) { // no organization is set, only the application's name
		char* c = xdg_dir("XDG_CONFIG_HOME", ".config");
		n = path_join(c, "Unknown Organization/quickshell.conf");
		free(c);
	}
	free(p);
	return n;
}
static void attach(Settings* s) {
	free(s->pre);
	s->pre = key_norm(NULL, str_c(s->o.v[SE_CATEGORY].s));
	Store* old = s->st;
	s->st = store_open(file_of(s));
	if (old) store_close(old);
}
static void moved(QObj* o, int slot) {
	Settings* s = (Settings*) o;
	if (!s->st) return;
	save(s); // where it was until now
	attach(s);
	load(s);
}
static void se_complete(QObj* o) {
	Settings* s = (Settings*) o;
	int from = o->type->nslots, n = o->shape->slots.n - from;
	s->props = xcalloc((size_t) MAX(n, 1), sizeof *s->props);
	for (int i = from; i < from + n; i++)
		if (slot_info(o, i)->cname) s->props[s->nprops++] = (Prop) {.s = s, .name = slot_info(o, i)->cname, .slot = i};
	attach(s);
	load(s);
	if (!obj_alive(o)) return;
	for (int i = 0; i < s->nprops; i++) obj_connect(o, s->props[i].slot, on_change, &s->props[i]);
}
static void se_init(QObj* o) {
	((Settings*) o)->next = all;
	all = (Settings*) o;
}
static void se_destroy(QObj* o) {
	Settings* s = (Settings*) o;
	save(s);
	for (Settings** p = &all; *p; p = &(*p)->next)
		if (*p == s) {
			*p = s->next;
			break;
		}
	for (int i = 0; i < s->nprops; i++) {
		Target t = {0};
		if (prop_target(&s->props[i], &t)) obj_disconnect(t.o, t.m->idx, on_change, &s->props[i]);
		value_free(&s->props[i].v);
	}
	free(s->props);
	s->props = NULL;
	s->nprops = 0;
	if (s->st) store_close(s->st);
	s->st = NULL;
	free(s->pre);
	s->pre = NULL;
}
static char* arg_key(Settings* s, JSValueConst v, const char* fn) { // NULL: empty
	char *a = js_cstr(v), *k = key_norm(s->pre, a);
	bool none = !a[strspn(a, "/")];
	free(a);
	if (!none) return k;
	warn("Settings.%s: empty key", fn);
	free(k);
	return NULL;
}
static JSValue se_value(QObj* o, int argc, JSValueConst* argv) {
	Settings* s = (Settings*) o;
	if (!s->st) attach(s);
	char* k = arg_key(s, ARG(0), "value");
	bool hit = false;
	int i = k ? find(&s->st->e, k, &hit) : 0;
	free(k);
	return hit ? value_js(&s->st->e.d[i].v) : k ? JS_DupValue(js, ARG(1)) : JS_UNDEFINED;
}
static JSValue se_set(QObj* o, int argc, JSValueConst* argv) {
	Settings* s = (Settings*) o;
	if (!s->st) attach(s);
	char* k = arg_key(s, ARG(0), "setValue");
	Value v;
	if (k && value_make(&v, ARG(1), AS_PLAIN)) store_put(s->st, k, v);
	else if (k) warn("Settings.setValue: the value of \"%s\" cannot be stored", k);
	free(k);
	return JS_UNDEFINED;
}
static JSValue se_sync(QObj* o, int argc, JSValueConst* argv) {
	Settings* s = (Settings*) o;
	if (!s->st) attach(s);
	timer_stop(&s->st->t);
	if (s->st->dirty) flush(s->st);
	else refresh(s->st);
	return JS_UNDEFINED;
}
static const PropDef se_props[] = {{SE_CATEGORY, "category", T_STR, .changed = moved}, {SE_LOCATION, "location", T_URL, .changed = moved}};
static const PropDef lab_props[] = {{SE_CATEGORY, "category", T_STR, .changed = moved}, {SE_LOCATION, "fileName", T_STR, .changed = moved}};
static const MethodDef se_methods[] = {{"value", se_value, 2}, {"setValue", se_set, 2}, {"sync", se_sync, 0}};
#define SETTINGS(mod, pr) {.name = "Settings", .module = mod, .size = sizeof(Settings), .nslots = SE_NSLOTS, PROPS(pr), METHODS(se_methods), .init = se_init, .complete = se_complete, .destroy = se_destroy}
static TypeDef t_settings = SETTINGS("QtCore", se_props), t_lab_settings = SETTINGS("Qt.labs.settings", lab_props);

// ---- StandardPaths -----------------------------------------------------------------------
enum { APP = 1, LIST_FONTS = 2 };
static const struct { const char *name, *title, *env, *home, *sub, *user, *dirs, *dirs_def; int fl; } locs[] = {
    {"DesktopLocation", "Desktop", NULL, "Desktop", .user = "DESKTOP"},
    {"DocumentsLocation", "Documents", NULL, "Documents", .user = "DOCUMENTS"},
    {"FontsLocation", "Fonts", "XDG_DATA_HOME", ".local/share", "fonts", NULL, "XDG_DATA_DIRS", "/usr/local/share:/usr/share", LIST_FONTS},
    {"ApplicationsLocation", "Applications", "XDG_DATA_HOME", ".local/share", "applications", NULL, "XDG_DATA_DIRS", "/usr/local/share:/usr/share"},
    {"MusicLocation", "Music", NULL, "Music", .user = "MUSIC"},
    {"MoviesLocation", "Movies", NULL, "Videos", .user = "VIDEOS"},
    {"PicturesLocation", "Pictures", NULL, "Pictures", .user = "PICTURES"},
    {"TempLocation", "Temporary Directory"},
    {"HomeLocation", "Home", NULL, ""},
    {"AppLocalDataLocation", "Application Data", "XDG_DATA_HOME", ".local/share", NULL, NULL, "XDG_DATA_DIRS", "/usr/local/share:/usr/share", APP},
    {"CacheLocation", "Cache", "XDG_CACHE_HOME", ".cache", .fl = APP},
    {"GenericDataLocation", "Shared Data", "XDG_DATA_HOME", ".local/share", NULL, NULL, "XDG_DATA_DIRS", "/usr/local/share:/usr/share"},
    {"RuntimeLocation", "Runtime"},
    {"ConfigLocation", "Configuration", "XDG_CONFIG_HOME", ".config", NULL, NULL, "XDG_CONFIG_DIRS", "/etc/xdg"},
    {"DownloadLocation", "Downloads", NULL, "Downloads", .user = "DOWNLOAD"},
    {"GenericCacheLocation", "Shared Cache", "XDG_CACHE_HOME", ".cache"},
    {"GenericConfigLocation", "Shared Configuration", "XDG_CONFIG_HOME", ".config", NULL, NULL, "XDG_CONFIG_DIRS", "/etc/xdg"},
    {"AppDataLocation", "Application Configuration", "XDG_DATA_HOME", ".local/share", NULL, NULL, "XDG_DATA_DIRS", "/usr/local/share:/usr/share", APP}, // the title is Qt's
    {"AppConfigLocation", "Application Configuration", "XDG_CONFIG_HOME", ".config", NULL, NULL, "XDG_CONFIG_DIRS", "/etc/xdg", APP},
    {"PublicShareLocation", "Public", NULL, "Public", .user = "PUBLICSHARE"},
    {"TemplatesLocation", "Templates", NULL, "Templates", .user = "TEMPLATES"},
    {"StateLocation", "State", "XDG_STATE_HOME", ".local/state", .fl = APP},
    {"GenericStateLocation", "Shared State", "XDG_STATE_HOME", ".local/state"}};
enum { L_TEMP = 7, L_RUNTIME = 12 };
static char* user_dir(const char* which) { // from user-dirs.dirs; NULL when it says nothing
	char *c = xdg_dir("XDG_CONFIG_HOME", ".config"), *f = path_join(c, "user-dirs.dirs"), *r = NULL, *save;
	char* d = read_regular(f, 1 << 20, NULL);
	char* pre = xasprintf("XDG_%s_DIR=", which);
	for (char* l = d ? strtok_r(d, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
		if (!starts_with(l, pre)) continue;
		char* v = l + strlen(pre);
		size_t n = strlen(v);
		if (n > 1 && *v == '"' && v[n - 1] == '"') v[n - 1] = 0, v++;
		char* p = starts_with(v, "$HOME") ? xasprintf("%s%s", home_dir(), v + 5) : *v == '/' ? xstrdup(v) : NULL;
		if (!p) continue;
		free(r);
		r = path_norm(p);
		free(p);
	}
	free(pre);
	free(d);
	free(f);
	free(c);
	return r;
}
static char* in_dir(int l, const char* base) {
	char *a = locs[l].sub ? path_join(base, locs[l].sub) : xstrdup(base), *b = locs[l].fl & APP ? path_join(a, "quickshell") : xstrdup(a);
	free(a);
	return b;
}
static char* writable(int l) { // NULL: no such location
	if (l < 0 || l >= LEN(locs)) return NULL;
	if (l == L_TEMP) return path_norm(getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (l == L_RUNTIME) return runtime_dir();
	char* u = locs[l].user ? user_dir(locs[l].user) : NULL;
	if (u) return u;
	char *b = locs[l].env ? xdg_dir(locs[l].env, locs[l].home) : path_join(home_dir(), locs[l].home), *n = path_norm(b), *r = in_dir(l, n);
	free(n);
	free(b);
	return r;
}
typedef Vec(char*) Paths;
static Paths standard(int l) {
	Paths v = {0};
	char* w = writable(l);
	if (!w) return v;
	vec_push(&v, w);
	if (locs[l].fl & LIST_FONTS) vec_push(&v, path_join(home_dir(), ".fonts"));
	if (!locs[l].dirs) return v;
	const char* e = getenv(locs[l].dirs);
	char *d = xstrdup(e && *e ? e : locs[l].dirs_def), *save;
	for (char* p = strtok_r(d, ":", &save); p; p = strtok_r(NULL, ":", &save)) {
		if (*p != '/') continue;
		char* n = path_norm(p);
		vec_push(&v, in_dir(l, n));
		free(n);
	}
	free(d);
	return v;
}
static JSValue url_js(char* path) { // takes it; NULL is the empty URL
	char* u = path ? to_url(path) : xstrdup("");
	JSValue r = js_str(u);
	free(u);
	free(path);
	return r;
}
static JSValue sp_writable(QObj* o, int argc, JSValueConst* argv) { return url_js(writable(js_int(ARG(0)))); }
static JSValue sp_standard(QObj* o, int argc, JSValueConst* argv) {
	Paths v = standard(js_int(ARG(0)));
	JSValue r = js_array();
	for (int i = 0; i < v.n; i++) js_push(r, url_js(v.d[i]));
	vec_free(&v);
	return r;
}
static JSValue located(int argc, JSValueConst* argv, bool every) {
	Paths v = standard(js_int(ARG(0)));
	char *f = js_cstr(ARG(1)), *one = NULL;
	bool dir = js_int(ARG(2)) == 1;
	JSValue r = every ? js_array() : JS_UNDEFINED;
	for (int i = 0; i < v.n; i++) {
		char* p = xasprintf("%s/%s", v.d[i], f);
		struct stat st;
		bool ok = !stat(p, &st) && S_ISDIR(st.st_mode) == dir;
		if (ok && every) js_push(r, url_js(p));
		else if (ok && !one) one = p;
		else free(p);
		free(v.d[i]);
	}
	vec_free(&v);
	free(f);
	return every ? r : url_js(one);
}
static JSValue sp_locate(QObj* o, int argc, JSValueConst* argv) { return located(argc, argv, false); }
static JSValue sp_locate_all(QObj* o, int argc, JSValueConst* argv) { return located(argc, argv, true); }
static bool runnable(const char* p) {
	struct stat st;
	return *p == '/' && !stat(p, &st) && S_ISREG(st.st_mode) && !access(p, X_OK);
}
static JSValue sp_exe(QObj* o, int argc, JSValueConst* argv) {
	char *n = js_cstr(ARG(0)), *r = NULL;
	Paths v = {0};
	if (JS_IsArray(ARG(1)) && js_len(ARG(1))) {
		for (int i = 0; i < js_len(ARG(1)); i++) {
			JSValue x = js_at(ARG(1), i);
			vec_push(&v, js_cstr(x));
			JS_FreeValue(js, x);
		}
	} else {
		char *e = xstrdup(getenv("PATH") ? getenv("PATH") : ""), *save;
		for (char* p = strtok_r(e, ":", &save); p; p = strtok_r(NULL, ":", &save)) vec_push(&v, xstrdup(p));
		free(e);
	}
	if (*n == '/') r = runnable(n) ? path_norm(n) : NULL;
	for (int i = 0; i < v.n; i++) {
		if (*n && *n != '/' && !r) {
			char *a = path_join(v.d[i], n), *p = path_norm(a);
			free(a);
			if (runnable(p)) r = p;
			else free(p);
		}
		free(v.d[i]);
	}
	vec_free(&v);
	free(n);
	return url_js(r);
}
static JSValue sp_name(QObj* o, int argc, JSValueConst* argv) {
	int l = js_int(ARG(0));
	return js_str(l >= 0 && l < LEN(locs) ? locs[l].title : "");
}
static const MethodDef sp_methods[] = {{"writableLocation", sp_writable, 1}, {"standardLocations", sp_standard, 1}, {"locate", sp_locate, 3}, {"locateAll", sp_locate_all, 3}, {"findExecutable", sp_exe, 2}, {"displayName", sp_name, 1}};
static EnumDef sp_enums[LEN(locs) + 2] = {{"LocateFile", 0}, {"LocateDirectory", 1}};
// ---- SystemInformation --------------------------------------------------------------------
enum { SY_WORD, SY_ORDER, SY_BARCH, SY_ARCH, SY_ABI, SY_KERNEL, SY_KVER, SY_PRODUCT, SY_PVER, SY_PRETTY, SY_HOST, SY_MACHINE, SY_BOOT, SY_NSLOTS };
static void first_line(QObj* o, int slot, const char* path) {
	size_t n = 0;
	char* s = read_file(path, &n);
	if (s) s[strcspn(s, "\r\n")] = 0;
	slot_store(o, slot, v_str(str_new(s ? s : "")));
	free(s);
}
static void os_release(QObj* o, int slot, const char* key, const char* def) { // KEY=value or KEY="value"
	size_t n = 0, k = strlen(key);
	char *s = read_file("/etc/os-release", &n), *found = NULL;
	if (!s) s = read_file("/usr/lib/os-release", &n);
	for (char *save, *l = s ? strtok_r(s, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save))
		if (!strncmp(l, key, k) && l[k] == '=') {
			found = l + k + 1;
			size_t m = strlen(found);
			if (m > 1 && (*found == '"' || *found == '\'') && found[m - 1] == *found) found[m - 1] = 0, found++;
			break;
		}
	slot_store(o, slot, v_str(str_new(found && *found ? found : def)));
	free(s);
}
static void sy_read(QObj* o, int slot) {
	struct utsname u;
	if (uname(&u)) memset(&u, 0, sizeof u);
	switch (slot) {
	case SY_ARCH: slot_store(o, slot, v_str(str_new(u.machine))); break;
	case SY_KVER: slot_store(o, slot, v_str(str_new(u.release))); break;
	case SY_HOST: slot_store(o, slot, v_str(str_new(u.nodename))); break;
	case SY_PRODUCT: os_release(o, slot, "ID", "unknown"); break;
	case SY_PVER: os_release(o, slot, "VERSION_ID", "unknown"); break;
	case SY_PRETTY: os_release(o, slot, "PRETTY_NAME", "Linux"); break;
	case SY_MACHINE: first_line(o, slot, "/etc/machine-id"); break;
	case SY_BOOT: first_line(o, slot, "/proc/sys/kernel/random/boot_id"); break;
	}
}
#if defined __x86_64__
#define ARCH "x86_64"
#elif defined __aarch64__
#define ARCH "arm64"
#elif defined __riscv
#define ARCH "riscv64"
#elif defined __i386__
#define ARCH "i386"
#else
#define ARCH "unknown"
#endif
#define SY(slot, name) {slot, name, T_STR, PF_RO, .refresh = sy_read}
static const PropDef sy_props[] = {{SY_WORD, "wordSize", T_INT, PF_RO, .def = sizeof(void*) * 8}, {SY_ORDER, "byteOrder", T_INT, PF_RO, .def = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__},
    {SY_BARCH, "buildCpuArchitecture", T_STR, PF_RO, .sdef = ARCH}, SY(SY_ARCH, "currentCpuArchitecture"),
    {SY_ABI, "buildAbi", T_STR, PF_RO, .sdef = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ ? (sizeof(void*) == 8 ? ARCH "-little_endian-lp64" : ARCH "-little_endian-ilp32") : ARCH "-big_endian"},
    {SY_KERNEL, "kernelType", T_STR, PF_RO, .sdef = "linux"}, SY(SY_KVER, "kernelVersion"), SY(SY_PRODUCT, "productType"), SY(SY_PVER, "productVersion"), SY(SY_PRETTY, "prettyProductName"), SY(SY_HOST, "machineHostName"),
    SY(SY_MACHINE, "machineUniqueId"), SY(SY_BOOT, "bootUniqueId")};
static const EnumDef sy_enums[] = {{"Big", 0}, {"Little", 1}};
static TypeDef t_sysinfo = {.name = "SystemInformation", .module = "QtCore", .size = sizeof(QObj), .nslots = SY_NSLOTS, PROPS(sy_props), ENUMS(sy_enums), .fl = TF_SINGLETON};

#define PATHS(mod) {.name = "StandardPaths", .module = mod, .size = sizeof(QObj), METHODS(sp_methods), ENUMS(sp_enums), .fl = TF_SINGLETON}
static TypeDef t_paths = PATHS("QtCore"), t_lab_paths = PATHS("Qt.labs.platform");

void reg_qtcore_settings(void);
void reg_qtcore_settings(void) {
	for (int i = 0; i < LEN(locs); i++) sp_enums[i + 2] = (EnumDef) {locs[i].name, i};
	TypeDef* t[] = {&t_settings, &t_lab_settings, &t_paths, &t_lab_paths};
	type_register(&t_sysinfo);
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
