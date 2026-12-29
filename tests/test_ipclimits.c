// The IPC socket under hostile clients, and files opened by path. Runs without a compositor or a bus.
#include "../src/engine_int.h"
#include "../src/ipc.h"
#include "../src/loop.h"
#include "../src/modules.h"
#include "../src/shared.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

void reg_ipc(void);
static int fails;
static const char* now_in;
#define CHECK(c, ...) do { if (!(c)) fails++, printf("FAIL %s:%d: %s ", now_in, __LINE__, #c), printf(" " __VA_ARGS__), puts(""); } while (0)
static void die(const char* s) { printf("FAIL %s: %s\n", now_in, s), exit(1); }
static void on_alarm(int s) {
	(void) !write(1, "FAIL ", 5), (void) !write(1, now_in, strlen(now_in)), (void) !write(1, ": stuck\n", 8);
	_exit(1);
}
#ifdef __SANITIZE_ADDRESS__
size_t __sanitizer_get_current_allocated_bytes(void);
static double live(void) { return (double) __sanitizer_get_current_allocated_bytes() / (1 << 20); } // MiB
#else
static double live(void) { struct mallinfo2 m = mallinfo2(); return (double) (m.uordblks + m.hblkhd) / (1 << 20); }
#endif

static void pump(int ms) {
	for (double end = now_ms() + ms; now_ms() < end;) loop_iterate(1);
}
static char dir[] = "/tmp/qs-ipc-XXXXXX";
static const char* at(const char* name) {
	static char p[256];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	return p;
}
static QObj* load(const char* qml) {
	char *p = xstrdup(at("limits.qml")), *e = NULL;
	if (write_file(p, qml, strlen(qml), false)) die("cannot write the QML file");
	Doc* d = doc_load(p, &e);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (!o) die(e ? e : "load failed");
	free(p);
	return o;
}
// ---- IPC ------------------------------------------------------------------
static const char ipc_qml[] = "import Quickshell.Io\nIpcHandler { target: 't'; property int num: 3; function f(): void {} }\n";
static int ipc_connect(void) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", at("limits.sock"));
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || connect(fd, (struct sockaddr*) &a, sizeof a)) die("cannot connect");
	return fd;
}
static void ipc_client(int from, int to, int ok) { // in a process of its own: 900 KB names nobody has
	enum { N = 900000 };
	static char b[N + 200], r[4096];
	static const char* const cmds[] = {"call", "show", "prop", "listen"};
	int fd = ipc_connect();
	for (int i = from; i < to; i++) {
		int n = snprintf(b, sizeof b, "{\"cmd\":\"%s\",\"target\":\"t\",\"args\":[],\"name\":\"n%06d", cmds[i % 4], i);
		memset(b + n, 'x', N);
		n += N + snprintf(b + n + N, 100, "Changed\"}\n");
		for (int k = 0; k < n;) {
			ssize_t w = write(fd, b + k, (size_t) (n - k));
			if (w <= 0) _exit(1);
			k += (int) w;
		}
		ssize_t g = read(fd, r, sizeof r - 1);
		if (g <= 0) _exit(1);
		r[g] = 0;
		if (!strstr(r, "not found")) _exit(1);
	}
	_exit(write(ok, "y", 1) != 1);
}
static void t_ipc_names(void) {
	QObj* o = load(ipc_qml);
	if (!ipc_serve(at("limits.sock"))) die("cannot serve");
	double base = 0;
	for (int run = 0; run < 2; run++) {
		int p[2]; // the loop collects children itself, so their status is not to be had
		char ok = 0;
		if (pipe2(p, O_CLOEXEC | O_NONBLOCK)) die("no pipe");
		if (!fork()) close(p[0]), ipc_client(run ? 4 : 0, run ? 204 : 4, p[1]);
		close(p[1]);
		while (read(p[0], &ok, 1) < 0) pump(1);
		close(p[0]);
		CHECK(ok == 'y');
		pump(20);
		if (!run) base = live();
	}
	CHECK(live() - base < 4, "%.0f MiB", live() - base);
	int fd = ipc_connect(), n = 0; // what does exist is still found
	char b[1024];
	static const char q[] = "{\"cmd\":\"prop\",\"target\":\"t\",\"name\":\"num\"}\n{\"cmd\":\"call\",\"target\":\"t\",\"name\":\"f\",\"args\":[]}\n{\"cmd\":\"listen\",\"target\":\"t\",\"name\":\"numChanged\"}\n";
	CHECK(write(fd, q, sizeof q - 1) == sizeof q - 1);
	pump(50);
	set_int(o, slot_find(o, "num"), 4), pump(50);
	n = (int) recv(fd, b, sizeof b - 1, MSG_DONTWAIT);
	b[MAX(n, 0)] = 0;
	CHECK(strstr(b, "\"out\":\"3\\n\"") && strstr(b, "\"more\":true") && !strstr(b, "not found"), "%s", b);
	close(fd), pump(20);
	ipc_stop(), obj_destroy(o);
}
static void t_ipc_accept(void) {
	QObj* o = load(ipc_qml);
	if (!ipc_serve(at("limits.sock"))) die("cannot serve");
	struct rlimit was, low;
	getrlimit(RLIMIT_NOFILE, &was);
	int fd = ipc_connect(), top = dup(fd);
	close(top);
	low = was, low.rlim_cur = (rlim_t) top;
	setrlimit(RLIMIT_NOFILE, &low);
	clock_t c = clock();
	pump(1000);
	double cpu = (double) (clock() - c) / CLOCKS_PER_SEC;
	CHECK(cpu < .3, "%.2f s of CPU in one second", cpu);
	setrlimit(RLIMIT_NOFILE, &was);
	char b[256];
	CHECK(write(fd, "{\"cmd\":\"prop\",\"target\":\"t\",\"name\":\"num\"}\n", 42) == 42);
	ssize_t got = -1;
	for (int i = 0; i < 100 && got < 0; i++) pump(20), got = recv(fd, b, sizeof b, MSG_DONTWAIT);
	CHECK(got > 0, "%s", strerror(errno)); // accepted once there is room
	close(fd);
	fd = ipc_connect(), setrlimit(RLIMIT_NOFILE, &low), pump(50); // stopped while it waits
	ipc_stop(), pump(600);
	setrlimit(RLIMIT_NOFILE, &was);
	close(fd), obj_destroy(o);
}

// ---- files ----------------------------------------------------------------
static int mode_of(const char* p) { struct stat st; return stat(p, &st) ? -1 : (int) (st.st_mode & 0777); }
static void t_files(void) {
	static const struct { int mask, want; } m[] = {{077, 0600}, {022, 0644}, {002, 0664}};
	for (int i = 0; i < LEN(m); i++)
		for (int atomic = 0; atomic < 2; atomic++) {
			mode_t old = umask((mode_t) m[i].mask);
			CHECK(!write_file(at("new"), "x", 1, atomic));
			CHECK(umask(old) == (mode_t) m[i].mask, "the mask was changed");
			CHECK(mode_of(at("new")) == m[i].want, "%d %d: %o", i, atomic, mode_of(at("new")));
			chmod(at("new"), 0640);
			CHECK(!write_file(at("new"), "y", 1, atomic) && mode_of(at("new")) == 0640); // an existing file keeps its own
			unlink(at("new"));
		}
	size_t n = 0;
	CHECK(!mkfifo(at("pipe"), 0600));
	CHECK(!read_regular(at("pipe"), 100, &n) && errno == EINVAL);
	CHECK(!read_regular("/dev/zero", 100, &n) && errno == EINVAL);
	CHECK(!read_regular(dir, 100, &n) && errno == EISDIR);
	CHECK(!read_regular(at("none"), 100, &n) && errno == ENOENT);
	CHECK(!write_file(at("f"), "0123456789", 10, false));
	CHECK(!read_regular(at("f"), 9, &n) && errno == EFBIG);
	char* d = read_regular(at("f"), 10, &n);
	CHECK(d && n == 10 && !strcmp(d, "0123456789"));
	free(d);
	d = read_regular("/proc/self/status", 1 << 20, &n); // says that it is empty
	CHECK(d && n > 100);
	free(d);
	unlink(at("pipe")), unlink(at("f"));
}

static const struct { const char* name; void (*fn)(void); } cases[] = {{"files", t_files}, {"ipc-names", t_ipc_names}, {"ipc-accept", t_ipc_accept}};
int main(void) {
	if (!mkdtemp(dir)) return 1;
	signal(SIGALRM, on_alarm), alarm(180);
	loop_init(), engine_init();
	reg_qtcore(), reg_item(), reg_ipc();
	for (int i = 0; i < LEN(cases); i++) now_in = cases[i].name, cases[i].fn();
	engine_shutdown();
	unlink(at("limits.qml")), rmdir(dir);
	printf("%s\n", fails ? "FAIL ipclimits" : "ok ipclimits");
	return fails != 0;
}
