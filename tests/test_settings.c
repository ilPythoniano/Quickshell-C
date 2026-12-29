// Settings on files: other programs' files, broken ones, links, failures, exit. Works only inside a throwaway HOME.
#include "host.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
void reg_qtcore_settings(void);
void __lsan_disable(void) __attribute__((weak)); // only in sanitized builds
static int checks, bad;
static char dir[256];
#define CHECK(c) do { checks++; if (!(c)) bad++, printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); } while (0)
static char* at(const char* n) {
	static char b[4][512];
	static int i;
	i = (i + 1) % 4;
	snprintf(b[i], sizeof b[i], "%s/%s", dir, n);
	return b[i];
}
static void spill(const char* n, const char* s) { if (write_file(at(n), s, strlen(s), false)) exit(2); }
static bool same(const char* n, const char* s) {
	char* f = read_file(at(n), NULL);
	bool r = f && !strcmp(f, s);
	if (!r) printf("%s is:\n%s", n, f ? f : "(none)\n");
	free(f);
	return r;
}
static bool has(const char* n, const char* s) {
	char* f = read_file(at(n), NULL);
	bool r = f && strstr(f, s);
	free(f);
	return r;
}
static QObj* open_(const char* file, const char* props) { // a Settings object on dir/file
	char* q = xasprintf("import QtQml\nimport QtCore\nSettings { location: \"file://%s\"; %s }\n", at(file), props);
	static int n;
	char name[32];
	snprintf(name, sizeof name, "T%d.qml", n++);
	spill(name, q);
	free(q);
	return host_load(at(name));
}
static char* get(QObj* o, const char* key) { // JSON of value(key, "none")
	static char out[512];
	JSValue f = obj_get(o, "value"), a[2] = {js_str(key), js_str("none")}, s = obj_js(o), r = js_callv(f, s, 2, a), j = JS_JSONStringify(js, r, JS_UNDEFINED, JS_UNDEFINED);
	char* c = js_cstr(j);
	snprintf(out, sizeof out, "%s", c);
	free(c);
	for (int i = 0; i < 2; i++) JS_FreeValue(js, a[i]);
	JS_FreeValue(js, f), JS_FreeValue(js, s), JS_FreeValue(js, r), JS_FreeValue(js, j);
	return out;
}
static void set(QObj* o, const char* key, JSValue v) {
	JSValue f = obj_get(o, "setValue"), a[2] = {js_str(key), v}, s = obj_js(o);
	JS_FreeValue(js, js_callv(f, s, 2, a));
	JS_FreeValue(js, a[0]), JS_FreeValue(js, v), JS_FreeValue(js, f), JS_FreeValue(js, s);
}
static mode_t mode(const char* n) {
	struct stat st;
	return stat(at(n), &st) ? 0 : st.st_mode & 0777;
}
static void from_qt(void) { // the file real Qt wrote: read, change one value, every other byte stays
	char *f = read_file("tests/qml/SettingsFile.ini", NULL), *line = f ? strstr(f, "\nn=5\n") : NULL;
	CHECK(line);
	if (!line) return;
	spill("qt.ini", f);
	QObj* o = open_("qt.ini", "property int n: 1; property var obj; property point pt");
	CHECK(host_int(o, "n") == 5 && !strcmp(get(o, "obj"), "{\"k\":1,\"l\":[1,\"\u00e9\"],\"z\":{\"q\":\"x\"}}") && !strcmp(get(o, "list"), "[\"a\",\"b,c\",\"\"]") && strcmp(get(o, "none"), "\"none\""));
	obj_set(o, "n", JS_NewInt32(js, 7));
	obj_destroy(o);
	line[3] = '7';
	CHECK(same("qt.ini", f));
	free(f);
}
static void malformed(void) {
	spill("m.ini", "top=1\n; note\n[General]\nn=6\nno equals here\nraw=  a  b  \nmix= \"a\" b \"c\"\nsemi=a;b\ncut=\\x\nlong=va\\\nlue\nv=@Variant(\\0\\0\\0\\b\\xff\\xff\\xff\\xff)\nfont=@Variant(\\0\\0\\0\\x40\\0\\0)\nodd=@Foo(x)\n%zz=1\n=2\n[broken\nz=9\n[]\nem=1\n[ok]\nk=\"open\nafter=3\nlast=4\\");
	QObj* o = open_("m.ini", "property int n: 1; property var font: 5; property int added: 2");
	CHECK(host_int(o, "n") == 6 && host_int(o, "font") == 5);
	CHECK(!strcmp(get(o, "top"), "\"1\"") && !strcmp(get(o, "raw"), "\"a  b\"") && !strcmp(get(o, "mix"), "\"ab c\"") && !strcmp(get(o, "semi"), "\"a\""));
	CHECK(!strcmp(get(o, "long"), "\"value\"") && !strcmp(get(o, "broken/z"), "\"9\"") && !strcmp(get(o, "ok/after"), "\"3\"") && !strcmp(get(o, "ok/k"), "\"open\"") && !strcmp(get(o, "%zz"), "\"1\""));
	host_run(700);
	CHECK(has("m.ini", "\nfont=@Variant(\\0\\0\\0\\x40\\0\\0)\n") && has("m.ini", "\nodd=@Foo(x)\n") && has("m.ini", "\nadded=2\n") && has("m.ini", "\nlong=value\n") && has("m.ini", "\n[ok]\nafter=3\nk=open\nlast=4\n"));
	obj_destroy(o);
	o = open_("m.ini", "");
	CHECK(!strcmp(get(o, "ok/last"), "\"4\"") && !strcmp(get(o, "mix"), "\"ab c\"") && !strcmp(get(o, "added"), "\"2\""));
	obj_destroy(o);
	unsigned seed = 7; // noise and truncations of a real file
	size_t n;
	char* f = read_file("tests/qml/SettingsFile.ini", &n);
	for (int i = 0; f && i < 300; i++) {
		char* g = xmalloc(n + 1);
		memcpy(g, f, n);
		for (int k = 0; k < 12; k++) g[(size_t) rand_r(&seed) % n] = "\\\"=;[]@,)\0\xff\nx"[rand_r(&seed) % 13];
		write_file(at("noise.ini"), g, i % 2 ? n : (size_t) rand_r(&seed) % n, false);
		free(g);
		o = open_("noise.ini", "property var obj; property var nest; property var two; property color c; property date dt; property list<string> list; property int fresh: 1");
		get(o, "nest"), get(o, "two"), get(o, "v3");
		obj_destroy(o);
	}
	CHECK(f && has("noise.ini", "fresh=1"));
	free(f);
	int fd = open(at("big.ini"), O_CREAT | O_WRONLY, 0600);
	CHECK(fd >= 0 && !ftruncate(fd, (4 << 20) + 1) && !close(fd));
	o = open_("big.ini", "property int n: 1");
	obj_destroy(o);
	struct stat st;
	CHECK(!stat(at("big.ini"), &st) && st.st_size == (4 << 20) + 1); // too big to read: never replaced
}
static void links(void) {
	mkdir(at("real"), 0755);
	spill("real/t.ini", "[General]\nkeep=1\n");
	chmod(at("real/t.ini"), 0640);
	CHECK(!symlink("real/t.ini", at("l.ini")) && !symlink("real/new.ini", at("dangling.ini")));
	QObj *a = open_("l.ini", "property int n: 3"), *b = open_("dangling.ini", "property int n: 4"), *c = open_("sub/dir/fresh.ini", "property int n: 5");
	obj_destroy(a), obj_destroy(b), obj_destroy(c);
	struct stat st;
	CHECK(!lstat(at("l.ini"), &st) && S_ISLNK(st.st_mode) && same("real/t.ini", "[General]\nkeep=1\nn=3\n") && mode("real/t.ini") == 0640);
	CHECK(!lstat(at("dangling.ini"), &st) && S_ISLNK(st.st_mode) && same("real/new.ini", "[General]\nn=4\n") && mode("real/new.ini") == 0600);
	CHECK(same("sub/dir/fresh.ini", "[General]\nn=5\n") && mode("sub/dir/fresh.ini") == 0600);
}
static void read_only(void) {
	mkdir(at("ro"), 0755);
	spill("ro/t.ini", "[General]\nn=1\n");
	chmod(at("ro"), 0555);
	QObj* o = open_("ro/t.ini", "property int n: 0");
	set(o, "k", js_str("v"));
	host_run(120);
	CHECK(host_int(o, "n") == 1 && !strcmp(get(o, "k"), "\"v\"") && same("ro/t.ini", "[General]\nn=1\n"));
	chmod(at("ro"), 0755); // the change was not lost
	obj_destroy(o);
	CHECK(same("ro/t.ini", "[General]\nk=v\nn=1\n"));
	chmod(at("ro/t.ini"), 0444);
	o = open_("ro/t.ini", "property int n: 0; property int more: 1");
	obj_destroy(o);
	CHECK(same("ro/t.ini", "[General]\nk=v\nn=1\n"));
}
static void shared(void) {
	QObj *a = open_("s.ini", "property int n: 1"), *b = open_("s.ini", "category: \"B\"; property int n: 2; property string t");
	set(a, "x", js_str("y"));
	CHECK(!strcmp(get(b, "../x"), "\"none\"") && !strcmp(get(a, "B/n"), "\"none\"") && !strcmp(get(a, "x"), "\"y\""));
	set(b, "k", JS_NewInt32(js, 4));
	CHECK(!strcmp(get(a, "B/k"), "4"));
	host_run(650);
	CHECK(!strcmp(get(a, "B/n"), "2") && same("s.ini", "[General]\nn=1\nx=y\n\n[B]\nk=4\nn=2\nt=\n"));
	spill("s.ini", "[General]\nn=1\nx=other\nouter=5\n"); // another program; our next change is added to it
	set(b, "k", JS_NewInt32(js, 5));
	host_run(120);
	CHECK(same("s.ini", "[General]\nn=1\nouter=5\nx=other\n\n[B]\nk=5\n") && !strcmp(get(a, "outer"), "\"5\""));
	obj_destroy(a), obj_destroy(b);
}
static void coalesced(void) {
	QObj* o = open_("c.ini", "property int n: 1");
	obj_set(o, "n", JS_NewInt32(js, 2));
	host_run(300);
	obj_set(o, "n", JS_NewInt32(js, 3));
	host_run(300);
	CHECK(!file_exists(at("c.ini")));
	host_run(400);
	CHECK(same("c.ini", "[General]\nn=3\n"));
	struct stat st, now;
	CHECK(!stat(at("c.ini"), &st));
	set(o, "n", JS_NewInt32(js, 3)); // the same value: nothing to write
	host_run(120);
	CHECK(!stat(at("c.ini"), &now) && now.st_ino == st.st_ino && !memcmp(&now.st_mtim, &st.st_mtim, sizeof st.st_mtim));
	obj_destroy(o);
}
static void leaving(void) {
	fflush(stdout);
	pid_t p = fork();
	if (!p) {
		QObj* o = open_("e.ini", "property int n: 1; property var l: [1, \"b\"]");
		obj_set(o, "n", JS_NewInt32(js, 9));
		set(o, "k", js_str("v"));
		if (__lsan_disable) __lsan_disable();
		exit(0); // nothing was destroyed
	}
	int st;
	CHECK(waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0 && same("e.ini", "[General]\nk=v\nl=1, b\nn=9\n"));
	QObj* o = open_("d.ini", "property int n: 1; property QtObject x: QtObject { objectName: \"y\" } property alias al: inner.objectName; property QtObject inner_: QtObject { id: inner; objectName: \"z\" }");
	obj_set(o, "al", js_str("zz"));
	obj_destroy(o);
	CHECK(same("d.ini", "[General]\nal=zz\nn=1\n"));
}
int main(int argc, char** argv) {
	const char *h = getenv("HOME"), *x = getenv("SETTINGS_TEST_HOME");
	if (!h || !x || strcmp(h, x) || !strstr(h, "/tmp.") || getenv("XDG_CONFIG_HOME")) return fprintf(stderr, "needs a throwaway HOME, see tests/run.sh\n"), 2;
	snprintf(dir, sizeof dir, "%s/t", h);
	mkdir(dir, 0700);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_qtcore_settings();
	from_qt(), malformed(), links(), read_only(), shared(), coalesced(), leaving();
	engine_shutdown();
	printf("%d checks, %d failed\n", checks, bad);
	return bad != 0;
}
