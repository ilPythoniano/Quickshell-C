// The object engine and loader against tests/qml/Engine.qml, which checks itself.
#include "engine_int.h"
#include "loop.h"
#include "modules.h"
#include <unistd.h>

static int geti(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	int i = js_int(v);
	JS_FreeValue(js, v);
	return i;
}
static int fails;
static int print_results(QObj* o) {
	JSValue r = obj_get(o, "results");
	int n = js_len(r);
	for (int i = 0; i < n; i++) {
		JSValue v = js_at(r, i);
		char* s = js_cstr(v);
		printf("FAIL %s\n", s);
		free(s);
		JS_FreeValue(js, v);
	}
	JS_FreeValue(js, r);
	return n;
}

// An object that gets children while it is being destroyed.
static QObj *owner, *made, *loose, *owned;
static void late_destroy(QObj* o);
static TypeDef t_plain = {.name = "Plain", .size = sizeof(QObj)}, t_late = {.name = "Late", .size = sizeof(QObj), .destroy = late_destroy};
static void late_destroy(QObj* o) {
	made = obj_ref(obj_new(&t_plain, o));
	obj_set_parent(loose, o);
	obj_set_parent(owned, o);
}
static void check(bool ok, const char* what) {
	if (!ok) fails++, printf("FAIL %s\n", what);
}
static void test_late_children(void) {
	owner = obj_new(&t_plain, NULL);
	loose = obj_ref(obj_new(&t_plain, NULL));
	owned = obj_ref(obj_new(&t_plain, owner));
	obj_destroy(obj_new(&t_late, NULL));
	check(obj_alive(made) && !made->parent, "object made under a dying parent");
	check(obj_alive(loose) && !loose->parent, "object given to a dying parent");
	check(obj_alive(owned) && owned->parent == owner, "owner of an object given to a dying parent");
	loop_iterate(0);
	check(!obj_alive(made) && !obj_alive(loose), "objects without an owner are destroyed later");
	check(obj_alive(owned), "objects with an owner stay");
	obj_destroy(owner);
	check(!obj_alive(owned), "and go with it");
	obj_unref(made), obj_unref(loose), obj_unref(owned);
}
static QObj* load(const char* cwd, const char* file) {
	char *p = path_join(cwd, file), *e = NULL;
	Doc* d = doc_load(p, &e);
	free(p);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (!o) fprintf(stderr, "%s\n", e);
	return o;
}
static void run(double ms) {
	double t0 = now_ms();
	while (now_ms() - t0 < ms) loop_iterate(10);
}
extern void item_shutdown(void);

// Models that change under their views: tests/qml/Nested.qml, and two watchers of an object model.
typedef struct { ModelWatch w; QObj *m, *drop; char log[64]; } Hearer;
static void hear(Hearer* h, char c, int at) {
	size_t l = strlen(h->log);
	snprintf(h->log + l, sizeof h->log - l, "%c%d/%d ", c, at, model_count(h->m));
	QObj* x = h->drop;
	h->drop = NULL;
	if (x) model_remove(h->m, x);
}
static void hear_ins(void* ud, int at, int n) { hear(ud, 'i', at); }
static void hear_rem(void* ud, int at, int n) { hear(ud, 'r', at); }
static int nested_model(int who) { // watcher `who` takes the new row out again
	QObj *m = obj_ref(model_new(NULL)), *a = obj_ref(model_new(NULL)), *b = obj_ref(model_new(NULL));
	Hearer h[2] = {0};
	for (int i = 0; i < 2; i++) {
		h[i].m = m;
		h[i].w = (ModelWatch) {.inserted = hear_ins, .removed = hear_rem, .ud = &h[i]};
		model_watch(m, &h[i].w);
	}
	model_insert(m, -1, a);
	h[who].drop = b;
	model_insert(m, 0, b);
	int fails = 0;
	for (int i = 0; i < 2; i++)
		if (strcmp(h[i].log, "i0/1 i0/2 r0/1 ")) fails++, printf("FAIL object model, watcher %d after a change by %d: %s\n", i, who, h[i].log);
	for (int i = 0; i < 2; i++) model_unwatch(m, &h[i].w);
	obj_destroy(m), obj_destroy(a), obj_destroy(b);
	obj_unref(m), obj_unref(a), obj_unref(b);
	return fails;
}
static int nested_views(const char* cwd) {
	QObj* o = load(cwd, "tests/qml/Nested.qml");
	if (!o) return printf("FAIL Nested.qml\n"), 1;
	int fails = print_results(o);
	if (geti(o, "checks") != 12) fails++, printf("FAIL only %d nested checks ran\n", geti(o, "checks"));
	obj_destroy(o);
	return fails;
}
int main(int argc, char** argv) {
	char cwd[4096];
	if (!getcwd(cwd, sizeof cwd)) return 2;
	alarm(60); // a parent that never runs out of children would keep us here
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	reg_views();
	reg_input();
	QObj* o = load(cwd, argc > 1 ? argv[1] : "tests/qml/Engine.qml");
	if (!o) return 1;
	run(60);
	fails = print_results(o);
	if (geti(o, "ticks") < 5) fails++, printf("FAIL timer ticks: %d\n", geti(o, "ticks"));
	JSValue r = obj_get(o, "laters");
	char* l = js_cstr(r);
	if (strcmp(l, "2")) fails++, printf("FAIL callLater: %s\n", l);
	free(l);
	JS_FreeValue(js, r);
	int n = geti(o, "checks");
	if (n < 40) fails++, printf("FAIL only %d checks ran\n", n);
	obj_destroy(o);
	fails += nested_model(0) + nested_model(1) + nested_views(cwd);
	test_late_children();
	if (!(o = load(cwd, "tests/qml/EngineDying.qml"))) return 1;
	run(100);
	fails += print_results(o);
	check(geti(o, "checks") == 10, "EngineDying: not every check ran");
	obj_destroy(o);
	item_shutdown();
	engine_shutdown();
	printf("engine: %d checks, %d failures\n", n, fails);
	fflush(stdout);
	return fails != 0;
}
