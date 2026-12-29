// main: starts a configuration, keeps it running, reloads it when its files change.
#include "cli.h"
#include "engine_int.h"
#include "image.h"
#include "ipc.h"
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"
#include "shell.h"
#include "wl.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static QObj *root, *popup;
static char** self_argv;
static double started; // monotonic

// ---- Pragmas ----------------------------------------------------------------------------------------
static bool take(const char* s, const char* key, const char** rest) {
	if (!starts_with(s, key)) return false;
	*rest = s + strlen(key);
	while (**rest == ' ') (*rest)++;
	return true;
}
static char* with_base(const char* dir, const char* var, const char* dflt) { // "$BASE" is quickshell's own directory for that kind
	char *home = xdg_dir(var, dflt), *base = path_join(home, "quickshell"), *out;
	out = starts_with(dir, "$BASE") ? xasprintf("%s%s", base, dir + 5) : xstrdup(dir);
	free(home);
	free(base);
	return out;
}
static void set_string(char** p, const char* s) {
	free(*p);
	*p = xstrdup(s);
}
static bool read_pragmas(const char* file) {
	char *text = read_file(file, NULL), *save;
	if (!text) {
		err("Could not open config file %s: %m", file);
		return false;
	}
	bool ok = true;
	for (char* l = strtok_r(text, "\n", &save); l && ok; l = strtok_r(NULL, "\n", &save)) {
		while (*l == ' ' || *l == '\t') l++;
		for (size_t n = strlen(l); n && strchr(" \t\r", l[n - 1]);) l[--n] = 0;
		if (starts_with(l, "import")) break;
		if (!starts_with(l, "//@ pragma ")) continue;
		const char *p = l + 11, *v;
		while (*p == ' ') p++;
		bool dflt = starts_with(p, "DefaultEnv ");
		if (dflt || starts_with(p, "Env ")) {
			const char *c = p + (dflt ? 11 : 4), *eq = strchr(c, '=');
			if (!eq) {
				err("Env pragma \"%s\" not in the form 'VAR = VALUE'", p);
				ok = false;
				break;
			}
			while (*c == ' ') c++;
			const char *e = eq, *val = eq + 1;
			while (e > c && e[-1] == ' ') e--;
			while (*val == ' ') val++;
			char* var = xstrndup(c, (size_t) (e - c));
			if (*var) setenv(var, val, !dflt);
			free(var);
		} else if (take(p, "IconTheme ", &v)) icon_set_theme(v);
		else if (take(p, "AppId ", &v)) set_string(&shell.app_id, v);
		else if (take(p, "ShellId ", &v)) set_string(&shell.id, v);
		else if (take(p, "DataDir ", &v)) shell.data_dir = with_base(v, "XDG_DATA_HOME", ".local/share");
		else if (take(p, "StateDir ", &v)) shell.state_dir = with_base(v, "XDG_STATE_HOME", ".local/state");
		else if (take(p, "CacheDir ", &v)) shell.cache_dir = with_base(v, "XDG_CACHE_HOME", ".cache");
		// These choose between Qt behaviours that do not exist here.
		else if (strcmp(p, "UseQApplication") && strcmp(p, "NativeTextRendering") && strcmp(p, "IgnoreSystemSettings") && strcmp(p, "RespectSystemStyle") && strcmp(p, "DropExpensiveFonts") && strcmp(p, "Internal"))
			warn("Unrecognized pragma \"%s\"", p);
	}
	free(text);
	return ok;
}

// ---- Watching the configuration's files ------------------------------------------------------------------
typedef struct { char* path; FileWatch* w; } Watched;
static Vec(Watched) watched;
static int watched_docs = -1; // docs_count() when `watched` was built
static bool keep_extra;       // files of a generation that failed to load stay watched
static Tmr settle;
static void reload_now(bool hard);
static void settled(void* ud) { reload_now(false); }
static void file_changed(void* ud) { timer_start(&settle, 60, 0, settled, NULL); } // editors write in several steps
static struct timespec looked; // files not watched yet were read after this moment
static void look(void) { clock_gettime(CLOCK_REALTIME_COARSE, &looked); }
static bool later(const struct timespec* a, const struct timespec* b) { return a->tv_sec > b->tv_sec || (a->tv_sec == b->tv_sec && a->tv_nsec > b->tv_nsec); }
static void files_add(void* ud, const char* path) {
	for (int i = 0; i < watched.n; i++)
		if (!strcmp(watched.d[i].path, path)) return;
	Watched x = {xstrdup(path), watch_file(path, false, file_changed, NULL)};
	vec_push(&watched, x);
	struct stat st; // edited between being read and being watched
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now); // a file from the future says nothing, and would have us reload forever
	if (looked.tv_sec && !stat(path, &st) && later(&st.st_mtim, &looked) && !later(&st.st_mtim, &now)) file_changed(NULL);
}
static void files_clear(void) {
	for (int i = 0; i < watched.n; i++) {
		if (watched.d[i].w) unwatch_file(watched.d[i].w);
		free(watched.d[i].path);
	}
	vec_free(&watched);
	watched_docs = -1;
}
static void files_update(void) { // cheap when nothing new was loaded
	if (!shell.watch_files) {
		if (watched.n) files_clear();
		return;
	}
	if (watched_docs == docs_count()) return;
	if (!keep_extra) files_clear();
	docs_each_file(files_add, NULL);
	watched_docs = docs_count();
}

// ---- Loading ------------------------------------------------------------------------------------------------
static QObj* load(char** error) {
	look();
	Doc* d = doc_load(shell.config, error);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, error) : NULL;
	if (!o) return NULL;
	TypeDef* item = type_find("QtQuick", "Item");
	if (item && obj_isa(o, item)) { // a bare item gets a window of its size
		QObj* w = obj_new(type_find("Quickshell", "FloatingWindow"), NULL);
		JSValue width = obj_get(o, "width"), height = obj_get(o, "height"), content = obj_get(w, "contentItem");
		obj_set_parent(o, w);
		item_set_parent((Item*) o, (Item*) js_obj(content), -1);
		obj_set(w, "implicitWidth", width);
		obj_set(w, "implicitHeight", height);
		JS_FreeValue(js, content);
		o = w;
	}
	o->fl |= OF_DELEGATE; // not for scripts to destroy
	return o;
}
static void popup_show(bool failed, const char* text) {
	if (getenv("QS_NO_RELOAD_POPUP")) return;
	char* e = NULL;
	Doc* d = doc_load("builtin:Quickshell/Internal/ReloadPopup.qml", &e);
	JSValue p = JS_NewObject(js);
	js_set(p, "failed", JS_NewBool(js, failed));
	js_set(p, "errorString", js_str(text));
	popup = d ? comp_create(&d->root, NULL, NULL, NULL, p, &e) : NULL;
	JS_FreeValue(js, p);
	if (e) warn("reload popup: %s", e);
	free(e);
	if (popup) obj_ref(popup);
}
static void popup_close(void) {
	if (!popup) return;
	if (obj_alive(popup)) obj_destroy(popup);
	obj_unref(popup);
	popup = NULL;
}
static void reload_now(bool hard) {
	timer_stop(&settle);
	popup_close();
	log_msg(LOG_INFO, NULL, "Reloading configuration...");
	void* old_docs = docs_stash();
	char* e = NULL;
	win_reload_begin();
	servers_reload_begin();
	QObj *old = root, *fresh = load(&e);
	if (!fresh) {
		win_reload_end();
		servers_reload_end();
		char* text = xasprintf("Failed to load configuration\n  %s", e ? e : "unknown error");
		err("%s", text);
		if (shell.watch_files) docs_each_file(files_add, NULL); // a fix may be in a file only the new version uses
		keep_extra = true;
		docs_restore(old_docs);
		watched_docs = docs_count();
		shell_popup_inhibited();
		shell_signal("reloadFailed", text);
		if (!shell_popup_inhibited()) popup_show(true, text);
		free(text);
		free(e);
		return;
	}
	free(e);
	reload_state(fresh, hard ? NULL : old);
	root = fresh;
	obj_destroy(old);
	docs_drop(old_docs);
	win_reload_end();
	servers_reload_end();
	keep_extra = false;
	watched_docs = -1;
	log_msg(LOG_INFO, NULL, "Configuration Loaded");
	shell_popup_inhibited();
	shell_signal("reloadCompleted", NULL);
	if (!shell_popup_inhibited()) popup_show(false, "");
}
static bool want_hard;
static void reload_later(void* ud) { reload_now(want_hard); }
static void request_reload(bool hard) { // from QML: the caller is about to be destroyed
	want_hard = hard;
	loop_defer_cancel(reload_later, &want_hard);
	loop_defer(reload_later, &want_hard);
}

// ---- Process ---------------------------------------------------------------------------------------------------
static int ready_pipe = -1;
static void ready(int code) { // the foreground process of --daemonize exits with this
	if (ready_pipe < 0) return;
	(void) !write(ready_pipe, &code, sizeof code);
	close(ready_pipe);
	ready_pipe = -1;
	int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
	if (fd < 0) return;
	fflush(stdout);
	for (int i = 0; i < 3; i++) dup2(fd, i);
	close(fd);
}
static void daemonize(void) {
	int p[2], code = 1;
	if (pipe2(p, O_CLOEXEC)) return;
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0) {
		close(p[0]), close(p[1]);
		return;
	}
	if (pid) {
		close(p[1]);
		ssize_t r;
		while ((r = read(p[0], &code, sizeof code)) < 0 && errno == EINTR) {}
		_exit(r == sizeof code ? code : 1);
	}
	close(p[0]);
	ready_pipe = p[1];
	setsid();
}
#ifndef __SANITIZE_ADDRESS__
static void crashed(int sig) { // only async-signal-safe calls from here on
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	static const char msg[] = "\nQuickshell has crashed. ", again[] = "Restarting.\n", no[] = "Not restarting: it had only just started.\n";
	(void) !write(2, msg, sizeof msg - 1);
	bool restart = (double) t.tv_sec * 1e3 - started > 10000;
	(void) !write(2, restart ? again : no, restart ? sizeof again - 1 : sizeof no - 1);
	if (restart && fork() == 0) { // this process goes on to leave a core dump
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		loop_core_back();
		execve("/proc/self/exe", self_argv, start_env ? start_env : environ);
		_exit(127);
	}
	raise(sig); // SA_RESETHAND
}
static void catch_crashes(void) {
	if (getenv("QS_DISABLE_CRASH_HANDLER")) return;
	static char stack[32768];
	sigaltstack(&(stack_t) {.ss_sp = stack, .ss_size = sizeof stack}, NULL);
	struct sigaction a = {.sa_handler = crashed, .sa_flags = (int) (SA_RESETHAND | SA_ONSTACK)};
	static const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
	for (int i = 0; i < LEN(sigs); i++) sigaction(sigs[i], &a, NULL);
}
#else
static void catch_crashes(void) {}
#endif
static char* base36(char* end, uint64_t v) {
	*end = 0;
	do *--end = "0123456789abcdefghijklmnopqrstuvwxyz"[v % 36];
	while (v /= 36);
	return end;
}
static Tmr trim;
static void trim_now(void* ud) { // start-up needs far more memory than running does
	JS_RunGC(rt);
	malloc_trim(0);
}
static void before_sleep(void) {
	scene_polish();
	files_update();
	look();
	wl_flush();
}
static void reg_all(void) {
	reg_qtcore(), reg_item(), reg_text(), reg_palette(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_shape(), reg_controls(), reg_quick_extra(), reg_widgets(), reg_objmodel(), reg_models_extra(), reg_pathview(), reg_xmlmodel(), reg_particles(), reg_dialogs(), reg_tableview(), reg_sprite(), reg_worker(), reg_folderlist(), reg_qtcore_settings(), reg_window(), reg_platform_menu();
	reg_qs_core(), reg_qs_io(), reg_ipc(), reg_wl_ext(), reg_hyprland(), reg_pipewire(), reg_auth(), reg_notifications(), reg_tray();
	reg_mpris(), reg_upower(), reg_bluetooth(), reg_network();
}
static int run(Cli* c, char* config) {
	char id[40];
	shell.config = config;
	shell.dir = path_dir(config);
	shell.watch_files = true;
	shell.launched = wall_ms();
	started = now_ms();
	char hash[33], b1[16], b2[16];
	md5_hex(config, strlen(config), hash);
	shell.id = xstrdup(hash);
	shell.app_id = xstrdup("org.quickshell");
	shell.reload = request_reload;
	info("Launching config: \"%s\"", config);
	size_t vars = 0;
	while (environ[vars]) vars++;
	start_env = memcpy(xcalloc(vars + 1, sizeof *environ), environ, vars * sizeof *environ); // what the pragmas set is for us, not for the programs we start
	if (!read_pragmas(config)) return 255;
	snprintf(id, sizeof id, "%s%s", base36(b1 + sizeof b1 - 1, (uint64_t) getpid()), base36(b2 + sizeof b2 - 1, (uint64_t) shell.launched));
	shell.instance = xstrdup(id);
	info("Shell ID: \"%s\" Path ID \"%s\"", shell.id, hash);
	char* dir = instance_create(id, shell.id, shell.app_id, config, shell.launched);
	if (dir) {
		char* f = path_join(dir, "log");
		int fd = open(f, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd >= 0) log_file = fdopen(fd, "w");
		info("Saving logs to \"%s\"", f);
		free(f);
	}
	catch_crashes();
	bool headless = !strcmp(getenv("QT_QPA_PLATFORM") ?: "", "offscreen");
	const char *rend = getenv("QS_RENDERER"), *rhi = getenv("QSG_RHI_BACKEND"); // the second is Qt's name for it
	wl_use_vulkan = !strcmp(rend ? rend : rhi ? rhi : "", "vulkan");
	if (!headless && !wl_init()) {
		err("Could not connect to a Wayland compositor (WAYLAND_DISPLAY=%s)", getenv("WAYLAND_DISPLAY") ?: "");
		return 1;
	}
	reg_all();
	char* e = NULL;
	root = load(&e);
	if (!root) {
		free(dir);
		err("Failed to load configuration");
		err("  %s", e ? e : "unknown error");
		free(e);
		return 255;
	}
	free(e);
	reload_state(root, NULL);
	shell.watch_changed = files_update;
	loop_set_idle(before_sleep);
	if (dir) {
		char* s = path_join(dir, "ipc.sock");
		if (!ipc_serve(s)) err("Could not listen for commands at %s: %m", s);
		free(s);
	}
	free(dir);
	info("Configuration Loaded");
	ready(0);
	timer_start(&trim, 3000, 0, trim_now, NULL);
	int code = loop_run();
	loop_set_idle(NULL);
	ipc_stop();
	timer_stop(&trim);
	timer_stop(&settle);
	loop_defer_cancel(reload_later, &want_hard);
	files_clear();
	popup_close();
	obj_destroy(root);
	orphans_sweep(true);
	root = NULL;
	wl_flush();
	return code;
}
int main(int argc, char** argv) {
	mallopt(M_ARENA_MAX, 1); // one thread allocates nearly everything
	mallopt(M_TRIM_THRESHOLD, 256 << 10);
	mallopt(M_MMAP_THRESHOLD, 128 << 10);
	self_argv = argv;
	log_out = stdout;
	Cli c;
	int code;
	if (!cli_parse(&c, argc, argv, &code)) return code;
	cli_log_rules(c.rules, c.verbose > 1 ? LOG_DEBUG : LOG_INFO);
	char* config = NULL;
	if (c.cmd == CMD_RUN && !(config = cli_config(&c))) return 255;
	if (c.cmd == CMD_RUN && c.daemonize) daemonize(); // before anything that belongs to one process
	loop_init();
	engine_init();
	if (c.cmd != CMD_RUN) code = cli_command(&c);
	else if (c.no_duplicate && cli_running(&c)) {
		printf("An instance of this configuration is already running.\n");
		free(config);
		code = 0;
	} else code = run(&c, config);
	vec_free(&c.args);
	extern void item_shutdown(void);
	item_shutdown();
	win_shutdown();
	if (wl_use_vulkan) vk_shutdown();
	engine_shutdown();
	ready(code);
	return code;
}
