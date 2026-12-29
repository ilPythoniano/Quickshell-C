// JsonAdapter against tests/qml/Json.qml; the files live in a private directory and are changed from here.
#include "host.h"
#include <sys/stat.h>
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static int fails;
static char dir[] = "/tmp/qs-json-XXXXXX";
static void check(bool ok, const char* what) {
	if (!ok) fails++, printf("FAIL %s\n", what);
}
static const char* at(const char* name) {
	static char b[256];
	snprintf(b, sizeof b, "%s/%s", dir, name);
	return b;
}
static void put(const char* name, const char* text) {
	if (write_file(at(name), text, strlen(text), false)) perror(name), exit(2);
}
static void holds(const char* name, const char* want, const char* what) {
	char* s = read_file(at(name), NULL);
	bool ok = s && !strcmp(s, want);
	check(ok, what);
	if (!ok) printf("got <<%s>>\nwant <<%s>>\n", s ? s : "(none)", want);
	free(s);
}
static bool contains(const char* name, const char* want) {
	char* s = read_file(at(name), NULL);
	bool ok = s && strstr(s, want);
	free(s);
	return ok;
}
static char* captured(FILE* f) {
	fflush(f);
	long n = ftell(f);
	char* s = xcalloc((size_t) n + 1, 1);
	rewind(f);
	if (fread(s, 1, (size_t) n, f) != (size_t) n) perror("log"), exit(2);
	fseek(f, 0, SEEK_END);
	return s;
}
static void destroy_it(void* ud, QObj* o, int argc, JSValueConst* argv) { obj_destroy(ud); }
static QObj* child(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}
static void call(QObj* o, const char* fn, JSValue arg) {
	JSValue f = obj_get(o, fn), self = obj_js(o);
	JS_FreeValue(js, js_callv(f, self, 1, &arg));
	JS_FreeValue(js, f);
	JS_FreeValue(js, self);
	JS_FreeValue(js, arg);
}

int main(int argc, char** argv) {
	if (!mkdtemp(dir)) return perror(dir), 2;
	put("in.json", "\xef\xbb\xbf{\"i\": 5, \"fromStr\": \" 12 \", \"rounded\": 2.7, \"keepInt\": \"5.6\", \"r\": 2.25, \"b\": 1,"
	    "\"notB\": \"False\", \"s\": \"text\", \"nullStr\": null, \"numStr\": 1.5, \"c\": \"#0000ff\", \"u\": \"http://x/y\","
	    "\"when\": \"1970-01-01T00:00:01.000Z\", \"v\": {\"n\": [1, {\"z\": null}]}, \"same\": {\"k\": [1, 2]}, \"bound\": 77,"
	    "\"fixed\": 8, \"ints\": [1, \"2\", \"x\", 2.7], \"strs\": [\"a\", 5, []], \"vars\": [1, \"b\", {\"c\": 2}],"
	    "\"sub\": {\"deep\": 2, \"more\": {\"t\": \"t1\"}, \"unknown\": 1}, \"made\": {\"name\": \"new\"}, \"gone\": null,"
	    "\"items\": [{\"name\": \"one\"}, {\"name\": \"two\"}, null], \"objs\": [{\"a\": 1}], \"method\": 5, \"extra\": {}}");
	put("lazy.json", "{\"n\": 5}");
	put("nested.json", "{\"first\": 1, \"second\": 10}");
	FILE* log = tmpfile();
	if (!log) return perror("log"), 2;
	log_file = log;

	(void) host_load; // properties are passed below
	loop_init();
	engine_init();
	reg_qtcore();
	reg_qs_io();
	char *path = realpath(argc > 1 ? argv[1] : "tests/qml/Json.qml", NULL), *e = NULL;
	Doc* d = path ? doc_load(path, &e) : NULL;
	free(path);
	JSValue props = JS_NewObject(js);
	js_set(props, "dir", js_str(dir));
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, props, &e) : NULL;
	JS_FreeValue(js, props);
	if (!o) return fprintf(stderr, "%s\n", e ? e : "load failed"), 1;

	int steps = host_int(o, "steps");
	for (int i = 0; i < steps; i++) {
		call(o, "step", JS_NewInt32(js, i));
		if (i == 2) {
			host_run(100);
			holds("out.json",
			    "{\n    \"c\": \"#80ff0000\",\n    \"empty\": null,\n    \"items\": [\n    ],\n    \"none\": [\n    ],\n"
			    "    \"other\": null,\n    \"s\": \"\\\"\\\\/\\u0001\x7fè\\n\",\n    \"sub\": {\n        \"q\": 1\n    },\n"
			    "    \"u\": \"file:///a%20b\",\n    \"v\": {\n        \"B\": {\n        },\n        \"a\": [\n            1,\n"
			    "            [\n                2\n            ]\n        ],\n        \"b\": [\n        ],\n"
			    "        \"d\": \"1970-01-01T00:00:00.000Z\",\n        \"f\": null,\n        \"i\": null,\n        \"u\": null\n    },\n"
			    "    \"x\": 1,\n    \"y\": 2,\n    \"z\": 0.1,\n    \"zero\": 0\n}\n", "written document");
			put("out.json", "{\"x\": 10, \"y\": 20, \"items\": [{\"name\": \"i0\"}, {\"name\": \"i1\"}], \"sub\": {\"q\": 5}}");
		}
		if (i == 3) host_run(100), put("out.json", "{\"x\": 10, \"items\": [{\"name\": \"j0\"}]}");
		if (i == 4) put("out.json", "{\"x\": 77,\n \"items\": [],}");
		if (i == 6) {
			host_run(100);
			check(contains("out.json", "\"v\": [\n        1e-04,\n        0.001,\n        1e-07,\n        1e+21,\n        1.5e+20,\n"
			    "        12345678901234568,\n        0,\n        123456.789,\n        1.7976931348623157e+308,\n        0.00012,\n"
			    "        -2.5,\n        1.25e+19\n    ]"), "number formats");
			Buf b = {0};
			buf_puts(&b, "{\"x\": ");
			for (int k = 0; k < 200000; k++) buf_putc(&b, '[');
			put("out.json", b.d);
			buf_free(&b);
		}
		host_run(150);
	}
	char* l = captured(log);
	static const char* const warnings[] = {"line 2 column 14", "too deeply nested", "cyclic", "property keepInt: expected int but got string",
	    "list member 2 of property ints", "property sub: expected JsonObject but got number", "without an adapter"};
	for (int i = 0; i < LEN(warnings); i++) check(strstr(l, warnings[i]), warnings[i]);
	free(l);

	int spins = 0;
	for (double t0 = now_ms(); now_ms() - t0 < 300; spins++) loop_iterate(50);
	check(spins < 20, "idle adapters wake the loop");

	// Destroying things from handlers that run in the middle of a load or an update.
	QObj *in = child(o, "input"), *a = obj_ref(child(in, "adapter")), *out = obj_ref(child(o, "output"));
	obj_connect(a, slot_find(a, "i"), destroy_it, a);
	call(in, "setText", js_str("{\"i\": 1234, \"sub\": {\"deep\": 8}, \"items\": [{}, {}]}"));
	host_run(50);
	check(!obj_alive(a) && obj_alive(in), "adapter destroyed while loading");
	call(in, "writeAdapter", JS_UNDEFINED);
	QObj* oa = obj_ref(child(out, "adapter"));
	obj_connect(out, sig_find(out, "adapterUpdated"), destroy_it, out);
	set_int(oa, slot_find(oa, "x"), 5);
	host_run(50);
	check(!obj_alive(out) && !obj_alive(oa), "view destroyed from adapterUpdated");
	obj_unref(a);
	obj_unref(oa);
	obj_unref(out);

	fails += host_print_results(o);
	int n = host_int(o, "checks");
	check(n >= 33, "too few checks ran");
	obj_destroy(o);
	engine_shutdown();
	log_file = NULL;
	fclose(log);
	pid_t pid = spawn(&(SpawnOpts) {.argv = (const char*[]) {"rm", "-r", "-f", "--", dir, NULL}});
	check(pid > 0, "cleanup");
	for (int i = 0; i < 100 && file_exists(dir); i++) usleep(20000);
	printf("json: %d checks, %d failures\n", n, fails);
	fflush(stdout);
	return fails != 0;
}
