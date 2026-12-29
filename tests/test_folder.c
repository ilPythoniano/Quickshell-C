// FolderListModel on directories that change: every check compares the model, and a view fed only by its
// change signals, with what is on disk.
#include "host.h"
#include "model.h"
#include <fcntl.h>
#include <sys/stat.h>
void reg_folderlist(void);
static int checks, failed;
#define CHECK(c, ...) do { checks++; if (!(c)) { failed++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static char top[] = "/tmp/test-folder-XXXXXX";
static char* at(const char* rel) { static char b[4][512]; static int k; k = (k + 1) % 4; snprintf(b[k], sizeof b[k], "%s/%s", top, rel); return b[k]; }
static void put(const char* rel, const char* text) { if (write_file(at(rel), text, strlen(text), false)) perror(rel), exit(2); }

static Vec(char*) view; // rebuilt from signals alone
static int resets;
static RowModel* src;
static char* name_at(int i) { return i < src->rows.n ? js_prop_str(src->rows.d[i], "fileName") : xstrdup("?"); }
static void on_ins(void* ud, int i, int n) { for (int k = 0; k < n; k++) vec_ins(&view, i + k, name_at(i + k)); }
static void on_rem(void* ud, int i, int n) { while (n--) { free(view.d[i]); vec_del(&view, i); } }
static void on_mov(void* ud, int a, int b) { char* s = view.d[a]; vec_del(&view, a); vec_ins(&view, b, s); }
static void on_reset(void* ud) {
	resets++;
	while (view.n) free(view.d[--view.n]);
	for (int i = 0; i < src->rows.n; i++) vec_push(&view, name_at(i));
}
static ModelWatch mw = {on_ins, on_rem, on_mov, on_reset};
static char* names(bool from_view) {
	static char b[2][4096];
	char* o = b[from_view];
	size_t n = 0;
	o[0] = 0;
	for (int i = 0; i < (from_view ? view.n : src->rows.n); i++) {
		char* s = from_view ? xstrdup(view.d[i]) : name_at(i);
		n += (size_t) snprintf(o + n, n < 4096 ? 4096 - n : 0, "%s%s", i ? " " : "", s);
		free(s);
		if (n >= 4000) break;
	}
	return o;
}
static bool wait_names(const char* want) {
	for (double t0 = now_ms(); now_ms() - t0 < 3000;) {
		if (!strcmp(names(false), want)) return true;
		loop_iterate(10);
	}
	return false;
}
#define EXPECT(want) do { bool ok = wait_names(want); CHECK(ok, "want [%s] got [%s]", want, names(false)); CHECK(!strcmp(names(true), names(false)), "view [%s] model [%s]", names(true), names(false)); } while (0)
static QObj* child(QObj* o, const char* n) { JSValue v = obj_get(o, n); QObj* c = js_obj(v); JS_FreeValue(js, v); return c; }
static void folder(QObj* m, const char* rel) { char* u = xasprintf("file://%s", at(rel)); obj_set(m, "folder", js_str(u)); free(u); }

int main(void) {
	if (!mkdtemp(top)) return 2;
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	reg_views();
	reg_folderlist();
	mkdir(at("d"), 0755);
	mkdir(at("big"), 0755);
	put("d/b", "1");
	char* q = xasprintf("import QtQuick\nimport Qt.labs.folderlistmodel\nItem {\n\tproperty alias a: m\n\tproperty alias twin: w\n\tproperty QtObject third: FolderListModel { folder: \"file://%s/d\" }\n"
	    "\tFolderListModel { id: m; folder: \"file://%s/d\" }\n\tFolderListModel { id: w; folder: \"file://%s/d\" }\n}\n", top, top, top);
	put("T.qml", q);
	free(q);
	QObj *root = host_load(at("T.qml")), *m = child(root, "a"), *twin = child(root, "twin"), *third = child(root, "third");
	src = (RowModel*) m;
	model_watch(m, &mw);
	EXPECT("b");
	int r0 = resets;

	put("d/a", "x"); // added, removed, renamed
	put("d/c", "x");
	EXPECT("a b c");
	unlink(at("d/b"));
	EXPECT("a c");
	rename(at("d/a"), at("d/z"));
	EXPECT("c z");
	CHECK(resets == r0, "small changes reset the model %d times", resets - r0);
	put("d/c", "12345");
	host_run(300);
	JSValue sz = js_prop(src->rows.d[0], "fileSize");
	CHECK(js_int(sz) == 5, "size %d", js_int(sz));
	JS_FreeValue(js, sz);
	obj_destroy(twin); // shares the directory's watch
	put("d/d", "");
	EXPECT("c d z");
	CHECK(host_int(third, "count") == 3, "third %d", host_int(third, "count"));

	put("d/bad\xff\xfe", ""); // unusual contents
	mkfifo(at("d/pipe"), 0600);
	if (symlink("nowhere", at("d/dangling"))) return 2;
	put("d/\xc3\xa8", "");
	EXPECT("c d z \xc3\xa8");
	unlink(at("d/bad\xff\xfe"));
	unlink(at("d/pipe"));
	unlink(at("d/dangling"));
	unlink(at("d/\xc3\xa8"));
	EXPECT("c d z");
	struct timespec old[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}}, older[2] = {{.tv_sec = 500}, {.tv_sec = 500}};
	utimensat(AT_FDCWD, at("d/c"), old, 0);
	utimensat(AT_FDCWD, at("d/d"), older, 0);
	obj_set(m, "sortField", JS_NewInt32(js, 2));
	EXPECT("z c d");
	utimensat(AT_FDCWD, at("d/d"), NULL, 0);
	EXPECT("d z c");
	obj_set(m, "sortField", JS_NewInt32(js, 1));
	EXPECT("c d z");

	unlink(at("d/c")); // directory deleted and recreated
	unlink(at("d/d"));
	unlink(at("d/z"));
	rmdir(at("d"));
	EXPECT("");
	host_run(200);
	CHECK(host_int(m, "status") == 0, "status %d", host_int(m, "status"));
	mkdir(at("d"), 0755);
	put("d/new", "");
	EXPECT("new");
	put("d/new2", "");
	EXPECT("new new2");
	rename(at("d"), at("e"));
	EXPECT("");
	rename(at("e"), at("d"));
	EXPECT("new new2");
	folder(m, "x/y"); // not even the parent exists
	EXPECT("");
	mkdir(at("x"), 0755);
	host_run(200);
	mkdir(at("x/y"), 0755);
	put("x/y/f", "");
	EXPECT("f");

	enum { MANY = 3000 }; // changes while it is being read
	char n[64];
	for (int i = 0; i < MANY; i++) snprintf(n, sizeof n, "big/f%05d", i), put(n, "");
	folder(m, "big");
	for (int i = 0; i < 50 && host_int(m, "status") != 2; i++) loop_iterate(0);
	CHECK(host_int(m, "status") == 2 && host_int(m, "count") == 1, "not caught reading with the old row still there: %d %d", host_int(m, "status"), host_int(m, "count"));
	unlink(at("big/f00007"));
	unlink(at("big/f02999"));
	put("big/added", "");
	host_run(1500);
	CHECK(host_int(m, "count") == MANY - 1, "count %d", host_int(m, "count"));
	char* first = name_at(0);
	CHECK(!strcmp(first, "added"), "first %s", first);
	free(first);
	CHECK(view.n == src->rows.n, "view %d", view.n);
	folder(m, "x/y"); // and the folder itself changed while reading
	folder(m, "big");
	for (int i = 0; i < 50 && host_int(m, "status") != 2; i++) loop_iterate(0);
	folder(m, "x/y");
	EXPECT("f");

	chmod(at("x/y"), 0); // unreadable
	folder(m, "d");
	EXPECT("new new2");
	folder(m, "x/y");
	EXPECT("");
	chmod(at("x/y"), 0755);
	folder(m, "T.qml");
	EXPECT("");

	folder(m, "big"); // destroyed while reading, and with an update pending
	for (int i = 0; i < 50 && host_int(m, "status") != 2; i++) loop_iterate(0);
	put("d/new3", "");
	loop_iterate(20);
	model_unwatch(m, &mw);
	obj_destroy(root);
	host_run(200);
	CHECK(true, "survived");
	while (view.n) free(view.d[--view.n]);
	vec_free(&view);
	engine_shutdown();
	for (int i = 0; i < MANY; i++) snprintf(n, sizeof n, "big/f%05d", i), unlink(at(n));
	const char* files[] = {"big/added", "d/new", "d/new2", "d/new3", "x/y/f", "T.qml"};
	const char* dirs[] = {"big", "d", "x/y", "x"};
	for (int i = 0; i < LEN(files); i++) unlink(at(files[i]));
	for (int i = 0; i < LEN(dirs); i++) rmdir(at(dirs[i]));
	CHECK(!rmdir(top), "left something in %s", top);
	printf("%d checks, %d failed\n", checks, failed);
	return failed != 0;
}
