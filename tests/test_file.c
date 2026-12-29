// FileView against tests/qml/File.qml; the files live in a private directory and are changed from here.
#include "host.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static int fails;
static char dir[] = "/tmp/qs-file-XXXXXX";
static void check(bool ok, const char* what) {
	if (!ok) fails++, printf("FAIL %s\n", what);
}
static char* at(const char* name) { // valid for the next few calls
	static char b[4][256];
	static int i;
	char* r = b[i++ % 4];
	snprintf(r, 256, "%s/%s", dir, name);
	return r;
}
static void put(const char* name, const char* text) {
	int fd = open(at(name), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t) strlen(text)) perror(name), exit(2);
	close(fd);
}
static bool holds(const char* name, const char* text) {
	char b[64] = {0};
	int fd = open(at(name), O_RDONLY);
	if (fd < 0) return false;
	ssize_t n = read(fd, b, sizeof b - 1);
	close(fd);
	return n == (ssize_t) strlen(text) && !strcmp(b, text);
}
static int count(const char* sub) {
	DIR* d = opendir(at(sub));
	int n = 0;
	while (d && readdir(d)) n++;
	if (d) closedir(d);
	return n - 2;
}
static mode_t mode(const char* name, bool link) {
	struct stat st = {0};
	(link ? lstat : stat)(at(name), &st);
	return st.st_mode;
}
static void destroy_view(void* ud, QObj* o, int argc, JSValueConst* argv) { obj_destroy(o); }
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
	if (geteuid() == 0) return puts("needs an unprivileged user: root ignores file permissions"), 2;
	if (!mkdtemp(dir)) return perror(dir), 2;
	umask(022);
	put("a.txt", "hello è\n");
	put("w.txt", "w0");
	put("secret", "s");
	put("readonly", "r");
	put("mode", "old");
	put("real", "old");
	put("big", "");
	if (truncate(at("big"), (256l << 20) + 1) || chmod(at("secret"), 0) || chmod(at("readonly"), 0444) ||
	    chmod(at("mode"), 0640) || mkfifo(at("fifo"), 0600) || mkdir(at("sub"), 0755) || mkdir(at("locked"), 0555) ||
	    symlink("real", at("link")) || symlink("later", at("dangling")))
		return perror("setup"), 2;

	(void) host_load; // properties are passed below
	loop_init();
	engine_init();
	reg_qtcore();
	reg_qs_io();
	char *path = realpath(argc > 1 ? argv[1] : "tests/qml/File.qml", NULL), *e = NULL;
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
		if (i == 4) put("w.tmp", "w1"), check(!rename(at("w.tmp"), at("w.txt")), "rename");
		if (i == 5) put("w.txt", "w2");
		if (i == 6) unlink(at("w.txt"));
		if (i == 7) put("w.txt", "w3");
		if (i == 8) put("w.txt", "w4");
		host_run(150);
	}
	check(host_int(o, "changes") == 0, "watchChanges: false still reports changes");
	check(holds("a.txt", ""), "a.txt contents");
	check(holds("new", "n") && (mode("new", false) & 07777) == 0644, "new file");
	check(holds("deep/er/new", "d"), "parent directories");
	check(holds("mode", "m") && (mode("mode", false) & 07777) == 0640, "mode kept");
	check(holds("real", "l") && S_ISLNK(mode("link", true)), "symlink followed");
	check(holds("later", "plain") && S_ISLNK(mode("dangling", true)), "dangling symlink followed");
	check(holds("readonly", "r") && S_ISFIFO(mode("fifo", true)), "refused targets untouched");
	check(holds("chain.txt", "n3"), "chain.txt contents");
	// a w secret readonly mode real big fifo sub locked link dangling later new deep chain hop1
	check(count(".") == 17, "no temporary files left");

	int spins = 0;
	for (double t0 = now_ms(); now_ms() - t0 < 300; spins++) loop_iterate(50);
	check(spins < 20, "idle views wake the loop");

	// Destroying the view from its own handlers, and with work pending.
	QObj *v = obj_ref(child(o, "async")), *w = obj_ref(child(o, "watched")), *l = obj_ref(child(o, "lazy"));
	obj_connect(v, sig_find(v, "textChanged"), destroy_view, NULL);
	call(v, "setText", js_str("bye"));
	host_run(50);
	check(!obj_alive(v), "destroyed from textChanged");
	obj_set(w, "watchChanges", JS_TRUE);
	obj_connect(w, sig_find(w, "fileChanged"), destroy_view, NULL);
	put("w.txt", "w5");
	host_run(100);
	check(!obj_alive(w), "destroyed from fileChanged");
	call(l, "setText", js_str("last"));
	obj_destroy(l);
	check(holds("a.txt", "last"), "write survives the view");
	host_run(50);
	obj_unref(v);
	obj_unref(w);
	obj_unref(l);

	fails += host_print_results(o);
	int n = host_int(o, "checks");
	check(n >= 40, "too few checks ran");
	obj_destroy(o);
	engine_shutdown();
	chmod(at("locked"), 0755);
	pid_t pid = spawn(&(SpawnOpts) {.argv = (const char*[]) {"rm", "-r", "-f", "--", dir, NULL}});
	check(pid > 0, "cleanup");
	for (int i = 0; i < 100 && file_exists(dir); i++) usleep(20000);
	printf("file: %d checks, %d failures\n", n, fails);
	fflush(stdout);
	return fails != 0;
}
