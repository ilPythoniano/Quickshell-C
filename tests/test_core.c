// The Quickshell module: runs tests/qml/Core.qml in private XDG directories and compares it with Core.expected.
// Also state handover between two generations.
#include "host.h"
#include "scene.h"
#include "shared.h"
#include "shell.h"
#include <sys/stat.h>
#include <sys/wait.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) fails++, printf("FAIL %s: ", #c), printf(__VA_ARGS__), puts(""); } while (0)
static char tmp[] = "/tmp/qscore-XXXXXX";
static void put(const char* rel, const char* s) {
	char *p = path_join(tmp, rel), *d = path_dir(p);
	mkdirs(d, 0755);
	write_file(p, s, strlen(s), false);
	free(d);
	free(p);
}
static void env(const char* k, const char* rel) {
	char* p = path_join(tmp, rel);
	mkdirs(p, 0700);
	setenv(k, p, 1);
	free(p);
}
static void cleanup(void) {
	const char* a[] = {"rm", "-rf", "--", tmp, NULL};
	pid_t p = spawn(&(SpawnOpts) {.argv = a});
	if (p > 0) waitpid(p, NULL, 0);
}
static int ended[3]; // destructions seen: old, new configuration, Again.qml
static JSValue js_ended(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return ended[js_int(argv[0]) % 3]++, JS_UNDEFINED; }
static QObj* orphan_of(QObj* o) {
	JSValue v = obj_get(o, "orphan");
	QObj* k = js_obj(v);
	JS_FreeValue(js, v);
	return k ? obj_ref(k) : NULL;
}
static QObj* gen_load(int gen) {
	char* t = xasprintf("import QtQuick\nItem {\n property var orphan\n Component { id: c; Item { id: it; property int n: 0; Timer { interval: 10; repeat: true; running: true; onTriggered: it.n++ }\n"
		" Component.onDestruction: { ended(%d); Qt.createComponent(\"Again.qml\").createObject(null) } } }\n Component.onCompleted: orphan = c.createObject(null)\n}\n", gen);
	put("conf/shell.qml", t);
	free(t);
	char* p = path_join(tmp, "conf/shell.qml");
	QObj* o = host_load(p);
	free(p);
	reload_state(o, NULL);
	return o;
}
__attribute__((weak)) size_t __sanitizer_get_current_allocated_bytes(void);
static void churn(void) { // popups made and thrown away all day long
	put("conf/Churn.qml", "import QtQuick\nItem { property int go: 0; Component { id: c; Item { } }\n onGoChanged: for (let i = 0; i < 3000; i++) c.createObject(null).destroy() }\n");
	char* p = path_join(tmp, "conf/Churn.qml");
	QObj* o = host_load(p);
	free(p);
	size_t was = 0;
	for (int i = 1; i < 4; i++) {
		obj_set(o, "go", JS_NewInt32(js, i));
		host_run(20);
		size_t now = __sanitizer_get_current_allocated_bytes ? __sanitizer_get_current_allocated_bytes() : 0;
		CHECK(i < 3 || now < was + 200000, "%zu bytes after %zu", now, was);
		was = now;
	}
	obj_destroy(o);
}
static void orphans(void) {
	JSValue g = JS_GetGlobalObject(js);
	JS_SetPropertyStr(js, g, "ended", JS_NewCFunction(js, js_ended, "ended", 1));
	JS_FreeValue(js, g);
	put("conf/Again.qml", "import QtQml\nQtObject { Component.onDestruction: { ended(2); var c = Qt.createComponent('Again.qml'); c.createObject(null); c.createObject(null) } }\n");
	QObj *o = gen_load(0), *was = orphan_of(o);
	CHECK(was, "orphan made");
	if (!was) return;
	// A reload that fails, after its own orphan was made.
	void* st = docs_stash();
	QObj *bad = gen_load(1), *k = orphan_of(bad);
	obj_destroy(bad);
	docs_restore(st);
	CHECK(!obj_alive(k) && ended[1] == 1, "failed configuration: %d destroyed", ended[1]);
	obj_unref(k);
	int n = host_int(was, "n");
	host_run(60);
	CHECK(obj_alive(was) && !ended[0] && host_int(was, "n") > n, "old orphan after a failed reload: %d destroyed", ended[0]);
	// One that succeeds.
	ended[1] = 0;
	st = docs_stash();
	QObj* fresh = gen_load(1);
	k = orphan_of(fresh);
	reload_state(fresh, o);
	obj_destroy(o);
	CHECK(obj_alive(was), "destroyed with the documents, not before");
	docs_drop(st);
	CHECK(!obj_alive(was) && ended[0] == 1, "old orphan: %d destroyed", ended[0]);
	n = host_int(k, "n");
	host_run(60);
	CHECK(ended[0] == 1 && !ended[1] && obj_alive(k) && host_int(k, "n") > n, "new orphan: %d, %d destroyed", ended[0], ended[1]);
	obj_unref(was);
	obj_destroy(fresh);
	orphans_sweep(true);
	CHECK(!obj_alive(k) && ended[1] == 1 && ended[2] > 100 && ended[2] < 100000, "at exit: %d destroyed, then %d", ended[1], ended[2]);
	obj_unref(k);
}
int main(int argc, char** argv) {
	if (!mkdtemp(tmp)) return 2;
	env("HOME", "home"), env("XDG_DATA_HOME", "data"), env("XDG_STATE_HOME", "state"), env("XDG_CACHE_HOME", "cache"), env("XDG_RUNTIME_DIR", "run"), env("XDG_DATA_DIRS", "sys");
	setenv("LC_ALL", "it_IT.UTF-8", 1);
	unsetenv("WAYLAND_DISPLAY");
	put("data/applications/one.desktop", "[Desktop Entry]\nType=Application\nName=One\nName[it]=Uno\nName[de]=Eins\nComment=c1\nExec=one %U\nCategories=A;B;\nActions=new;gone;\n[Desktop Action new]\nName=New\nName[it_IT]=Nuovo\nExec=one --new\n");
	put("sys/applications/one.desktop", "[Desktop Entry]\nType=Application\nName=Shadowed\n");
	put("sys/applications/sub/two.desktop", "# x\n[Desktop Entry]\nType=Application\nName=Two\nStartupWMClass=TwoClass\nExec=sh -c \"echo \\\\\"a b\\\\\" 100%%\" 'q r' x\\ y %f\nnonsense\n");
	put("sys/applications/hid.desktop", "[Desktop Entry]\nType=Application\nName=H\nHidden=true\n");
	put("sys/applications/nod.desktop", "[Desktop Entry]\nType=Application\nName=N\nNoDisplay=true\n");
	put("sys/applications/link.desktop", "[Desktop Entry]\nType=Link\nName=L\n");
	shell = (Shell) {.id = "tid", .instance = "iid", .dir = "/x", .config = "/x/shell.qml", .watch_files = true};
	loop_init();
	engine_init();
	reg_qtcore(), reg_item(), reg_text(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_window(), reg_qs_io(), reg_qs_core();
	loop_set_idle(scene_polish);
	QObj* o = host_load("tests/qml/Core.qml");
	reload_state(o, NULL);
	host_run(1400);
	fflush(stdout);
	host_print_results(o);
	fflush(stdout);
	char *a = path_join(tmp, "run/det"), *b = path_join(tmp, "run/det2");
	CHECK(file_exists(a) && file_exists(b), "execDetached");
	free(a), free(b);
	// The next generation takes over persistent state.
	obj_set(o, "keep", JS_NewInt32(js, 42));
	QObj* n = host_load("tests/qml/Core.qml");
	reload_state(n, o);
	CHECK(host_int(n, "keep") == 42, "persistent value: %d", host_int(n, "keep"));
	put("sys/applications/three.desktop", "[Desktop Entry]\nType=Application\nName=Three\n");
	host_run(200);
	char* ic = desktop_icon("three.desktop");
	CHECK(!ic, "no icon");
	churn();
	obj_destroy(o);
	obj_destroy(n);
	orphans();
	engine_shutdown();
	cleanup();
	printf("%d failed\n", fails);
	return fails != 0;
}
