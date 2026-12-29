// qs_auth: helpers and registration for Quickshell.Services.Pam, .Greetd and .Polkit.
#include "auth.h"
#include "modules.h"

char* auth_text(const char* s, size_t n, size_t cap) {
	Buf b = {0};
	for (const char *p = s, *end = s + n; p < end;) {
		char u[8];
		uint32_t c = utf8_next(&p, end);
		if (!c) continue;
		int k = utf8_put(u, c);
		if (b.n + (size_t) k > cap) break;
		buf_add(&b, u, (size_t) k);
	}
	return b.d ? b.d : xstrdup("");
}

char* auth_secret(JSValueConst v, size_t* n) {
	JSValue s = JS_ToString(js, v);
	if (JS_IsException(s)) {
		JS_FreeValue(js, JS_GetException(js));
		return NULL;
	}
	// JS_ToCString may leave a converted copy on the heap, so read the string unit by unit.
	// js_prop reads objects only.
	JSValue len = JS_GetPropertyStr(js, s, "length"), at = JS_GetPropertyStr(js, s, "charCodeAt");
	int units = js_int(len);
	char* out = NULL;
	if (units >= 0 && units <= AUTH_SECRET_UNITS) {
		out = xmalloc((size_t) units * 3 + 8);
		size_t k = 0;
		uint32_t high = 0;
		for (int i = 0; i < units; i++) {
			JSValue idx = JS_NewInt32(js, i), r = JS_Call(js, at, s, 1, &idx);
			uint32_t c = (uint32_t) js_int(r);
			JS_FreeValue(js, r);
			if (high && c >= 0xDC00 && c < 0xE000) c = 0x10000 + ((high - 0xD800) << 10) + (c - 0xDC00);
			else if (high) k += (size_t) utf8_put(out + k, 0xFFFD);
			high = 0;
			if (c >= 0xD800 && c < 0xDC00) high = c;
			else k += (size_t) utf8_put(out + k, c >= 0xDC00 && c < 0xE000 ? 0xFFFD : c);
		}
		if (high) k += (size_t) utf8_put(out + k, 0xFFFD);
		out[k] = 0;
		*n = k;
	}
	JS_FreeValue(js, at);
	JS_FreeValue(js, len);
	JS_FreeValue(js, s);
	return out;
}
void auth_wipe(void* p, size_t n) {
	if (!p) return;
	explicit_bzero(p, n);
	free(p);
}
void auth_update(QObj* o, int slot, Val v) {
	if (!obj_alive(o) || val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(o, slot, v);
	slot_notify(o, slot);
}

#pragma weak reg_greetd // a test program may link only some of the modules
#pragma weak reg_polkit
void reg_auth(void) {
	reg_pam();
	if (reg_greetd) reg_greetd();
	if (reg_polkit) reg_polkit();
}
