// auth: what the Pam, Greetd and Polkit modules share. Implemented in qs_auth.c.
#pragma once
#include "engine.h"

enum { AUTH_TEXT_MAX = 16 << 10, AUTH_SECRET_UNITS = 16 << 10, AUTH_SECRET_MAX = AUTH_SECRET_UNITS * 3 };
// malloc'd copy of untrusted text: at most `cap` bytes of valid UTF-8, without NUL.
char* auth_text(const char* s, size_t n, size_t cap);
// UTF-8 bytes of a JS string, NUL-terminated, with no other copy made on the way. NULL when longer than
// AUTH_SECRET_UNITS. Release with auth_wipe.
char* auth_secret(JSValueConst v, size_t* n);
void auth_wipe(void* p, size_t n); // zeroes and frees
// Backend update: stores and notifies without going through the setter meant for QML.
void auth_update(QObj* o, int slot, Val v);
static inline void auth_update_str(QObj* o, int slot, const char* s) { auth_update(o, slot, v_str(str_new(s))); }

void reg_pam(void);
void reg_greetd(void);
void reg_polkit(void);

// Only test programs define this. It is a hidden weak symbol, so in a normal build the address is a link
// time NULL and nothing loaded later can provide it.
typedef struct {
	const char *pam_lib, *helper_socket, *helper_bin, *session;
} AuthTest;
extern const AuthTest auth_test __attribute__((weak, visibility("hidden")));
#define AUTH_PARAM(field, normal) (&auth_test ? auth_test.field : (normal))
