#include "base.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void* chk(void* p) {
	if (!p) {
		fputs("quickshell: out of memory\n", stderr);
		abort();
	}
	return p;
}
void* xmalloc(size_t n) { return chk(malloc(n ? n : 1)); }
void* xcalloc(size_t n, size_t sz) { return chk(calloc(n ? n : 1, sz ? sz : 1)); }
void* xrealloc(void* p, size_t n) { return chk(realloc(p, n ? n : 1)); }
char* xstrdup(const char* s) { return chk(strdup(s ? s : "")); }
char* xstrndup(const char* s, size_t n) { return chk(strndup(s, n)); }
char* xasprintf(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char* s = NULL;
	if (vasprintf(&s, fmt, ap) < 0) s = NULL;
	va_end(ap);
	return chk(s);
}

Str* str_newn(const char* s, size_t n) {
	if (!n || n > INT_MAX - 64) return NULL;
	Str* r = xmalloc(sizeof(Str) + n + 1);
	r->refs = 1;
	r->len = (int) n;
	memcpy(r->s, s, n);
	r->s[n] = 0;
	return r;
}
Str* str_new(const char* s) { return s ? str_newn(s, strlen(s)) : NULL; }
Str* str_ref(Str* s) {
	if (s) s->refs++;
	return s;
}
void str_unref(Str* s) {
	if (s && --s->refs == 0) free(s);
}
bool str_eq(const Str* a, const Str* b) {
	if (a == b) return true;
	return str_len(a) == str_len(b) && !memcmp(str_c(a), str_c(b), (size_t) str_len(a));
}

static void buf_reserve(Buf* b, size_t extra) {
	if (b->n + extra + 1 <= b->cap) return;
	b->cap = MAX(b->n + extra + 1, b->cap ? b->cap * 2 : 64);
	b->d = xrealloc(b->d, b->cap);
}
void buf_add(Buf* b, const void* p, size_t n) {
	buf_reserve(b, n);
	if (n) memcpy(b->d + b->n, p, n);
	b->n += n;
	b->d[b->n] = 0;
}
void buf_puts(Buf* b, const char* s) { buf_add(b, s, strlen(s)); }
void buf_putc(Buf* b, char c) { buf_add(b, &c, 1); }
void buf_printf(Buf* b, const char* fmt, ...) {
	if (!fmt) return;
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n > 0) {
		buf_reserve(b, (size_t) n);
		vsnprintf(b->d + b->n, (size_t) n + 1, fmt, ap2);
		b->n += (size_t) n;
	}
	va_end(ap2);
}
void buf_free(Buf* b) {
	free(b->d);
	*b = (Buf) {0};
}
void buf_json_str(Buf* b, const char* s) {
	buf_putc(b, '"');
	for (const unsigned char* p = (const unsigned char*) s; *p; p++) {
		if (*p == '"' || *p == '\\') buf_printf(b, "\\%c", *p);
		else if (*p == '\n') buf_puts(b, "\\n");
		else if (*p == '\t') buf_puts(b, "\\t");
		else if (*p < 0x20) buf_printf(b, "\\u%04x", *p);
		else buf_putc(b, (char) *p);
	}
	buf_putc(b, '"');
}

LogLevel log_level = LOG_INFO;
bool log_color = true, log_times = false;
FILE* log_file;
FILE* log_out;
bool (*log_filter)(LogLevel lvl, const char* cat);

void log_raw(LogLevel lvl, const char* cat, const char* msg) {
	static const char* names[] = {"DEBUG", "INFO", "WARN", "ERROR"};
	static const char* cols[] = {"\033[34m", "\033[32m", "\033[33m", "\033[31m"};
	char ts[32] = "";
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S ", &tm);
	if (log_filter ? log_filter(lvl, cat) : lvl >= log_level || (cat && !strcmp(cat, "qml"))) { // console.log is always shown
		FILE* f = log_out ? log_out : stderr;
		if (log_times) fputs(ts, f);
		if (log_color) fprintf(f, "%s%5s\033[0m", cols[lvl], names[lvl]);
		else fprintf(f, "%5s", names[lvl]);
		if (cat) fprintf(f, " %s", cat);
		fprintf(f, ": %s\n", msg);
		fflush(f);
	}
	if (log_file) {
		fprintf(log_file, "%s%5s%s%s: %s\n", ts, names[lvl], cat ? " " : "", cat ? cat : "", msg);
		fflush(log_file);
		if (ftell(log_file) > 4 << 20) { // it usually lives in RAM
			rewind(log_file);
			if (!ftruncate(fileno(log_file), 0)) fputs("[earlier messages were dropped]\n", log_file);
		}
	}
}
void log_msg(LogLevel lvl, const char* cat, const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char* s = NULL;
	if (vasprintf(&s, fmt, ap) >= 0) {
		log_raw(lvl, cat, s);
		free(s);
	}
	va_end(ap);
}

static double clock_ms(clockid_t c) {
	struct timespec t;
	clock_gettime(c, &t);
	return (double) t.tv_sec * 1e3 + (double) t.tv_nsec / 1e6;
}
double now_ms(void) { return clock_ms(CLOCK_MONOTONIC); }
double wall_ms(void) { return clock_ms(CLOCK_REALTIME); }

bool starts_with(const char* s, const char* p) { return !strncmp(s, p, strlen(p)); }
bool ends_with(const char* s, const char* x) {
	size_t a = strlen(s), b = strlen(x);
	return a >= b && !strcmp(s + a - b, x);
}

static char* read_fd(int fd, size_t max, size_t* len) { // closes fd
	Buf b = {0};
	int e = 0;
	for (;;) {
		buf_reserve(&b, 65536);
		ssize_t r = read(fd, b.d + b.n, 65536);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) e = errno;
		if (r <= 0) break;
		b.n += (size_t) r;
		if (b.n > max) {
			e = EFBIG;
			break;
		}
	}
	close(fd);
	if (e) {
		buf_free(&b);
		errno = e;
		return NULL;
	}
	b.d[b.n] = 0;
	if (len) *len = b.n;
	return xrealloc(b.d, b.n + 1);
}
static char* open_read(const char* path, int flags, bool regular, size_t max, size_t* len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC | flags);
	if (fd < 0) return NULL;
	struct stat st;
	int e = fstat(fd, &st) ? errno : S_ISDIR(st.st_mode) ? EISDIR : regular && !S_ISREG(st.st_mode) ? EINVAL : regular && (size_t) st.st_size > max ? EFBIG : 0;
	if (!e) return read_fd(fd, max, len);
	close(fd);
	errno = e;
	return NULL;
}
char* read_file(const char* path, size_t* len) { return open_read(path, 0, false, 256u << 20, len); }
char* read_regular(const char* path, size_t max, size_t* len) { return open_read(path, O_NONBLOCK | O_NOCTTY, true, max, len); }

static int write_all(int fd, const char* p, size_t n) {
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -errno;
		}
		p += w;
		n -= (size_t) w;
	}
	return 0;
}
int write_file(const char* path, const void* data, size_t len, bool atomic) {
	if (!atomic) {
		int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
		if (fd < 0) return -errno;
		int r = write_all(fd, data, len);
		if (close(fd) < 0 && !r) r = -errno;
		return r;
	}
	// Replace the symlink's target, not the symlink: dotfiles are commonly symlinked.
	char* real = realpath(path, NULL);
	const char* dst = real ? real : path;
	mode_t mode = umask(077); // the only way to read it
	umask(mode);
	mode = 0666 & ~mode;
	struct stat st;
	if (stat(dst, &st) == 0) mode = st.st_mode & 0777;
	char* tmp = xasprintf("%s.XXXXXX", dst);
	int fd = mkostemp(tmp, O_CLOEXEC);
	int r = fd < 0 ? -errno : 0;
	if (!r) {
		r = write_all(fd, data, len);
		if (!r && fchmod(fd, mode) < 0) r = -errno;
		if (close(fd) < 0 && !r) r = -errno;
		if (!r && rename(tmp, dst) < 0) r = -errno;
		if (r) unlink(tmp);
	}
	free(tmp);
	free(real);
	return r;
}
bool file_exists(const char* p) { return access(p, F_OK) == 0; }
bool is_dir(const char* p) {
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}
int mkdirs(const char* path, unsigned mode) {
	char* s = xstrdup(path);
	int r = 0;
	for (char* p = s + 1;; p++) {
		if (*p && *p != '/') continue;
		char c = *p;
		*p = 0;
		if (mkdir(s, mode) < 0 && errno != EEXIST) r = -errno;
		else r = 0;
		*p = c;
		if (!c) break;
	}
	free(s);
	return r;
}
char* path_join(const char* a, const char* b) {
	if (b[0] == '/' || !a[0]) return xstrdup(b);
	return xasprintf(ends_with(a, "/") ? "%s%s" : "%s/%s", a, b);
}
char* path_dir(const char* p) {
	const char* s = strrchr(p, '/');
	if (!s) return xstrdup(".");
	return s == p ? xstrdup("/") : xstrndup(p, (size_t) (s - p));
}
const char* path_base(const char* p) {
	const char* s = strrchr(p, '/');
	return s ? s + 1 : p;
}
char* path_norm(const char* path) {
	bool abs = path[0] == '/';
	char* copy = xstrdup(path);
	Vec(char*) parts = {0};
	char* save = NULL;
	for (char* t = strtok_r(copy, "/", &save); t; t = strtok_r(NULL, "/", &save)) {
		if (!strcmp(t, ".")) continue;
		if (!strcmp(t, "..") && parts.n && strcmp(parts.d[parts.n - 1], "..")) {
			parts.n--;
			continue;
		}
		if (!strcmp(t, "..") && abs) continue;
		vec_push(&parts, t);
	}
	Buf b = {0};
	if (abs) buf_putc(&b, '/');
	for (int i = 0; i < parts.n; i++) {
		if (i) buf_putc(&b, '/');
		buf_puts(&b, parts.d[i]);
	}
	if (!b.n) buf_putc(&b, '.');
	vec_free(&parts);
	free(copy);
	return b.d;
}
const char* home_dir(void) {
	const char* h = getenv("HOME");
	if (h && *h) return h;
	struct passwd* pw = getpwuid(getuid());
	return pw && pw->pw_dir ? pw->pw_dir : "/";
}
char* xdg_dir(const char* var, const char* rel) {
	const char* v = getenv(var);
	return v && v[0] == '/' ? xstrdup(v) : path_join(home_dir(), rel);
}
char* runtime_dir(void) {
	const char* v = getenv("XDG_RUNTIME_DIR");
	return v && v[0] == '/' ? xstrdup(v) : xasprintf("/run/user/%u", (unsigned) getuid());
}
static int hexv(char c) {
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
char* url_decode(const char* s) {
	Buf b = {0};
	buf_add(&b, "", 0);
	for (; *s; s++) {
		if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
			buf_putc(&b, (char) (hexv(s[1]) * 16 + hexv(s[2])));
			s += 2;
		} else buf_putc(&b, *s);
	}
	return b.d;
}
char* url_encode_path(const char* s) {
	Buf b = {0};
	buf_add(&b, "", 0);
	for (; *s; s++) {
		unsigned char c = (unsigned char) *s;
		if (c <= 0x20 || c == '%' || c == '#' || c == '?' || c == '"' || c >= 0x7f) buf_printf(&b, "%%%02X", c);
		else buf_putc(&b, (char) c);
	}
	return b.d;
}
char* url_to_path(const char* url) {
	if (url[0] == '/') return xstrdup(url);
	if (starts_with(url, "file://")) return url_decode(url + 7);
	if (starts_with(url, "file:")) return url_decode(url + 5);
	return NULL;
}

uint32_t utf8_next(const char** pp, const char* end) {
	const unsigned char* p = (const unsigned char*) *pp;
	const unsigned char* e = (const unsigned char*) end;
	uint32_t c = *p;
	int n = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
	if (n <= 0 || p + n >= e + 0) {
		if (n == 0) {
			*pp += 1;
			return c;
		}
		if (n < 0 || p + n >= e) {
			*pp += 1;
			return 0xfffd;
		}
	}
	uint32_t v = c & (0x3fu >> n);
	for (int i = 1; i <= n; i++) {
		if ((p[i] & 0xc0) != 0x80) {
			*pp += 1;
			return 0xfffd;
		}
		v = v << 6 | (p[i] & 0x3fu);
	}
	*pp += n + 1;
	static const uint32_t lo[] = {0, 0x80, 0x800, 0x10000};
	return v < lo[n] || v > 0x10ffff ? 0xfffd : v;
}
int utf8_put(char* o, uint32_t c) {
	if (c < 0x80) return o[0] = (char) c, 1;
	if (c < 0x800) return o[0] = (char) (0xc0 | c >> 6), o[1] = (char) (0x80 | (c & 63)), 2;
	if (c < 0x10000)
		return o[0] = (char) (0xe0 | c >> 12), o[1] = (char) (0x80 | (c >> 6 & 63)), o[2] = (char) (0x80 | (c & 63)), 3;
	o[0] = (char) (0xf0 | c >> 18);
	o[1] = (char) (0x80 | (c >> 12 & 63));
	o[2] = (char) (0x80 | (c >> 6 & 63));
	o[3] = (char) (0x80 | (c & 63));
	return 4;
}
int utf8_fwd(const char* s, int len, int i) {
	if (i >= len) return len;
	for (i++; i < len && (s[i] & 0xc0) == 0x80;) i++;
	return i;
}

void md5_hex(const void* data, size_t len, char out[33]) {
	static const uint8_t r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9,
	    14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15,
	    21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
	static uint32_t k[64];
	if (!k[0])
		for (int i = 0; i < 64; i++) k[i] = (uint32_t) (__builtin_fabs(__builtin_sin(i + 1)) * 4294967296.0);
	size_t total = ((len + 8) / 64 + 1) * 64;
	uint8_t* m = xcalloc(1, total);
	memcpy(m, data, len);
	m[len] = 0x80;
	uint64_t bits = (uint64_t) len * 8;
	memcpy(m + total - 8, &bits, 8);
	uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
	for (size_t o = 0; o < total; o += 64) {
		uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
		memcpy(w, m + o, 64);
		for (int i = 0; i < 64; i++) {
			uint32_t f, g;
			if (i < 16) f = (b & c) | (~b & d), g = (uint32_t) i;
			else if (i < 32) f = (d & b) | (~d & c), g = (uint32_t) (5 * i + 1) % 16;
			else if (i < 48) f = b ^ c ^ d, g = (uint32_t) (3 * i + 5) % 16;
			else f = c ^ (b | ~d), g = (uint32_t) (7 * i) % 16;
			uint32_t t = d, x = a + f + k[i] + w[g];
			d = c;
			c = b;
			b += x << r[i] | x >> (32 - r[i]);
			a = t;
		}
		h[0] += a, h[1] += b, h[2] += c, h[3] += d;
	}
	free(m);
	for (int i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", (h[i / 4] >> (i % 4 * 8)) & 0xff);
}
