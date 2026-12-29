#include "cli.h"
#include "ipc.h"
#include "loop.h"
#include "shell.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ---- Command line -----------------------------------------------------------------------------------
static const char usage[] =
    "Usage: qs [OPTIONS] [COMMAND]\n\n"
    "Runs a configuration, or talks to running instances.\n\n"
    "Config selection:\n"
    "  -p, --path PATH        QML file or config folder            (QS_CONFIG_PATH)\n"
    "  -c, --config NAME      named config under an XDG config dir (QS_CONFIG_NAME)\n"
    "  -m, --manifest PATH    manifest file, deprecated            (QS_MANIFEST)\n"
    "      --any-display      commands: match instances on every display\n"
    "  -n, --newest           commands: pick the newest instance, not the oldest\n\n"
    "Running:\n"
    "  -n, --no-duplicate     exit at once if this config is already running\n"
    "  -d, --daemonize        detach from the terminal\n"
    "  -V, --version          print the version\n\n"
    "Logging:\n"
    "      --no-color   --log-times   --log-rules RULES   -v, -vv   --no-detailed-logs\n\n"
    "Commands (each also accepts config selection, -i/--id ID and --pid PID):\n"
    "  log [FILE] [-t N] [-f] [-r RULES]     print an instance's log\n"
    "  list [-a] [-j] [--show-dead]          list running instances\n"
    "  kill                                  stop an instance\n"
    "  ipc show [TARGET [NAME]]              describe IPC targets\n"
    "  ipc call TARGET FUNCTION [ARGS...]    call a function of an IpcHandler\n"
    "  ipc prop get TARGET PROPERTY          read a property\n"
    "  ipc listen TARGET SIGNAL              print a signal each time it is emitted\n"
    "  ipc wait TARGET SIGNAL                the same, once\n"
    "  msg [-s] [TARGET [FUNCTION [ARGS]]]   deprecated spelling of `ipc call`\n";
enum { RUN = 1, LOG = 2, LIST = 4, KILL = 8, IPC = 16, MSG = 32, SEL = LOG | KILL | IPC | MSG, SUB = SEL | LIST, ANY = RUN | SUB };
typedef struct { char s; const char* l; int in; bool val; int id; } Opt;
enum { OPT_PATH, OPT_NAME, OPT_MANIFEST, OPT_NEWEST, OPT_ANYDPY, OPT_NODUP, OPT_DAEMON, OPT_VERSION, OPT_NOCOLOR, OPT_TIMES, OPT_RULES, OPT_VERBOSE, OPT_SPARSE, OPT_DEBUG, OPT_WAITDBG, OPT_ID, OPT_PID, OPT_TAIL, OPT_FOLLOW, OPT_RRULES, OPT_ALL, OPT_JSON, OPT_DEAD, OPT_SHOW, OPT_HELP };
static const Opt opts[] = {
    {'p', "path", ANY, true, OPT_PATH}, {'c', "config", ANY, true, OPT_NAME}, {'m', "manifest", ANY, true, OPT_MANIFEST}, {'n', "newest", SUB, false, OPT_NEWEST}, {0, "any-display", SUB, false, OPT_ANYDPY},
    {'n', "no-duplicate", RUN, false, OPT_NODUP}, {'d', "daemonize", RUN, false, OPT_DAEMON}, {'V', "version", RUN, false, OPT_VERSION},
    {0, "no-color", ANY, false, OPT_NOCOLOR}, {0, "log-times", ANY, false, OPT_TIMES}, {0, "log-rules", ANY, true, OPT_RULES}, {'v', "verbose", ANY, false, OPT_VERBOSE}, {0, "no-detailed-logs", ANY, false, OPT_SPARSE},
    {0, "debug", RUN, true, OPT_DEBUG}, {0, "waitfordebug", RUN, false, OPT_WAITDBG}, {'i', "id", SEL, true, OPT_ID}, {0, "pid", SEL, true, OPT_PID},
    {'t', "tail", LOG, true, OPT_TAIL}, {'f', "follow", LOG, false, OPT_FOLLOW}, {'r', "rules", LOG, true, OPT_RRULES}, {'a', "all", LIST, false, OPT_ALL}, {'j', "json", LIST, false, OPT_JSON}, {0, "show-dead", LIST, false, OPT_DEAD},
    {'s', "show", MSG, false, OPT_SHOW}, {'h', "help", ANY, false, OPT_HELP}};
static bool number(const char* s, long* out) {
	char* e;
	errno = 0;
	*out = strtol(s, &e, 10);
	return *s && !*e && !errno && *out >= 0;
}
bool cli_parse(Cli* c, int argc, char** argv, int* code) {
	*c = (Cli) {.pid = -1, .tail = -1};
	log_color = isatty(1) && !getenv("NO_COLOR");
	int ctx = RUN;
	bool words = false, show = false; // words: everything left is an argument
	const char* bad = NULL;
	Vec(const char*) pos = {0};
	*code = 0;
	for (int i = 1; i < argc && !bad; i++) {
		const char* a = argv[i];
		if (words || a[0] != '-' || !a[1]) {
			if (ctx == RUN) {
				ctx = !strcmp(a, "log") ? LOG : !strcmp(a, "list") ? LIST : !strcmp(a, "kill") ? KILL : !strcmp(a, "ipc") ? IPC : !strcmp(a, "msg") ? MSG : 0;
				if (!ctx) bad = a;
				continue;
			}
			vec_push(&pos, a);
			// The arguments of a call may look like options.
			if ((ctx == IPC && pos.n == 3 && !strcmp(pos.d[0], "call")) || (ctx == MSG && pos.n == 2 && !show)) {
				words = true;
				if (i + 1 < argc && !strcmp(argv[i + 1], "--")) i++;
			}
			continue;
		}
		if (!strcmp(a, "--")) {
			words = true;
			continue;
		}
		bool lng = a[1] == '-';
		const char* eq = lng ? strchr(a, '=') : NULL;
		size_t n = eq ? (size_t) (eq - a - 2) : lng ? strlen(a + 2) : 0;
		for (const char* p = a + 1; *p && !bad; p++) { // "-vv", "-aj", "-cname"
			const Opt* o = NULL;
			for (int k = 0; k < LEN(opts) && !o; k++)
				if (opts[k].in & ctx && (lng ? strlen(opts[k].l) == n && !strncmp(opts[k].l, a + 2, n) : opts[k].s == *p)) o = &opts[k];
			const char* v = NULL;
			if (!o || (eq && !o->val)) bad = a;
			else if (o->val) {
				v = lng ? (eq ? eq + 1 : NULL) : p[1] ? p + 1 : NULL;
				if (!v && i + 1 < argc) v = argv[++i];
				if (!v) bad = a;
			}
			if (bad) break;
			switch (o->id) {
			case OPT_PATH: c->path = v; break;
			case OPT_NAME: c->name = v; break;
			case OPT_MANIFEST: c->manifest = v; break;
			case OPT_NEWEST: c->newest = true; break;
			case OPT_ANYDPY: c->any_display = true; break;
			case OPT_NODUP: c->no_duplicate = true; break;
			case OPT_DAEMON: c->daemonize = true; break;
			case OPT_VERSION: printf("Quickshell " QS_VERSION " (C " QSC_VERSION ")\n"); goto stop;
			case OPT_NOCOLOR: log_color = false; break;
			case OPT_TIMES: log_times = true; break;
			case OPT_RULES: c->rules = v; break;
			case OPT_VERBOSE: c->verbose++; break;
			case OPT_SPARSE: break; // the log file never holds more than what is worth keeping
			case OPT_DEBUG: case OPT_WAITDBG: warn("--debug and --waitfordebug need Qt's QML debugger and are ignored"); break;
			case OPT_ID: c->id = v; break;
			case OPT_PID: if (!number(v, &c->pid)) bad = v; break;
			case OPT_TAIL: if (!number(v, &c->tail)) bad = v; break;
			case OPT_FOLLOW: c->follow = true; break;
			case OPT_RRULES: c->read_rules = v; break;
			case OPT_ALL: c->all = true; break;
			case OPT_JSON: c->json = true; break;
			case OPT_DEAD: c->dead = true; break;
			case OPT_SHOW: show = true; break;
			case OPT_HELP: fputs(usage, stdout); goto stop;
			}
			if (lng || v) break;
		}
	}
	if (!bad && (c->path != NULL) + (c->name != NULL) > 1) bad = "--path excludes --config";
	if (!bad && c->path && c->manifest) bad = "--path excludes --manifest";
	if (!c->path && !c->name && !c->manifest) c->path = getenv("QS_CONFIG_PATH");
	if (c->path && !*c->path) c->path = NULL;
	if (!c->path && !c->name) c->name = getenv("QS_CONFIG_NAME");
	if (!c->path && !c->manifest) c->manifest = getenv("QS_MANIFEST");
	const char** p = pos.d;
	int np = pos.n;
	if (ctx == LOG) {
		c->cmd = CMD_LOG;
		if (np) c->file = p[0];
		if (np > 1) bad = p[1];
	} else if (ctx == LIST || ctx == KILL) {
		c->cmd = ctx == LIST ? CMD_LIST : CMD_KILL;
		if (np) bad = p[0];
	} else if (ctx == MSG) {
		c->cmd = show ? CMD_SHOW : CMD_CALL;
		c->target = np ? p[0] : NULL;
		c->entry = np > 1 ? p[1] : NULL;
		for (int i = 2; i < np; i++) vec_push(&c->args, p[i]);
		if (!np && !show) bad = "msg needs a target";
	} else if (ctx == IPC) {
		static const struct { const char* n; int cmd; } subs[] = {{"show", CMD_SHOW}, {"call", CMD_CALL}, {"prop", CMD_PROP}, {"listen", CMD_LISTEN}, {"wait", CMD_WAIT}};
		int k = 0, skip = 1;
		while (np && k < LEN(subs) && strcmp(p[0], subs[k].n)) k++;
		if (!np) bad = "ipc needs one of: show, call, prop, listen, wait";
		else if (k == LEN(subs)) bad = p[0];
		else {
			c->cmd = subs[k].cmd;
			if (c->cmd == CMD_PROP) {
				if (np < 2 || strcmp(p[1], "get")) bad = "ipc prop needs: get";
				skip = 2;
			}
			c->target = np > skip ? p[skip] : NULL;
			c->entry = np > skip + 1 ? p[skip + 1] : NULL;
			for (int i = skip + 2; i < np; i++) {
				if (c->cmd == CMD_CALL) vec_push(&c->args, p[i]);
				else bad = p[i];
			}
		}
	}
	vec_free(&pos);
	if (!bad) return true;
	printf("The following argument was not expected or is incomplete: %s\nRun with --help for more information.\n", bad);
	*code = 109;
	return false;
stop:
	vec_free(&pos);
	return false;
}

// ---- Log rules -----------------------------------------------------------------------------------------
typedef struct { char* cat; int lvl; bool on; } Rule; // lvl -1: all
typedef Vec(Rule) Rules;
static Rules rules;
static LogLevel shown = LOG_INFO;
static void rules_parse(Rules* r, const char* text) {
	char *t = xstrdup(text), *save;
	for (char* l = strtok_r(t, ";\n", &save); l; l = strtok_r(NULL, ";\n", &save)) {
		char* eq = strchr(l, '=');
		if (!eq) continue;
		*eq = 0;
		while (*l == ' ') l++;
		l[strcspn(l, " \t")] = 0;
		static const char* const lv[] = {".debug", ".info", ".warning", ".critical"};
		Rule x = {.lvl = -1, .on = strstr(eq + 1, "true") != NULL};
		for (int i = 0; i < 4; i++)
			if (ends_with(l, lv[i])) {
				l[strlen(l) - strlen(lv[i])] = 0;
				x.lvl = i;
				break;
			}
		x.cat = xstrdup(l);
		vec_push(r, x);
	}
	free(t);
}
static bool glob(const char* p, const char* s) { // '*' only at either end, as in Qt
	size_t n = strlen(p);
	bool a = p[0] == '*', z = n > a && p[n - 1] == '*';
	char* k = xasprintf("%.*s", (int) (n - a - z), p + a);
	bool ok = a && z ? strstr(s, k) != NULL : a ? ends_with(s, k) : z ? starts_with(s, k) : !strcmp(s, k);
	free(k);
	return ok;
}
static bool rules_apply(const Rules* r, LogLevel lvl, const char* cat, bool on) {
	char* full = !cat || !*cat ? xstrdup("default") : !strcmp(cat, "qml") ? xstrdup(cat) : xasprintf("quickshell.%s", cat);
	for (int i = 0; i < r->n; i++)
		if ((r->d[i].lvl < 0 || r->d[i].lvl == (int) lvl) && glob(r->d[i].cat, full)) on = r->d[i].on;
	free(full);
	return on;
}
static bool filter(LogLevel lvl, const char* cat) { return rules_apply(&rules, lvl, cat, lvl >= shown || (cat && !strcmp(cat, "qml"))); }
void cli_log_rules(const char* text, LogLevel dflt) {
	shown = dflt;
	const char* env = getenv("QT_LOGGING_RULES");
	if (env) rules_parse(&rules, env);
	if (text) rules_parse(&rules, text);
	bool debug = dflt == LOG_DEBUG;
	for (int i = 0; i < rules.n; i++) debug |= rules.d[i].on && rules.d[i].lvl <= 0;
	if (debug) log_level = LOG_DEBUG;
	log_filter = filter;
}

// ---- Configurations ----------------------------------------------------------------------------------------
static char* absolute(const char* p) {
	if (p[0] == '/') return path_norm(p);
	char* cwd = getcwd(NULL, 0);
	char *j = path_join(cwd ? cwd : "/", p), *n = path_norm(j);
	free(cwd);
	free(j);
	return n;
}
static bool is_file(const char* p) { return file_exists(p) && !is_dir(p); }
static char* trim(char* s) {
	while (*s == ' ' || *s == '\t') s++;
	for (size_t n = strlen(s); n && strchr(" \t\r\n", s[n - 1]);) s[--n] = 0;
	return s;
}
static char* from_manifest(const char* file, const char* name) {
	warn("Config manifests (manifest.conf) are deprecated and will be removed in a future release.");
	warn("Consider using symlinks to a subfolder of quickshell's XDG config dirs.");
	char *text = read_file(file, NULL), *save, *out = NULL, *full = absolute(file), *dir = path_dir(full);
	bool bad = false;
	if (!text) printf("Could not open manifest at path %s\n", file);
	for (char* l = text ? strtok_r(text, "\n", &save) : NULL; l && !out && !bad; l = strtok_r(NULL, "\n", &save)) {
		l = trim(l);
		char* eq = strchr(l, '=');
		if (!*l || *l == '#') continue;
		if (!eq || strchr(eq + 1, '=')) {
			err("Manifest line not in expected format 'name = relativepath': %s", l);
			bad = true;
			break;
		}
		*eq = 0;
		char* v = trim(eq + 1);
		if (!strcmp(trim(l), name)) out = v[0] == '/' ? xstrdup(v) : path_join(dir, v);
	}
	if (text && !out && !bad) printf("Configuration %s not found when searching manifest %s\n", name, file);
	free(text);
	free(full);
	free(dir);
	return out;
}
char* cli_config(const Cli* c) {
	const char* name = c->name && *c->name ? c->name : "default";
	char *p = NULL, *home = xdg_dir("XDG_CONFIG_HOME", ".config");
	if (c->path) p = xstrdup(c->path);
	else {
		char* mf = c->manifest && *c->manifest ? xstrdup(c->manifest) : path_join(home, "quickshell/manifest.conf");
		if ((c->manifest && *c->manifest) || is_file(mf)) {
			p = from_manifest(mf, name);
			free(mf);
			if (!p) {
				free(home);
				return NULL;
			}
		} else free(mf);
	}
	if (!p) {
		const char* more = getenv("XDG_CONFIG_DIRS");
		char *dirs = xasprintf("%s:%s", home, more && *more ? more : "/etc/xdg"), *save;
		for (char* d = strtok_r(dirs, ":", &save); d && !p; d = strtok_r(NULL, ":", &save)) {
			char *top = xasprintf("%s/quickshell/shell.qml", d), *sub = xasprintf("%s/quickshell/%s/shell.qml", d, name);
			if (is_file(top)) { // a folder that is itself a config has no named ones
				if (!strcmp(name, "default")) p = xstrdup(top);
			} else if (is_file(sub)) p = xstrdup(sub);
			free(top);
			free(sub);
		}
		free(dirs);
		if (!p && !strcmp(name, "default")) printf("Could not find \"default\" config directory or shell.qml in any valid config path.\n");
		else if (!p) printf("Could not find \"%s\" config directory in any valid config path.\n", name);
	}
	free(home);
	if (!p) return NULL;
	if (is_dir(p)) {
		char* f = path_join(p, "shell.qml");
		free(p);
		p = f;
	}
	if (!is_file(p)) {
		printf("Could not open config file at \"%s\"\n", p);
		free(p);
		return NULL;
	}
	char* a = absolute(p);
	free(p);
	return a;
}

// ---- Instances ------------------------------------------------------------------------------------------------
typedef struct { char *id, *shell_id, *config, *display, *dir; long pid; double launched; bool alive; } Inst;
typedef Vec(Inst) Insts;
static char* display(void) {
	const char *w = getenv("WAYLAND_DISPLAY"), *x = getenv("DISPLAY");
	return w && *w ? xasprintf("wayland/%s", w) : xasprintf("x11/%s", x ? x : "");
}
static char* base_dir(void) {
	char *r = runtime_dir(), *p = path_join(r, "quickshell-c");
	free(r);
	return p;
}
static char* json_get(const char* text, const char* key) { // of the flat object instance_create() writes
	JSValue v = js_json_parse(text, strlen(text));
	char* s = js_prop_str(v, key);
	JS_FreeValue(js, v);
	return s ? s : xstrdup("");
}
static bool locked(const char* file) {
	int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) return false;
	struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
	bool on = !fcntl(fd, F_GETLK, &l) && l.l_type != F_UNLCK;
	close(fd);
	return on;
}
static void inst_free(Inst* i) { free(i->id), free(i->shell_id), free(i->config), free(i->display), free(i->dir); }
static void insts_free(Insts* v) {
	for (int i = 0; i < v->n; i++) inst_free(&v->d[i]);
	vec_free(v);
}
static int by_age(const void* a, const void* b) {
	double x = ((const Inst*) a)->launched, y = ((const Inst*) b)->launched;
	return (x > y) - (x < y);
}
static Insts scan(void) { // oldest first
	Insts v = {0};
	char* base = base_dir();
	DIR* d = opendir(base);
	for (struct dirent* e; d && (e = readdir(d));) {
		if (e->d_name[0] == '.') continue;
		char *dir = path_join(base, e->d_name), *f = path_join(dir, "info.json"), *text = read_file(f, NULL);
		if (text) {
			char *pid = json_get(text, "pid"), *t = json_get(text, "launched");
			Inst i = {json_get(text, "id"), json_get(text, "shell_id"), json_get(text, "config_path"), json_get(text, "display"), xstrdup(dir), strtol(pid, NULL, 10), strtod(t, NULL), locked(f)};
			vec_push(&v, i);
			free(pid);
			free(t);
		}
		free(text);
		free(f);
		free(dir);
	}
	if (d) closedir(d);
	free(base);
	if (v.n) qsort(v.d, (size_t) v.n, sizeof(Inst), by_age);
	return v;
}
static void remove_instance(const char* dir) {
	static const char* const files[] = {"info.json", "info.json.new", "log", "ipc.sock"};
	for (int i = 0; i < LEN(files); i++) {
		char* p = path_join(dir, files[i]);
		unlink(p);
		free(p);
	}
	rmdir(dir);
}
char* instance_create(const char* id, const char* shell_id, const char* app_id, const char* config, double launched) {
	Insts old = scan();
	int dead = 0;
	for (int i = old.n - 1; i >= 0; i--) // the logs of the last few that ended are kept
		if (!old.d[i].alive && ++dead > 8) remove_instance(old.d[i].dir);
	insts_free(&old);
	char *base = base_dir(), *dir = path_join(base, id), *tmp = path_join(dir, "info.json.new"), *file = path_join(dir, "info.json"), *dpy = display();
	int r = mkdirs(base, 0700);
	if (r == 0 && mkdir(dir, 0700)) r = -errno;
	int fd = r ? -1 : open(tmp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	Buf b = {0};
	const struct { const char *k, *v; } kv[] = {{"id", id}, {"shell_id", shell_id}, {"app_id", app_id}, {"config_path", config}, {"display", dpy}};
	for (int i = 0; i < LEN(kv); i++) buf_printf(&b, "%s\"%s\":", i ? "," : "{", kv[i].k), buf_json_str(&b, kv[i].v);
	buf_printf(&b, ",\"pid\":\"%d\",\"launched\":\"%.0f\"}\n", (int) getpid(), launched);
	struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET}; // held, with the descriptor, until the process ends
	if (fd < 0 || fcntl(fd, F_SETLK, &l) || write(fd, b.d, b.n) != (ssize_t) b.n || rename(tmp, file)) {
		err("Could not create the instance directory %s: %s", dir, strerror(r ? -r : errno));
		if (fd >= 0) close(fd);
		free(dir);
		dir = NULL;
	}
	buf_free(&b);
	free(base), free(tmp), free(file), free(dpy);
	return dir;
}
static void list_ids(const Insts* v, bool alive, bool dpy) {
	for (int i = 0; i < v->n; i++)
		if (v->d[i].alive == alive) printf(dpy ? " - %s (%s)\n" : " - %s\n", v->d[i].id, v->d[i].display);
}
static bool pick(const Cli* c, Inst* out, bool dead_ok, bool talk) {
	Insts all = scan(), m = {0}, away = {0}; // m: candidates, away: on other displays
	char *cfg = NULL, *dpy = display();
	bool ok = false;
	if (c->pid < 0 && !c->id && !(cfg = cli_config(c))) goto end;
	for (int i = 0; i < all.n; i++) {
		Inst* x = &all.d[i];
		if (c->pid >= 0 ? x->pid != c->pid : c->id ? !starts_with(x->id, c->id) : strcmp(x->config, cfg)) continue;
		if (x->alive && c->pid < 0 && !c->any_display && strcmp(x->display, dpy)) vec_push(&away, *x);
		else vec_push(&m, *x);
	}
	int live = 0;
	for (int i = 0; i < m.n; i++) live += m.d[i].alive;
	bool want = live || !dead_ok; // dead ones only when nothing is running
	int hits = want ? live : m.n;
	if (hits > 1 && c->id) {
		if (talk) printf("More than one instance starts with \"%s\"\n", c->id), list_ids(&m, want, false);
	} else if (hits) {
		bool newest = c->newest || !want;
		for (int i = 0; i < m.n && !ok; i++) {
			Inst* x = &m.d[newest ? m.n - 1 - i : i];
			if (x->alive != want) continue;
			*out = (Inst) {xstrdup(x->id), xstrdup(x->shell_id), xstrdup(x->config), xstrdup(x->display), xstrdup(x->dir), x->pid, x->launched, x->alive};
			ok = true;
		}
	} else if (talk) {
		if (c->pid >= 0) printf("No instance found for pid %ld\n", c->pid);
		else if (away.n) {
			if (c->id) printf("No running instances on the current display \"%s\" start with \"%s\"\n", dpy, c->id);
			else printf("No running instances for \"%s\" on the current display \"%s\"\n", cfg, dpy);
			printf("Some instances on other displays match:\n");
			list_ids(&away, true, true);
		} else {
			if (c->id) printf("No running instances start with \"%s\"\n", c->id);
			else printf("No running instances for \"%s\"\n", cfg);
			if (m.n) printf("Some dead instances match:\n"), list_ids(&m, false, false);
		}
	}
end:
	insts_free(&all);
	vec_free(&m);
	vec_free(&away);
	free(cfg);
	free(dpy);
	return ok;
}
bool cli_running(Cli* c) {
	Inst i;
	if (!pick(c, &i, false, false)) return false;
	inst_free(&i);
	return true;
}

static int list(Cli* c) {
	char *cfg = NULL, *dpy = display();
	if (!c->all && !(cfg = cli_config(c))) {
		printf("Use --all to list all instances.\n");
		free(dpy);
		return 255;
	}
	Insts v = scan(), m = {0};
	for (int pass = c->dead ? 0 : 1; pass < 2; pass++)
		for (int k = 0; k < v.n; k++) {
			Inst* x = &v.d[c->newest ? v.n - 1 - k : k];
			if (x->alive == pass && (c->all || (!strcmp(x->config, cfg) && (!pass || c->any_display || !strcmp(x->display, dpy))))) vec_push(&m, *x);
		}
	if (c->json) {
		Buf b = {0};
		buf_puts(&b, "[");
		for (int i = 0; i < m.n; i++) {
			char ts[64];
			time_t t = (time_t) (m.d[i].launched / 1000);
			struct tm tm;
			localtime_r(&t, &tm);
			strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &tm);
			buf_puts(&b, i ? ",\n    {\n        \"config_path\": " : "\n    {\n        \"config_path\": ");
			buf_json_str(&b, m.d[i].config);
			buf_puts(&b, ",\n        \"id\": ");
			buf_json_str(&b, m.d[i].id);
			buf_printf(&b, ",\n        \"launch_time\": \"%s\",\n        \"pid\": %ld,\n        \"shell_id\": ", ts, m.d[i].pid);
			buf_json_str(&b, m.d[i].shell_id);
			buf_puts(&b, "\n    }");
		}
		buf_puts(&b, "\n]\n");
		fputs(b.d, stdout);
		buf_free(&b);
	} else if (!m.n) {
		if (c->all) printf("No running instances.\n");
		else printf("No running instances for \"%s\"\nUse --all to list all instances.\n", cfg);
	}
	for (int i = 0; i < m.n && !c->json; i++) {
		Inst* x = &m.d[i];
		char ts[64];
		time_t t = (time_t) (x->launched / 1000);
		long s = (long) (time(NULL) - t);
		struct tm tm;
		localtime_r(&t, &tm);
		strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
		bool gray = log_color && !x->alive;
		printf("%sInstance %s%s:\n  Process ID: %ld\n  Shell ID: %s\n  Config path: %s\n  Display connection: %s\n  Launch time: %s", gray ? "\033[90m" : "", x->id, x->alive ? "" : " (dead)", x->pid, x->shell_id, x->config, x->display, ts);
		if (x->alive) printf(" (running for %ld hours, %ld minutes, %ld seconds)", s / 3600, s / 60 % 60, s % 60);
		printf("\n%s\n", gray ? "\033[0m" : "");
	}
	vec_free(&m);
	insts_free(&v);
	free(cfg);
	free(dpy);
	return 0;
}

// ---- Log reading ---------------------------------------------------------------------------------------------------
// A line is "YYYY-MM-DD HH:MM:SS LEVEL cat: text"; lines without a time continue the previous message.
enum { TS_LEN = 20 };
static bool has_ts(const char* l) { return strlen(l) > TS_LEN + 5 && l[4] == '-' && l[7] == '-' && l[10] == ' ' && l[13] == ':' && l[16] == ':' && l[19] == ' '; }
static void print_line(const Rules* r, const char* l, bool* on) {
	static const char* const names[] = {"DEBUG", " INFO", " WARN", "ERROR"};
	static const char* const cols[] = {"\033[34m", "\033[32m", "\033[33m", "\033[31m"};
	int lv = -1;
	const char* rest = l;
	if (has_ts(l))
		for (int i = 0; i < 4; i++)
			if (starts_with(l + TS_LEN, names[i])) lv = i;
	if (lv >= 0) {
		rest = l + TS_LEN + 5;
		char* cat = *rest == ' ' ? xasprintf("%.*s", (int) strcspn(rest + 1, ":"), rest + 1) : NULL;
		*on = rules_apply(r, lv, cat, true);
		free(cat);
	}
	if (!*on) return;
	if (lv >= 0) {
		if (log_times) printf("%.*s", TS_LEN, l);
		if (log_color) printf("%s%s\033[0m", cols[lv], names[lv]);
		else fputs(names[lv], stdout);
	}
	fputs(rest, stdout);
}
static int show_log(Cli* c) {
	Inst i = {0};
	char* file;
	if (c->file) file = xstrdup(c->file);
	else if (pick(c, &i, true, true)) file = path_join(i.dir, "log");
	else return 255;
	FILE* f = fopen(file, "re");
	int code = 0;
	if (!f) {
		printf("Could not open the log file %s: %m\n", file);
		code = 255;
		goto end;
	}
	Rules r = {0};
	if (c->read_rules) rules_parse(&r, c->read_rules);
	char* line = NULL;
	size_t cap = 0;
	bool on = true;
	long skip = 0;
	if (c->tail >= 0) {
		while (getline(&line, &cap, f) > 0) skip++;
		skip -= c->tail;
		rewind(f);
	}
	char* info = i.dir ? path_join(i.dir, "info.json") : NULL;
	for (bool alive = true;;) {
		while (getline(&line, &cap, f) > 0)
			if (skip-- <= 0) print_line(&r, line, &on);
		fflush(stdout);
		if (!c->follow || !alive || ferror(stdout)) break;
		clearerr(f);
		struct stat st;
		if (!fstat(fileno(f), &st) && st.st_size < ftell(f)) rewind(f); // it was cut
		alive = !info || locked(info); // one more read after it ended
		usleep(150000);
	}
	free(line);
	free(info);
	for (int k = 0; k < r.n; k++) free(r.d[k].cat);
	vec_free(&r);
	fclose(f);
end:
	free(file);
	inst_free(&i);
	return code;
}

int cli_command(Cli* c) {
	if (c->cmd == CMD_LIST) return list(c);
	if (c->cmd == CMD_LOG) return show_log(c);
	if (c->cmd != CMD_KILL && c->cmd != CMD_SHOW) {
		const char* what = c->cmd == CMD_CALL ? "Function" : c->cmd == CMD_PROP ? "Property" : "Signal";
		if (!c->target) printf("Target required to send message.\n");
		else if (!c->entry) printf("%s required to send message.\n", what);
		if (!c->target || !c->entry) return 255;
	}
	Inst i;
	if (!pick(c, &i, false, true)) return 255;
	static const char* const cmds[] = {[CMD_KILL] = "kill", [CMD_SHOW] = "show", [CMD_CALL] = "call", [CMD_PROP] = "prop", [CMD_LISTEN] = "listen", [CMD_WAIT] = "listen"};
	Buf b = {0};
	buf_printf(&b, "{\"cmd\":\"%s\",\"target\":", cmds[c->cmd]);
	buf_json_str(&b, c->target ? c->target : "");
	buf_puts(&b, ",\"name\":");
	buf_json_str(&b, c->entry ? c->entry : "");
	buf_puts(&b, ",\"args\":[");
	for (int k = 0; k < c->args.n; k++) buf_puts(&b, k ? "," : ""), buf_json_str(&b, c->args.d[k]);
	buf_puts(&b, "]}");
	char* sock = path_join(i.dir, "ipc.sock");
	int code = ipc_request(sock, b.d, c->cmd == CMD_WAIT);
	if (c->cmd == CMD_KILL && !code) printf("Killed %s\n", i.id);
	free(sock);
	buf_free(&b);
	inst_free(&i);
	return code;
}
