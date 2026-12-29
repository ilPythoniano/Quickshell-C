// Quickshell.Io against tests/qml/Io.qml, which checks itself; lifetime and idle checks are driven from here.
#include "host.h"
#include <errno.h>
#include <signal.h>
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

#if defined(__SANITIZE_ADDRESS__)
int __sanitizer_install_malloc_and_free_hooks(void (*m)(const volatile void*, size_t), void (*f)(const volatile void*));
size_t __sanitizer_get_allocated_size(const volatile void* p);
static volatile int leaked; // freed blocks that still hold the text
static volatile bool watching;
static void on_malloc(const volatile void* p, size_t n) {}
static void on_free(const volatile void* p) { // the block is still readable here
	if (!watching || !p) return;
	watching = false;
	if (memmem((const void*) p, __sanitizer_get_allocated_size(p), "hunter2", 7)) leaked++;
	watching = true;
}
#endif

static int fails;
static void check(bool ok, const char* what) {
	if (!ok) fails++, printf("FAIL %s\n", what);
}
static int reads;
static void kill_owner(void* ud, QObj* o, int argc, JSValueConst* argv) {
	reads++;
	obj_destroy(ud);
}
static QObj* child(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}
int main(int argc, char** argv) {
	setenv("QS_IO_KEEP", "kept", 1);
	setenv("QS_IO_DROP", "dropped", 1);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_qs_io();
	QObj* o = host_load(argc > 1 ? argv[1] : "tests/qml/Io.qml");
	double t0 = now_ms();
	while (host_int(o, "pending") > 0 && now_ms() - t0 < 10000) loop_iterate(20);
	fails += host_print_results(o);
	check(host_int(o, "pending") == 0, "some processes never finished");
	check(host_int(o, "checks") >= 13, "too few checks ran");

	// A child that closed its stdin must not make the loop spin.
	QObj* c = child(o, "closer");
	obj_set(c, "running", JS_TRUE);
	int spins = 0;
	for (t0 = now_ms(); now_ms() - t0 < 300; spins++) loop_iterate(50);
	check(host_int(c, "processId") > 0, "closer is running");
	check(spins < 40, "idle process wakes the loop");

#if defined(__SANITIZE_ADDRESS__)
	// What is written to a process does not stay in freed memory: the first text goes out at once, the others wait
	// in a buffer that grows, and that goes away with the process.
	check(__sanitizer_install_malloc_and_free_hooks(on_malloc, on_free), "hooks installed");
	QObj* s = child(o, "deaf");
	obj_set(s, "running", JS_TRUE);
	JSValue f = obj_get(s, "write"), self = obj_js(s), text[3];
	char* big = xmalloc(200001);
	memset(big, 'x', 200000), big[200000] = 0;
	memcpy(big, "hunter2", 7), memcpy(big + 199000, "hunter2", 7);
	text[0] = js_str("hunter2 \u00e9"), text[1] = js_str(big), text[2] = js_str(big);
	watching = true;
	for (int i = 0; i < 3; i++) JS_FreeValue(js, js_callv(f, self, 1, &text[i]));
	check(leaked == 0, "written text left behind when it was sent or the buffer grew");
	leaked = 0;
	obj_set(s, "running", JS_FALSE);
	host_run(200);
	watching = false;
	check(leaked == 0, "written text left behind by a process that ended");
	for (int i = 0; i < 3; i++) JS_FreeValue(js, text[i]);
	JS_FreeValue(js, f), JS_FreeValue(js, self);
	free(big);
#endif

	// Destroying the process from a read handler, with a second line still buffered.
	QObj *v = child(o, "victim"), *p = child(o, "victimOut");
	obj_connect(p, sig_find(p, "read"), kill_owner, v);
	obj_ref(v);
	obj_set(v, "running", JS_TRUE);
	JSValue pv = obj_get(v, "processId");
	pid_t pid = js_int(pv);
	host_run(300);
	check(reads >= 1 && !obj_alive(v), "victim destroyed from its handler");
	check(pid > 0 && kill(pid, 0) < 0 && errno == ESRCH, "victim's child killed and reaped");
	obj_unref(v);
	int n = host_int(o, "checks");
	obj_destroy(o);
	engine_shutdown();
	printf("io: %d checks, %d failures\n", n, fails);
	fflush(stdout);
	return fails != 0;
}
