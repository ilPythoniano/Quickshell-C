// base: strings, vectors, logging, paths. No dependencies beyond libc.
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LEN(a) ((int) (sizeof(a) / sizeof((a)[0])))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define container_of(p, T, m) ((T*) ((char*) (p) - offsetof(T, m)))
#define PRINTF(a, b) __attribute__((format(printf, a, b)))

void* xmalloc(size_t n);
void* xcalloc(size_t n, size_t sz);
void* xrealloc(void* p, size_t n);
char* xstrdup(const char* s);
char* xstrndup(const char* s, size_t n);
char* xasprintf(const char* fmt, ...) PRINTF(1, 2);

// Growable array: Vec(T) v = {0}; vec_push(&v, x); v.d[i]; v.n
#define Vec(...) struct { __VA_ARGS__* d; int n, cap; }
#define vec_grow(v, extra) \
	do { \
		if ((v)->n + (extra) > (v)->cap) { \
			(v)->cap = MAX((v)->n + (extra), (v)->cap ? (v)->cap * 2 : 4); \
			(v)->d = xrealloc((v)->d, (size_t) (v)->cap * sizeof(*(v)->d)); \
		} \
	} while (0)
#define vec_push(v, x) do { vec_grow(v, 1); (v)->d[(v)->n++] = (x); } while (0)
#define vec_del(v, i) \
	do { \
		int _i = (i); \
		memmove(&(v)->d[_i], &(v)->d[_i + 1], (size_t) ((v)->n - _i - 1) * sizeof(*(v)->d)); \
		(v)->n--; \
	} while (0)
#define vec_ins(v, i, x) \
	do { \
		int _i = (i); \
		vec_grow(v, 1); \
		memmove(&(v)->d[_i + 1], &(v)->d[_i], (size_t) ((v)->n - _i) * sizeof(*(v)->d)); \
		(v)->d[_i] = (x); \
		(v)->n++; \
	} while (0)
#define vec_free(v) do { free((v)->d); (v)->d = NULL; (v)->n = (v)->cap = 0; } while (0)

// Refcounted immutable string. NULL is the empty string.
typedef struct Str { int refs; int len; char s[]; } Str;
Str* str_new(const char* s);
Str* str_newn(const char* s, size_t n);
Str* str_ref(Str* s);
void str_unref(Str* s);
static inline const char* str_c(const Str* s) { return s ? s->s : ""; }
static inline int str_len(const Str* s) { return s ? s->len : 0; }
bool str_eq(const Str* a, const Str* b);

// Byte buffer / string builder; always NUL-terminated once written to.
typedef struct { char* d; size_t n, cap; } Buf;
void buf_add(Buf* b, const void* p, size_t n);
void buf_puts(Buf* b, const char* s);
void buf_putc(Buf* b, char c);
void buf_printf(Buf* b, const char* fmt, ...) PRINTF(2, 3);
void buf_free(Buf* b);
void buf_json_str(Buf* b, const char* s);

typedef enum { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR } LogLevel;
extern LogLevel log_level;
extern bool log_color, log_times;
// Decides whether a message is shown; NULL: by level.
extern bool (*log_filter)(LogLevel lvl, const char* cat);
extern FILE* log_out;  // terminal output; NULL: stderr
extern FILE* log_file; // persistent copy for `qs log`; may be NULL
void log_msg(LogLevel lvl, const char* cat, const char* fmt, ...) PRINTF(3, 4);
void log_raw(LogLevel lvl, const char* cat, const char* msg);
#define dbg(...) do { if (log_level <= LOG_DEBUG) log_msg(LOG_DEBUG, NULL, __VA_ARGS__); } while (0)
#define info(...) log_msg(LOG_INFO, NULL, __VA_ARGS__)
#define warn(...) log_msg(LOG_WARN, NULL, __VA_ARGS__)
#define err(...) log_msg(LOG_ERROR, NULL, __VA_ARGS__)

double now_ms(void);     // monotonic
double wall_ms(void);    // realtime since epoch
bool starts_with(const char* s, const char* prefix);
bool ends_with(const char* s, const char* suffix);
char* read_file(const char* path, size_t* len); // NULL on error (errno set); capped at 256 MiB
char* read_regular(const char* path, size_t max, size_t* len); // likewise, but never blocks: a FIFO or a device is an error
int write_file(const char* path, const void* data, size_t len, bool atomic); // 0 or -errno
bool file_exists(const char* path);
bool is_dir(const char* path);
int mkdirs(const char* path, unsigned mode);
char* path_join(const char* a, const char* b);
char* path_dir(const char* path);
const char* path_base(const char* path);
char* path_norm(const char* path); // collapse //, ., ..
const char* home_dir(void);
char* xdg_dir(const char* var, const char* fallback_rel_home);
char* runtime_dir(void);
char* url_decode(const char* s);
char* url_encode_path(const char* s);
char* url_to_path(const char* url); // file://x or /x → path; NULL otherwise
uint32_t utf8_next(const char** p, const char* end); // 0xFFFD on malformed input
int utf8_put(char* out, uint32_t cp);
int utf8_fwd(const char* s, int len, int i);
void md5_hex(const void* data, size_t len, char out[33]);
