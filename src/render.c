// render: matrices, refcounted resources, paths, the display list and its diff.
#include "render_int.h"
#include <ctype.h>
#include <math.h>
#include <pthread.h>

// ---- matrices ----------------------------------------------------------------
Mat mat_mul(Mat a, Mat b) {
	return (Mat) {
		a.a * b.a + a.c * b.b, a.b * b.a + a.d * b.b,
		a.a * b.c + a.c * b.d, a.b * b.c + a.d * b.d,
		a.a * b.tx + a.c * b.ty + a.tx, a.b * b.tx + a.d * b.ty + a.ty,
	};
}

bool mat_invert(Mat m, Mat* out) {
	double det = (double) m.a * m.d - (double) m.b * m.c;
	if (!isfinite(det) || fabs(det) < 1e-12) return false;
	double k = 1 / det;
	*out = (Mat) {
		(float) (m.d * k), (float) (-m.b * k), (float) (-m.c * k), (float) (m.a * k),
		(float) (((double) m.c * m.ty - (double) m.d * m.tx) * k),
		(float) (((double) m.b * m.tx - (double) m.a * m.ty) * k),
	};
	return true;
}

RectF mat_bounds(Mat m, RectF r) {
	float ax = m.a * r.w, ay = m.b * r.w, bx = m.c * r.h, by = m.d * r.h;
	float x = m.a * r.x + m.c * r.y + m.tx, y = m.b * r.x + m.d * r.y + m.ty;
	float x0 = x + MIN(ax, 0) + MIN(bx, 0), y0 = y + MIN(ay, 0) + MIN(by, 0);
	return (RectF) {x0, y0, fabsf(ax) + fabsf(bx), fabsf(ay) + fabsf(by)};
}

// ---- resources ---------------------------------------------------------------
// Images are decoded on worker threads, hence the atomics here.
static u64 next_id(void) {
	static u64 id;
	return __atomic_add_fetch(&id, 1, __ATOMIC_RELAXED);
}
#define REF(o) do { if (o) __atomic_add_fetch(&(o)->refs, 1, __ATOMIC_RELAXED); } while (0)
#define UNREF(o) (!(o) || __atomic_sub_fetch(&(o)->refs, 1, __ATOMIC_ACQ_REL) > 0)

static struct {
	pthread_mutex_t mu;
	bool on;
	Vec(u64) ids;
} dead = {PTHREAD_MUTEX_INITIALIZER, false, {0}};

void tex_dead_enable(bool on) {
	pthread_mutex_lock(&dead.mu);
	dead.on = on;
	if (!on) vec_free(&dead.ids);
	pthread_mutex_unlock(&dead.mu);
}

int tex_dead_take(u64* out, int max) {
	pthread_mutex_lock(&dead.mu);
	int n = MIN(max, dead.ids.n);
	dead.ids.n -= n;
	if (n) memcpy(out, dead.ids.d + dead.ids.n, (size_t) n * sizeof(*out));
	pthread_mutex_unlock(&dead.mu);
	return n;
}

Tex* tex_new(int w, int h, TexFmt fmt) {
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return NULL;
	size_t stride = fmt == TEX_A8 ? ((size_t) w + 3) & ~(size_t) 3 : (size_t) w * 4;
	if (stride * (size_t) h > (size_t) 256 << 20) return NULL;
	uint8_t* px = calloc((size_t) h, stride);
	if (!px) return NULL;
	Tex* t = xcalloc(1, sizeof(*t));
	*t = (Tex) {.refs = 1, .w = w, .h = h, .stride = (int) stride, .fmt = fmt, .px = px, .gen = 1, .id = next_id()};
	return t;
}
Tex* tex_ref(Tex* t) { REF(t); return t; }
void tex_unref(Tex* t) {
	if (UNREF(t)) return;
	pthread_mutex_lock(&dead.mu);
	if (dead.on) vec_push(&dead.ids, t->id);
	pthread_mutex_unlock(&dead.mu);
	free(t->px);
	free(t);
}

Grad* grad_new(GradKind k, int n) {
	n = MAX(n, 0);
	Grad* g = xcalloc(1, sizeof(*g) + (size_t) n * sizeof(GradStop));
	g->refs = 1;
	g->kind = k;
	g->n = n;
	return g;
}
Grad* grad_ref(Grad* g) { REF(g); return g; }
void grad_unref(Grad* g) { if (!UNREF(g)) free(g); }

GlyphRun* run_new(int n) {
	n = MAX(n, 0);
	GlyphRun* r = xcalloc(1, sizeof(*r) + (size_t) n * sizeof(GlyphPos));
	r->refs = 1;
	r->n = n;
	r->id = next_id();
	r->scale = 1;
	return r;
}
GlyphRun* run_ref(GlyphRun* r) { REF(r); return r; }
void run_unref(GlyphRun* r) {
	if (UNREF(r)) return;
	for (int i = 0; i < r->n; i++) tex_unref(r->g[i].tex);
	free(r);
}

// ---- hashing -----------------------------------------------------------------
u64 hash_mix(u64 a, u64 b) {
	__uint128_t r = (__uint128_t) (a ^ 0x2d358dccaa6c78a5ull) * (b ^ 0x8bb84b93962eacc9ull);
	return (u64) r ^ (u64) (r >> 64);
}

u64 hash_bytes(const void* p, size_t n, u64 h) {
	const uint8_t* s = p;
	h = hash_mix(h, n);
	for (; n >= 8; n -= 8, s += 8) {
		u64 v;
		memcpy(&v, s, 8);
		h = hash_mix(h, v);
	}
	if (n) {
		u64 v = 0;
		memcpy(&v, s, n);
		h = hash_mix(h, v);
	}
	return h;
}

u64 grad_hash(const Grad* g) {
	u64 h = hash_bytes(&g->x0, sizeof(float) * 6, (u64) g->kind);
	return hash_bytes(g->s, (size_t) g->n * sizeof(GradStop), h);
}

// ---- paths -------------------------------------------------------------------
Path* path_new(void) {
	Path* p = xcalloc(1, sizeof(*p));
	p->refs = 1;
	p->id = next_id();
	return p;
}
Path* path_ref(Path* p) { REF(p); return p; }
void path_unref(Path* p) {
	if (UNREF(p)) return;
	vec_free(&p->ops);
	vec_free(&p->pts);
	free(p);
}
void path_touch(Path* p) { p->id = next_id(); }

static void path_add(Path* p, PathOp op, const float* f, int n) {
	vec_push(&p->ops, (uint8_t) op);
	vec_grow(&p->pts, n);
	for (int i = 0; i < n; i++) p->pts.d[p->pts.n++] = f[i];
}

static const int op_pts[] = {2, 2, 6, 0};

// Current point; after a close it is the start of the closed subpath.
static void path_cur(const Path* p, float* x, float* y) {
	*x = *y = 0;
	int n = p->ops.n, k = p->pts.n;
	if (!n) return;
	if (p->ops.d[n - 1] == PATH_CLOSE) {
		while (n > 0 && p->ops.d[n - 1] != PATH_MOVE) k -= op_pts[p->ops.d[--n]];
	}
	if (k >= 2) *x = p->pts.d[k - 2], *y = p->pts.d[k - 1];
}

// Drawing without a current point starts at the given position, like QPainterPath would at the origin.
static void path_begin(Path* p) {
	if (p->ops.n && p->ops.d[p->ops.n - 1] != PATH_CLOSE) return;
	float x, y;
	path_cur(p, &x, &y);
	path_move(p, x, y);
}

void path_move(Path* p, float x, float y) { path_add(p, PATH_MOVE, (float[]) {x, y}, 2); }
void path_line(Path* p, float x, float y) {
	path_begin(p);
	path_add(p, PATH_LINE, (float[]) {x, y}, 2);
}
void path_cubic(Path* p, float x1, float y1, float x2, float y2, float x, float y) {
	path_begin(p);
	path_add(p, PATH_CUBIC, (float[]) {x1, y1, x2, y2, x, y}, 6);
}
void path_quad(Path* p, float cx, float cy, float x, float y) {
	float x0, y0;
	path_cur(p, &x0, &y0);
	path_cubic(p, x0 + (cx - x0) * 2 / 3, y0 + (cy - y0) * 2 / 3, x + (cx - x) * 2 / 3, y + (cy - y) * 2 / 3, x, y);
}
void path_close(Path* p) {
	if (p->ops.n && p->ops.d[p->ops.n - 1] != PATH_CLOSE) path_add(p, PATH_CLOSE, NULL, 0);
}

// Elliptic arc from angle a over s radians, on an ellipse rotated by (cr, sr); the pen is already at its start.
static void arc_cubics(Path* p, float cx, float cy, float rx, float ry, float cr, float sr, double a, double s) {
	int n = MAX(1, (int) ceil(fabs(s) / (M_PI / 2) - 1e-6));
	double d = s / n, k = 4.0 / 3 * tan(d / 4);
	for (int i = 0; i < n; i++, a += d) {
		double c0 = cos(a), s0 = sin(a), c1 = cos(a + d), s1 = sin(a + d);
		double q[6] = {c0 - k * s0, s0 + k * c0, c1 + k * s1, s1 - k * c1, c1, s1};
		float f[6];
		for (int j = 0; j < 6; j += 2) {
			double x = q[j] * rx, y = q[j + 1] * ry;
			f[j] = (float) (cx + x * cr - y * sr);
			f[j + 1] = (float) (cy + x * sr + y * cr);
		}
		path_cubic(p, f[0], f[1], f[2], f[3], f[4], f[5]);
	}
}

void path_arc(Path* p, float cx, float cy, float rx, float ry, float start, float sweep, bool connect) {
	if (!isfinite(start) || !isfinite(sweep)) return;
	double a = start * M_PI / 180, s = CLAMP(sweep, -360.f, 360.f) * M_PI / 180;
	float x = cx + rx * (float) cos(a), y = cy + ry * (float) sin(a);
	if (connect && p->ops.n) path_line(p, x, y);
	else path_move(p, x, y);
	if (s != 0) arc_cubics(p, cx, cy, rx, ry, 1, 0, a, s);
}

void path_svg_arc(Path* p, float rx, float ry, float xrot, bool large, bool sweep, float x, float y) {
	float x0, y0;
	path_cur(p, &x0, &y0);
	rx = fabsf(rx), ry = fabsf(ry);
	if (x0 == x && y0 == y) return;
	if (!(rx > 0) || !(ry > 0)) { path_line(p, x, y); return; }
	double phi = fmod(xrot, 360) * M_PI / 180, c = cos(phi), s = sin(phi);
	double dx = (x0 - x) / 2.0, dy = (y0 - y) / 2.0;
	double x1 = c * dx + s * dy, y1 = -s * dx + c * dy;
	double l = x1 * x1 / ((double) rx * rx) + y1 * y1 / ((double) ry * ry);
	if (l > 1) rx *= (float) sqrt(l), ry *= (float) sqrt(l);
	double rx2 = (double) rx * rx, ry2 = (double) ry * ry;
	double den = rx2 * y1 * y1 + ry2 * x1 * x1;
	double k = den > 0 ? sqrt(MAX(0, (rx2 * ry2 - den) / den)) : 0;
	if (large == sweep) k = -k;
	double cx1 = k * rx * y1 / ry, cy1 = -k * ry * x1 / rx;
	double a = atan2((y1 - cy1) / ry, (x1 - cx1) / rx), b = atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx);
	double d = b - a;
	if (sweep && d < 0) d += 2 * M_PI;
	if (!sweep && d > 0) d -= 2 * M_PI;
	path_begin(p);
	arc_cubics(p, (float) (c * cx1 - s * cy1 + (x0 + x) / 2.0), (float) (s * cx1 + c * cy1 + (y0 + y) / 2.0),
		rx, ry, (float) c, (float) s, a, d);
}

static bool norm_radii(RectF r, const float in[4], float out[4]) {
	float lim = MIN(r.w, r.h) / 2;
	bool any = false;
	for (int i = 0; i < 4; i++) {
		out[i] = in && in[i] > 0 ? MIN(in[i], lim) : 0;
		any |= out[i] > 0;
	}
	return any;
}

void path_rrect(Path* p, RectF r, const float radii[4]) {
	float q[4], x1 = r.x + r.w, y1 = r.y + r.h;
	norm_radii(r, radii, q);
	path_move(p, r.x + q[0], r.y);
	path_line(p, x1 - q[1], r.y);
	if (q[1] > 0) arc_cubics(p, x1 - q[1], r.y + q[1], q[1], q[1], 1, 0, -M_PI / 2, M_PI / 2);
	path_line(p, x1, y1 - q[2]);
	if (q[2] > 0) arc_cubics(p, x1 - q[2], y1 - q[2], q[2], q[2], 1, 0, 0, M_PI / 2);
	path_line(p, r.x + q[3], y1);
	if (q[3] > 0) arc_cubics(p, r.x + q[3], y1 - q[3], q[3], q[3], 1, 0, M_PI / 2, M_PI / 2);
	path_line(p, r.x, r.y + q[0]);
	if (q[0] > 0) arc_cubics(p, r.x + q[0], r.y + q[0], q[0], q[0], 1, 0, M_PI, M_PI / 2);
	path_close(p);
}

static void cubic_range(float a, float b, float c, float d, float* lo, float* hi) {
	*lo = MIN(*lo, d), *hi = MAX(*hi, d);
	if (b >= *lo && b <= *hi && c >= *lo && c <= *hi) return;
	double qa = -a + 3.0 * b - 3.0 * c + d, qb = 2.0 * (a - 2.0 * b + c), qc = (double) b - a, t[2];
	int n = 0;
	if (fabs(qa) < 1e-9) {
		if (fabs(qb) > 1e-12) t[n++] = -qc / qb;
	} else {
		double disc = qb * qb - 4 * qa * qc;
		if (disc >= 0) {
			disc = sqrt(disc);
			t[n++] = (-qb + disc) / (2 * qa);
			t[n++] = (-qb - disc) / (2 * qa);
		}
	}
	for (int i = 0; i < n; i++) {
		if (!(t[i] > 0 && t[i] < 1)) continue;
		double u = 1 - t[i];
		float v = (float) (u * u * u * a + 3 * u * u * t[i] * b + 3 * u * t[i] * t[i] * c + t[i] * t[i] * t[i] * d);
		*lo = MIN(*lo, v), *hi = MAX(*hi, v);
	}
}

RectF path_bounds(const Path* p) {
	float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY, cx = 0, cy = 0;
	const float* f = p->pts.d;
	for (int i = 0; i < p->ops.n; i++) {
		switch (p->ops.d[i]) {
		case PATH_MOVE:
			// a trailing or doubled move draws nothing
			if (i + 1 == p->ops.n || p->ops.d[i + 1] == PATH_MOVE) break;
			[[fallthrough]];
		case PATH_LINE:
			x0 = MIN(x0, f[0]), x1 = MAX(x1, f[0]), y0 = MIN(y0, f[1]), y1 = MAX(y1, f[1]);
			break;
		case PATH_CUBIC:
			cubic_range(cx, f[0], f[2], f[4], &x0, &x1);
			cubic_range(cy, f[1], f[3], f[5], &y0, &y1);
			break;
		}
		int k = op_pts[p->ops.d[i]];
		f += k;
		if (k) cx = f[-2], cy = f[-1];
		else path_cur(&(Path) {.ops = {p->ops.d, i + 1, 0}, .pts = {p->pts.d, (int) (f - p->pts.d), 0}}, &cx, &cy);
	}
	if (!(x1 >= x0) || !(y1 >= y0)) return (RectF) {0};
	return (RectF) {x0, y0, x1 - x0, y1 - y0};
}

// ---- SVG path data -----------------------------------------------------------
static void svg_ws(const char** s) { while (isspace((unsigned char) **s) || **s == ',') ++*s; }

// Locale-independent, and stops where SVG says a number stops ("1.5.5" is two numbers).
static bool svg_num(const char** s, float* out) {
	svg_ws(s);
	const char* p = *s;
	double v = 0, sign = 1, k = 1;
	int digits = 0, e = 0;
	if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
	for (; isdigit((unsigned char) *p); p++, digits++) v = v * 10 + (*p - '0');
	if (*p == '.') for (p++; isdigit((unsigned char) *p); p++, digits++) v += (*p - '0') * (k /= 10);
	if (!digits) return false;
	if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char) p[1]) || ((p[1] == '-' || p[1] == '+') && isdigit((unsigned char) p[2])))) {
		bool neg = p[1] == '-';
		for (p += isdigit((unsigned char) p[1]) ? 1 : 2; isdigit((unsigned char) *p); p++) e = MIN(e * 10 + (*p - '0'), 99);
		v *= pow(10, neg ? -e : e);
	}
	*out = (float) CLAMP(sign * v, -1e9, 1e9);
	*s = p;
	return true;
}

static bool svg_flag(const char** s, float* out) {
	svg_ws(s);
	if (**s != '0' && **s != '1') return false;
	*out = (float) (*(*s)++ - '0');
	return true;
}

bool path_parse_svg(Path* p, const char* s) {
	if (!s) return false;
	char cmd = 0, prev = 0;
	float cx = 0, cy = 0, sx = 0, sy = 0, kx = 0, ky = 0, a[7]; // current, subpath start, last control point
	path_touch(p);
	for (;;) {
		svg_ws(&s);
		if (!*s) return true;
		if (isalpha((unsigned char) *s)) cmd = *s++;
		else if (!cmd || cmd == 'Z' || cmd == 'z') return false;
		char u = (char) toupper((unsigned char) cmd);
		if (!prev && u != 'M') return false;
		int n = 0;
		if (!strchr("MLHVCSQTAZ", u)) return false;
		if (u == 'M' || u == 'L') n = 2;
		if (u == 'H' || u == 'V') n = 1;
		if (u == 'C') n = 6;
		if (u == 'S' || u == 'Q') n = 4;
		if (u == 'T') n = 2;
		if (u == 'A') n = 7;
		for (int i = 0; i < n; i++) {
			if (!(u == 'A' && (i == 3 || i == 4) ? svg_flag(&s, &a[i]) : svg_num(&s, &a[i]))) return false;
		}
		if (cmd != u) {
			if (u == 'H') a[0] += cx;
			else if (u == 'V') a[0] += cy;
			else if (u == 'A') a[5] += cx, a[6] += cy;
			else for (int i = 0; i < n; i += 2) a[i] += cx, a[i + 1] += cy;
		}
		if (!strchr("CS", prev ? prev : ' ') && u == 'S') kx = cx, ky = cy;
		if (!strchr("QT", prev ? prev : ' ') && u == 'T') kx = cx, ky = cy;
		switch (u) {
		case 'M':
			path_move(p, a[0], a[1]);
			sx = cx = a[0], sy = cy = a[1];
			cmd = cmd == 'm' ? 'l' : 'L';
			break;
		case 'L': path_line(p, cx = a[0], cy = a[1]); break;
		case 'H': path_line(p, cx = a[0], cy); break;
		case 'V': path_line(p, cx, cy = a[0]); break;
		case 'C':
			path_cubic(p, a[0], a[1], a[2], a[3], a[4], a[5]);
			kx = a[2], ky = a[3], cx = a[4], cy = a[5];
			break;
		case 'S':
			path_cubic(p, 2 * cx - kx, 2 * cy - ky, a[0], a[1], a[2], a[3]);
			kx = a[0], ky = a[1], cx = a[2], cy = a[3];
			break;
		case 'Q':
			path_quad(p, a[0], a[1], a[2], a[3]);
			kx = a[0], ky = a[1], cx = a[2], cy = a[3];
			break;
		case 'T':
			kx = 2 * cx - kx, ky = 2 * cy - ky;
			path_quad(p, kx, ky, a[0], a[1]);
			cx = a[0], cy = a[1];
			break;
		case 'A':
			path_svg_arc(p, a[0], a[1], a[2], a[3] != 0, a[4] != 0, a[5], a[6]);
			cx = a[5], cy = a[6];
			break;
		case 'Z':
			path_close(p);
			cx = sx, cy = sy;
			break;
		}
		prev = u;
	}
}

// ---- device geometry -----------------------------------------------------------
int f2i(float v) { return v > -1e7f ? v < 1e7f ? (int) v : 10000000 : v <= -1e7f ? -10000000 : 0; }
int snap(float v) { return f2i(ceilf(v - 0.5f)); }

RectI ri_and(RectI a, RectI b) {
	int x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
	return x1 > x0 && y1 > y0 ? (RectI) {x0, y0, x1 - x0, y1 - y0} : (RectI) {0};
}
RectI ri_or(RectI a, RectI b) {
	if (ri_empty(a)) return ri_empty(b) ? (RectI) {0} : b;
	if (ri_empty(b)) return a;
	int x0 = MIN(a.x, b.x), y0 = MIN(a.y, b.y), x1 = MAX(a.x + a.w, b.x + b.w), y1 = MAX(a.y + a.h, b.y + b.h);
	return (RectI) {x0, y0, x1 - x0, y1 - y0};
}

// Slivers below 1/1024 px cannot change an 8-bit pixel.
static RectI outer(float x0, float y0, float x1, float y1) {
	const float e = 1.f / 1024;
	int ix = f2i(floorf(x0 + e)), iy = f2i(floorf(y0 + e));
	return (RectI) {ix, iy, MAX(0, f2i(ceilf(x1 - e)) - ix), MAX(0, f2i(ceilf(y1 - e)) - iy)};
}
RectI ri_outer(RectF r) { return outer(r.x, r.y, r.x + r.w, r.y + r.h); }

bool rr_make(RR* o, Mat d, RectF r, const float rad[4], bool rounded) {
	float sx = hypotf(d.a, d.b), sy = hypotf(d.c, d.d), k = MIN(sx, sy), eps = 1e-5f * (sx + sy);
	Mat inv;
	if (!(r.w > 0 && r.h > 0) || !mat_invert(d, &inv)) return false;
	o->rounded = rounded;
	o->axis = (fabsf(d.b) < eps && fabsf(d.c) < eps) || (fabsf(d.a) < eps && fabsf(d.d) < eps);
	if (!o->axis) {
		o->inv = (Mat) {inv.a * sx, inv.b * sy, inv.c * sx, inv.d * sy, inv.tx * sx, inv.ty * sy};
		o->x0 = r.x * sx, o->y0 = r.y * sy, o->x1 = (r.x + r.w) * sx, o->y1 = (r.y + r.h) * sy;
		for (int i = 0; i < 4; i++) o->rad[i] = rounded ? rad[i] * k : 0;
		return true;
	}
	o->inv = mat_id();
	RectF b = mat_bounds(d, r);
	o->x0 = b.x, o->y0 = b.y, o->x1 = b.x + b.w, o->y1 = b.y + b.h;
	memset(o->rad, 0, sizeof(o->rad));
	for (int i = 0; rounded && i < 4; i++) { // flips and quarter turns move the corners around
		float x = i == 1 || i == 2 ? 1 : -1, y = i >= 2 ? 1 : -1;
		bool right = d.a * x + d.c * y > 0, low = d.b * x + d.d * y > 0;
		o->rad[low ? right ? 2 : 3 : right ? 1 : 0] = rad[i] * k;
	}
	if (!rounded) o->x0 = (float) snap(o->x0), o->y0 = (float) snap(o->y0), o->x1 = (float) snap(o->x1), o->y1 = (float) snap(o->y1);
	return true;
}

RR rr_inset(const RR* o, float b) {
	RR i = *o;
	i.x0 += b, i.y0 += b, i.x1 -= b, i.y1 -= b;
	if (rr_crisp(o)) i.x0 = (float) snap(i.x0), i.y0 = (float) snap(i.y0), i.x1 = (float) snap(i.x1), i.y1 = (float) snap(i.y1);
	i.x1 = MAX(i.x1, i.x0), i.y1 = MAX(i.y1, i.y0);
	for (int k = 0; k < 4; k++) i.rad[k] = MAX(0, i.rad[k] - b);
	return i;
}

RectI rr_bounds(const RR* o, Mat dev, RectF r) {
	return o->axis ? outer(o->x0, o->y0, o->x1, o->y1) : ri_outer(mat_bounds(dev, r));
}

float rr_cov(const RR* o, float px, float py) {
	float x = px, y = py;
	if (!o->axis) x = o->inv.a * px + o->inv.c * py + o->inv.tx, y = o->inv.b * px + o->inv.d * py + o->inv.ty;
	float cx = MIN(x + .5f, o->x1) - MAX(x - .5f, o->x0), cy = MIN(y + .5f, o->y1) - MAX(y - .5f, o->y0);
	if (cx <= 0 || cy <= 0) return 0;
	float c = MIN(cx, 1) * MIN(cy, 1);
	if (!o->rounded) return c;
	bool right = x + x > o->x0 + o->x1, low = y + y > o->y0 + o->y1;
	float r = o->rad[low ? right ? 2 : 3 : right ? 1 : 0];
	float qx = (right ? x - o->x1 : o->x0 - x) + r, qy = (low ? y - o->y1 : o->y0 - y) + r;
	if (qx > 0 && qy > 0) {
		float d = .5f - (sqrtf(qx * qx + qy * qy) - r);
		c = MIN(c, MAX(d, 0));
	}
	return c;
}

bool rr_covers(const RR* o, RectI b) {
	// the fully covered region is convex, so its corners decide
	float x0 = (float) b.x + .5f, y0 = (float) b.y + .5f, x1 = x0 + (float) (b.w - 1), y1 = y0 + (float) (b.h - 1);
	const float one = 1 - 1.f / 1024;
	return rr_cov(o, x0, y0) >= one && rr_cov(o, x1, y0) >= one && rr_cov(o, x0, y1) >= one && rr_cov(o, x1, y1) >= one;
}

bool img_map(ImgMap* o, Mat dev, const Tex* t, RectF src, RectF dst) {
	Mat inv;
	if (!(src.w > 0 && src.h > 0) || !rr_make(&o->rr, dev, dst, NULL, false) || !mat_invert(dev, &inv)) return false;
	o->b = rr_bounds(&o->rr, dev, dst);
	float kx = src.w / dst.w, ky = src.h / dst.h;
	o->t = mat_mul((Mat) {kx, 0, 0, ky, src.x - dst.x * kx, src.y - dst.y * ky}, inv);
	o->u0 = MAX(src.x, 0) + .5f, o->v0 = MAX(src.y, 0) + .5f;
	o->u1 = MIN(src.x + src.w, (float) t->w) - .5f, o->v1 = MIN(src.y + src.h, (float) t->h) - .5f;
	if (!(o->u1 >= o->u0)) o->u0 = o->u1 = CLAMP(src.x + src.w / 2, .5f, (float) t->w - .5f);
	if (!(o->v1 >= o->v0)) o->v0 = o->v1 = CLAMP(src.y + src.h / 2, .5f, (float) t->h - .5f);
	float sx = floorf(src.x), sy = floorf(src.y);
	// 1:1 images land on whole pixels: sharper than Qt's half-pixel blur, and a plain copy.
	o->fetch = fabsf(o->t.b) < 1e-5f && fabsf(o->t.c) < 1e-5f && fabsf(o->t.a - 1) * dst.w < .01f && fabsf(o->t.d - 1) * dst.h < .01f
		&& sx == src.x && sy == src.y && sx >= 0 && sy >= 0;
	if (o->fetch) {
		o->ox = o->b.x - f2i(sx), o->oy = o->b.y - f2i(sy);
		o->b = ri_and(o->b, (RectI) {o->ox, o->oy, t->w, t->h});
	}
	return true;
}

bool cmd_img(ImgMap* o, const Cmd* c, Mat dev) {
	RectF src = c->op == C_IMAGE ? (RectF) {c->u[0], c->u[1], c->u[2], c->u[3]} : (RectF) {0, 0, (float) c->tex->w, (float) c->tex->h};
	return img_map(o, dev, c->tex, src, c->r);
}

bool run_direct(const GlyphRun* g, Mat d) {
	float e = g->scale * 1e-3f;
	return fabsf(d.a - g->scale) < e && fabsf(d.d - g->scale) < e && fabsf(d.b) < e && fabsf(d.c) < e;
}

Mat run_mat(const GlyphRun* g, const Cmd* c, Mat dev) {
	float k = 1 / g->scale;
	return mat_mul(dev, (Mat) {k, 0, 0, k, c->u[0], c->u[1]});
}

RectI cmd_bounds(const Cmd* c, Mat dev) {
	switch (c->op) {
	case C_RRECT: {
		RR rr;
		return rr_make(&rr, dev, c->r, c->u, c->rounded) ? rr_bounds(&rr, dev, c->r) : (RectI) {0};
	}
	case C_IMAGE:
	case C_MASK: {
		ImgMap im;
		return cmd_img(&im, c, dev) ? im.b : (RectI) {0};
	}
	case C_GLYPHS: {
		const GlyphRun* g = c->run;
		if (!run_direct(g, dev)) return ri_outer(mat_bounds(run_mat(g, c, dev), c->r));
		float ox = dev.a * c->u[0] + dev.c * c->u[1] + dev.tx, oy = dev.b * c->u[0] + dev.d * c->u[1] + dev.ty;
		// rounding is monotonic, but widths added before or after it may differ by one pixel
		int x0 = glyph_pos(ox, c->r.x), y0 = glyph_pos(oy, c->r.y);
		return (RectI) {x0, y0, glyph_pos(ox, c->r.x + c->r.w) - x0 + 1, glyph_pos(oy, c->r.y + c->r.h) - y0 + 1};
	}
	case C_PATH: return ri_outer(mat_bounds(dev, c->r));
	}
	return (RectI) {0};
}

// ---- clips -------------------------------------------------------------------
void clips_reset(Clips* c, RectI hard) {
	c->s.n = c->save.n = 0;
	c->hard = hard;
	c->top = -1;
}
static void clips_save(Clips* c) {
	vec_grow(&c->save, 1);
	c->save.d[c->save.n].hard = c->hard;
	c->save.d[c->save.n++].top = c->top;
}
void clips_push(Clips* c, const Cmd* cmd, float scale) {
	Mat dev = mat_dev(scale, cmd->m);
	SoftClip s;
	clips_save(c);
	if (!rr_make(&s.rr, dev, cmd->r, cmd->u, cmd->rounded)) { c->hard = (RectI) {0}; return; }
	c->hard = ri_and(c->hard, rr_bounds(&s.rr, dev, cmd->r));
	if (rr_crisp(&s.rr) || ri_empty(c->hard) || rr_covers(&s.rr, c->hard)) return;
	s.up = c->top;
	vec_push(&c->s, s);
	c->top = c->s.n - 1;
}
void clips_push_target(Clips* c, RectI hard) {
	clips_save(c);
	c->hard = hard;
	c->top = -1;
}
void clips_pop(Clips* c) { // soft clips stay allocated: the Vulkan backend refers to them by index
	c->save.n--;
	c->hard = c->save.d[c->save.n].hard;
	c->top = c->save.d[c->save.n].top;
}

// ---- layers --------------------------------------------------------------------
void blur_boxes(float sigma, int r[3]) {
	r[0] = r[1] = r[2] = 0;
	if (!(sigma > 0)) return;
	sigma = MIN(sigma, FX_MAX_SPREAD / 3.2f);
	int w = (int) sqrtf(4 * sigma * sigma + 1);
	if (!(w & 1)) w--;
	float m = (12 * sigma * sigma - (float) (3 * w * w + 12 * w + 9)) / (float) (-4 * w - 4);
	for (int i = 0; i < 3; i++) r[i] = (w - 1) / 2 + ((float) i + .5f >= m);
}

FxDev fx_dev(const LayerFx* f, Mat d) {
	FxDev o = {0};
	if (!f) return o;
	float k = mat_scale(d);
	blur_boxes(f->blur * k, o.r);
	o.spread = o.r[0] + o.r[1] + o.r[2];
	o.blur = o.spread > 0;
	o.color = f->saturation != 0 || f->contrast != 0 || f->brightness != 0 || f->colorize > 0;
	o.mask = f->mask != NULL;
	o.shadow = f->shadow && f->shadow_opacity > 0 && f->shadow_color >> 24;
	if (o.shadow) {
		blur_boxes(f->shadow_blur * k, o.sr);
		o.sspread = o.sr[0] + o.sr[1] + o.sr[2];
		o.dx = CLAMP(snap(d.a * f->shadow_x + d.c * f->shadow_y), -16384, 16384);
		o.dy = CLAMP(snap(d.b * f->shadow_x + d.d * f->shadow_y), -16384, 16384);
	}
	o.any = o.blur || o.color || o.mask || o.shadow;
	return o;
}

static RectI scaled(const FxDev* f, RectI b, float k) {
	if (!f->ss || ri_empty(b)) return b;
	RectF r = {f->scx + ((float) b.x - f->scx) * k, f->scy + ((float) b.y - f->scy) * k, (float) b.w * k, (float) b.h * k};
	return ri_grow(ri_outer(r), 1);
}
RectI fx_out(const FxDev* f, RectI b) {
	if (ri_empty(b)) return b;
	RectI o = ri_grow(b, f->spread);
	if (!f->shadow) return o;
	RectI s = scaled(f, ri_grow(b, f->sspread), f->ss);
	s.x += f->dx, s.y += f->dy;
	return ri_or(o, s);
}
RectI fx_shade(const FxDev* f, RectI b) {
	b.x -= f->dx, b.y -= f->dy;
	return f->ss ? scaled(f, b, 1 / f->ss) : b;
}
RectI fx_need(const FxDev* f, RectI b) {
	if (ri_empty(b)) return b;
	RectI o = ri_grow(b, f->spread);
	if (!f->shadow) return o;
	return ri_or(o, ri_grow(fx_shade(f, b), f->sspread));
}

LayerInfo layer_info(const DList* l, int i, float scale) {
	const Cmd* c = &l->c.d[i];
	Mat dev = mat_dev(scale, c->m);
	LayerInfo o = {.opacity = c->f, .b = ri_outer(mat_bounds(dev, c->r))};
	if (c->x >= 0) {
		const LayerFx* f = &l->fx.d[c->x];
		o.fx = fx_dev(f, dev);
		RectF m = mat_bounds(dev, c->r);
		if (o.fx.shadow && f->shadow_scale > 0 && f->shadow_scale != 1) o.fx.ss = CLAMP(f->shadow_scale, .01f, 64), o.fx.scx = m.x + m.w / 2, o.fx.scy = m.y + m.h / 2;
	}
	o.plain = !o.fx.any && o.opacity >= 1;
	o.single = !o.fx.any && c->link == i + 2 && l->c.d[i + 1].op < C_CLIP;
	return o;
}

// ---- display list ---------------------------------------------------------------
DList* dl_new(void) {
	DList* l = xcalloc(1, sizeof(*l));
	l->m = mat_id();
	return l;
}

void dl_clear(DList* l) {
	for (int i = 0; i < l->c.n; i++) {
		Cmd* c = &l->c.d[i];
		if (c->op == C_IMAGE || c->op == C_MASK) tex_unref(c->tex);
		else if (c->op == C_GLYPHS) run_unref(c->run);
		else if (c->op == C_PATH) path_unref(c->path);
		grad_unref(c->grad);
	}
	for (int i = 0; i < l->fx.n; i++) tex_unref(l->fx.d[i].mask);
	l->c.n = l->fx.n = l->st.n = l->dashes.n = l->open.n = 0;
	l->m = mat_id();
}

void dl_free(DList* l) {
	if (!l) return;
	dl_clear(l);
	vec_free(&l->c);
	vec_free(&l->fx);
	vec_free(&l->st);
	vec_free(&l->dashes);
	vec_free(&l->open);
	free(l);
}

void dl_set_matrix(DList* l, Mat m) { l->m = m; }

static Cmd* cmd_new(DList* l, CmdOp op, RectF r) {
	vec_grow(&l->c, 1);
	Cmd* c = &l->c.d[l->c.n++];
	memset(c, 0, sizeof(*c));
	c->op = (uint8_t) op;
	c->m = l->m;
	c->r = r;
	c->x = -1;
	return c;
}
static void cmd_done(Cmd* c) {
	c->h = hash_bytes(c, offsetof(Cmd, h), c->oh);
	if (c->grad) c->h = hash_mix(c->h, grad_hash(c->grad));
}
static u64 tex_hash(const Tex* t) { return hash_mix(t->id, t->gen); }

void dl_push_clip(DList* l, RectF r, const float radii[4]) {
	Cmd* c = cmd_new(l, C_CLIP, r);
	c->rounded = norm_radii(r, radii, c->u);
	cmd_done(c);
	vec_push(&l->open, l->c.n - 1);
}

void dl_push_layer(DList* l, RectF r, float opacity, const LayerFx* fx) {
	Cmd* c = cmd_new(l, C_LAYER, r);
	c->f = opacity > 0 ? MIN(opacity, 1) : 0;
	if (fx && fx_dev(fx, mat_id()).any) {
		LayerFx f;
		memset(&f, 0, sizeof(f)); // padding is hashed
		f.blur = fx->blur, f.saturation = fx->saturation, f.contrast = fx->contrast, f.brightness = fx->brightness;
		f.colorize = fx->colorize, f.colorize_color = fx->colorize_color, f.shadow = fx->shadow;
		f.shadow_x = fx->shadow_x, f.shadow_y = fx->shadow_y, f.shadow_blur = fx->shadow_blur;
		f.shadow_scale = fx->shadow_scale, f.shadow_opacity = fx->shadow_opacity, f.shadow_color = fx->shadow_color, f.mask_inverted = fx->mask_inverted;
		c->oh = hash_bytes(&f, sizeof(f), 1);
		if (fx->mask) c->oh = hash_mix(c->oh, tex_hash(fx->mask));
		f.mask = tex_ref(fx->mask);
		c->x = l->fx.n;
		vec_push(&l->fx, f);
	}
	cmd_done(c);
	vec_push(&l->open, l->c.n - 1);
}

static void dl_pop(DList* l, CmdOp push, CmdOp pop) {
	if (!l->open.n || l->c.d[l->open.d[l->open.n - 1]].op != push) return; // unbalanced: ignore
	int at = l->open.d[--l->open.n];
	cmd_done(cmd_new(l, pop, (RectF) {0}));
	l->c.d[at].link = l->c.n - 1;
}
void dl_pop_clip(DList* l) { dl_pop(l, C_CLIP, C_POP_CLIP); }
void dl_pop_layer(DList* l) { dl_pop(l, C_LAYER, C_POP_LAYER); }

void dl_rrect(DList* l, RectF r, const float radii[4], uint32_t fill, const Grad* grad, float border, uint32_t border_color) {
	if (grad && (grad->kind == GRAD_NONE || grad->n <= 0)) grad = NULL;
	if (!(border > 0) || !(border_color >> 24)) border = 0, border_color = 0;
	if (!(r.w > 0 && r.h > 0) || (!grad && !border && !(fill >> 24))) return;
	Cmd* c = cmd_new(l, C_RRECT, r);
	c->rounded = norm_radii(r, radii, c->u);
	c->color = grad ? 0xffffffff : fill;
	c->f = border;
	c->color2 = border_color;
	c->grad = grad_ref((Grad*) grad);
	cmd_done(c);
}

void dl_image(DList* l, Tex* t, RectF src, RectF dst, float opacity, Filter f) {
	uint32_t a = mul_alpha(0xffffffff, opacity > 0 ? opacity : 0);
	if (!t || !(dst.w > 0 && dst.h > 0 && src.w > 0 && src.h > 0) || !(a >> 24)) return;
	Cmd* c = cmd_new(l, C_IMAGE, dst);
	c->u[0] = src.x, c->u[1] = src.y, c->u[2] = src.w, c->u[3] = src.h;
	c->filter = (uint8_t) f;
	c->color = a;
	c->tex = tex_ref(t);
	c->oh = tex_hash(t);
	cmd_done(c);
}

void dl_mask(DList* l, Tex* t, RectF dst, uint32_t color) {
	if (!t || !(dst.w > 0 && dst.h > 0) || !(color >> 24)) return;
	Cmd* c = cmd_new(l, C_MASK, dst);
	c->filter = FILTER_LINEAR;
	c->color = color;
	c->tex = tex_ref(t);
	c->oh = tex_hash(t);
	cmd_done(c);
}

void dl_glyphs(DList* l, GlyphRun* run, float x, float y, uint32_t color) {
	if (!run || run->n <= 0 || !(color >> 24) || !(run->scale > 0)) return;
	float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
	u64 h = (u64) run->n;
	for (int i = 0; i < run->n; i++) {
		const GlyphPos* g = &run->g[i];
		if (!g->tex) continue;
		uint32_t p[2];
		memcpy(p, &g->x, 8);
		h = hash_mix(h ^ g->tex->id, (u64) p[0] << 32 | p[1]);
		x0 = MIN(x0, g->x), y0 = MIN(y0, g->y);
		x1 = MAX(x1, g->x + (float) g->tex->w), y1 = MAX(y1, g->y + (float) g->tex->h);
	}
	if (!(x1 > x0 && y1 > y0)) return;
	Cmd* c = cmd_new(l, C_GLYPHS, (RectF) {x0, y0, x1 - x0, y1 - y0});
	c->u[0] = x, c->u[1] = y, c->u[2] = run->scale;
	c->color = color;
	c->run = run_ref(run);
	c->oh = h;
	cmd_done(c);
}

void dl_path(DList* l, Path* p, uint32_t color, const Grad* grad, const StrokeOpts* o) {
	if (grad && (grad->kind == GRAD_NONE || grad->n <= 0)) grad = NULL;
	if (!p || p->ops.n < 2 || (!grad && !(color >> 24))) return;
	RectF r = path_bounds(p);
	bool stroke = o && o->width > 0;
	if (stroke) {
		float k = MAX(o->cap == CAP_SQUARE ? 1.42f : 1.f, o->join == JOIN_MITER ? o->miter : 1.f) * o->width / 2;
		r = (RectF) {r.x - k, r.y - k, r.w + 2 * k, r.h + 2 * k};
	}
	if (!(r.w > 0 && r.h > 0)) return;
	Cmd* c = cmd_new(l, C_PATH, r);
	c->color = grad ? 0xffffffff : color;
	c->path = path_ref(p);
	c->grad = grad_ref((Grad*) grad);
	c->oh = hash_bytes(p->ops.d, (size_t) p->ops.n, 2);
	c->oh = hash_bytes(p->pts.d, (size_t) p->pts.n * sizeof(float), c->oh);
	if (o) {
		Stroke s = {.o = *o, .dash = l->dashes.n};
		s.o.dash = NULL;
		s.o.ndash = stroke && o->dash ? MAX(o->ndash, 0) : 0;
		vec_grow(&l->dashes, s.o.ndash);
		for (int i = 0; i < s.o.ndash; i++) l->dashes.d[l->dashes.n++] = o->dash[i];
		c->x = l->st.n;
		vec_push(&l->st, s);
		float k[6] = {stroke ? o->width : 0, (float) o->cap, (float) o->join, o->miter, o->evenodd, s.o.ndash ? o->dash_off : 0};
		c->oh = hash_bytes(k, sizeof(k), c->oh);
		c->oh = hash_bytes(l->dashes.d + s.dash, (size_t) s.o.ndash * sizeof(float), c->oh);
	}
	cmd_done(c);
}

bool dl_equal(const DList* a, const DList* b) {
	if (a == b) return true;
	if (!a || !b || a->c.n != b->c.n) return false;
	for (int i = 0; i < a->c.n; i++) if (a->c.d[i].h != b->c.d[i].h) return false;
	return true;
}

// ---- damage -------------------------------------------------------------------
// Each list is reduced to the drawing commands that reach the screen, as (hash, visible bounds). The hash
// folds in every enclosing clip or layer that alters the command's pixels, so equal items paint the same
// pixels, and a common subsequence of items is a set of pixels that did not change.
typedef struct { u64 h; RectI b; } Item;
typedef Vec(Item) Items;
typedef struct { const Cmd* c; RR rr; RectI b; bool soft, dead; LayerInfo li; } Node;
typedef Vec(Node) Nodes;

static void item_add(Items* out, const Nodes* st, int depth, u64 h, RectI b, RectI screen) {
	for (int i = depth - 1; i >= 0; i--) {
		const Node* n = &st->d[i];
		RectI c = ri_and(b, n->b);
		if (ri_empty(c)) return;
		b = c;
		if (n->soft && !rr_covers(&n->rr, b)) h = hash_mix(h, n->c->h);
		if (n->c->op == C_LAYER && !n->li.plain) {
			// what the layer sees of the item matters before the effects spread it
			h = hash_mix(hash_bytes(&b, sizeof(b), h), n->c->h);
			b = fx_out(&n->li.fx, b);
		}
	}
	b = ri_and(b, screen);
	if (ri_empty(b)) return;
	h = hash_bytes(&b, sizeof(b), h);
	vec_push(out, ((Item) {h, b}));
}

static void items_of(const DList* l, float scale, RectI screen, Items* out, Nodes* st) {
	out->n = st->n = 0;
	for (int i = 0; l && i < l->c.n; i++) {
		const Cmd* c = &l->c.d[i];
		Mat dev = mat_dev(scale, c->m);
		if (c->op == C_CLIP) {
			Node n = {.c = c};
			if (rr_make(&n.rr, dev, c->r, c->u, c->rounded)) n.b = rr_bounds(&n.rr, dev, c->r), n.soft = !rr_crisp(&n.rr);
			vec_push(st, n);
		} else if (c->op == C_LAYER) {
			Node n = {.c = c, .li = layer_info(l, i, scale)};
			n.b = n.li.opacity > 0 ? n.li.b : (RectI) {0};
			// group boundaries matter on their own: two adjacent layers are not one
			if (!n.li.plain) item_add(out, st, st->n, hash_mix(c->h, 1), fx_out(&n.li.fx, n.b), screen);
			vec_push(st, n);
		} else if (c->op == C_POP_CLIP) {
			st->n--;
		} else if (c->op == C_POP_LAYER) {
			const Node* n = &st->d[--st->n];
			if (!n->li.plain) item_add(out, st, st->n, hash_mix(n->c->h, 2), fx_out(&n->li.fx, n->b), screen);
		} else {
			item_add(out, st, st->n, c->h, cmd_bounds(c, dev), screen);
		}
	}
}

RectI dl_damage(const DList* old, const DList* cur, float scale, int w, int h) {
	static Items ia, ib;
	static Nodes st;
	RectI screen = {0, 0, MAX(w, 0), MAX(h, 0)}, d = {0};
	if (!old || !cur) return screen;
	if (old == cur || dl_equal(old, cur)) return d;
	items_of(old, scale, screen, &ia, &st);
	items_of(cur, scale, screen, &ib, &st);
	const Item *a = ia.d, *b = ib.d;
	int i = 0, j = 0, n = ia.n, m = ib.n;
	while (n > 0 && m > 0 && a[n - 1].h == b[m - 1].h) n--, m--;
	while (i < n && j < m) {
		if (a[i].h == b[j].h) { i++, j++; continue; }
		// nearest point where the lists agree again
		int di = 1, dj = 1;
		for (int k = 1; k <= 48; k++) {
			for (int q = 0; q <= k; q++) {
				if (i + q < n && j + k - q < m && a[i + q].h == b[j + k - q].h) {
					di = q, dj = k - q;
					k = 48;
					break;
				}
			}
		}
		while (di-- > 0 && i < n) d = ri_or(d, a[i++].b);
		while (dj-- > 0 && j < m) d = ri_or(d, b[j++].b);
	}
	while (i < n) d = ri_or(d, a[i++].b);
	while (j < m) d = ri_or(d, b[j++].b);
	return d;
}
