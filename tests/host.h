// Minimal host for test programs: loads a QML file whose root has `results` and `checks`.
#pragma once
#include "engine_int.h"
#include "loop.h"
#include "modules.h"
#include <unistd.h>
static int host_int(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	int i = js_int(v);
	JS_FreeValue(js, v);
	return i;
}
static QObj* host_load(const char* file) {
	char cwd[4096], *e = NULL;
	if (!getcwd(cwd, sizeof cwd)) exit(2);
	char* p = file[0] == '/' ? xstrdup(file) : path_join(cwd, file);
	Doc* d = doc_load(p, &e);
	free(p);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (!o) fprintf(stderr, "%s\n", e ? e : "load failed"), exit(1);
	return o;
}
static void host_run(double ms) {
	double t0 = now_ms();
	while (now_ms() - t0 < ms) loop_iterate(10);
}
static int host_print_results(QObj* o) {
	JSValue r = obj_get(o, "results");
	int n = js_len(r);
	for (int i = 0; i < n; i++) {
		JSValue v = js_at(r, i);
		char* s = js_cstr(v);
		puts(s);
		free(s);
		JS_FreeValue(js, v);
	}
	JS_FreeValue(js, r);
	return n;
}
