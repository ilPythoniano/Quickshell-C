// anim: animation clock, easing curves, animation types, Behavior, states and transitions.
//
// Animation objects only describe. Starting one (or a Behavior write, or a state change) builds a tree of
// Jobs, which do the timing the way QAbstractAnimationJob and its groups do. Reversed transitions are built
// as mirrored trees that run forwards.
#include "pathview.h"
#include "scene.h"
#include "loop.h"
#include "modules.h"
#include <ctype.h>

// ---- Clock --------------------------------------------------------------------
static Vec(AnimTick*) ticks;
static int nticks;
static bool ticking;
static Tmr fallback; // drives the animations when no window delivers frames
static void run_fallback(void* ud);
bool anim_active(void) { return nticks > 0; }
void anim_tick_start(AnimTick* t) {
	if (t->on) return;
	t->on = true;
	vec_push(&ticks, t);
	if (!nticks++) timer_start(&fallback, 16, 0, run_fallback, NULL);
}
void anim_tick_stop(AnimTick* t) {
	if (!t->on) return;
	t->on = false;
	for (int i = 0; i < ticks.n; i++)
		if (ticks.d[i] == t) {
			if (ticking) ticks.d[i] = NULL;
			else vec_del(&ticks, i);
			break;
		}
	if (!--nticks) timer_stop(&fallback);
}
static void run_ticks(double now, double next) {
	if (ticking) return;
	ticking = true;
	for (int i = 0, n = ticks.n; i < n; i++)
		if (ticks.d[i]) ticks.d[i]->fn(ticks.d[i]->ud, now);
	ticking = false;
	int k = 0;
	for (int i = 0; i < ticks.n; i++)
		if (ticks.d[i]) ticks.d[k++] = ticks.d[i];
	ticks.n = k;
	if (nticks) timer_start(&fallback, next, 0, run_fallback, NULL);
}
static void run_fallback(void* ud) { run_ticks(now_ms(), 16); }
void anim_run(double now) {
	if (nticks) run_ticks(now, 20);
}

// ---- Easing (QEasingCurve) -------------------------------------------------------
enum { EZ_LINEAR, EZ_INCURVE = 41, EZ_OUTCURVE, EZ_SINECURVE, EZ_COSINECURVE, EZ_BEZIER };
static double ez_in(int fam, double t, double a, double s, double p) {
	switch (fam) {
	case 0: return t * t;
	case 1: return t * t * t;
	case 2: return t * t * t * t;
	case 3: return t * t * t * t * t;
	case 4: return t == 1 ? 1 : 1 - cos(t * M_PI_2);
	case 5: return t == 0 || t == 1 ? t : pow(2, 10 * (t - 1)) - 0.001;
	case 6: return -(sqrt(1 - t * t) - 1);
	default: return t * t * ((s + 1) * t - s);
	}
}
static double ez_out(int fam, double t, double a, double s, double p) {
	double u = t - 1;
	switch (fam) {
	case 0: return -t * (t - 2);
	case 1: return u * u * u + 1;
	case 2: return -(u * u * u * u - 1);
	case 3: return u * u * u * u * u + 1;
	case 4: return sin(t * M_PI_2);
	case 5: return t == 1 ? 1 : 1.001 * (1 - pow(2, -10 * t));
	case 6: return sqrt(1 - u * u);
	default: return u * u * ((s + 1) * u + s) + 1;
	}
}
static double ez_inout(int fam, double t, double a, double s, double p) {
	t *= 2;
	double u = t - 2;
	switch (fam) {
	case 0: return t < 1 ? t * t / 2 : -0.5 * ((t - 1) * (t - 3) - 1);
	case 1: return t < 1 ? 0.5 * t * t * t : 0.5 * (u * u * u + 2);
	case 2: return t < 1 ? 0.5 * t * t * t * t : -0.5 * (u * u * u * u - 2);
	case 3: return t < 1 ? 0.5 * t * t * t * t * t : 0.5 * (u * u * u * u * u + 2);
	case 4: return -0.5 * (cos(M_PI * t / 2) - 1);
	case 5: return t == 0 ? 0 : t == 2 ? 1 : t < 1 ? 0.5 * pow(2, 10 * (t - 1)) - 0.0005 : 0.5 * 1.0005 * (2 - pow(2, -10 * (t - 1)));
	case 6: return t < 1 ? -0.5 * (sqrt(1 - t * t) - 1) : 0.5 * (sqrt(1 - u * u) + 1);
	default: s *= 1.525; return t < 1 ? 0.5 * (t * t * ((s + 1) * t - s)) : 0.5 * (u * u * ((s + 1) * u + s) + 2);
	}
}
static double elastic_shift(double* a, double c, double p) {
	if (*a < c) return *a = c, p / 4;
	return p / (2 * M_PI) * asin(c / *a);
}
static double elastic_in(double t, double b, double c, double a, double p) {
	if (t == 0) return b;
	if (t == 1) return b + c;
	double s = elastic_shift(&a, c, p);
	t -= 1;
	return b - a * pow(2, 10 * t) * sin((t - s) * 2 * M_PI / p);
}
static double elastic_out(double t, double c, double a, double p) {
	if (t == 0) return 0;
	if (t == 1) return c;
	double s = elastic_shift(&a, c, p);
	return a * pow(2, -10 * t) * sin((t - s) * 2 * M_PI / p) + c;
}
static double bounce_out(double t, double c, double a) {
	if (t == 1) return c;
	if (t < 4 / 11.0) return c * (7.5625 * t * t);
	double off = t < 8 / 11.0 ? 6 / 11.0 : t < 10 / 11.0 ? 9 / 11.0 : 21 / 22.0, k = t < 8 / 11.0 ? .75 : t < 10 / 11.0 ? .9375 : .984375;
	t -= off;
	return -a * (1 - (7.5625 * t * t + k)) + c;
}
static double bezier_at(double t, double a, double b, double c, double d) {
	double u = 1 - t;
	return u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d;
}
static double bezier_ease(double x, const float* b, int n) { // n floats: (c1, c2, end) per segment
	double px = 0, py = 0;
	int i = 0;
	for (; i + 12 <= n && b[i + 4] < x; i += 6) px = b[i + 4], py = b[i + 5];
	double lo = 0, hi = 1;
	for (int k = 0; k < 60; k++) { // x(t) is monotonic within a segment
		double m = (lo + hi) / 2;
		if (bezier_at(m, px, b[i], b[i + 2], b[i + 4]) < x) lo = m;
		else hi = m;
	}
	return bezier_at((lo + hi) / 2, py, b[i + 1], b[i + 3], b[i + 5]);
}
double easing_apply(int type, double t, double amplitude, double overshoot, double period, const float* bezier, int nbezier) {
	double a = amplitude, s = overshoot, p = period;
	t = isnan(t) ? 0 : CLAMP(t, 0, 1);
	if (type >= 29 && type <= 32) switch (type) {
		case 29: return elastic_in(t, 0, 1, a, p);
		case 30: return elastic_out(t, 1, a, p);
		case 31: {
			if (t == 0 || t == 1) return t;
			double sh = elastic_shift(&a, 1, p), u = 2 * t - 1;
			return u < 0 ? -0.5 * (a * pow(2, 10 * u) * sin((u - sh) * 2 * M_PI / p)) : a * pow(2, -10 * u) * sin((u - sh) * 2 * M_PI / p) * .5 + 1;
		}
		default: return t < 0.5 ? elastic_out(t * 2, 0.5, a, p) : elastic_in(2 * t - 1, 0.5, 0.5, a, p);
		}
	if (type >= 37 && type <= 40) switch (type) {
		case 37: return 1 - bounce_out(1 - t, 1, a);
		case 38: return bounce_out(t, 1, a);
		case 39: return t < 0.5 ? (1 - bounce_out(1 - 2 * t, 1, a)) / 2 : t == 1 ? 1 : bounce_out(2 * t - 1, 1, a) / 2 + 0.5;
		default: return t < 0.5 ? bounce_out(t * 2, 0.5, a) : 1 - bounce_out(2 - 2 * t, 0.5, a);
		}
	if (type >= 1 && type <= 36) {
		int fam = (type - 1) / 4;
		if (fam == 8) fam = 7; // Back; Elastic (7) is handled above
		switch ((type - 1) % 4) {
		case 0: return ez_in(fam, t, a, s, p);
		case 1: return ez_out(fam, t, a, s, p);
		case 2: return ez_inout(fam, t, a, s, p);
		default: return t < 0.5 ? ez_out(fam, 2 * t, a, s, p) / 2 : ez_in(fam, 2 * t - 1, a, s, p) / 2 + 0.5;
		}
	}
	double sp = sin(t * M_PI - M_PI_2) / 2 + 0.5;
	switch (type) {
	case EZ_INCURVE: {
		double m = CLAMP(1 - t * 2 + 0.3, 0, 1);
		return sp * m + t * (1 - m);
	}
	case EZ_OUTCURVE: {
		double m = CLAMP(1 - (1 - t) * 2 + 0.3, 0, 1);
		return sp * m + t * (1 - m);
	}
	case EZ_SINECURVE: return (sin(t * 2 * M_PI - M_PI_2) + 1) / 2;
	case EZ_COSINECURVE: return (cos(t * 2 * M_PI - M_PI_2) + 1) / 2;
	case EZ_BEZIER: return bezier && nbezier >= 6 ? bezier_ease(t, bezier, nbezier) : t;
	default: return t;
	}
}
static const EnumDef easing_enums[] = {{"Linear", 0}, {"InQuad", 1}, {"OutQuad", 2}, {"InOutQuad", 3}, {"OutInQuad", 4}, {"InCubic", 5}, {"OutCubic", 6}, {"InOutCubic", 7}, {"OutInCubic", 8},
    {"InQuart", 9}, {"OutQuart", 10}, {"InOutQuart", 11}, {"OutInQuart", 12}, {"InQuint", 13}, {"OutQuint", 14}, {"InOutQuint", 15}, {"OutInQuint", 16}, {"InSine", 17}, {"OutSine", 18}, {"InOutSine", 19}, {"OutInSine", 20},
    {"InExpo", 21}, {"OutExpo", 22}, {"InOutExpo", 23}, {"OutInExpo", 24}, {"InCirc", 25}, {"OutCirc", 26}, {"InOutCirc", 27}, {"OutInCirc", 28}, {"InElastic", 29}, {"OutElastic", 30}, {"InOutElastic", 31}, {"OutInElastic", 32},
    {"InBack", 33}, {"OutBack", 34}, {"InOutBack", 35}, {"OutInBack", 36}, {"InBounce", 37}, {"OutBounce", 38}, {"InOutBounce", 39}, {"OutInBounce", 40}, {"InCurve", 41}, {"OutCurve", 42}, {"SineCurve", 43}, {"CosineCurve", 44},
    {"BezierSpline", 45}, {"Bezier", 45}};

// ---- Jobs --------------------------------------------------------------------------
typedef enum { J_SEQ, J_PAR, J_PAUSE, J_PROPS, J_FN, J_PATH, J_SPRING, J_SMOOTH } JKind;
typedef enum { S_STOP, S_PAUSE, S_RUN } JState;
typedef enum { IP_TYPE, IP_REAL, IP_COLOR, IP_ROT } Interp; // IP_TYPE: by the property's type
typedef struct PAct { QObj* o; int slot; Val from, to; bool has_from, sourced; } PAct; // holds references
typedef struct Ease { int type; double amp, over, period; float* bez; int nbez; } Ease;
typedef struct Job Job;
struct Job {
	JKind k;
	JState st;
	bool dead, cont; // cont: group that lasts until all of its open-ended children are done
	Job* up;
	Vec(Job*) ch;
	double dur, cur, total, fin; // fin: when an open-ended job finished inside its group, or -1
	int loops, loop;
	int at, prev_loop;           // groups
	double prev_cur;
	Vec(PAct) acts;
	Ease ez;
	Interp ip;
	int dir;
	bool rev;
	void (*fn)(Job* j);          // J_FN: runs when started; J_PATH: at every step
	QObj* obj;                   // its argument (referenced)
	// Spring and smoothed: one property, state kept across retargeting
	QObj* anim;                  // the describing object (referenced)
	double value, vel, last, target;
	double vi, a, d, tf, tp, td, vp, sp, sd, s, from;
	bool invert, skip;
	// Root
	AnimTick tick;
	double tlast;
	void (*on_state)(void* ud, Job* j, bool running, bool ended);
	void (*on_done)(void* ud, Job* j);
	void* ud;
};
static int job_depth;
static Vec(Job*) graves; // freed once no job code is on the stack
static void motion_gone(Job* j);
static void bury(Job* j) {
	if (j->anim) motion_gone(j);
	for (int i = 0; i < j->ch.n; i++) bury(j->ch.d[i]);
	vec_free(&j->ch);
	for (int i = 0; i < j->acts.n; i++) {
		obj_unref(j->acts.d[i].o);
		val_free(&j->acts.d[i].from);
		val_free(&j->acts.d[i].to);
	}
	vec_free(&j->acts);
	free(j->ez.bez);
	obj_unref(j->obj);
	obj_unref(j->anim);
	free(j);
}
static void jobs_leave(void) {
	if (--job_depth) return;
	while (graves.n) bury(graves.d[--graves.n]);
	vec_free(&graves);
}
static void job_kill(Job* j) {
	j->dead = true;
	j->st = S_STOP;
	anim_tick_stop(&j->tick);
	for (int i = 0; i < j->ch.n; i++) job_kill(j->ch.d[i]);
}
static void job_free(Job* j) { // no callbacks
	if (!j) return;
	job_depth++;
	job_kill(j);
	vec_push(&graves, j);
	jobs_leave();
}
static Job* job_new(JKind k, double dur) {
	Job* j = xcalloc(1, sizeof *j);
	j->k = k;
	j->dur = dur;
	j->loops = 1;
	j->fin = -1;
	return j;
}
static void job_add(Job* g, Job* c) {
	c->up = g;
	vec_push(&g->ch, c);
}
static double job_total_dur(const Job* j);
static double job_dur(const Job* j) {
	if (j->k == J_SPRING || j->k == J_SMOOTH || j->cont) return -1;
	if (j->k > J_PAR) return j->dur;
	double r = 0;
	for (int i = 0; i < j->ch.n; i++) {
		double d = job_total_dur(j->ch.d[i]);
		if (d < 0) return -1;
		r = j->k == J_SEQ ? r + d : MAX(r, d);
	}
	return r;
}
static double job_total_dur(const Job* j) {
	double d = job_dur(j);
	return d <= 0 ? d : j->loops < 0 ? -1 : d * j->loops;
}
static double job_actual(const Job* c) {
	double d = job_total_dur(c);
	return d == -1 && c->fin >= 0 && (c->loops - 1 == c->loop || c->st == S_STOP) ? c->fin : d;
}
static void job_set_state(Job* j, JState ns);
static void job_set_time(Job* j, double t);
static void job_stop(Job* j) { job_set_state(j, S_STOP); }
static void job_loop_changed(Job* j) { // start values are read again on every loop of the root
	for (int i = 0; i < j->acts.n; i++) j->acts.d[i].sourced = false;
	for (int i = 0; i < j->ch.n; i++) job_loop_changed(j->ch.d[i]);
}

// Values
static Val val_conv(const Val* v, VType t) {
	Val r;
	if (v->t == t) return val_dup(*v);
	if (t == T_INT && v->t == T_REAL) return v_int((int) CLAMP(round(v->d), INT32_MIN, INT32_MAX));
	JSValue j = val_to_js(v);
	if (!val_from_js(j, t, NULL, &r)) r = (Val) {.t = (uint8_t) t};
	JS_FreeValue(js, j);
	return r;
}
static void prop_write(QObj* o, int slot, const Val* v) {
	if (obj_alive(o)) set_slot(o, slot, val_conv(v, slot_type(o, slot)), SET_DIRECT);
}
static Val prop_read(QObj* o, int slot) {
	Watch* save = cur_watch;
	cur_watch = NULL;
	Val v = val_dup(*slot_get(o, slot));
	cur_watch = save;
	return v;
}
static double lerp(double a, double b, double p) { return a + (b - a) * p; }
static uint32_t lerp_color(uint32_t a, uint32_t b, double p) {
	uint32_t r = 0;
	for (int s = 0; s < 32; s += 8) r |= (uint32_t) CLAMP((int) lerp(a >> s & 255, b >> s & 255, p), 0, 255) << s;
	return r;
}
static bool lerp_js(JSValueConst a, JSValueConst b, double p, Val* out) { // numbers, colours, points, sizes, rects, vectors
	if (JS_IsNumber(b)) return *out = v_js(JS_NewNumber(js, lerp(JS_IsNumber(a) ? js_num(a) : 0, js_num(b), p))), true;
	if (!JS_IsObject(b) || !JS_IsObject(a)) return false;
	uint32_t ca, cb;
	if (JS_GetOpaque(b, cls_color) && js_to_color(a, &ca) && js_to_color(b, &cb)) return *out = v_js(js_make_color(lerp_color(ca, cb, p))), true;
	static const char* keys[] = {"x", "y", "z", "w", "width", "height"};
	JSValue proto = JS_GetPrototype(js, b), r = JS_NewObjectProto(js, proto);
	JS_FreeValue(js, proto);
	bool any = false;
	for (int i = 0; i < LEN(keys); i++) {
		double x = js_prop_num(a, keys[i], NAN), y = js_prop_num(b, keys[i], NAN);
		if (isnan(x) || isnan(y)) continue;
		js_set(r, keys[i], JS_NewNumber(js, lerp(x, y, p)));
		any = true;
	}
	if (any) *out = v_js(r);
	else JS_FreeValue(js, r);
	return any;
}
static bool interpolate(const Job* j, const PAct* a, double p, Val* out) {
	switch (j->ip) {
	case IP_REAL: return *out = v_real(lerp(a->from.d, a->to.d, p)), true;
	case IP_COLOR: return *out = v_color(lerp_color(a->from.c, a->to.c, p)), true;
	case IP_ROT: {
		double f = a->from.d, t = a->to.d, d = t - f;
		if (!isfinite(d)) d = 0;
		if (j->dir == 1) d = d > 180 ? d - 360 * ceil((d - 180) / 360) : d < -180 ? d + 360 * ceil((-180 - d) / 360) : d;
		else if (j->dir == 2 && d < 0) d += 360 * ceil(-d / 360);
		else if (j->dir == 3 && d > 0) d -= 360 * ceil(d / 360);
		return *out = v_real(f + d * p), true;
	}
	default: break;
	}
	switch (a->to.t) {
	case T_INT: return *out = v_int((int) lerp(a->from.i, a->to.i, p)), true;
	case T_REAL: return *out = v_real(lerp(a->from.d, a->to.d, p)), true;
	case T_COLOR: return *out = v_color(lerp_color(a->from.c, a->to.c, p)), true;
	case T_VAR: return lerp_js(val_js(&a->from), val_js(&a->to), p, out);
	default: return false; // only the final value is written
	}
}
static VType interp_type(const Job* j, const PAct* a) { return j->ip == IP_TYPE ? slot_type(a->o, a->slot) : j->ip == IP_COLOR ? T_COLOR : T_REAL; }
static void props_step(Job* j) {
	double p = easing_apply(j->ez.type, j->dur <= 0 ? 1 : (j->rev ? j->dur - j->cur : j->cur) / j->dur, j->ez.amp, j->ez.over, j->ez.period, j->ez.bez, j->ez.nbez);
	if (j->rev) p = j->dur <= 0 ? 1 : 1 - p;
	for (int i = 0; i < j->acts.n && !j->dead; i++) {
		PAct* a = &j->acts.d[i];
		if (!obj_alive(a->o)) continue;
		if (p == 1) {
			prop_write(a->o, a->slot, &a->to);
			continue;
		}
		if (!a->has_from && !a->sourced) {
			Val v = prop_read(a->o, a->slot);
			val_free(&a->from);
			a->from = val_conv(&v, interp_type(j, a));
			val_free(&v);
			a->sourced = true;
		}
		Val v;
		if (interpolate(j, a, p, &v)) {
			prop_write(a->o, a->slot, &v);
			val_free(&v);
		}
	}
}
static void spring_step(Job* j, double t);
static void smooth_step(Job* j, double t);
static void smooth_init(Job* j);
static void spring_init(Job* j);

// Groups
static Job* group_cur(Job* g) { return g->at >= 0 && g->at < g->ch.n ? g->ch.d[g->at] : NULL; }
static void seq_activate(Job* g, bool intermediate) {
	Job* c = group_cur(g);
	if (!c || g->st == S_STOP) return;
	job_stop(c);
	if (g->dead) return;
	if (job_total_dur(c) == -1) c->fin = -1;
	job_set_state(c, S_RUN);
	if (!g->dead && !intermediate && g->st == S_PAUSE) job_set_state(c, S_PAUSE);
}
static void seq_set(Job* g, int i, bool intermediate) {
	if (i == g->at) return;
	Job* c = group_cur(g);
	if (c) job_stop(c);
	if (g->dead) return;
	g->at = i;
	seq_activate(g, intermediate);
}
static void seq_restart(Job* g) {
	g->prev_loop = 0;
	if (g->at == 0) seq_activate(g, false);
	else seq_set(g, 0, false);
}
static bool seq_at_end(Job* g) {
	Job* c = group_cur(g);
	return c && g->loop == g->loops - 1 && g->at == g->ch.n - 1 && c->cur == job_actual(c);
}
static void seq_step(Job* g) {
	Job* c = group_cur(g);
	if (!c) return;
	double off = 0, d = 0;
	int i = 0;
	bool after = false;
	for (; i < g->ch.n; i++) {
		d = job_actual(g->ch.d[i]);
		if (d == -1 || g->cur < off + d) break;
		if (i == g->at) after = true;
		off += d;
	}
	if (i == g->ch.n) i--, off -= d;
	if (g->prev_loop < g->loop) { // finish the previous loop
		for (int k = g->at; k < g->ch.n && !g->dead; k++) {
			seq_set(g, k, true);
			if (!g->dead) job_set_time(g->ch.d[k], job_actual(g->ch.d[k]));
		}
		if (g->dead) return;
		if (g->ch.n == 1) seq_activate(g, false);
		else seq_set(g, 0, true);
		after = true;
	}
	if (g->at != i && after)
		for (int k = g->at; k < i && !g->dead; k++) {
			seq_set(g, k, true);
			if (!g->dead) job_set_time(g->ch.d[k], job_actual(g->ch.d[k]));
		}
	if (g->dead) return;
	seq_set(g, i, false);
	if (g->dead) return;
	double t = g->cur - off;
	job_set_time(g->ch.d[i], t);
	if (g->dead) return;
	if (seq_at_end(g)) {
		g->cur += g->ch.d[i]->cur - t;
		job_stop(g);
		if (g->dead) return;
	}
	g->prev_loop = g->loop;
}
static bool par_should_start(Job* g, Job* c, bool at_end) {
	double d = job_total_dur(c);
	if (d == -1) return c->fin == -1;
	return at_end ? g->cur <= d : g->cur < d;
}
static void par_apply_state(Job* g, Job* c) {
	if (g->st == S_RUN) job_set_state(c, S_RUN);
	else if (g->st == S_PAUSE) {
		job_set_state(c, S_RUN);
		if (!g->dead) job_set_state(c, S_PAUSE);
	}
}
static void par_step(Job* g) {
	if (g->loop > g->prev_loop) {
		double d = job_dur(g);
		if (d > 0)
			for (int i = 0; i < g->ch.n && !g->dead; i++)
				if (g->ch.d[i]->st != S_STOP) job_set_time(g->ch.d[i], d);
	}
	for (int i = 0; i < g->ch.n && !g->dead; i++) {
		Job* c = g->ch.d[i];
		double d = job_total_dur(c);
		if (g->loop > g->prev_loop || par_should_start(g, c, g->prev_cur > d)) {
			if (c->st == S_STOP) par_apply_state(g, c);
			if (g->dead) return;
		}
		if (c->st == g->st) {
			job_set_time(c, g->cur);
			if (g->dead) return;
			if (d > 0 && g->cur > d) job_stop(c);
		}
	}
	g->prev_loop = g->loop;
	g->prev_cur = g->cur;
}
static void group_child_done(Job* g, Job* c) { // an open-ended child finished
	if (g->k == J_SEQ) {
		if (group_cur(g) != c) return;
		c->fin = c->cur;
		if (g->at + 1 < g->ch.n) seq_set(g, g->at + 1, false);
		if (!g->dead && seq_at_end(g)) job_stop(g);
		return;
	}
	c->fin = c->cur;
	double max = 0;
	for (int i = 0; i < g->ch.n; i++) {
		Job* k = g->ch.d[i];
		double d = job_total_dur(k);
		if (d == -1 && k->fin < 0) return;
		max = MAX(max, d == -1 ? k->fin : d);
	}
	if (g->cont || (g->loop == g->loops - 1 && g->cur >= max)) job_stop(g);
}
static void group_state(Job* g, JState ns, JState old) {
	if (g->k == J_SEQ) {
		Job* c = group_cur(g);
		if (!g->ch.n) return;
		if (ns == S_STOP) {
			if (c) job_stop(c);
		} else if (c && ns == S_PAUSE && old == c->st && old == S_RUN) job_set_state(c, S_PAUSE);
		else if (c && ns == S_RUN && old == c->st && old == S_PAUSE) job_set_state(c, S_RUN);
		else seq_restart(g);
		return;
	}
	if (ns == S_RUN && old == S_STOP) g->prev_loop = 0, g->prev_cur = 0;
	for (int i = 0; i < g->ch.n && !g->dead; i++) {
		Job* c = g->ch.d[i];
		if (ns == S_STOP) job_stop(c);
		else if (ns == S_PAUSE) {
			if (c->st == S_RUN) job_set_state(c, S_PAUSE);
		} else {
			if (old == S_STOP) {
				job_stop(c);
				c->fin = -1;
			}
			if (!g->dead && par_should_start(g, c, old == S_STOP)) job_set_state(c, S_RUN);
		}
	}
}
static void job_tick(void* ud, double now) {
	Job* j = ud;
	double dt = now - j->tlast;
	if (dt <= 0) return;
	if (j->total == 0) dt = MIN(dt, 20); // whatever delayed the first frame is not part of the animation
	j->tlast = now;
	job_depth++;
	job_set_time(j, j->total + dt);
	jobs_leave();
}
static void job_step(Job* j) {
	switch (j->k) {
	case J_SEQ: seq_step(j); break;
	case J_PAR: par_step(j); break;
	case J_PROPS: if (j->st != S_STOP) props_step(j); break;
	case J_PATH: if (j->st != S_STOP) j->fn(j); break;
	case J_SPRING: if (j->st != S_STOP) spring_step(j, j->cur); break;
	case J_SMOOTH: if (j->st != S_STOP) smooth_step(j, j->cur); break;
	default: break;
	}
}
static void job_set_time(Job* j, double t) {
	t = MAX(t, 0);
	double d = job_dur(j), td = d <= 0 ? d : j->loops < 0 ? -1 : d * j->loops;
	if (td != -1) t = MIN(t, td);
	j->total = t;
	int old = j->loop;
	j->loop = d <= 0 ? 0 : (int) MIN(t / d, 1e9);
	if (j->loop == j->loops) {
		j->cur = MAX(0, d);
		j->loop = MAX(0, j->loops - 1);
	} else j->cur = d <= 0 ? t : t - d * j->loop;
	if (j->loop != old && !j->up) job_loop_changed(j);
	job_step(j);
	if (!j->dead && j->total == td) job_stop(j);
}
static void job_set_state(Job* j, JState ns) {
	JState old = j->st;
	if (old == ns || j->loops == 0 || j->dead) return;
	double cur = j->cur;
	int loop = j->loop;
	if (ns != S_STOP && old == S_STOP) j->cur = j->total = 0;
	j->st = ns;
	bool top = !j->up || j->up->st == S_STOP;
	if (!j->up) {
		if (ns == S_RUN) {
			j->tick.fn = job_tick;
			j->tick.ud = j;
			j->tlast = now_ms();
			anim_tick_start(&j->tick);
		} else anim_tick_stop(&j->tick);
		if (ns == S_RUN && old == S_STOP) job_loop_changed(j);
	}
	if (j->k <= J_PAR) group_state(j, ns, old);
	else if (ns == S_RUN && old == S_STOP) {
		if (j->k == J_FN) j->fn(j);
		else if (j->k == J_SMOOTH) smooth_init(j);
		else if (j->k == J_SPRING) spring_init(j);
	}
	if (j->dead || j->st != ns) return;
	double d = job_dur(j);
	bool ended = ns == S_STOP && (d == -1 || j->loops < 0 || cur + d * loop == d * j->loops);
	if (j->on_state) j->on_state(j->ud, j, ns != S_STOP, ended);
	if (j->dead || j->st != ns) return;
	if (ns == S_RUN && old == S_STOP) {
		j->loop = 0;
		if (top) job_set_time(j, j->total);
	} else if (ended) {
		if (j->on_done) j->on_done(j->ud, j);
		if (!j->dead && j->up && !j->up->dead && (d == -1 || j->loops < 0)) group_child_done(j->up, j);
	}
}
static void job_do(Job* j, JState ns) {
	job_depth++;
	job_set_state(j, ns);
	jobs_leave();
}

// ---- Spring and smoothed motion --------------------------------------------------------
enum { AB_RUNNING, AB_PAUSED, AB_RTE, AB_LOOPS, AB_NSLOTS };
enum { PA_DURATION = AB_NSLOTS, PA_FROM, PA_TO, PA_TARGET, PA_PROPERTY, PA_PROPERTIES, PA_TARGETS, PA_EXCLUDE, PA_ETYPE, PA_EAMP, PA_EOVER, PA_EPERIOD, PA_EBEZ, PA_NSLOTS };
enum { NA_FROM = PA_NSLOTS, NA_TO, NA_NSLOTS };
enum { RA_DIR = NA_NSLOTS, RA_NSLOTS };
enum { SP_VELOCITY = NA_NSLOTS, SP_SPRING, SP_DAMPING, SP_EPSILON, SP_MODULUS, SP_MASS, SP_NSLOTS };
enum { SM_VELOCITY = NA_NSLOTS, SM_REVERSING, SM_MAXEASE, SM_NSLOTS };
typedef struct Act { // one property change of a state or Behavior
	QObj* o; int slot;             // referenced
	QObj* so; const char* sprop;   // as written, before following aliases
	Val from, to;
	Binding* bind;                 // instead of `to`
	bool restore, touched, no_apply;
	QObj* script;                  // StateChangeScript, instead of a property
} Act;
typedef struct Acts { Act* d; int n, cap; QObj* item; } Acts; // item: what animations without a target act on (view transitions)
typedef struct Anim Anim;
struct Anim {
	QObj o;
	Job* (*build)(Anim* a, Acts* acts, bool rev);
	Job* job;
	QObj* dt; int dslot;           // default target: `on x`, Behavior (referenced)
	const char* fixed;             // property of an Animator, or defaults of RotationAnimation
	bool from_def, to_def, no_start, nouser, soft_fixed;
	Interp ip;
	int sfrom, sto;
	QMember* script; Doc* doc; Ctx* ctx;
	Vec(Job*) live;                // spring and smoothed jobs whose velocity carries over
};
static double num(const Anim* a, int slot) { return a->o.v[slot].d; }
static void live_add(Job* j) {
	Anim* a = (Anim*) j->anim;
	if (obj_alive(j->anim)) vec_push(&a->live, j);
}
static void motion_gone(Job* j) {
	Anim* a = (Anim*) j->anim;
	for (int i = a->live.n - 1; i >= 0; i--)
		if (a->live.d[i] == j) vec_del(&a->live, i);
}
static void spring_init(Job* j) {
	j->last = 0;
	Val v = prop_read(j->acts.d[0].o, j->acts.d[0].slot);
	j->value = val_num(&v);
	val_free(&v);
	if (isnan(j->value)) j->value = 0;
	j->target = j->acts.d[0].to.d;
}
static void motion_write(Job* j, double v) {
	Val r = v_real(v);
	prop_write(j->acts.d[0].o, j->acts.d[0].slot, &r);
}
static void spring_step(Job* j, double t) {
	Anim* a = (Anim*) j->anim;
	if (!obj_alive(j->anim) || !obj_alive(j->acts.d[0].o)) return job_stop(j);
	double maxv = num(a, SP_VELOCITY), spring = num(a, SP_SPRING), damp = num(a, SP_DAMPING), eps = num(a, SP_EPSILON), mod = num(a, SP_MODULUS), mass = num(a, SP_MASS);
	bool stop = false;
	if (spring <= 0 && maxv <= 0) {
		j->value = j->target;
		stop = true;
	} else {
		double el = t - j->last, to = j->target;
		if (el <= 0 || (spring > 0 && el < 16)) return;
		if (mod > 0) j->value = fmod(j->value, mod), to = fmod(to, mod);
		if (spring > 0) {
			int n = (int) (el / 16);
			j->last = t - (el - n * 16);
			for (int i = 0; i < n; i++) {
				double diff = to - j->value;
				if (mod > 0 && fabs(diff) > mod / 2) diff += diff < 0 ? mod : -mod;
				j->vel += (spring * diff - damp * j->vel) / (mass > 0 ? mass : 1);
				if (maxv > 0) j->vel = CLAMP(j->vel, -maxv, maxv);
				j->value += j->vel * 16 / 1000;
				if (mod > 0 && (j->value = fmod(j->value, mod)) < 0) j->value += mod;
			}
			if (fabs(j->vel) < eps && fabs(to - j->value) < eps) j->vel = 0, j->value = to, stop = true;
		} else {
			double move = el * maxv / 1000, diff = to - j->value;
			j->last = t;
			if (mod > 0 && fabs(diff) > mod / 2) diff += diff < 0 ? mod : -mod;
			if (fabs(diff) <= move) j->value = to, stop = true;
			else {
				j->value += diff > 0 ? move : -move;
				if (mod > 0 && (j->value = fmod(j->value, mod)) < 0) j->value += mod;
			}
		}
	}
	motion_write(j, j->value);
	if (stop && !j->dead) job_stop(j);
}
static bool smooth_plan(Job* j) {
	Anim* a = (Anim*) j->anim;
	double vel = num(a, SM_VELOCITY), user = a->o.v[PA_DURATION].i, met = a->o.v[SM_MAXEASE].d;
	double s = fabs(j->target - j->from), vi = j->vi, tf;
	if (user >= 0 && vel > 0) tf = MIN(s / vel, user / 1000);
	else if (user >= 0) tf = user / 1000;
	else if (vel > 0) tf = s / vel;
	else return false;
	if (tf <= 0) return false;
	j->s = s;
	j->tf = tf;
	if (met == 0) {
		j->a = j->d = j->tp = j->sp = 0;
		j->td = tf;
		j->vp = s / tf;
		j->sd = s;
	} else if (met > 0 && tf > met / 1000) {
		met /= 1000;
		j->td = tf - met;
		double c1 = j->td, c2 = met * vi - tf * vel, c3 = -0.5 * met * vi * vi;
		j->vp = (-c2 + sqrt(c2 * c2 - 4 * c1 * c3)) / (2 * c1);
		j->a = j->d = j->vp / met;
		j->tp = (j->vp - vi) / j->a;
		j->sp = vi * j->tp + 0.5 * j->a * j->tp * j->tp;
		j->sd = j->sp + (j->td - j->tp) * j->vp;
	} else {
		double c1 = 0.25 * tf * tf, c2 = 0.5 * vi * tf - s, c3 = -0.25 * vi * vi;
		double acc = (-c2 + sqrt(c2 * c2 - 4 * c1 * c3)) / (2 * c1);
		j->a = j->d = acc;
		j->tp = j->td = 0.5 * tf - 0.5 * vi / acc;
		j->vp = acc * j->tp + vi;
		j->sp = j->sd = 0.5 * acc * j->tp * j->tp + vi * j->tp;
	}
	return true;
}
static void smooth_init(Job* j) { // j->vel: speed along the previous direction (j->invert)
	Anim* a = (Anim*) j->anim;
	if (!obj_alive(j->anim) || !obj_alive(j->acts.d[0].o)) return job_stop(j);
	Val v = prop_read(j->acts.d[0].o, j->acts.d[0].slot);
	j->from = val_num(&v);
	val_free(&v);
	if (isnan(j->from)) j->from = 0;
	j->target = j->acts.d[0].to.d;
	j->last = 0;
	if (num(a, SM_VELOCITY) == 0 || j->target == j->from) return job_stop(j);
	bool up = j->target > j->from;
	j->vi = j->vel;
	if (j->vel != 0 && j->invert == up) switch (a->o.v[SM_REVERSING].i) {
		case 1: j->vi = 0; break;
		case 2:
			j->vel = 0;
			motion_write(j, j->target);
			if (!j->dead) job_stop(j);
			return;
		default: j->vi = -j->vel;
		}
	j->vel = j->vi;
	j->invert = !up;
	if (!smooth_plan(j)) {
		motion_write(j, j->target);
		if (!j->dead) job_stop(j);
	}
}
static void smooth_step(Job* j, double t) {
	double x;
	t /= 1000;
	if (t < j->tp) x = 0.5 * j->a * t * t + j->vi * t, j->vel = j->vi + t * j->a;
	else if (t < j->td) x = j->sp + (t - j->tp) * j->vp, j->vel = j->vp;
	else if (t < j->tf) {
		double u = t - j->td;
		x = j->sd - 0.5 * j->d * u * u + j->vp * u;
		j->vel = j->vp - u * j->d;
	} else {
		j->vel = 0;
		motion_write(j, j->target);
		if (!j->dead) job_stop(j);
		return;
	}
	motion_write(j, j->from + (j->invert ? -x : x));
}

// ---- Animation ---------------------------------------------------------------------------
static int sig_started, sig_stopped, sig_finished;
static void set_flag(QObj* o, int slot, bool v) { // changes the value, the caller notifies
	slot_store(o, slot, v_bool(v));
}
static void anim_set_running(Anim* a, bool r);
static void anim_done(void* ud, Job* j) {
	Anim* a = ud;
	QObj* o = &a->o;
	bool was = o->v[AB_RUNNING].b, rte = o->v[AB_RTE].b;
	obj_ref(o);
	if (was) {
		set_flag(o, AB_RUNNING, false);
		if (o->v[AB_PAUSED].b) set_bool(o, AB_PAUSED, false);
	}
	j->loops = o->v[AB_LOOPS].i < 0 ? -1 : o->v[AB_LOOPS].i;
	if ((was || rte) && obj_alive(o)) emit0(o, sig_stopped);
	if (was && obj_alive(o)) slot_notify(o, AB_RUNNING);
	if ((was || rte) && obj_alive(o)) emit0(o, sig_finished);
	obj_unref(o);
}
static void anim_set_running(Anim* a, bool r) {
	QObj* o = &a->o;
	if (!(o->fl & OF_COMPLETE)) {
		if (!r) a->no_start = true;
		if (o->v[AB_RUNNING].b != r) {
			set_flag(o, AB_RUNNING, r);
			slot_notify(o, AB_RUNNING);
		}
		return;
	}
	if (o->v[AB_RUNNING].b == r) return;
	if (a->nouser) {
		warn("%s: setRunning() cannot be used on non-root animation nodes.", o->type->name);
		return;
	}
	set_flag(o, AB_RUNNING, r);
	obj_ref(o);
	job_depth++;
	int loops = o->v[AB_LOOPS].i < 0 ? -1 : o->v[AB_LOOPS].i;
	if (r) {
		if (o->v[AB_RTE].b && loops != 1 && a->job && a->job->st == S_RUN) // restarted before the last loop ended: go on
			a->job->loops = loops < 0 ? -1 : a->job->loop + loops;
		else {
			emit0(o, sig_started);
			if (obj_alive(o) && o->v[AB_RUNNING].b) {
				Acts none = {0};
				Job* old = a->job;
				a->job = a->build(a, &none, false);
				a->job->loops = loops;
				a->job->on_done = anim_done;
				a->job->ud = a;
				job_free(old);
				job_set_state(a->job, S_RUN);
			}
		}
		if (obj_alive(o) && o->v[AB_RUNNING].b) slot_notify(o, AB_RUNNING);
	} else {
		if (o->v[AB_PAUSED].b) set_bool(o, AB_PAUSED, false);
		if (obj_alive(o) && a->job) {
			if (o->v[AB_RTE].b) {
				if (loops != 1) a->job->loops = a->job->loop + 1; // finish the current loop
			} else {
				job_set_state(a->job, S_STOP);
				if (obj_alive(o)) emit0(o, sig_stopped);
			}
		}
		if (obj_alive(o)) slot_notify(o, AB_RUNNING);
	}
	jobs_leave();
	obj_unref(o);
}
static bool set_running(QObj* o, int slot, const Val* v) { return anim_set_running((Anim*) o, v->b), true; }
static bool set_paused(QObj* o, int slot, const Val* v) {
	Anim* a = (Anim*) o;
	if (o->v[slot].b == v->b) return true;
	if (a->nouser) {
		warn("%s: setPaused() cannot be used on non-root animation nodes.", o->type->name);
		return true;
	}
	set_flag(o, slot, v->b);
	if (o->fl & OF_COMPLETE && a->job && a->job->st != S_STOP) job_do(a->job, v->b ? S_PAUSE : S_RUN);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void anim_complete(QObj* o) {
	bool p = o->v[AB_PAUSED].b;
	if (o->v[AB_PAUSED].b) set_flag(o, AB_PAUSED, false);
	if (o->v[AB_RUNNING].b) {
		set_flag(o, AB_RUNNING, false);
		anim_set_running((Anim*) o, true);
	}
	if (p && obj_alive(o)) set_paused(o, AB_PAUSED, &(Val) {.b = true, .t = T_BOOL});
}
static void anim_destroy(QObj* o) {
	Anim* a = (Anim*) o;
	job_free(a->job);
	a->job = NULL;
	obj_unref(a->dt);
	a->dt = NULL;
	ctx_unref(a->ctx);
	a->ctx = NULL;
	vec_free(&a->live);
}
static void anim_set_target(QObj* o, QObj* t, int slot) {
	Anim* a = (Anim*) o;
	obj_ref(t);
	obj_unref(a->dt);
	a->dt = t;
	a->dslot = slot;
	if (!a->no_start && !(o->fl & OF_COMPLETE)) anim_set_running(a, true);
}
static JSValue am_start(QObj* o, int argc, JSValueConst* argv) { return anim_set_running((Anim*) o, true), JS_UNDEFINED; }
static JSValue am_stop(QObj* o, int argc, JSValueConst* argv) { return anim_set_running((Anim*) o, false), JS_UNDEFINED; }
static JSValue am_restart(QObj* o, int argc, JSValueConst* argv) {
	anim_set_running((Anim*) o, false);
	if (obj_alive(o)) anim_set_running((Anim*) o, true);
	return JS_UNDEFINED;
}
static JSValue am_pause(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AB_PAUSED, true), JS_UNDEFINED; }
static JSValue am_resume(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AB_PAUSED, false), JS_UNDEFINED; }
static JSValue am_complete(QObj* o, int argc, JSValueConst* argv) {
	Anim* a = (Anim*) o;
	if (o->v[AB_RUNNING].b && a->job) {
		job_depth++;
		job_set_time(a->job, job_dur(a->job));
		jobs_leave();
	}
	return JS_UNDEFINED;
}
static const PropDef anim_props[] = {{AB_RUNNING, "running", T_BOOL, .set = set_running}, {AB_PAUSED, "paused", T_BOOL, .set = set_paused}, {AB_RTE, "alwaysRunToEnd", T_BOOL}, {AB_LOOPS, "loops", T_INT, .def = 1}};
static const SigDef anim_sigs[] = {{"started", NULL}, {"stopped", NULL}, {"finished", NULL}};
static const MethodDef anim_methods[] = {{"start", am_start, 0}, {"stop", am_stop, 0}, {"restart", am_restart, 0}, {"pause", am_pause, 0}, {"resume", am_resume, 0}, {"complete", am_complete, 0}};
static const EnumDef anim_enums[] = {{"Infinite", -2}};
static TypeDef t_anim = {.name = "Animation", .module = "QtQuick", .size = sizeof(Anim), .nslots = AB_NSLOTS, PROPS(anim_props), SIGS(anim_sigs), METHODS(anim_methods), ENUMS(anim_enums),
    .fl = TF_UNCREATABLE, .complete = anim_complete, .destroy = anim_destroy, .set_target = anim_set_target};

// ---- PropertyAnimation and relatives ----------------------------------------------------------
static Job* anim_job(Anim* a, Acts* acts, bool rev) {
	Job* j = a->build(a, acts, rev);
	int l = a->o.v[AB_LOOPS].i;
	j->loops = l < 0 ? -1 : l;
	return j;
}
static bool list_has(const Val* v, const QObj* o) {
	for (int i = 0; v->l && i < v->l->n; i++)
		if (v->l->d[i] == o) return true;
	return false;
}
typedef struct { const char* n[16]; int c; char* buf; } Names;
static void names_add(Names* s, char* list) { // cuts `list` in place
	char* save;
	for (char* p = strtok_r(list, ",", &save); p && s->c < LEN(s->n); p = strtok_r(NULL, ",", &save)) {
		while (isspace((unsigned char) *p)) p++;
		char* e = p + strlen(p);
		while (e > p && isspace((unsigned char) e[-1])) *--e = 0;
		if (*p) s->n[s->c++] = atom_str(atom_of(p));
	}
}
static void names_from(Names* s, const char* a) {
	char* t = xstrdup(a);
	names_add(s, t);
	free(t);
}
static bool names_has(const Names* s, const char* n) {
	for (int i = 0; n && i < s->c; i++)
		if (!strcmp(s->n[i], n)) return true;
	return false;
}
typedef struct { QObj* target; const Val *targets, *exclude; const char *prop, *props; Val to, from; bool to_def, from_def, use_type; Interp ip; } Sel;
static bool find_prop(QObj* o, const char* name, QObj** ro, int* slot) {
	Target t = {.o = o};
	if (!obj_alive(o) || !target_path(&t, name) || !target_settle(&t) || !t.m || t.m->k != K_PROP) return false;
	*ro = t.o;
	*slot = t.m->idx;
	return true;
}
static void pact_add(Job* j, const Sel* s, QObj* o, int slot, const Val* to) {
	PAct p = {.o = obj_ref(o), .slot = slot, .has_from = s->from_def};
	VType t = interp_type(j, &p);
	if (s->from_def) p.from = val_conv(&s->from, t);
	p.to = val_conv(to, t);
	vec_push(&j->acts, p);
}
static void select_props(Anim* a, Job* j, const Sel* s, Acts* acts) {
	Names n = {0};
	names_from(&n, s->props);
	names_from(&n, s->prop);
	QObj* one[1] = {s->target};
	QObj** tg = one;
	int nt = s->target ? 1 : 0;
	Vec(QObj*) all = {0};
	for (int i = 0; s->targets->l && i < s->targets->l->n; i++) vec_push(&all, s->targets->l->d[i]);
	if (all.n) {
		if (s->target) vec_push(&all, s->target);
		tg = all.d;
		nt = all.n;
	}
	bool use_type = !n.c && s->use_type, sel = n.c || nt || (s->exclude->l && s->exclude->l->n), dflt = false;
	if (a->fixed && !a->soft_fixed) n.c = 0, names_from(&n, a->fixed), sel = nt > 0;
	if (obj_alive(a->dt) && !sel) {
		dflt = true;
		one[0] = a->dt;
		nt = 1;
		n.c = 0;
		n.n[n.c++] = slot_info(a->dt, a->dslot)->cname;
	} else if (obj_alive(a->dt) && !nt) one[0] = a->dt, nt = 1;
	if (!nt && obj_alive(acts->item)) one[0] = acts->item, nt = 1;
	if (!n.c && a->fixed) names_from(&n, a->fixed);
	bool explicit = false;
	if (s->to_def)
		for (int i = 0; i < n.c; i++)
			for (int k = 0; k < nt; k++) {
				QObj* o = a->dt;
				int slot = a->dslot;
				if (!dflt && !find_prop(tg[k], n.n[i], &o, &slot)) {
					if (obj_alive(tg[k])) warn("%s: Cannot animate non-existent property \"%s\"", a->o.type->name, n.n[i]);
					continue;
				}
				if (slot_info(o, slot)->fl & PF_RO) {
					warn("%s: Cannot animate read-only property \"%s\"", a->o.type->name, n.n[i]);
					continue;
				}
				pact_add(j, s, o, slot, &s->to);
				explicit = true;
				for (int m = 0; m < acts->n; m++)
					if (acts->d[m].o == o && acts->d[m].slot == slot) acts->d[m].touched = true;
			}
	for (int i = 0; !explicit && i < acts->n; i++) {
		Act* c = &acts->d[i];
		if (!c->o || !obj_alive(c->o) || c->no_apply) continue;
		bool ot = nt == 0;
		for (int k = 0; k < nt; k++) ot |= tg[k] == c->o || tg[k] == c->so;
		if (!ot || list_has(s->exclude, c->o) || (c->so && list_has(s->exclude, c->so))) continue;
		VType t = slot_type(c->o, c->slot);
		if (!(dflt ? c->o == a->dt && c->slot == a->dslot : names_has(&n, slot_info(c->o, c->slot)->cname) || names_has(&n, c->sprop) || (use_type && s->ip == IP_COLOR && t == T_COLOR))) continue;
		pact_add(j, s, c->o, c->slot, s->to_def ? &s->to : &c->to);
		c->touched = true;
	}
	vec_free(&all);
}
static Sel anim_sel(Anim* a) {
	const Val* v = a->o.v;
	return (Sel) {slot_obj(&a->o, PA_TARGET), &v[PA_TARGETS], &v[PA_EXCLUDE], str_c(v[PA_PROPERTY].s), str_c(v[PA_PROPERTIES].s), v[a->sto], v[a->sfrom], a->to_def, a->from_def, a->ip == IP_COLOR, a->ip};
}
static Ease read_ease(const Val* v) { // v: type, amplitude, overshoot, period, bezierCurve
	Ease e = {v[0].i, v[1].d, v[2].d, v[3].d, NULL, 0};
	int n = e.type == EZ_BEZIER ? js_len(val_js(&v[4])) : 0;
	if (n < 6 || n % 6 || n > 6000) return e;
	e.bez = xmalloc(sizeof(float) * (size_t) n);
	e.nbez = n;
	for (int i = 0; i < n; i++) {
		JSValue x = js_at(val_js(&v[4]), i);
		double d = js_num(x);
		e.bez[i] = isnan(d) ? 0 : (float) d;
		JS_FreeValue(js, x);
	}
	return e;
}
static Job* build_prop(Anim* a, Acts* acts, bool rev) {
	Job* j = job_new(J_PROPS, MAX(a->o.v[PA_DURATION].i, 0));
	Sel s = anim_sel(a);
	j->ip = a->ip;
	j->rev = rev;
	j->ez = read_ease(&a->o.v[PA_ETYPE]);
	if (a->ip == IP_ROT) j->dir = a->o.v[RA_DIR].i;
	select_props(a, j, &s, acts);
	return j;
}
static TypeDef t_smoothanim;
// A velocity-driven job per property; one still running for the same property hands over its speed.
static Job* build_motion(Anim* a, Acts* acts, bool rev) {
	Job *g = job_new(J_PAR, 0), *tmp = job_new(J_PROPS, 0);
	Sel s = anim_sel(a);
	g->cont = true;
	tmp->ip = IP_REAL;
	select_props(a, tmp, &s, acts);
	typeof(a->live) old = a->live;
	memset(&a->live, 0, sizeof a->live);
	for (int i = 0; i < tmp->acts.n; i++) {
		PAct p = tmp->acts.d[i];
		Job* k = job_new(obj_isa(&a->o, &t_smoothanim) ? J_SMOOTH : J_SPRING, -1);
		if (p.has_from) prop_write(p.o, p.slot, &p.from);
		k->anim = obj_ref(&a->o);
		for (int m = 0; m < old.n; m++)
			if (!old.d[m]->dead && old.d[m]->st == S_RUN && old.d[m]->acts.d[0].o == p.o && old.d[m]->acts.d[0].slot == p.slot) {
				k->vel = old.d[m]->vel;
				k->invert = old.d[m]->invert;
			}
		vec_push(&k->acts, p);
		live_add(k);
		job_add(g, k);
	}
	tmp->acts.n = 0; // moved
	job_free(tmp);
	vec_free(&old);
	return g;
}
static bool set_from(QObj* o, int slot, const Val* v) { // remembers that a value was given; `undefined` clears it
	Anim* a = (Anim*) o;
	*(slot == a->sto ? &a->to_def : &a->from_def) = v != NULL && !(v->t == T_VAR && v->aux == JS_TAG_UNDEFINED);
	if (!v || val_eq(&o->v[slot], v)) return true;
	slot_store(o, slot, val_dup(*v));
	slot_notify(o, slot);
	return true;
}
static void prop_init(QObj* o) {
	Anim* a = (Anim*) o;
	a->build = build_prop;
	a->sfrom = PA_FROM;
	a->sto = PA_TO;
}
static void num_init(QObj* o) {
	Anim* a = (Anim*) o;
	a->ip = IP_REAL;
	a->sfrom = NA_FROM;
	a->sto = NA_TO;
}
static void color_init(QObj* o) {
	num_init(o);
	((Anim*) o)->ip = IP_COLOR;
}
static void rot_init(QObj* o) {
	Anim* a = (Anim*) o;
	num_init(o);
	a->ip = IP_ROT;
	a->fixed = "rotation";
}
static void rotanim_init(QObj* o) {
	rot_init(o);
	((Anim*) o)->soft_fixed = true;
}
static void spring_type_init(QObj* o) { ((Anim*) o)->build = build_motion; }
static void smooth_type_init(QObj* o) {
	((Anim*) o)->build = build_motion;
	o->v[PA_DURATION].i = -1;
}
#define EASING_PROPS(s) {s, "easing.type", T_INT}, {s + 1, "easing.amplitude", T_REAL, .def = 1}, {s + 2, "easing.overshoot", T_REAL, .def = 1.70158}, {s + 3, "easing.period", T_REAL, .def = 0.3}, {s + 4, "easing.bezierCurve", T_VAR}
static const PropDef prop_props[] = {{PA_DURATION, "duration", T_INT, .def = 250}, {PA_FROM, "from", T_VAR, PF_RESET, .set = set_from}, {PA_TO, "to", T_VAR, PF_RESET, .set = set_from}, {PA_TARGET, "target", T_OBJ}, {PA_PROPERTY, "property", T_STR},
    {PA_PROPERTIES, "properties", T_STR}, {PA_TARGETS, "targets", T_LIST}, {PA_EXCLUDE, "exclude", T_LIST}, EASING_PROPS(PA_ETYPE)};
static const PropDef num_props[] = {{NA_FROM, "from", T_REAL, PF_RESET, .set = set_from}, {NA_TO, "to", T_REAL, PF_RESET, .set = set_from}};
static const PropDef color_props[] = {{NA_FROM, "from", T_COLOR, PF_RESET, .set = set_from}, {NA_TO, "to", T_COLOR, PF_RESET, .set = set_from}};
static const PropDef rot_props[] = {{RA_DIR, "direction", T_INT}};
static const EnumDef rot_enums[] = {{"Numerical", 0}, {"Shortest", 1}, {"Clockwise", 2}, {"Counterclockwise", 3}};
static const PropDef spring_props[] = {{SP_VELOCITY, "velocity", T_REAL}, {SP_SPRING, "spring", T_REAL}, {SP_DAMPING, "damping", T_REAL}, {SP_EPSILON, "epsilon", T_REAL, .def = 0.01}, {SP_MODULUS, "modulus", T_REAL}, {SP_MASS, "mass", T_REAL, .def = 1}};
static const PropDef smooth_props[] = {{SM_VELOCITY, "velocity", T_REAL, .def = 200}, {SM_REVERSING, "reversingMode", T_INT}, {SM_MAXEASE, "maximumEasingTime", T_REAL, .def = -1}};
static const EnumDef smooth_enums[] = {{"Eased", 0}, {"Immediate", 1}, {"Sync", 2}};
#define ANIM_TYPE(var, nm, sup, slots, ...) static TypeDef var = {.name = nm, .module = "QtQuick", .super = &sup, .size = sizeof(Anim), .nslots = slots, .set_target = anim_set_target, __VA_ARGS__}
ANIM_TYPE(t_propanim, "PropertyAnimation", t_anim, PA_NSLOTS, PROPS(prop_props), .init = prop_init);
ANIM_TYPE(t_numanim, "NumberAnimation", t_propanim, NA_NSLOTS, PROPS(num_props), .init = num_init);
ANIM_TYPE(t_coloranim, "ColorAnimation", t_propanim, NA_NSLOTS, PROPS(color_props), .init = color_init);
ANIM_TYPE(t_vec3anim, "Vector3dAnimation", t_propanim, PA_NSLOTS);
ANIM_TYPE(t_rotanim, "RotationAnimation", t_numanim, RA_NSLOTS, PROPS(rot_props), ENUMS(rot_enums), .init = rotanim_init);
ANIM_TYPE(t_springanim, "SpringAnimation", t_numanim, SP_NSLOTS, PROPS(spring_props), .init = spring_type_init);
ANIM_TYPE(t_smoothanim, "SmoothedAnimation", t_numanim, SM_NSLOTS, PROPS(smooth_props), ENUMS(smooth_enums), .init = smooth_type_init);
#define ANIMATOR(var, nm, prop) static void var##_init(QObj* o) { ((Anim*) o)->fixed = prop; } ANIM_TYPE(var, nm, t_numanim, NA_NSLOTS, .init = var##_init)
ANIMATOR(t_xanimator, "XAnimator", "x");
ANIMATOR(t_yanimator, "YAnimator", "y");
ANIMATOR(t_scaleanimator, "ScaleAnimator", "scale");
ANIMATOR(t_opacityanimator, "OpacityAnimator", "opacity");
enum { UA_UNIFORM = NA_NSLOTS, UA_NSLOTS };
static void uniform_changed(QObj* o, int slot) { set_str(o, PA_PROPERTY, str_c(o->v[slot].s)); } // of a ShaderEffect: a property like any other here
static const PropDef uniform_props[] = {{UA_UNIFORM, "uniform", T_STR, .changed = uniform_changed}};
ANIM_TYPE(t_uniformanimator, "UniformAnimator", t_numanim, UA_NSLOTS, PROPS(uniform_props), .init = num_init);
ANIM_TYPE(t_rotanimator, "RotationAnimator", t_numanim, RA_NSLOTS, PROPS(rot_props), ENUMS(rot_enums), .init = rot_init);

// ---- Groups, PauseAnimation, actions ------------------------------------------------------------
enum { AG_ANIMS = AB_NSLOTS, AG_NSLOTS };
enum { PR_TARGET = AG_NSLOTS, PR_NEWPARENT, PR_VIA, PR_NSLOTS };
static void group_append(QObj* o, int slot, QObj* k) {
	if (obj_isa(k, &t_anim)) ((Anim*) k)->nouser = true;
	list_insert(o, slot, o->v[slot].l ? o->v[slot].l->n : 0, k);
}
static Job* build_list(const Val* list, JKind kind, Anim* a, Acts* acts, bool rev) {
	Job* g = job_new(kind, 0);
	int n = list->l ? list->l->n : 0;
	for (int i = 0; i < n; i++) {
		QObj* k = list->l->d[rev ? n - 1 - i : i];
		if (!obj_alive(k) || !obj_isa(k, &t_anim)) continue;
		Anim* c = (Anim*) k;
		if (a && a->dt && c->dt != a->dt) {
			obj_unref(c->dt);
			c->dt = obj_ref(a->dt);
			c->dslot = a->dslot;
		}
		job_add(g, anim_job(c, acts, rev));
	}
	double d = rev && kind == J_PAR ? job_dur(g) : -1;
	for (int i = 0; d > 0 && i < g->ch.n; i++) { // mirrored: shorter ones end together with the group
		double lead = d - job_total_dur(g->ch.d[i]);
		if (lead <= 0) continue;
		Job* s = job_new(J_SEQ, 0);
		s->up = g;
		job_add(s, job_new(J_PAUSE, lead));
		job_add(s, g->ch.d[i]);
		g->ch.d[i] = s;
	}
	return g;
}
static Job* build_seq(Anim* a, Acts* acts, bool rev) { return build_list(&a->o.v[AG_ANIMS], J_SEQ, a, acts, rev); }
static Job* build_par(Anim* a, Acts* acts, bool rev) { return build_list(&a->o.v[AG_ANIMS], J_PAR, a, acts, rev); }
static void act_set(Act* c, Val from) {
	val_free(&c->from);
	c->from = from;
}
static Job* build_parent(Anim* a, Acts* acts, bool rev) { // reparents first, keeping the position on screen
	QObj *t = slot_obj(&a->o, PR_TARGET), *np = slot_obj(&a->o, PR_NEWPARENT);
	for (int i = 0; i < acts->n; i++) {
		Act* c = &acts->d[i];
		Item* it = c->o && obj_alive(c->o) ? as_item(c->o) : NULL;
		if (!it || c->slot != IT_PARENT || (t && t != c->o)) continue;
		Item *old = it->par, *to = np ? as_item(np) : obj_alive(c->to.o) ? as_item(c->to.o) : NULL;
		double x = it->o.v[IT_X].d, y = it->o.v[IT_Y].d;
		if (!to) continue;
		item_map(old, to, &x, &y);
		c->touched = true;
		set_slot(c->o, IT_PARENT, v_obj(obj_ref(&to->o)), SET_DIRECT);
		set_slot(c->o, IT_X, v_real(x), SET_DIRECT);
		set_slot(c->o, IT_Y, v_real(y), SET_DIRECT);
		for (int k = 0; k < acts->n; k++)
			if (acts->d[k].o == c->o && (acts->d[k].slot == IT_X || acts->d[k].slot == IT_Y)) act_set(&acts->d[k], v_real(acts->d[k].slot == IT_X ? x : y));
	}
	return build_par(a, acts, rev);
}
static void seq_init(QObj* o) { ((Anim*) o)->build = build_seq; }
static void par_init(QObj* o) { ((Anim*) o)->build = build_par; }
static void parent_init(QObj* o) { ((Anim*) o)->build = build_parent; }
static const PropDef group_props[] = {{AG_ANIMS, "animations", T_LIST, .append = group_append}};
static const PropDef parent_props[] = {{PR_TARGET, "target", T_OBJ}, {PR_NEWPARENT, "newParent", T_OBJ}, {PR_VIA, "via", T_OBJ}};
ANIM_TYPE(t_seqanim, "SequentialAnimation", t_anim, AG_NSLOTS, PROPS(group_props), .default_prop = "animations", .init = seq_init);
ANIM_TYPE(t_paranim, "ParallelAnimation", t_anim, AG_NSLOTS, PROPS(group_props), .default_prop = "animations", .init = par_init);
ANIM_TYPE(t_parentanim, "ParentAnimation", t_paranim, PR_NSLOTS, PROPS(parent_props), .init = parent_init);

enum { PZ_DURATION = AB_NSLOTS, PZ_NSLOTS };
static Job* build_pause(Anim* a, Acts* acts, bool rev) { return job_new(J_PAUSE, MAX(a->o.v[PZ_DURATION].i, 0)); }
static void pause_init(QObj* o) { ((Anim*) o)->build = build_pause; }
static const PropDef pause_props[] = {{PZ_DURATION, "duration", T_INT, .def = 250}};
ANIM_TYPE(t_pauseanim, "PauseAnimation", t_anim, PZ_NSLOTS, PROPS(pause_props), .init = pause_init);

// `script:` holds code to run later, so the loader hands it over instead of binding it (see anim_member).
static void run_script(QObj* o, const QMember* m, Doc* d, Ctx* ctx) {
	if (!m || m->val.kind != V_SCRIPT || !obj_alive(o)) return;
	JSValue self = obj_js(o);
	JSValueConst sc = obj_scope(o, ctx);
	Watch* save = cur_watch;
	cur_watch = NULL;
	JS_FreeValue(js, js_callv(d->fns[m->val.fn], self, 1, &sc));
	cur_watch = save;
	JS_FreeValue(js, self);
}
enum { SA_NAME = AB_NSLOTS, SA_SCRIPT, SA_NSLOTS };
enum { CS_NAME, CS_SCRIPT, CS_NSLOTS };
typedef struct { QObj o; QMember* script; Doc* doc; Ctx* ctx; } ChangeScript;
static TypeDef t_script;
static void script_run(Job* j) {
	if (!obj_alive(j->obj)) return;
	if (j->obj->type == &t_script) {
		ChangeScript* c = (ChangeScript*) j->obj;
		run_script(j->obj, c->script, c->doc, c->ctx);
	} else {
		Anim* a = (Anim*) j->obj;
		run_script(j->obj, a->script, a->doc, a->ctx);
	}
}
static Job* build_script(Anim* a, Acts* acts, bool rev) {
	Job* j = job_new(J_FN, 0);
	j->fn = script_run;
	const char* name = str_c(a->o.v[SA_NAME].s);
	if (!*name) j->obj = obj_ref(&a->o);
	for (int i = 0; *name && i < acts->n; i++) {
		Act* c = &acts->d[i];
		if (!c->script || !obj_alive(c->script) || strcmp(str_c(c->script->v[CS_NAME].s), name)) continue;
		if (!rev) j->obj = obj_ref(c->script);
		c->touched = true;
		break;
	}
	return j;
}
static void script_init(QObj* o) { ((Anim*) o)->build = build_script; }
static const PropDef sa_props[] = {{SA_NAME, "scriptName", T_STR}, {SA_SCRIPT, "script", T_VAR}};
ANIM_TYPE(t_scriptaction, "ScriptAction", t_anim, SA_NSLOTS, PROPS(sa_props), .init = script_init);

enum { PC_TARGET = AB_NSLOTS, PC_PROPERTY, PC_PROPERTIES, PC_TARGETS, PC_EXCLUDE, PC_VALUE, PC_NSLOTS };
static void action_run(Job* j) {
	for (int i = 0; i < j->acts.n && !j->dead; i++) prop_write(j->acts.d[i].o, j->acts.d[i].slot, &j->acts.d[i].to);
}
static Job* build_action(Anim* a, Acts* acts, bool rev) {
	const Val* v = a->o.v;
	Job* j = job_new(J_FN, 0);
	j->fn = action_run;
	Sel s = {slot_obj(&a->o, PC_TARGET), &v[PC_TARGETS], &v[PC_EXCLUDE], str_c(v[PC_PROPERTY].s), str_c(v[PC_PROPERTIES].s), v[PC_VALUE], {.t = T_NONE}, a->to_def, false, false, IP_TYPE};
	select_props(a, j, &s, acts);
	return j;
}
static void action_init(QObj* o) {
	Anim* a = (Anim*) o;
	a->build = build_action;
	a->sto = PC_VALUE;
	a->sfrom = -1;
}
static const PropDef action_props[] = {{PC_TARGET, "target", T_OBJ}, {PC_PROPERTY, "property", T_STR}, {PC_PROPERTIES, "properties", T_STR}, {PC_TARGETS, "targets", T_LIST}, {PC_EXCLUDE, "exclude", T_LIST},
    {PC_VALUE, "value", T_VAR, PF_RESET, .set = set_from}};
ANIM_TYPE(t_propaction, "PropertyAction", t_anim, PC_NSLOTS, PROPS(action_props), .init = action_init);

enum { AA_DURATION = AB_NSLOTS, AA_TARGETS, AA_ETYPE, AA_EAMP, AA_EOVER, AA_EPERIOD, AA_EBEZ, AA_NSLOTS };
static void put_null_anchor(Act* c) {
	Val n = {.t = (uint8_t) slot_type(c->o, c->slot)};
	set_slot(c->o, c->slot, n, SET_DIRECT);
}
// Finds out where the new anchors lead, then moves there without them; they are set when the transition ends.
static Job* build_anchor(Anim* a, Acts* acts, bool rev) {
	const Val* v = a->o.v;
	Job* j = job_new(J_PROPS, MAX(v[AA_DURATION].i, 0));
	j->ip = IP_REAL;
	j->rev = rev;
	j->ez = read_ease(&v[AA_ETYPE]);
	for (int i = 0; i < acts->n; i++) {
		QObj* o = acts->d[i].o;
		if (!o || !obj_alive(o) || acts->d[i].touched || acts->d[i].slot < AN_L || acts->d[i].slot > AN_CENTER || !as_item(o)) continue;
		if (v[AA_TARGETS].l && v[AA_TARGETS].l->n && !list_has(&v[AA_TARGETS], o)) continue;
		double g0[4], g1[4];
		for (int k = 0; k < 4; k++) g0[k] = o->v[(const int[]) {IT_X, IT_Y, IT_W, IT_H}[k]].d;
		for (int k = i; k < acts->n; k++)
			if (acts->d[k].o == o && acts->d[k].slot >= AN_L && acts->d[k].slot <= AN_CENTER) put_null_anchor(&acts->d[k]);
		for (int k = i; k < acts->n; k++)
			if (acts->d[k].o == o && acts->d[k].slot >= AN_L && acts->d[k].slot <= AN_CENTER) set_slot(o, acts->d[k].slot, val_dup(acts->d[k].to), SET_DIRECT), acts->d[k].touched = true;
		for (int k = 0; k < 4; k++) g1[k] = o->v[(const int[]) {IT_X, IT_Y, IT_W, IT_H}[k]].d;
		for (int k = i; k < acts->n; k++)
			if (acts->d[k].o == o && acts->d[k].slot >= AN_L && acts->d[k].slot <= AN_CENTER) put_null_anchor(&acts->d[k]);
		for (int k = 0; k < 4; k++) {
			int slot = (const int[]) {IT_X, IT_Y, IT_W, IT_H}[k];
			if (g0[k] == g1[k]) continue;
			for (int m = 0; m < acts->n; m++)
				if (acts->d[m].o == o && acts->d[m].slot == slot) acts->d[m].touched = true;
			PAct p = {.o = obj_ref(o), .slot = slot, .from = v_real(g0[k]), .to = v_real(g1[k]), .has_from = true};
			vec_push(&j->acts, p);
		}
	}
	return j;
}
static void anchoranim_init(QObj* o) { ((Anim*) o)->build = build_anchor; }
static const PropDef anchoranim_props[] = {{AA_DURATION, "duration", T_INT, .def = 250}, {AA_TARGETS, "targets", T_LIST}, EASING_PROPS(AA_ETYPE)};
ANIM_TYPE(t_anchoranim, "AnchorAnimation", t_anim, AA_NSLOTS, PROPS(anchoranim_props), .init = anchoranim_init);

// ---- PathAnimation --------------------------------------------------------------------------
enum { PN_DURATION = AB_NSLOTS, PN_ETYPE, PN_EAMP, PN_EOVER, PN_EPERIOD, PN_EBEZ, PN_PATH, PN_TARGET, PN_ANCHOR, PN_ORIENT, PN_ENTRY, PN_EXIT, PN_ENDROT, PN_NSLOTS };
typedef struct { Anim a; Mover m; bool has_end; } PathAnim;
static void path_step(Job* j) {
	PathAnim* p = (PathAnim*) j->obj;
	if (!obj_alive(j->obj)) return;
	const Val* v = p->a.o.v;
	QObj* t = slot_obj(&p->a.o, PN_TARGET);
	if (!t) t = obj_alive(p->a.dt) ? p->a.dt : NULL;
	Item* it = as_item(t);
	if (!it) return;
	JSValueConst an = val_js(&v[PN_ANCHOR]);
	double d = MAX(v[PN_DURATION].i, 1);
	MoveSpec s = {v[PN_ORIENT].i, js_prop_num(an, "x", 0), js_prop_num(an, "y", 0), v[PN_ENTRY].i / d, v[PN_EXIT].i / d, p->has_end ? v[PN_ENDROT].d : NAN};
	double at = j->dur <= 0 ? !j->rev : (j->rev ? j->dur - j->cur : j->cur) / j->dur;
	mover_step(&p->m, it, easing_apply(j->ez.type, at, j->ez.amp, j->ez.over, j->ez.period, j->ez.bez, j->ez.nbez), j->rev, &s);
}
static Job* build_path(Anim* a, Acts* acts, bool rev) {
	PathAnim* p = (PathAnim*) a;
	Job* j = job_new(J_PATH, MAX(a->o.v[PN_DURATION].i, 0));
	j->rev = rev;
	j->ez = read_ease(&a->o.v[PN_ETYPE]);
	j->fn = path_step;
	j->obj = obj_ref(&a->o);
	Item* it = as_item(slot_obj(&a->o, PN_TARGET));
	if (it) p->m.from[0] = it->o.v[IT_X].d, p->m.from[1] = it->o.v[IT_Y].d;
	p->m.t.from = p->m.from;
	p->m.t.stale = true;
	if (!rev) p->m.has_rot = false;
	return j;
}
static void pathanim_path(QObj* o, int slot) { track_set(&((PathAnim*) o)->m.t, slot_obj(o, slot), NULL, NULL); }
static void pathanim_destroy(QObj* o) { track_set(&((PathAnim*) o)->m.t, NULL, NULL, NULL); }
static bool endrot_set(QObj* o, int slot, const Val* v) {
	((PathAnim*) o)->has_end = true;
	if (o->v[slot].d == v->d) return true;
	o->v[slot].d = v->d;
	slot_notify(o, slot);
	return true;
}
static JSValue anchor_get(QObj* o, int slot) {
	const Val* v = slot_get(o, slot);
	return JS_IsUndefined(val_js(v)) ? js_make_point(0, 0) : val_to_js(v);
}
static void pathanim_init(QObj* o) { ((Anim*) o)->build = build_path; }
static const PropDef pathanim_props[] = {{PN_DURATION, "duration", T_INT, .def = 250}, EASING_PROPS(PN_ETYPE), {PN_PATH, "path", T_OBJ, .changed = pathanim_path}, {PN_TARGET, "target", T_OBJ}, {PN_ANCHOR, "anchorPoint", T_VAR, .js_get = anchor_get},
    {PN_ORIENT, "orientation", T_INT}, {PN_ENTRY, "orientationEntryDuration", T_INT}, {PN_EXIT, "orientationExitDuration", T_INT}, {PN_ENDROT, "endRotation", T_REAL, .set = endrot_set}};
static const EnumDef pathanim_enums[] = {{"Fixed", 0}, {"RightFirst", 1}, {"LeftFirst", 2}, {"BottomFirst", 3}, {"TopFirst", 4}};
static TypeDef t_pathanim = {.name = "PathAnimation", .module = "QtQuick", .super = &t_anim, .size = sizeof(PathAnim), .nslots = PN_NSLOTS, PROPS(pathanim_props), ENUMS(pathanim_enums), .init = pathanim_init, .destroy = pathanim_destroy};

// ---- Behavior -------------------------------------------------------------------------------
enum { BH_ANIM, BH_ENABLED, BH_TVALUE, BH_TPROP, BH_NSLOTS };
typedef struct { QObj o; QObj* t; int slot; Job* job; Val last; bool has_last, block, ready; } Behavior;
static bool behaviors_off; // a transition is probing end values
static bool all_complete(QObj* o) {
	for (; o; o = o->parent)
		if (!(o->fl & OF_COMPLETE)) return false;
	return true;
}
static void bh_state(void* ud, Job* j, bool running, bool ended) { // the animation object mirrors the Behavior's job
	Behavior* b = ud;
	QObj* a = slot_obj(&b->o, BH_ANIM);
	if (b->block || !a || a->v[AB_RUNNING].b == running) return;
	set_flag(a, AB_RUNNING, running);
	slot_notify(a, AB_RUNNING);
}
static bool bh_write(QObj* by, QObj* o, int slot, const Val* v) {
	Behavior* b = (Behavior*) by;
	if (!obj_alive(by) || behaviors_off) return false;
	Anim* a = (Anim*) slot_obj(by, BH_ANIM);
	bool changed = !b->has_last || !val_eq(&b->last, v);
	obj_ref(by);
	job_depth++;
	bool handled = false;
	if (changed) {
		val_free(&b->last);
		b->last = val_dup(*v);
		b->has_last = true;
		set_js(by, BH_TVALUE, val_to_js(v));
		if (!obj_alive(by)) goto out;
	}
	b->ready = b->ready || all_complete(by);
	if (!a || !by->v[BH_ENABLED].b || !b->ready) {
		if (b->job) job_set_state(b->job, S_STOP);
		goto out;
	}
	bool active = a->o.v[AB_RUNNING].b;
	if (active && !changed) {
		handled = true;
		goto out;
	}
	if (b->job && b->job->st != S_STOP && job_dur(b->job) != -1) {
		b->block = true;
		job_set_state(b->job, S_STOP);
	}
	Val cur = prop_read(o, slot);
	bool same = val_eq(&cur, v);
	if (!active && same) {
		val_free(&cur);
		b->block = false;
		goto out;
	}
	Acts acts = {0};
	Act c = {.o = o, .slot = slot, .to = val_dup(*v), .from = cur};
	vec_push(&acts, c);
	if (a->dt != o) {
		obj_unref(a->dt);
		a->dt = obj_ref(o);
	}
	a->dslot = slot;
	Job* old = b->job;
	b->job = anim_job(a, &acts, false);
	b->job->on_state = bh_state;
	b->job->ud = b;
	job_free(old);
	job_set_state(b->job, S_RUN);
	b->block = false;
	if (obj_alive(by) && b->job && b->job->st == S_STOP) bh_state(b, b->job, false, true);
	handled = acts.d[0].touched;
	val_free(&acts.d[0].to);
	val_free(&acts.d[0].from);
	vec_free(&acts);
out:
	jobs_leave();
	obj_unref(by);
	return handled;
}
static void bh_anim_changed(QObj* o, int slot) {
	QObj* a = slot_obj(o, slot);
	if (a && !obj_isa(a, &t_anim)) warn("Behavior: animation must be an Animation"), slot_store(o, slot, v_obj(NULL));
	else if (a) ((Anim*) a)->nouser = true;
}
static void bh_set_target(QObj* o, QObj* t, int slot) {
	Behavior* b = (Behavior*) o;
	if (b->t) return;
	b->t = obj_ref(t);
	b->slot = slot;
	icept_add(t, slot, o, bh_write);
	JSValue p = JS_NewObject(js);
	js_set(p, "name", js_str(slot_info(t, slot)->cname));
	js_set(p, "object", obj_js(t));
	set_js(o, BH_TPROP, p);
}
static void bh_destroy(QObj* o) {
	Behavior* b = (Behavior*) o;
	if (obj_alive(b->t)) icept_remove(b->t, o);
	obj_unref(b->t);
	b->t = NULL;
	job_free(b->job);
	b->job = NULL;
	val_free(&b->last);
}
static const PropDef bh_props[] = {{BH_ANIM, "animation", T_OBJ, .changed = bh_anim_changed}, {BH_ENABLED, "enabled", T_BOOL, .def = 1}, {BH_TVALUE, "targetValue", T_VAR, PF_RO}, {BH_TPROP, "targetProperty", T_VAR, PF_RO}};
static TypeDef t_behavior = {.name = "Behavior", .module = "QtQuick", .size = sizeof(Behavior), .nslots = BH_NSLOTS, PROPS(bh_props), .default_prop = "animation", .destroy = bh_destroy, .set_target = bh_set_target};

// ---- FrameAnimation ---------------------------------------------------------------------------
enum { FA_RUNNING, FA_PAUSED, FA_FRAME, FA_TIME, FA_SMOOTH, FA_ELAPSED, FA_NSLOTS };
typedef struct { QObj o; AnimTick t; double last; } FrameAnim;
static int sig_frame;
static void fa_tick(void* ud, double now) {
	FrameAnim* f = ud;
	QObj* o = ud;
	double dt = MAX(now - f->last, 0) / 1000;
	f->last = now;
	obj_ref(o);
	set_int(o, FA_FRAME, o->v[FA_FRAME].i + 1);
	if (obj_alive(o)) set_real(o, FA_TIME, dt);
	if (obj_alive(o)) set_real(o, FA_SMOOTH, o->v[FA_SMOOTH].d == 0 ? dt : 0.9 * o->v[FA_SMOOTH].d + 0.1 * dt);
	if (obj_alive(o)) set_real(o, FA_ELAPSED, o->v[FA_ELAPSED].d + dt);
	if (obj_alive(o)) emit0(o, sig_frame);
	obj_unref(o);
}
static void fa_sync(QObj* o, int slot) {
	FrameAnim* f = (FrameAnim*) o;
	if (!(o->fl & OF_COMPLETE)) return;
	bool on = o->v[FA_RUNNING].b && !o->v[FA_PAUSED].b;
	if (on == f->t.on) return;
	f->t.fn = fa_tick;
	f->t.ud = f;
	f->last = now_ms();
	if (on) anim_tick_start(&f->t);
	else anim_tick_stop(&f->t);
}
static JSValue fa_reset(QObj* o, int argc, JSValueConst* argv) {
	set_int(o, FA_FRAME, 0);
	for (int s = FA_TIME; s <= FA_ELAPSED && obj_alive(o); s++) set_real(o, s, 0);
	return JS_UNDEFINED;
}
static void fa_running(QObj* o, int slot) {
	if (o->v[FA_RUNNING].b && o->fl & OF_COMPLETE) fa_reset(o, 0, NULL);
	if (obj_alive(o)) fa_sync(o, slot);
}
static void fa_complete(QObj* o) { fa_sync(o, FA_RUNNING); }
static void fa_destroy(QObj* o) { anim_tick_stop(&((FrameAnim*) o)->t); }
static JSValue fa_start(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, FA_RUNNING, true), JS_UNDEFINED; }
static JSValue fa_stop(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, FA_RUNNING, false), JS_UNDEFINED; }
static JSValue fa_restart(QObj* o, int argc, JSValueConst* argv) {
	set_bool(o, FA_RUNNING, false);
	if (obj_alive(o)) set_bool(o, FA_RUNNING, true);
	return JS_UNDEFINED;
}
static JSValue fa_pause(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, FA_PAUSED, true), JS_UNDEFINED; }
static JSValue fa_resume(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, FA_PAUSED, false), JS_UNDEFINED; }
static const PropDef fa_props[] = {{FA_RUNNING, "running", T_BOOL, .changed = fa_running}, {FA_PAUSED, "paused", T_BOOL, .changed = fa_sync}, {FA_FRAME, "currentFrame", T_INT, PF_RO}, {FA_TIME, "frameTime", T_REAL, PF_RO}, {FA_SMOOTH, "smoothFrameTime", T_REAL, PF_RO}, {FA_ELAPSED, "elapsedTime", T_REAL, PF_RO}};
static const SigDef fa_sigs[] = {{"triggered", NULL}};
static const MethodDef fa_methods[] = {{"start", fa_start, 0}, {"stop", fa_stop, 0}, {"restart", fa_restart, 0}, {"pause", fa_pause, 0}, {"resume", fa_resume, 0}, {"reset", fa_reset, 0}};
static TypeDef t_frameanim = {.name = "FrameAnimation", .module = "QtQuick", .size = sizeof(FrameAnim), .nslots = FA_NSLOTS, PROPS(fa_props), SIGS(fa_sigs), METHODS(fa_methods), .complete = fa_complete, .destroy = fa_destroy};

// ---- State changes: what a State contains --------------------------------------------------------
enum { PX_TARGET, PX_EXPLICIT, PX_RESTORE, PX_NSLOTS };
typedef struct { QMember* m; Doc* doc; Ctx* ctx; } PxItem;
typedef struct { QObj o; Vec(PxItem) items; } PropChanges;
static const PropDef px_props[] = {{PX_TARGET, "target", T_OBJ}, {PX_EXPLICIT, "explicit", T_BOOL}, {PX_RESTORE, "restoreEntryValues", T_BOOL, .def = 1}};
static void px_destroy(QObj* o) {
	PropChanges* p = (PropChanges*) o;
	for (int i = 0; i < p->items.n; i++) ctx_unref(p->items.d[i].ctx);
	vec_free(&p->items);
}
static TypeDef t_propchanges = {.name = "PropertyChanges", .module = "QtQuick", .size = sizeof(PropChanges), .nslots = PX_NSLOTS, PROPS(px_props), .destroy = px_destroy};
static void cs_destroy(QObj* o) {
	ctx_unref(((ChangeScript*) o)->ctx);
	((ChangeScript*) o)->ctx = NULL;
}
static const PropDef cs_props[] = {{CS_NAME, "name", T_STR}, {CS_SCRIPT, "script", T_VAR}};
static TypeDef t_script = {.name = "StateChangeScript", .module = "QtQuick", .size = sizeof(ChangeScript), .nslots = CS_NSLOTS, PROPS(cs_props), .destroy = cs_destroy};

// Called by the loader for every member written in an object: true when this file keeps it for later.
bool anim_member(QObj* o, QMember* m, Doc* d, Ctx* ctx) {
	if (o->type == &t_propchanges) {
		PropChanges* p = (PropChanges*) o;
		if (shape_find(o->shape, atom_of(m->name))) return false;
		PxItem it = {m, d, ctx_ref(ctx)};
		vec_push(&p->items, it);
		return true;
	}
	bool sa = o->type == &t_scriptaction;
	if ((!sa && o->type != &t_script) || strcmp(m->name, "script")) return false;
	QMember** ms = sa ? &((Anim*) o)->script : &((ChangeScript*) o)->script;
	Doc** ds = sa ? &((Anim*) o)->doc : &((ChangeScript*) o)->doc;
	Ctx** cs = sa ? &((Anim*) o)->ctx : &((ChangeScript*) o)->ctx;
	ctx_unref(*cs);
	*ms = m;
	*ds = d;
	*cs = ctx_ref(ctx);
	return true;
}

enum { AC_TARGET, AC_L, AC_R, AC_T, AC_B, AC_HC, AC_VC, AC_BL, AC_NSLOTS };
typedef struct { QObj o; unsigned set; } AnchorChanges;
static bool ac_set(QObj* o, int slot, const Val* v) { // `undefined` asks for no anchor
	((AnchorChanges*) o)->set |= 1u << slot;
	Val n = v ? val_dup(*v) : (Val) {.t = T_ANCHOR};
	slot_store(o, slot, n);
	return true;
}
#define ACH(s, n) {s, "anchors." n, T_ANCHOR, PF_RESET, .set = ac_set}
static const PropDef ac_props[] = {{AC_TARGET, "target", T_OBJ}, ACH(AC_L, "left"), ACH(AC_R, "right"), ACH(AC_T, "top"), ACH(AC_B, "bottom"), ACH(AC_HC, "horizontalCenter"), ACH(AC_VC, "verticalCenter"), ACH(AC_BL, "baseline")};
static TypeDef t_anchorchanges = {.name = "AnchorChanges", .module = "QtQuick", .size = sizeof(AnchorChanges), .nslots = AC_NSLOTS, PROPS(ac_props)};
enum { PT_TARGET, PT_PARENT, PT_X, PT_Y, PT_W, PT_H, PT_SCALE, PT_ROTATION, PT_NSLOTS };
static const PropDef pt_props[] = {{PT_TARGET, "target", T_OBJ}, {PT_PARENT, "parent", T_OBJ}, {PT_X, "x", T_VAR}, {PT_Y, "y", T_VAR}, {PT_W, "width", T_VAR}, {PT_H, "height", T_VAR}, {PT_SCALE, "scale", T_VAR}, {PT_ROTATION, "rotation", T_VAR}};
static TypeDef t_parentchange = {.name = "ParentChange", .module = "QtQuick", .size = sizeof(QObj), .nslots = PT_NSLOTS, PROPS(pt_props)};

static void act_free(Act* a) {
	obj_unref(a->o);
	obj_unref(a->so);
	obj_unref(a->script);
	val_free(&a->from);
	val_free(&a->to);
	if (a->bind) bind_drop(a->bind);
	*a = (Act) {0};
}
static void acts_clear(Acts* a) {
	while (a->n) act_free(&a->d[--a->n]);
	vec_free(a);
}
static int acts_find(const Acts* a, const QObj* o, int slot) {
	for (int i = 0; i < a->n; i++)
		if (a->d[i].o == o && o && a->d[i].slot == slot) return i;
	return -1;
}
static void acts_put(Acts* l, Act a) { // later changes of the same property win
	int i = a.o ? acts_find(l, a.o, a.slot) : -1;
	if (i < 0) {
		vec_push(l, a);
		return;
	}
	act_free(&l->d[i]);
	l->d[i] = a;
}
static void acts_slot(Acts* l, QObj* o, int slot, Val to, bool no_apply) {
	acts_put(l, (Act) {.o = obj_ref(o), .slot = slot, .to = to, .restore = true, .no_apply = no_apply});
}
static void px_acts(QObj* o, Acts* l) {
	PropChanges* p = (PropChanges*) o;
	QObj* tgt = slot_obj(o, PX_TARGET);
	for (int i = 0; i < p->items.n; i++) {
		PxItem* it = &p->items.d[i];
		QMember* m = it->m;
		const char* name = m->name;
		Target t = {.o = tgt};
		if (!tgt) { // `id.prop: value`
			const char* dot = strchr(name, '.');
			char id[128];
			if (!dot) {
				warn("%s:%d: PropertyChanges has no target for \"%s\"", it->doc->path, m->line, name);
				continue;
			}
			snprintf(id, sizeof id, "%.*s", (int) (dot - name), name);
			JSAtom a = atom_of(id);
			for (Ctx* c = it->ctx; c && !t.o; c = c->parent) {
				t.o = ctx_id(c, a);
				if (t.o || !obj_alive(c->root)) continue;
				Target r = {.o = c->root};
				if (shape_find(c->root->shape, a) && target_step(&r, a)) t = r;
			}
			name = dot + 1;
		}
		const char* last = strrchr(name, '.');
		Target own = t;
		if (!obj_alive(t.o)) continue;
		if (!target_path(&t, name)) {
			warn("%s:%d: Cannot assign to non-existent property \"%s\"", it->doc->path, m->line, name);
			continue;
		}
		Act a = {.so = obj_ref(own.o), .sprop = atom_str(atom_of(last && t.o != own.o ? last + 1 : name)), .restore = o->v[PX_RESTORE].b};
		if (!target_settle(&t) || !t.m || t.m->k != K_PROP || slot_info(t.o, t.m->idx)->fl & PF_RO) {
			warn("%s:%d: PropertyChanges cannot change \"%s\"", it->doc->path, m->line, name);
			obj_unref(a.so);
			continue;
		}
		a.o = obj_ref(t.o);
		a.slot = t.m->idx;
		VType vt = slot_type(a.o, a.slot);
		JSValue v = JS_UNDEFINED;
		QObj* self = own.o;
		bool ok = true;
		switch (m->val.kind) {
		case V_SCRIPT:
			if (!o->v[PX_EXPLICIT].b) {
				bind_new(a.o, a.slot, NULL, JS_DupValue(js, it->doc->fns[m->val.fn]), obj_scope(self, it->ctx), self, it->doc, false);
				a.bind = bind_take(a.o, a.slot);
				acts_put(l, a);
				continue;
			} else {
				JSValue s = obj_js(self);
				JSValueConst sc = obj_scope(self, it->ctx);
				v = js_callv(it->doc->fns[m->val.fn], s, 1, &sc);
				JS_FreeValue(js, s);
			}
			break;
		case V_NUM: v = JS_NewNumber(js, m->val.num); break;
		case V_BOOL: v = JS_NewBool(js, m->val.num != 0); break;
		case V_STR: v = js_str(m->val.str); break;
		case V_NULL: v = JS_NULL; break;
		default: ok = false;
		}
		if (ok) ok = val_from_js(v, vt, it->doc, &a.to);
		JS_FreeValue(js, v);
		if (ok) acts_put(l, a);
		else {
			warn("%s:%d: Invalid property assignment for \"%s\"", it->doc->path, m->line, name);
			a.to = (Val) {0};
			act_free(&a);
		}
	}
}
static void ac_acts(QObj* o, Acts* l) {
	QObj* t = slot_obj(o, AC_TARGET);
	unsigned set = ((AnchorChanges*) o)->set;
	if (!t || !as_item(t)) return;
	const Val* v = t->v;
	// Anchoring moves the item: remember where it was unless other anchors decided that.
	unsigned hor = 1u << AC_L | 1u << AC_R | 1u << AC_HC, ver = 1u << AC_T | 1u << AC_B | 1u << AC_VC | 1u << AC_BL;
	bool h0 = v[AN_L].o || v[AN_R].o || v[AN_HC].o, v0 = v[AN_T].o || v[AN_B].o || v[AN_VC].o || v[AN_BL].o;
	for (int s = AC_L; s <= AC_BL; s++)
		if (set & 1u << s) acts_slot(l, t, AN_L + s - AC_L, val_dup(o->v[s]), false);
	if (set & hor && !h0 && acts_find(l, t, IT_X) < 0) acts_slot(l, t, IT_X, v_real(0), true);
	if (set & ver && !v0 && acts_find(l, t, IT_Y) < 0) acts_slot(l, t, IT_Y, v_real(0), true);
	if (set & 1u << AC_L && set & 1u << AC_R && acts_find(l, t, IT_W) < 0) acts_slot(l, t, IT_W, v_real(0), true);
	if (set & 1u << AC_T && set & 1u << AC_B && acts_find(l, t, IT_H) < 0) acts_slot(l, t, IT_H, v_real(0), true);
}
static void pt_acts(QObj* o, Acts* l) {
	QObj *t = slot_obj(o, PT_TARGET), *p = slot_obj(o, PT_PARENT);
	Item *it = t ? as_item(t) : NULL, *np = p ? as_item(p) : NULL;
	if (!it) return;
	if (np && np != it->par) {
		double x = t->v[IT_X].d, y = t->v[IT_Y].d;
		item_map(it->par, np, &x, &y);
		acts_slot(l, t, IT_PARENT, v_obj(obj_ref(p)), false);
		acts_slot(l, t, IT_X, v_real(x), false);
		acts_slot(l, t, IT_Y, v_real(y), false);
	}
	static const int to[] = {IT_X, IT_Y, IT_W, IT_H, IT_SCALE, IT_ROTATION};
	for (int i = 0; i < LEN(to); i++) {
		double d = js_num(val_js(&o->v[PT_X + i]));
		if (!isnan(d)) acts_slot(l, t, to[i], v_real(d), false);
	}
}

// ---- State, Transition -------------------------------------------------------------------------------
typedef struct Grp { // states of an Item or StateGroup
	QObj* own;
	int s_state, s_states, s_trans;
	char* cur;            // applied state
	Acts revert;          // values to go back to
	Acts pend, finish;    // bindings and values to set when the running transition ends
	Job* job;
	QObj *trans, *target; // running transition and the state it leads to (referenced)
	bool ready, applying, choosing, skip_trans, dead;
} Grp;
enum { ST_NAME, ST_WHEN, ST_EXTEND, ST_CHANGES, ST_NSLOTS };
typedef struct { QObj o; QObj* own; bool has_when; } State;
enum { TR_FROM, TR_TO, TR_REVERSIBLE, TR_RUNNING, TR_ENABLED, TR_ANIMS, TR_NSLOTS };
enum { SG_STATE, SG_STATES, SG_TRANS, SG_NSLOTS };
typedef struct { QObj o; Grp* g; } GrpHolder; // also StateGroup
static TypeDef t_stategroup, t_state, t_grpholder;
static int sig_completed;

static Grp* grp_of(QObj* o) {
	if (!obj_alive(o)) return NULL;
	if (o->type == &t_stategroup) return ((GrpHolder*) o)->g;
	return as_item(o) ? ((Item*) o)->state_data : NULL;
}
static Grp* grp_new(QObj* own, int state, int states, int trans) {
	Grp* g = xcalloc(1, sizeof *g);
	g->own = own;
	g->s_state = state;
	g->s_states = states;
	g->s_trans = trans;
	g->cur = xstrdup("");
	return g;
}
static void grp_free(Grp* g) {
	if (!g) return;
	g->dead = true;
	job_free(g->job);
	g->job = NULL;
	acts_clear(&g->revert);
	acts_clear(&g->pend);
	acts_clear(&g->finish);
	obj_unref(g->trans);
	obj_unref(g->target);
	g->trans = g->target = NULL;
	if (g->applying) return; // grp_apply frees it
	free(g->cur);
	free(g);
}
static QObj* grp_state(Grp* g, const char* name) {
	ObjList* l = g->own->v[g->s_states].l;
	for (int i = 0; *name && l && i < l->n; i++)
		if (obj_alive(l->d[i]) && l->d[i]->type == &t_state && !strcmp(str_c(l->d[i]->v[ST_NAME].s), name)) return l->d[i];
	return NULL;
}
static bool state_in(const char* list, const char* name) {
	size_t n = strlen(name);
	for (const char* p = list;; p++) {
		while (isspace((unsigned char) *p)) p++;
		const char *e = strchrnul(p, ','), *t = e;
		while (t > p && isspace((unsigned char) t[-1])) t--;
		if ((size_t) (t - p) == n && !memcmp(p, name, n)) return true;
		if (!*e) return false;
		p = e;
	}
}
static QObj* grp_transition(Grp* g, const char* from, const char* to, bool* rev) {
	QObj* best = NULL;
	int score = 0;
	ObjList* l = g->own->v[g->s_trans].l;
	for (int i = 0; l && i < l->n && score < 4; i++) {
		QObj* t = l->d[i];
		if (!obj_alive(t) || !t->v[TR_ENABLED].b) continue;
		const char *f = str_c(t->v[TR_FROM].s), *o = str_c(t->v[TR_TO].s);
		for (int r = 0; r < 2; r++) {
			if (r && (!t->v[TR_REVERSIBLE].b || (!strcmp(f, "*") && !strcmp(o, "*")))) break;
			const char *a = r ? o : f, *b = r ? f : o;
			int x = state_in(a, from) ? 2 : state_in(a, "*"), y = state_in(b, to) ? 2 : state_in(b, "*");
			if (x && y && x + y > score) score = x + y, best = t, *rev = r;
		}
	}
	return best;
}
static void state_acts(Grp* g, QObj* s, Acts* l, int depth) {
	if (!s) return;
	const char* ext = str_c(s->v[ST_EXTEND].s);
	if (*ext && depth < 32) state_acts(g, grp_state(g, ext), l, depth + 1);
	ObjList* c = s->v[ST_CHANGES].l;
	for (int i = 0; c && i < c->n; i++) {
		QObj* k = c->d[i];
		if (!obj_alive(k)) continue;
		if (k->type == &t_propchanges) px_acts(k, l);
		else if (k->type == &t_anchorchanges) ac_acts(k, l);
		else if (k->type == &t_parentchange) pt_acts(k, l);
		else if (k->type == &t_script) acts_put(l, (Act) {.script = obj_ref(k)});
	}
}
static void put_bindings(Acts* l) {
	Acts b = *l;
	*l = (Acts) {0};
	for (int i = 0; i < b.n; i++) {
		Act* a = &b.d[i];
		if (a->bind && obj_alive(a->o)) {
			bind_remove(a->o, a->slot, NULL);
			bind_put(a->o, a->bind);
			a->bind = NULL;
		}
		act_free(a);
	}
	vec_free(&b);
}
static void grp_finish(Grp* g) { // the state is fully in place; g may be gone afterwards
	QObj* own = obj_ref(g->own);
	QObj* s = g->target;
	g->target = NULL;
	Acts f = g->finish;
	g->finish = (Acts) {0};
	put_bindings(&g->pend);
	for (int i = 0; i < f.n; i++) {
		Act* a = &f.d[i];
		if (obj_alive(a->o) && !val_eq(&a->o->v[a->slot], &a->to)) set_slot(a->o, a->slot, val_dup(a->to), SET_QML);
	}
	acts_clear(&f);
	if (obj_alive(s) && s->type == &t_state) emit0(s, sig_completed);
	obj_unref(s);
	obj_unref(own);
}
static void trans_running(QObj* t, bool on) {
	if (!obj_alive(t) || t->v[TR_RUNNING].b == on) return;
	set_flag(t, TR_RUNNING, on);
	slot_notify(t, TR_RUNNING);
}
static void trans_state(void* ud, Job* j, bool running, bool ended) {
	Grp* g = ud;
	if (g->job != j) return;
	QObj* t = obj_ref(g->trans);
	if (!running && ended && !g->applying) grp_finish(g);
	trans_running(t, running);
	obj_unref(t);
}
static void script_now(QObj* s) {
	ChangeScript* c = (ChangeScript*) s;
	run_script(s, c->script, c->doc, c->ctx);
}
static void run_transition(Grp* g, QObj* t, Acts* l, bool rev) {
	Job* j = build_list(&t->v[TR_ANIMS], J_PAR, NULL, l, rev);
	g->job = j;
	j->on_state = trans_state;
	j->ud = g;
	g->trans = obj_ref(t);
	for (int i = 0; i < l->n; i++) {
		Act* a = &l->d[i];
		if (!a->touched || a->bind || a->script) continue;
		Act f = {.o = obj_ref(a->o), .slot = a->slot, .to = val_dup(a->to)};
		vec_push(&g->finish, f);
	}
	job_set_state(j, S_RUN);
}
static void probe_ends(Acts* l) { // bindings have no end value until they run: apply everything, look, go back
	behaviors_off = true;
	for (int i = 0; i < l->n; i++) {
		Act* a = &l->d[i];
		if (!a->o || a->no_apply || !obj_alive(a->o)) continue;
		if (a->bind) bind_put(a->o, a->bind), a->bind = NULL, a->touched = true;
		else set_slot(a->o, a->slot, val_dup(a->to), SET_DIRECT);
	}
	for (int i = 0; i < l->n; i++) {
		Act* a = &l->d[i];
		if (!a->touched || !obj_alive(a->o)) continue;
		val_free(&a->to);
		a->to = prop_read(a->o, a->slot);
	}
	for (int i = 0; i < l->n; i++) {
		Act* a = &l->d[i];
		if (a->touched && obj_alive(a->o)) a->bind = bind_take(a->o, a->slot);
	}
	for (int i = l->n - 1; i >= 0; i--) {
		Act* a = &l->d[i];
		a->touched = false;
		if (a->o && obj_alive(a->o)) set_slot(a->o, a->slot, val_dup(a->from), SET_DIRECT);
	}
	behaviors_off = false;
}
static void grp_cancel(Grp* g) {
	Job* j = g->job;
	g->job = NULL;
	if (j) {
		if (j->st != S_STOP) trans_running(g->trans, false);
		job_free(j);
	}
	obj_unref(g->trans);
	g->trans = NULL;
	obj_unref(g->target);
	g->target = NULL;
	acts_clear(&g->finish);
}
static void grp_apply(Grp* g, const char* to) {
	bool rev = false;
	QObj* own = obj_ref(g->own);
	QObj* t = g->skip_trans ? NULL : grp_transition(g, g->cur, to, &rev);
	QObj* s = obj_ref(grp_state(g, to));
	Acts l = {0};
	g->applying = true;
	free(g->cur);
	g->cur = xstrdup(to);
	obj_ref(t);
	job_depth++;
	grp_cancel(g);
	if (g->dead) goto out;
	state_acts(g, s, &l, 0);
	Acts old = g->revert, kept = {0};
	g->revert = (Acts) {0};
	for (int i = 0; i < l.n; i++) {
		Act* a = &l.d[i];
		if (!a->o) continue;
		a->from = prop_read(a->o, a->slot);
		int r = acts_find(&old, a->o, a->slot), p = acts_find(&g->pend, a->o, a->slot);
		Binding* had = bind_take(a->o, a->slot);
		if (p >= 0 && r < 0) had = had ? had : g->pend.d[p].bind, g->pend.d[p].bind = NULL;
		if (p >= 0) act_free(&g->pend.d[p]);
		if (r >= 0) {
			vec_push(&kept, old.d[r]);
			old.d[r] = (Act) {0};
		} else if (a->restore) {
			Act x = {.o = obj_ref(a->o), .slot = a->slot, .so = obj_ref(a->so), .sprop = a->sprop, .to = val_dup(a->from), .bind = had, .restore = true};
			vec_push(&kept, x);
			had = NULL;
		}
		if (had) bind_drop(had);
	}
	for (int k = 0; k < 2; k++) { // what the new state does not touch goes back; so do restores a cancelled transition owed
		Acts* src = k ? &g->pend : &old;
		for (int i = 0; i < src->n; i++) {
			Act a = src->d[i];
			src->d[i] = (Act) {0};
			if (!obj_alive(a.o) || (k && (!a.bind || !a.restore || acts_find(&l, a.o, a.slot) >= 0))) {
				act_free(&a);
				continue;
			}
			val_free(&a.from);
			a.from = prop_read(a.o, a.slot);
			a.touched = a.no_apply = false;
			bind_remove(a.o, a.slot, NULL);
			vec_push(&l, a);
		}
	}
	acts_clear(&old);
	acts_clear(&g->pend);
	acts_clear(&g->revert);
	g->revert = kept;
	g->target = obj_ref(s);
	bool probe = false;
	for (int i = 0; i < l.n; i++) probe |= l.d[i].bind != NULL;
	if (t && probe) probe_ends(&l);
	if (t && obj_alive(t) && !g->dead) run_transition(g, t, &l, rev);
	for (int i = 0; i < l.n && !g->dead; i++) {
		Act* a = &l.d[i];
		if (a->script) {
			if (!a->touched) script_now(a->script);
		} else if (a->bind) {
			vec_push(&g->pend, *a);
			*a = (Act) {0};
		} else if (!a->touched && !a->no_apply && obj_alive(a->o)) set_slot(a->o, a->slot, val_dup(a->to), SET_QML);
	}
out:
	acts_clear(&l);
	g->applying = false;
	if (g->dead) grp_free(g);
	else if (!g->job || g->job->st == S_STOP) grp_finish(g);
	jobs_leave();
	obj_unref(t);
	obj_unref(s);
	obj_unref(own);
}
static void grp_changed(void* ud, QObj* o, int argc, JSValueConst* argv) { // after every QML handler of stateChanged
	Grp* g = ud;
	const char* to = str_c(o->v[g->s_state].s);
	if (!g->ready || !strcmp(g->cur, to)) return;
	if (g->applying) {
		warn("Can't apply a state change as part of a state definition.");
		return;
	}
	char* n = xstrdup(to);
	grp_apply(g, n);
	free(n);
}
void item_state_changed(QObj* o, int slot) {
	Grp* g = grp_of(o);
	if (!g || !g->ready) return;
	obj_disconnect(o, slot, grp_changed, g);
	obj_connect(o, slot, grp_changed, g);
}
static bool grp_choose(Grp* g) { // follow the `when` conditions; true if the state was set
	if (!g->ready || g->choosing) return false;
	QObj* own = g->own;
	ObjList* l = own->v[g->s_states].l;
	const char* pick = NULL;
	bool leave = false;
	Watch* save = cur_watch;
	cur_watch = NULL;
	g->choosing = true;
	for (int i = 0; l && i < l->n && !pick; i++) {
		State* s = (State*) l->d[i];
		if (!obj_alive(&s->o) || s->o.type != &t_state || !str_len(s->o.v[ST_NAME].s)) continue;
		if (!s->has_when && !slot_has_binding(&s->o, ST_WHEN)) continue;
		if (slot_get(&s->o, ST_WHEN)->b) pick = str_c(s->o.v[ST_NAME].s); // brings a queued binding up to date
		else if (!strcmp(str_c(s->o.v[ST_NAME].s), str_c(own->v[g->s_state].s))) leave = true;
	}
	g->choosing = false;
	cur_watch = save;
	if (!pick && !leave) return false;
	if (!strcmp(pick ? pick : "", str_c(own->v[g->s_state].s)) && !strcmp(pick ? pick : "", g->cur)) return false;
	if (!strcmp(pick ? pick : "", str_c(own->v[g->s_state].s))) slot_notify(own, g->s_state);
	else set_str(own, g->s_state, pick ? pick : "");
	return true;
}
static void grp_ready(Grp* g) {
	if (!g || g->ready) return;
	g->ready = true;
	QObj* own = g->own;
	if (grp_choose(g) || !obj_alive(own) || !str_len(own->v[g->s_state].s)) return;
	g->skip_trans = true;
	slot_notify(own, g->s_state);
	if (grp_of(own)) grp_of(own)->skip_trans = false;
}
static void states_put(QObj* o, int slot, QObj* s) {
	if (s->type == &t_state) {
		State* st = (State*) s;
		obj_unref(st->own);
		st->own = obj_ref(o);
	}
	list_insert(o, slot, o->v[slot].l ? o->v[slot].l->n : 0, s);
}
void item_states_append(QObj* o, int slot, QObj* s) {
	Item* it = (Item*) o;
	if (!it->state_data) {
		Grp* g = it->state_data = grp_new(o, IT_STATE, IT_STATES, IT_TRANSITIONS);
		((GrpHolder*) obj_new(&t_grpholder, o))->g = g;
	}
	states_put(o, slot, s);
}
static void holder_destroy(QObj* o) {
	Grp* g = ((GrpHolder*) o)->g;
	((GrpHolder*) o)->g = NULL;
	if (g && g->own != o) {
		obj_disconnect(g->own, g->s_state, grp_changed, g);
		((Item*) g->own)->state_data = NULL;
	}
	grp_free(g);
}
static TypeDef t_grpholder = {.name = "StateGroupHolder", .size = sizeof(GrpHolder), .destroy = holder_destroy};
static void sg_init(QObj* o) { ((GrpHolder*) o)->g = grp_new(o, SG_STATE, SG_STATES, SG_TRANS); }
static void sg_complete(QObj* o) { grp_ready(((GrpHolder*) o)->g); }
static const PropDef sg_props[] = {{SG_STATE, "state", T_STR, .changed = item_state_changed}, {SG_STATES, "states", T_LIST, .append = states_put}, {SG_TRANS, "transitions", T_LIST}};
static TypeDef t_stategroup = {.name = "StateGroup", .module = "QtQuick", .size = sizeof(GrpHolder), .nslots = SG_NSLOTS, PROPS(sg_props), .init = sg_init, .complete = sg_complete, .destroy = holder_destroy};

static bool st_set_when(QObj* o, int slot, const Val* v) {
	State* s = (State*) o;
	bool first = !s->has_when, diff = o->v[slot].b != v->b;
	s->has_when = true;
	if (!diff && !first) return true;
	o->v[slot].b = v->b;
	Grp* g = grp_of(s->own);
	obj_ref(o);
	if (diff) slot_notify(o, slot);
	if (g && obj_alive(o) && grp_of(s->own) == g) grp_choose(g);
	obj_unref(o);
	return true;
}
// An Item has no hook of its own to finish its states; its first State is completed after all the others.
static void st_complete(QObj* o) {
	QObj* own = ((State*) o)->own;
	Grp* g = grp_of(own);
	if (g && g->own == own && own->type != &t_stategroup && own->v[g->s_states].l->d[0] == o) grp_ready(g);
}
static void st_destroy(QObj* o) {
	obj_unref(((State*) o)->own);
	((State*) o)->own = NULL;
}
static const PropDef st_props[] = {{ST_NAME, "name", T_STR}, {ST_WHEN, "when", T_BOOL, .set = st_set_when}, {ST_EXTEND, "extend", T_STR}, {ST_CHANGES, "changes", T_LIST}};
static const SigDef st_sigs[] = {{"completed", NULL}};
static TypeDef t_state = {.name = "State", .module = "QtQuick", .size = sizeof(State), .nslots = ST_NSLOTS, PROPS(st_props), SIGS(st_sigs), .default_prop = "changes", .complete = st_complete, .destroy = st_destroy};
static const PropDef tr_props[] = {{TR_FROM, "from", T_STR, .sdef = "*"}, {TR_TO, "to", T_STR, .sdef = "*"}, {TR_REVERSIBLE, "reversible", T_BOOL}, {TR_RUNNING, "running", T_BOOL, PF_RO}, {TR_ENABLED, "enabled", T_BOOL, .def = 1}, {TR_ANIMS, "animations", T_LIST, .append = group_append}};
typedef struct { QObj o; int items; } Trans; // items: running view transitions
static TypeDef t_transition = {.name = "Transition", .module = "QtQuick", .size = sizeof(Trans), .nslots = TR_NSLOTS, PROPS(tr_props), .default_prop = "animations"};


// ---- Transitions of view items --------------------------------------------------------------------
enum { VT_INDEX, VT_ITEM, VT_DEST, VT_INDEXES, VT_ITEMS, VT_NSLOTS };
static JSValue point_js(double x, double y) {
	JSValue o = JS_NewObject(js);
	js_set(o, "x", JS_NewNumber(js, x));
	js_set(o, "y", JS_NewNumber(js, y));
	return o;
}
static void vt_init(QObj* o) {
	slot_store(o, VT_DEST, v_js(point_js(0, 0)));
	slot_store(o, VT_INDEXES, v_js(js_array()));
	slot_store(o, VT_ITEMS, v_js(js_array()));
}
static const PropDef vt_props[] = {{VT_INDEX, "index", T_INT, PF_RO, .def = -1}, {VT_ITEM, "item", T_OBJ, PF_RO}, {VT_DEST, "destination", T_VAR, PF_RO}, {VT_INDEXES, "targetIndexes", T_VAR, PF_RO}, {VT_ITEMS, "targetItems", T_VAR, PF_RO}};
static TypeDef t_vt_att = {.name = "ViewTransitionAttached", .size = sizeof(QObj), .nslots = VT_NSLOTS, PROPS(vt_props), .init = vt_init, .fl = TF_ATTACHED_ONLY};
static TypeDef t_viewtrans = {.name = "ViewTransition", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE | TF_ATTACHED_ONLY, .attached = &t_vt_att};

typedef struct ItemTrans {
	QObj* t; Item* it; // referenced
	Job* job;
	Acts acts;         // x and y
	void (*done)(void* ud, Item* it);
	void* ud;
	bool starting, ended, busy, stopped;
} ItemTrans;
static void itrans_count(QObj* t, int d) { // `running` covers all the items
	Trans* tr = (Trans*) t;
	tr->items += d;
	if (tr->items == (d > 0)) trans_running(t, d > 0);
}
static void itrans_free(ItemTrans* r) {
	job_free(r->job);
	acts_clear(&r->acts);
	obj_unref(&r->it->o);
	obj_unref(r->t);
	free(r);
}
static void itrans_apply(ItemTrans* r, bool touched) {
	for (int i = 0; i < r->acts.n; i++)
		if (r->acts.d[i].touched == touched) prop_write(r->acts.d[i].o, r->acts.d[i].slot, &r->acts.d[i].to);
}
static void itrans_state(void* ud, Job* j, bool running, bool ended) {
	if (running) itrans_count(((ItemTrans*) ud)->t, 1); // the end is counted in itrans_done
}
static void itrans_done(void* ud, Job* j) {
	ItemTrans* r = ud;
	r->ended = true;
	if (r->starting) return;
	r->busy = true;
	itrans_apply(r, true);
	itrans_count(r->t, -1);
	if (!r->stopped) r->done(r->ud, r->it);
	itrans_free(r);
}
ItemTrans* trans_run(QObj* t, Item* it, int index, double x0, double y0, double x1, double y1, void (*done)(void* ud, Item* it), void* ud) {
	if (!obj_alive(t) || !obj_isa(t, &t_transition) || !it || !obj_alive(&it->o) || !t->v[TR_ENABLED].b) return NULL;
	ItemTrans* r = xcalloc(1, sizeof *r);
	*r = (ItemTrans) {.t = obj_ref(t), .it = it, .done = done, .ud = ud, .starting = true};
	obj_ref(&it->o);
	Act x = {.o = obj_ref(&it->o), .slot = IT_X, .sprop = "x", .to = v_real(x1)}, y = {.o = obj_ref(&it->o), .slot = IT_Y, .sprop = "y", .to = v_real(y1)};
	vec_push(&r->acts, x);
	vec_push(&r->acts, y);
	r->acts.item = &it->o;
	job_depth++;
	QObj* a = obj_ref(attached_get(t, &t_viewtrans, true)); // before building: durations may depend on it
	if (obj_alive(a)) set_int(a, VT_INDEX, index);
	if (obj_alive(a)) set_obj(a, VT_ITEM, &it->o);
	if (obj_alive(a)) set_js(a, VT_DEST, point_js(x1, y1));
	obj_unref(a);
	Val from[2] = {v_real(x0), v_real(y0)};
	prop_write(&it->o, IT_X, &from[0]);
	prop_write(&it->o, IT_Y, &from[1]);
	if (obj_alive(t) && obj_alive(&it->o)) r->job = build_list(&t->v[TR_ANIMS], J_PAR, NULL, &r->acts, false);
	if (!r->job || !r->job->ch.n) r->ended = true;
	else {
		r->job->on_state = itrans_state;
		r->job->on_done = itrans_done;
		r->job->ud = r;
		itrans_apply(r, false);
		job_set_state(r->job, S_RUN);
		if (r->ended) { // took no time: the caller has no handle yet
			itrans_apply(r, true);
			itrans_count(t, -1);
		}
	}
	r->starting = false;
	if (r->ended) itrans_free(r), r = NULL;
	jobs_leave();
	return r;
}
void trans_stop(ItemTrans* r) { // the item stays where it is
	if (!r) return;
	r->stopped = true;
	if (r->busy) return; // from its own final notifications
	r->busy = true;
	job_free(r->job);
	r->job = NULL;
	itrans_count(r->t, -1);
	itrans_free(r);
}

void reg_anim(void) {
	enum_register("QtQuick", "Easing", easing_enums, LEN(easing_enums));
	TypeDef* t[] = {&t_anim, &t_propanim, &t_numanim, &t_coloranim, &t_vec3anim, &t_rotanim, &t_springanim, &t_smoothanim, &t_xanimator, &t_yanimator, &t_uniformanimator, &t_scaleanimator, &t_opacityanimator, &t_rotanimator,
	    &t_seqanim, &t_paranim, &t_parentanim, &t_pauseanim, &t_scriptaction, &t_propaction, &t_anchoranim, &t_pathanim, &t_behavior, &t_frameanim, &t_propchanges, &t_anchorchanges, &t_parentchange, &t_script,
	    &t_state, &t_transition, &t_stategroup, &t_grpholder, &t_viewtrans};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	QObj tmp = {.shape = type_shape(&t_anim)};
	sig_started = sig_find(&tmp, "started");
	sig_stopped = sig_find(&tmp, "stopped");
	sig_finished = sig_find(&tmp, "finished");
	tmp.shape = type_shape(&t_frameanim);
	sig_frame = sig_find(&tmp, "triggered");
	tmp.shape = type_shape(&t_state);
	sig_completed = sig_find(&tmp, "completed");
}
