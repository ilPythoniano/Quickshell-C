// anim: trans_run/trans_stop, easing curves against Qt, springs, destruction while animating, idle clock.
#include "host.h"
#include "scene.h"
static int fails, tests;
#define CHECK(c, ...) (tests++, (c) ? (void) 0 : (fails++, fprintf(stderr, "FAIL %s:%d %s: ", __FILE__, __LINE__, #c), (void) fprintf(stderr, " " __VA_ARGS__), (void) fputc('\n', stderr)))

// Printed by a real Qt 6 (AnimationController over a 0..1 NumberAnimation): type, amplitude, overshoot, period, values at `at`.
static const double at[5] = {0.125, 0.25, 0.5, 0.75, 0.875};
static const struct { int type; double amp, over, period, v[5]; } curves[] = {
	{0, 1, 1.70158, 0.3, {0.125000000000, 0.250000000000, 0.500000000000, 0.750000000000, 0.875000000000}},
	{1, 1, 1.70158, 0.3, {0.015625000000, 0.062500000000, 0.250000000000, 0.562500000000, 0.765625000000}},
	{2, 1, 1.70158, 0.3, {0.234375000000, 0.437500000000, 0.750000000000, 0.937500000000, 0.984375000000}},
	{3, 1, 1.70158, 0.3, {0.031250000000, 0.125000000000, 0.500000000000, 0.875000000000, 0.968750000000}},
	{4, 1, 1.70158, 0.3, {0.218750000000, 0.375000000000, 0.500000000000, 0.625000000000, 0.781250000000}},
	{5, 1, 1.70158, 0.3, {0.001953125000, 0.015625000000, 0.125000000000, 0.421875000000, 0.669921875000}},
	{6, 1, 1.70158, 0.3, {0.330078125000, 0.578125000000, 0.875000000000, 0.984375000000, 0.998046875000}},
	{7, 1, 1.70158, 0.3, {0.007812500000, 0.062500000000, 0.500000000000, 0.937500000000, 0.992187500000}},
	{8, 1, 1.70158, 0.3, {0.289062500000, 0.437500000000, 0.500000000000, 0.562500000000, 0.710937500000}},
	{9, 1, 1.70158, 0.3, {0.000244140625, 0.003906250000, 0.062500000000, 0.316406250000, 0.586181640625}},
	{10, 1, 1.70158, 0.3, {0.413818359375, 0.683593750000, 0.937500000000, 0.996093750000, 0.999755859375}},
	{11, 1, 1.70158, 0.3, {0.001953125000, 0.031250000000, 0.500000000000, 0.968750000000, 0.998046875000}},
	{12, 1, 1.70158, 0.3, {0.341796875000, 0.468750000000, 0.500000000000, 0.531250000000, 0.658203125000}},
	{13, 1, 1.70158, 0.3, {3.05175781250e-5, 0.000976562500, 0.031250000000, 0.237304687500, 0.512908935547}},
	{14, 1, 1.70158, 0.3, {0.487091064453, 0.762695312500, 0.968750000000, 0.999023437500, 0.999969482422}},
	{15, 1, 1.70158, 0.3, {0.000488281250, 0.015625000000, 0.500000000000, 0.984375000000, 0.999511718750}},
	{16, 1, 1.70158, 0.3, {0.381347656250, 0.484375000000, 0.500000000000, 0.515625000000, 0.618652343750}},
	{17, 1, 1.70158, 0.3, {0.0192147195968, 0.0761204674887, 0.292893218813, 0.617316567635, 0.804909677984}},
	{18, 1, 1.70158, 0.3, {0.195090322016, 0.382683432365, 0.707106781187, 0.923879532511, 0.980785280403}},
	{19, 1, 1.70158, 0.3, {0.0380602337444, 0.146446609407, 0.500000000000, 0.853553390593, 0.961939766256}},
	{20, 1, 1.70158, 0.3, {0.191341716183, 0.353553390593, 0.500000000000, 0.646446609407, 0.808658283817}},
	{21, 1, 1.70158, 0.3, {0.00132267014649, 0.00452427172802, 0.030250000000, 0.175776695297, 0.419448207627}},
	{22, 1, 1.70158, 0.3, {0.580131344166, 0.824046528008, 0.969718750000, 0.995470204000, 0.998675007183}},
	{23, 1, 1.70158, 0.3, {0.00226213586401, 0.015125000000, 0.500250000000, 0.984867187500, 0.997736483068}},
	{24, 1, 1.70158, 0.3, {0.412023264004, 0.484859375000, 0.500000000000, 0.515125000000, 0.587888347648}},
	{25, 1, 1.70158, 0.3, {0.00784325835078, 0.0317541634481, 0.133974596216, 0.338562172234, 0.515877081724}},
	{26, 1, 1.70158, 0.3, {0.484122918276, 0.661437827766, 0.866025403784, 0.968245836552, 0.992156741649}},
	{27, 1, 1.70158, 0.3, {0.0158770817241, 0.0669872981078, 0.500000000000, 0.933012701892, 0.984122918276}},
	{28, 1, 1.70158, 0.3, {0.330718913883, 0.433012701892, 0.500000000000, 0.566987298108, 0.669281086117}},
	{29, 1, 1.70158, 0.3, {0.00201149135147, -0.00552427172802, -0.015625000000, 0.0883883476483, -0.364118828780}},
	{30, 1, 1.70158, 0.3, {1.36411882878, 0.911611652352, 1.01562500000, 1.00552427173, 0.997988508649}},
	{31, 1, 1.70158, 0.3, {-0.00276213586401, -0.007812500000, 0.500000000000, 1.00781250000, 1.00276213586}},
	{32, 1, 1.70158, 0.3, {0.323223304703, 0.484375000000, 0.500000000000, 0.468750000000, 0.411611652352}},
	{33, 1, 1.70158, 0.3, {-0.0213106640625, -0.064136562500, -0.087697500000, 0.182590312500, 0.507075351562}},
	{34, 1, 1.70158, 0.3, {0.492924648438, 0.817409687500, 1.08769750000, 1.06413656250, 1.02131066406}},
	{35, 1, 1.70158, 0.3, {-0.0530056904554, -0.0996818412144, 0.500000000000, 1.09968184121, 1.05300569046}},
	{36, 1, 1.70158, 0.3, {0.408704843750, 0.543848750000, 0.500000000000, 0.456151250000, 0.591295156250}},
	{37, 1, 1.70158, 0.3, {0.038085937500, 0.027343750000, 0.234375000000, 0.527343750000, 0.881835937500}},
	{38, 1, 1.70158, 0.3, {0.118164062500, 0.472656250000, 0.765625000000, 0.972656250000, 0.961914062500}},
	{39, 1, 1.70158, 0.3, {0.013671875000, 0.117187500000, 0.500000000000, 0.882812500000, 0.986328125000}},
	{40, 1, 1.70158, 0.3, {0.236328125000, 0.265625000000, 0.500000000000, 0.734375000000, 0.763671875000}},
	{41, 1, 1.70158, 0.3, {0.0380602337444, 0.167157287525, 0.500000000000, 0.750000000000, 0.875000000000}},
	{42, 1, 1.70158, 0.3, {0.125000000000, 0.250000000000, 0.500000000000, 0.832842712475, 0.961939766256}},
	{43, 1, 1.70158, 0.3, {0.146446609407, 0.500000000000, 1.00000000000, 0.500000000000, 0.146446609407}},
	{44, 1, 1.70158, 0.3, {0.853553390593, 1.00000000000, 0.500000000000, 0.00000000000, 0.146446609407}},
	{29, 1.5, 2.5, 0.45, {0.0012944298229, -0.00811098896465, 0.0463969636967, -0.233713422258, 0.389923820201}},
	{30, 1.5, 2.5, 0.45, {1.53594395032, 1.09851808994, 0.998519186002, 0.997413282763, 0.996929237829}},
	{31, 1.5, 2.5, 0.45, {-0.00405549448232, 0.0231984818484, 0.500000000000, 0.999259593001, 0.998706641382}},
	{32, 1.5, 2.5, 0.45, {0.497552842217, 0.516438022931, 0.500000000000, 0.540376911778, 0.331437086120}},
	{33, 1.5, 2.5, 0.45, {-0.032226562500, -0.101562500000, -0.187500000000, 0.070312500000, 0.430664062500}},
	{34, 1.5, 2.5, 0.45, {0.569335937500, 0.929687500000, 1.18750000000, 1.10156250000, 1.03222656250}},
	{35, 1.5, 2.5, 0.45, {-0.081542967353, -0.175781246275, 0.500000000000, 1.17578124627, 1.08154296735}},
	{36, 1.5, 2.5, 0.45, {0.464843750000, 0.593750000000, 0.500000000000, 0.406250000000, 0.535156250000}},
	{37, 1.5, 2.5, 0.45, {0.057128906250, 0.041015625000, 0.351562500000, 0.527343750000, 0.881835937500}},
	{38, 1.5, 2.5, 0.45, {0.118164062500, 0.472656250000, 0.648437500000, 0.958984375000, 0.942871093750}},
	{39, 1.5, 2.5, 0.45, {0.020507812500, 0.175781250000, 0.500000000000, 0.824218750000, 0.979492187500}},
	{40, 1.5, 2.5, 0.45, {0.236328125000, 0.148437500000, 0.500000000000, 0.851562500000, 0.763671875000}},
	{45, 1, 1.70158, 0.3, {0.255551051956, 0.607221382280, 0.877845155377, 0.975481391524, 0.994380104642}},
	{45, 1, 1.70158, 0.3, {0.163435805892, 0.773380926497, 0.950637959082, 0.991401458062, 0.998123788544}},
};
static const float bez1[] = {0.2f, 0, 0, 1, 1, 1}, bez2[] = {0.05f, 0, 0.133f, 0.06f, 0.166f, 0.4f, 0.208f, 0.82f, 0.25f, 1, 1, 1};
static void test_easing(void) {
	int nb = 0;
	bool seen[46] = {0};
	for (int i = 0; i < LEN(curves); i++) {
		const float* b = curves[i].type != 45 ? NULL : nb++ ? bez2 : bez1;
		seen[curves[i].type] = true;
		for (int k = 0; k < 5; k++) {
			double v = easing_apply(curves[i].type, at[k], curves[i].amp, curves[i].over, curves[i].period, b, !b ? 0 : b == bez1 ? LEN(bez1) : LEN(bez2));
			CHECK(fabs(v - curves[i].v[k]) < (b ? 1e-4 : 1e-6), // Qt solves the spline approximately, off by up to 8e-5 here
			     "type %d (row %d) at %g: %.12g, Qt %.12g", curves[i].type, i, at[k], v, curves[i].v[k]);
		}
	}
	for (int i = 0; i < 46; i++) CHECK(seen[i], "type %d", i);
}

static const char qml[] =
    "import QtQuick\n"
    "Item { id: root; property int n: 0; property real sp: 0; property real sm: 0; property real plain: 0; property real beh: 0\n"
    " property int runs: 0; property string log: ''\n"
    " Behavior on beh { NumberAnimation { duration: 80 } }\n"
    " property Component box: Component { Item { width: 10; height: 10 } }\n"
    " function make() { return box.createObject(root) }\n"
    " property Transition move: Transition { onRunningChanged: root.log += running ? '+' : '-'\n"
    "   NumberAnimation { properties: 'x,y'; duration: 150 } NumberAnimation { property: 'opacity'; to: 0.2; duration: 100 } NumberAnimation { property: 'scale'; from: 0; to: 1; duration: 100 } }\n"
    " property Transition stagger: Transition { id: st; SequentialAnimation { PauseAnimation { duration: st.ViewTransition.index * 120 }\n"
    "   ScriptAction { script: root.log += st.ViewTransition.targetIndexes.length + '' + st.ViewTransition.targetItems.length } NumberAnimation { property: 'x'; duration: 60 } } }\n"
    " property Transition yonly: Transition { NumberAnimation { property: 'y'; duration: 80 } }\n"
    " property Transition zero: Transition { PropertyAction { property: 'opacity'; value: 0.3 } NumberAnimation { properties: 'x,y'; duration: 0 } }\n"
    " property Transition order: Transition { onRunningChanged: root.log += running ? '+' : '-'; NumberAnimation { property: 'x'; duration: 40 } ScriptAction { script: root.log += 's' } }\n"
    " property Transition off: Transition { enabled: false; NumberAnimation { properties: 'x,y'; duration: 50 } }\n"
    " property Transition empty: Transition { }\n"
    " property Transition detour: Transition { SequentialAnimation { NumberAnimation { property: 'x'; to: 500; duration: 60 } PauseAnimation { duration: 60 } NumberAnimation { property: 'x'; duration: 60 } } }\n"
    " property Transition spring: Transition { SpringAnimation { property: 'x'; spring: 5; damping: 0.4 } SmoothedAnimation { property: 'y'; velocity: 1000 } }\n"
    " property Transition forever: Transition { NumberAnimation { property: 'rotation'; from: 0; to: 360; duration: 50; loops: Animation.Infinite } }\n"
    " property SpringAnimation spa: SpringAnimation { target: root; property: 'sp'; to: 100; spring: 5; damping: 0.4; epsilon: 0.01 }\n"
    " property SmoothedAnimation sma: SmoothedAnimation { target: root; property: 'sm'; to: 100; velocity: 500 }\n"
    " property NumberAnimation na: NumberAnimation { target: root; property: 'plain'; from: 0; to: 1000; duration: 1000 }\n"
    " property Component anim: Component { NumberAnimation { target: root; property: 'plain'; from: 0; to: 1000; duration: 60 } }\n"
    " function vt(t) { var v = t.ViewTransition; log += [v.index, v.item.parent === root, v.destination.x, v.destination.y].join(); return root }\n"
    " function mkanim(t) { var a = anim.createObject(root); if (t) { a.target = t; a.property = 'x' } return a }\n"
    "}\n";
static QObj* root;
static QObj* get(const char* n) {
	JSValue v = obj_get(root, n);
	QObj* o = js_obj(v);
	JS_FreeValue(js, v);
	if (!o) fprintf(stderr, "no %s\n", n), exit(1);
	return o;
}
static double real(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	double d = js_num(v);
	JS_FreeValue(js, v);
	return d;
}
static QObj* call(const char* fn, QObj* arg) {
	JSValue f = obj_get(root, fn), self = obj_js(root), a = obj_js(arg), r = js_callv(f, self, 1, &a);
	QObj* o = js_obj(r);
	JS_FreeValue(js, r);
	JS_FreeValue(js, a);
	JS_FreeValue(js, self);
	JS_FreeValue(js, f);
	if (!o) fprintf(stderr, "%s failed\n", fn), exit(1);
	return o;
}
static Item* box(void) { return (Item*) call("make", NULL); }
static bool logged(const char* want) { // and clears
	JSValue v = obj_get(root, "log");
	char* s = js_cstr(v);
	JS_FreeValue(js, v);
	bool ok = !strcmp(s, want);
	if (!ok) fprintf(stderr, "log: \"%s\", expected \"%s\"\n", s, want);
	free(s);
	obj_set(root, "log", js_str(""));
	return ok;
}
#define X(it) ((it)->o.v[IT_X].d)
#define Y(it) ((it)->o.v[IT_Y].d)

typedef struct { int n; Item* it; double when; struct ItemTrans** stop; } Done;
static void on_done(void* ud, Item* it) {
	Done* d = ud;
	d->n++;
	d->it = it;
	d->when = now_ms();
	if (d->stop && *d->stop) trans_stop(*d->stop), *d->stop = NULL;
}
static void settle(double ms) { // until no animation runs
	double t0 = now_ms();
	while (anim_active() && now_ms() - t0 < ms) loop_iterate(10);
	CHECK(!anim_active(), "still animating");
}

static void test_trans(void) {
	enum { N = 4 };
	Item* it[N];
	Done d[N] = {0};
	struct ItemTrans* r[N];
	QObj* t = get("move");
	for (int i = 0; i < N; i++) it[i] = box();
	for (int i = 0; i < N; i++) {
		r[i] = trans_run(t, it[i], i, 10 * i, 0, 100 + 10 * i, 50, on_done, &d[i]);
		CHECK(r[i] && X(it[i]) == 10 * i && Y(it[i]) == 0 && real(&it[i]->o, "scale") == 0, "%d", i);
		if (i == 1) host_run(40);
	}
	host_run(40);
	for (int i = 0; i < N; i++) CHECK(X(it[i]) > 10 * i && X(it[i]) < 100 + 10 * i && real(&it[i]->o, "opacity") < 1, "%d: x %g", i, X(it[i]));
	CHECK(X(it[0]) > X(it[2]) - 20 + 5, "started earlier: %g %g", X(it[0]), X(it[2]));
	trans_stop(r[2]);
	double x = X(it[2]);
	obj_destroy(&it[3]->o);
	settle(3000);
	CHECK(X(it[2]) == x && !d[2].n, "stopped at %g, now %g", x, X(it[2]));
	for (int i = 0; i < 2; i++) CHECK(d[i].n == 1 && d[i].it == it[i] && X(it[i]) == 100 + 10 * i && Y(it[i]) == 50 && fabs(real(&it[i]->o, "opacity") - 0.2) < 1e-9 && real(&it[i]->o, "scale") == 1, "%d: n %d x %g", i, d[i].n, X(it[i]));
	CHECK(d[3].n == 1, "destroyed item: done ran %d times", d[3].n);
	CHECK(d[0].when < d[1].when + 1);
	CHECK(logged("+-"), "running covers all the items");

	// `done` stops another item, which finishes in the same frame
	Done p = {.stop = &r[1]}, q = {0};
	r[0] = trans_run(t, it[0], 0, 0, 0, 5, 5, on_done, &p);
	r[1] = trans_run(t, it[1], 1, 0, 0, 5, 5, on_done, &q);
	settle(3000);
	CHECK(p.n == 1 && q.n == 0, "%d %d", p.n, q.n);
	// and itself
	p = (Done) {.stop = &r[0]};
	r[0] = trans_run(t, it[0], 0, 0, 0, 5, 5, on_done, &p);
	settle(3000);
	CHECK(p.n == 1);
	logged("+-+-");

	// ViewTransition is per item although the objects are shared
	Done s[2] = {0};
	double t0 = now_ms();
	r[0] = trans_run(get("stagger"), it[0], 0, 0, 0, 100, 0, on_done, &s[0]);
	r[1] = trans_run(get("stagger"), it[1], 2, 0, 0, 100, 7, on_done, &s[1]);
	settle(3000);
	CHECK(s[0].n == 1 && s[1].n == 1 && s[0].when - t0 > 50 && s[0].when - t0 < 220 && s[1].when - t0 > 290, "%g %g", s[0].when - t0, s[1].when - t0);
	CHECK(logged("0000"), "empty target lists");
	call("vt", get("stagger"));
	CHECK(logged("2,true,100,7"));

	Done e = {0};
	r[0] = trans_run(get("yonly"), it[0], 0, 0, 0, 30, 40, on_done, &e);
	CHECK(r[0] && X(it[0]) == 30 && Y(it[0]) < 40, "x is not animated: %g %g", X(it[0]), Y(it[0]));
	settle(3000);
	CHECK(e.n == 1 && Y(it[0]) == 40);
	CHECK(!trans_run(get("zero"), it[0], 0, 0, 0, 11, 12, on_done, &e) && e.n == 1 && X(it[0]) == 11 && Y(it[0]) == 12 && fabs(real(&it[0]->o, "opacity") - 0.3) < 1e-9);
	CHECK(!trans_run(get("off"), it[0], 0, 0, 0, 1, 1, on_done, &e) && e.n == 1 && X(it[0]) == 11);
	CHECK(!trans_run(get("empty"), it[0], 0, 0, 0, 1, 1, on_done, &e) && e.n == 1);
	CHECK(!trans_run(NULL, it[0], 0, 0, 0, 1, 1, on_done, &e) && !trans_run(root, it[0], 0, 0, 0, 1, 1, on_done, &e));
	CHECK(!anim_active());
	trans_stop(NULL);

	r[0] = trans_run(get("order"), it[0], 0, 0, 0, 1, 0, on_done, &e);
	settle(3000);
	CHECK(e.n == 2 && logged("s+-"), "as Qt: actions run first, then `running` changes");
	// an explicit `to`, then back to where the view wants the item
	r[0] = trans_run(get("detour"), it[0], 0, 0, 0, 20, 0, on_done, &e);
	host_run(90);
	CHECK(X(it[0]) == 500, "%g", X(it[0]));
	settle(3000);
	CHECK(e.n == 3 && X(it[0]) == 20);

	Done z[2] = {0};
	for (int i = 0; i < 2; i++) r[i] = trans_run(get("spring"), it[i], i, 0, 0, 80 + i, 60 + i, on_done, &z[i]);
	settle(10000);
	for (int i = 0; i < 2; i++) CHECK(z[i].n == 1 && X(it[i]) == 80 + i && Y(it[i]) == 60 + i, "%g %g", X(it[i]), Y(it[i]));

	Done f = {0};
	r[0] = trans_run(get("forever"), it[0], 0, 0, 0, 0, 0, on_done, &f);
	host_run(200);
	CHECK(r[0] && anim_active() && !f.n);
	trans_stop(r[0]);
	CHECK(!anim_active());
	host_run(40);
	CHECK(!f.n);
	obj_destroy(&it[0]->o);
	CHECK(trans_run(get("yonly"), it[1], 0, 0, 0, 0, 0, on_done, &f));
	settle(3000);
	obj_destroy(&it[1]->o);
	obj_destroy(&it[2]->o);
}

// Handlers that pull things away while the animation code is on the stack.
typedef struct { struct ItemTrans** r; QObj* kill; double past; int hits; } Pull;
static void on_x(void* ud, QObj* o, int argc, JSValueConst* argv) {
	Pull* p = ud;
	if (o->v[IT_X].d < p->past || p->hits) return;
	p->hits++;
	if (p->r) trans_stop(*p->r);
	if (p->kill) obj_destroy(p->kill);
}
static void on_sig(void* ud, QObj* o, int argc, JSValueConst* argv) {
	Pull* p = ud;
	p->hits++;
	if (p->kill) obj_destroy(p->kill);
}
static void test_destroy(void) {
	for (int k = 0; k < 5; k++) { // 0, 1: trans_stop midway and at the final value; 2, 3: the item; 4: stop, then the item
		Item* it = box();
		Done d = {0};
		struct ItemTrans* r = NULL;
		Pull p = {.r = k < 2 || k == 4 ? &r : NULL, .kill = k >= 2 ? &it->o : NULL, .past = k == 0 || k == 2 ? 50 : k == 4 ? 20 : 100};
		obj_connect(&it->o, IT_X, on_x, &p);
		r = trans_run(get("move"), it, 0, 0, 0, 100, 100, on_done, &d);
		settle(3000);
		CHECK(p.hits == 1 && d.n == (p.r ? 0 : 1), "case %d: hits %d, done %d", k, p.hits, d.n);
		if (!p.kill) CHECK(X(it) >= p.past && (k || X(it) < 100)), obj_destroy(&it->o);
	}
	const char* sig[] = {"started", "stopped", "finished", "runningChanged"};
	for (int k = 0; k < 4; k++)
		for (int own = 0; own < 2; own++) { // the animation or its target goes away inside its signals
			Item* it = box();
			QObj* a = call("mkanim", &it->o);
			Pull p = {.kill = own ? a : &it->o};
			int key = sig_find(a, sig[k]);
			obj_connect(a, key >= 0 ? key : slot_find(a, "running"), on_sig, &p);
			set_slot_js(a, slot_find(a, "running"), JS_TRUE, false);
			if (p.hits) p.kill = NULL;
			settle(3000);
			CHECK(p.hits >= 1, "%s", sig[k]);
			obj_destroy(own ? &it->o : a);
		}
	for (int own = 0; own < 3; own++) { // while running, and from a write (2: the animation)
		Item* it = box();
		QObj* a = call("mkanim", &it->o);
		Pull p = {.kill = a, .past = 300};
		if (own == 2) obj_connect(&it->o, IT_X, on_x, &p);
		set_slot_js(a, slot_find(a, "running"), JS_TRUE, false);
		host_run(30);
		CHECK(anim_active() || own == 2);
		if (own < 2) obj_destroy(own ? a : &it->o);
		settle(3000);
		if (own == 2) CHECK(p.hits == 1);
		obj_destroy(own ? &it->o : a);
	}
	// the Transition itself, in the middle of a run
	Item* it = box();
	Done d = {0};
	CHECK(trans_run(get("spring"), it, 0, 0, 0, 100, 100, on_done, &d) != NULL);
	CHECK(trans_run(get("detour"), it, 0, 0, 0, 100, 100, on_done, &d) != NULL);
	host_run(30);
	obj_destroy(get("spring"));
	obj_destroy(get("detour"));
	settle(5000);
	CHECK(d.n == 2, "%d", d.n);
	obj_destroy(&it->o);
}
static void test_motion(void) {
	QObj *a = get("spa"), *b = get("sma");
	set_slot_js(a, slot_find(a, "running"), JS_TRUE, false);
	set_slot_js(b, slot_find(b, "running"), JS_TRUE, false);
	CHECK(anim_active());
	double top = 0, t0 = now_ms();
	while (anim_active() && now_ms() - t0 < 10000) loop_iterate(10), top = fmax(top, real(root, "sp"));
	CHECK(!anim_active() && real(root, "sp") == 100 && real(root, "sm") == 100, "%g %g", real(root, "sp"), real(root, "sm"));
	CHECK(top > 100, "underdamped: overshoots");
	obj_set(root, "beh", JS_NewInt32(js, 10));
	CHECK(anim_active() && real(root, "beh") < 10);
	settle(3000);
	CHECK(real(root, "beh") == 10);
}
static void on_step(void* ud, QObj* o, int argc, JSValueConst* argv) { ++*(int*) ud; }
static void test_clock(void) {
	settle(3000);
	for (int i = 0; i < 5; i++) loop_iterate(0);
	double t0 = now_ms();
	loop_iterate(400); // a single sleep: nothing may cut it short
	double idle = now_ms() - t0;
	CHECK(idle > 395, "woke up after %g ms", idle);
	int n = 0, key = slot_find(root, "plain");
	QObj* a = get("na");
	obj_connect(root, key, on_step, &n);
	set_slot_js(a, slot_find(a, "running"), JS_TRUE, false);
	t0 = now_ms();
	settle(5000);
	double ms = now_ms() - t0, hz = n / ms * 1000;
	CHECK(hz > 45 && hz < 66, "%d steps in %g ms", n, ms);
	CHECK(ms > 990 && ms < 1100, "lasted %g ms", ms);
	CHECK(real(root, "plain") == 1000);
	obj_disconnect(root, key, on_step, &n);
	t0 = now_ms();
	loop_iterate(200);
	CHECK(now_ms() - t0 > 195, "the timer stops with the last animation");
	printf("idle sleep %.0f ms, animation %.1f Hz\n", idle, hz);
}
int main(void) {
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	reg_anim();
	reg_input();
	loop_set_idle(scene_polish);
	char dir[] = "/tmp/test-anim-XXXXXX", file[64];
	if (!mkdtemp(dir)) return 1;
	snprintf(file, sizeof file, "%s/T.qml", dir);
	FILE* f = fopen(file, "w");
	if (!f || fputs(qml, f) < 0 || fclose(f)) return 1;
	root = host_load(file);
	unlink(file);
	rmdir(dir);
	test_easing();
	test_trans();
	test_motion();
	test_destroy();
	test_clock();
	// torn down in full flight
	Item* it = box();
	Done d = {0};
	struct ItemTrans* r = trans_run(get("move"), it, 0, 0, 0, 1, 1, on_done, &d);
	QObj* a = get("na");
	set_slot_js(a, slot_find(a, "running"), JS_TRUE, false);
	host_run(20);
	obj_destroy(root);
	trans_stop(r);
	CHECK(!d.n);
	engine_shutdown();
	printf("%d checks, %d failed\n", tests, fails);
	return fails != 0;
}
