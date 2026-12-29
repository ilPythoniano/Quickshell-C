// File dialogs against a fake portal on a private bus. The title of a dialog tells the portal how to behave.
#include "../src/dbus.h"
#include "host.h"
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; }
static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) fails++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } while (0)
static void die(const char* s) { fprintf(stderr, "test_dialogs: %s\n", s); exit(1); }

// ---- Private bus ----------------------------------------------------------
static pid_t daemon_pid, portal_pid;
static char dir[64], addr[512], log_path[80];
static void cleanup(void) {
	if (portal_pid > 0) kill(portal_pid, SIGKILL);
	if (daemon_pid > 0) kill(daemon_pid, SIGKILL);
	const char* names[] = {"bus", "c", "log", "D.qml"};
	for (int i = 0; i < LEN(names); i++) {
		char p[80];
		snprintf(p, sizeof p, "%s/%s", dir, names[i]), unlink(p);
	}
	rmdir(dir);
}
static void start_bus(void) {
	const char* tmp = getenv("TMPDIR");
	snprintf(dir, sizeof dir, "%s/qsdlgXXXXXX", tmp && strlen(tmp) < 45 ? tmp : "/tmp");
	if (!mkdtemp(dir)) die("mkdtemp failed");
	atexit(cleanup);
	snprintf(log_path, sizeof log_path, "%s/log", dir);
	char p[80], cfg[1024];
	snprintf(p, sizeof p, "%s/c", dir);
	int n = snprintf(cfg, sizeof cfg, "<busconfig><type>session</type><listen>unix:path=%s/bus</listen><auth>EXTERNAL</auth><policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>", dir);
	if (write_file(p, cfg, (size_t) n, false)) die("cannot write the bus configuration");
	int fd[2];
	if (pipe(fd)) die("pipe failed");
	if (!(daemon_pid = fork())) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		char a[100], b[40];
		snprintf(a, sizeof a, "--config-file=%s", p);
		snprintf(b, sizeof b, "--print-address=%d", fd[1]);
		execlp("dbus-daemon", "dbus-daemon", a, b, "--nofork", NULL);
		_exit(127);
	}
	close(fd[1]);
	ssize_t r = read(fd[0], addr, sizeof addr - 1);
	close(fd[0]);
	if (r <= 0 || !strstr(addr, dir)) die("no private bus: refusing to run");
	addr[strcspn(addr, "\n")] = 0;
	setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1);
	setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent", 1);
	setenv("XDG_RUNTIME_DIR", dir, 1);
}

// ---- The portal, in a process of its own ----------------------------------
static FILE* out;
static int portal_call(sd_bus_message* m, void* ud, sd_bus_error* e) {
	sd_bus* b = sd_bus_message_get_bus(m);
	const char *member = sd_bus_message_get_member(m), *title = "", *parent, *key, *token = "none";
	if (sd_bus_message_is_method_call(m, "org.freedesktop.portal.Request", "Close")) {
		fprintf(out, "CLOSE %s\n", sd_bus_message_get_path(m));
		fflush(out);
		return sd_bus_reply_method_return(m, NULL);
	}
	if (!sd_bus_message_is_method_call(m, "org.freedesktop.portal.FileChooser", NULL)) return 0;
	fprintf(out, "CALL %s\n", member);
	sd_bus_message_dump(m, out, 0);
	fflush(out);
	sd_bus_message_rewind(m, true);
	if (sd_bus_message_read(m, "ss", &parent, &title) <= 0 || sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return 0;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		sd_bus_message_read(m, "s", &key);
		if (!strcmp(key, "handle_token")) sd_bus_message_read(m, "v", "s", &token);
		else sd_bus_message_skip(m, "v");
		sd_bus_message_exit_container(m);
	}
	if (!strcmp(title, "error")) return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_FAILED, "no backend");
	char path[256], who[64];
	snprintf(who, sizeof who, "%s", sd_bus_message_get_sender(m) + 1);
	for (char* c = who; *c; c++) if (*c == '.') *c = '_';
	snprintf(path, sizeof path, "/org/freedesktop/portal/desktop/request/%s/%s", who, token);
	if (!strcmp(title, "handle")) sd_bus_reply_method_return(m, "s", "nonsense");
	else if (strcmp(title, "early")) sd_bus_reply_method_return(m, "o", path);
	if (!strcmp(title, "hang") || !strcmp(title, "handle")) return 1;
	if (!strcmp(title, "gone")) { sd_bus_flush(b); _exit(0); }
	sd_bus_message* s = NULL;
	sd_bus_message_new_signal(b, &s, path, "org.freedesktop.portal.Request", "Response");
	sd_bus_message_set_destination(s, sd_bus_message_get_sender(m));
	if (!strcmp(title, "one") || !strcmp(title, "early")) sd_bus_message_append(s, "ua{sv}", 0, 2, "uris", "as", 1, "file:///tmp/a%20b.png", "current_filter", "(sa(us))", "All", 1, 0, "*");
	else if (!strcmp(title, "many")) sd_bus_message_append(s, "ua{sv}", 0, 2, "choices", "a(ss)", 1, "a", "b", "uris", "as", 3, "file:///tmp/1", "file:///tmp/2", "file:///tmp/3");
	else if (!strcmp(title, "cancel")) sd_bus_message_append(s, "ua{sv}", 1, 0);
	else if (!strcmp(title, "evil")) sd_bus_message_append(s, "ua{sv}", 0, 1, "uris", "as", 7, "http://example.org/x", "javascript:1", "file://host/etc", "file:///a%00b", "file:///a%zz", "", "file:///a?b");
	else if (!strcmp(title, "mixed")) sd_bus_message_append(s, "ua{sv}", 0, 1, "uris", "as", 3, "http://example.org/x", "file:///good", "/bare");
	else if (!strcmp(title, "types")) sd_bus_message_append(s, "ua{sv}", 0, 2, "uris", "s", "file:///tmp/x", "current_filter", "i", 5);
	else if (!strcmp(title, "body")) sd_bus_message_append(s, "s", "file:///tmp/x");
	else if (!strcmp(title, "flood")) {
		sd_bus_message_append(s, "u", 0);
		sd_bus_message_open_container(s, 'a', "{sv}");
		sd_bus_message_open_container(s, 'e', "sv");
		sd_bus_message_append(s, "s", "uris");
		sd_bus_message_open_container(s, 'v', "as");
		sd_bus_message_open_container(s, 'a', "s");
		for (int i = 0; i < 10000; i++) {
			char u[40];
			snprintf(u, sizeof u, "file:///tmp/%d", i);
			sd_bus_message_append(s, "s", u);
		}
		for (int i = 0; i < 4; i++) sd_bus_message_close_container(s);
	}
	sd_bus_send(b, s, NULL);
	sd_bus_message_unref(s);
	if (!strcmp(title, "early")) sd_bus_reply_method_return(m, "o", path);
	return 1;
}
static void start_portal(void) {
	int fd[2];
	char c;
	if (pipe(fd)) die("pipe failed");
	if (!(portal_pid = fork())) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		sd_bus* b = NULL;
		out = fopen(log_path, "a");
		if (!out || sd_bus_open_user(&b) < 0 || sd_bus_add_filter(b, NULL, portal_call, NULL) < 0 || sd_bus_request_name(b, "org.freedesktop.portal.Desktop", 0) < 0) _exit(1);
		if (write(fd[1], "r", 1) != 1) _exit(1);
		for (;;)
			if (sd_bus_process(b, NULL) == 0) sd_bus_wait(b, UINT64_MAX);
	}
	close(fd[1]);
	if (read(fd[0], &c, 1) != 1) die("the fake portal did not start");
	close(fd[0]);
}

// ---- Scenario -------------------------------------------------------------
static const char scene[] =
	"import QtQuick\nimport QtQuick.Dialogs\nItem {\n id: root\n property string log\n property int sum: 0\n property var made\n"
	" component F: FileDialog { currentFolder: 'file:///usr'; onAccepted: root.log += 'A' + selectedFiles.length + ' ' + selectedFile + ' ' + currentFolder + ' ' + result + visible; onRejected: root.log += 'R' + result + visible }\n"
	" F { id: f; nameFilters: ['Images (*.png *.jpg)', 'All (*)']; selectedNameFilter.index: 0; acceptLabel: 'Take' }\n"
	" FolderDialog { id: d; title: 'one'; onAccepted: root.log += 'D' + selectedFolder }\n"
	" Component { id: c; F { title: 'hang' } }\n"
	" function run(title, mode) { log = ''; f.title = title; f.fileMode = mode; f.open(); log += f.visible ? 'V' : 'v' }\n"
	" function save() { log = ''; f.title = 'one'; f.fileMode = FileDialog.SaveFile; f.selectedFile = 'file:///nowhere/new%20name'; f.open() }\n"
	" function filter() { log = f.selectedNameFilter.index + f.selectedNameFilter.name }\n"
	" function folder() { log = ''; d.open() }\n function shut() { f.close() }\n"
	" function make() { log = ''; made = c.createObject(root); made.open() }\n function drop() { made.destroy() }\n}\n";
static QObj* root;
static char* text(void) {
	JSValue v = obj_get(root, "log");
	char* s = js_cstr(v);
	JS_FreeValue(js, v);
	return s;
}
static void call(const char* fn, const char* title, int mode) {
	JSValue f = obj_get(root, fn), a[2] = {js_str(title), JS_NewInt32(js, mode)};
	JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 2, a));
	JS_FreeValue(js, a[0]);
	JS_FreeValue(js, f);
}
static bool logged(const char* want) {
	for (int i = 0; i < 300; i++) {
		char* s = text();
		bool ok = !strcmp(s, want);
		if (!ok && i == 299) fprintf(stderr, "got \"%.300s\", wanted \"%s\"\n", s, want);
		free(s);
		if (ok) return true;
		loop_iterate(10);
	}
	return false;
}
static bool sent(const char* want) { // to the portal, since the last forget()
	for (int i = 0; i < 300; i++) {
		char* s = read_file(log_path, NULL);
		bool ok = s && strstr(s, want);
		if (!ok && i == 299) fprintf(stderr, "no \"%s\" in:\n%s\n", want, s ? s : "");
		free(s);
		if (ok) return true;
		loop_iterate(10);
	}
	return false;
}
static void forget(void) { if (truncate(log_path, 0)) {} }

int main(void) {
	start_bus();
	loop_init();
	engine_init();
	reg_qtcore(), reg_item(), reg_text(), reg_palette(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_shape(), reg_controls();
	extern void reg_dialogs(void);
	reg_dialogs();
	char p[80];
	snprintf(p, sizeof p, "%s/D.qml", dir);
	if (write_file(p, scene, sizeof scene - 1, false)) die("cannot write the scene");
	root = host_load(p);

	call("run", "one", 0); // no portal yet
	CHECK(logged("VR0false"));
	start_portal();
	call("run", "one", 0);
	CHECK(logged("VA1 file:///tmp/a%20b.png file:///tmp 1false"));
	CHECK(sent("CALL OpenFile"));
	CHECK(sent("STRING \"Images\"") && sent("STRING \"*.png\"") && sent("STRING \"*.jpg\"") && sent("STRING \"All\"") && sent("a(sa(us))") && sent("current_filter"));
	CHECK(sent("accept_label") && sent("STRING \"Take\"") && sent("current_folder"));
	call("filter", "", 0);
	CHECK(logged("1All"));
	call("run", "early", 0);
	CHECK(logged("VA1 file:///tmp/a%20b.png file:///tmp 1false"));
	call("run", "many", 1);
	CHECK(logged("VA3 file:///tmp/1 file:///tmp 1false"));
	call("run", "many", 0); // more than asked for
	CHECK(logged("VA1 file:///tmp/1 file:///tmp 1false"));
	call("run", "flood", 1);
	CHECK(logged("VA4096 file:///tmp/0 file:///tmp 1false"));
	call("run", "mixed", 1);
	CHECK(logged("VA1 file:///good file:/// 1false"));
	const char* bad[] = {"cancel", "evil", "types", "body", "error", "handle"};
	for (int i = 0; i < LEN(bad); i++) {
		call("run", bad[i], 1);
		CHECK(logged("VR0false"));
	}
	forget();
	call("save", "", 0);
	CHECK(logged("A1 file:///tmp/a%20b.png file:///tmp 1false"));
	CHECK(sent("CALL SaveFile") && sent("current_name") && sent("STRING \"new name\""));
	forget();
	call("folder", "", 0);
	CHECK(logged("Dfile:///tmp/a%20b.png"));
	CHECK(sent("STRING \"directory\""));

	forget();
	call("run", "hang", 0);
	CHECK(sent("CALL OpenFile"));
	host_run(50);
	call("shut", "", 0);
	CHECK(sent("CLOSE /org/freedesktop/portal/desktop/request/"));
	CHECK(logged("VR0false"));
	forget();
	call("run", "hang", 0); // closed before the portal has answered the call
	call("shut", "", 0);
	CHECK(sent("CLOSE /org/freedesktop/portal/desktop/request/"));
	for (int i = 0; i < 2; i++) { // destroyed while open, late and at once
		forget();
		call("make", "", 0);
		if (!i) {
			CHECK(sent("CALL OpenFile"));
			host_run(50);
		}
		call("drop", "", 0);
		CHECK(sent("CLOSE /org/freedesktop/portal/desktop/request/"));
		CHECK(logged(""));
	}
	call("run", "gone", 0);
	CHECK(logged("VR0false"));
	waitpid(portal_pid, NULL, 0);
	portal_pid = 0;

	obj_destroy(root);
	extern void item_shutdown(void);
	item_shutdown();
	engine_shutdown();
	printf("test_dialogs: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
