// qs_pam: Quickshell.Services.Pam. PAM modules cannot be interrupted, so every conversation runs in a forked
// child that loads libpam itself and talks to us over a socketpair.
#include "auth.h"
#include "loop.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define MODULE "Quickshell.Services.Pam"
#define LOG_CAT "quickshell.service.pam"
#define fail(...) log_msg(LOG_ERROR, LOG_CAT, __VA_ARGS__)

// The parts of libpam's ABI used here (security/_pam_types.h); the header is not needed to build.
enum { PAM_SUCCESS = 0, PAM_BUF_ERR = 5, PAM_AUTH_ERR = 7, PAM_MAXTRIES = 11, PAM_CONV_ERR = 19 };
enum { PAM_PROMPT_ECHO_OFF = 1, PAM_PROMPT_ECHO_ON = 2, PAM_ERROR_MSG = 3, PAM_TEXT_INFO = 4, PAM_MAX_NUM_MSG = 32 };
struct pam_message { int msg_style; const char* msg; };
struct pam_response { char* resp; int resp_retcode; };
struct pam_conv { int (*conv)(int, const struct pam_message**, struct pam_response**, void*); void* appdata_ptr; };

enum { R_SUCCESS, R_FAILED, R_ERROR, R_MAX_TRIES };
static const EnumDef result_enums[] = {{"Success", R_SUCCESS}, {"Failed", R_FAILED}, {"Error", R_ERROR}, {"MaxTries", R_MAX_TRIES}};
enum { E_START = 1, E_TRY_AUTH, E_INTERNAL };
static const EnumDef error_enums[] = {{"StartFailed", E_START}, {"TryAuthFailed", E_TRY_AUTH}, {"InternalError", E_INTERNAL}};

// ---- Wire -----------------------------------------------------------------
// Child → parent: Head + len bytes of text. Parent → child: uint32_t length + response.
enum { MSG_TEXT, MSG_EXIT };
enum { EXIT_OK, EXIT_START_FAILED, EXIT_AUTH_FAILED, EXIT_MAX_TRIES, EXIT_PAM_ERROR };
typedef struct { uint32_t len; uint8_t type, arg, pad[2]; } Head; // arg: message style or exit code
enum { IN_MAX = sizeof(Head) + AUTH_TEXT_MAX };

// ---- Child ----------------------------------------------------------------
enum { CHILD_FD = 3 };

static bool child_send(int type, int arg, const char* s, size_t n) {
	Head h = {(uint32_t) n, (uint8_t) type, (uint8_t) arg, {0}};
	struct iovec v[2] = {{&h, sizeof h}, {(void*) s, n}};
	for (int i = 0; i < 2;) {
		if (!v[i].iov_len) { i++; continue; }
		struct msghdr m = {.msg_iov = &v[i], .msg_iovlen = (size_t) (2 - i)};
		ssize_t r = sendmsg(CHILD_FD, &m, MSG_NOSIGNAL);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return false;
		for (size_t left = (size_t) r; left && i < 2;) {
			size_t k = MIN(left, v[i].iov_len);
			v[i].iov_base = (char*) v[i].iov_base + k;
			v[i].iov_len -= k;
			left -= k;
			if (!v[i].iov_len) i++;
		}
	}
	return true;
}
static bool child_recv(void* p, size_t n) {
	for (char* c = p; n;) {
		ssize_t r = recv(CHILD_FD, c, n, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return false;
		c += r;
		n -= (size_t) r;
	}
	return true;
}
static int child_conv(int n, const struct pam_message** msgs, struct pam_response** out, void* ud) {
	(void) ud;
	if (n < 1 || n > PAM_MAX_NUM_MSG || !msgs || !out) return PAM_CONV_ERR;
	struct pam_response* res = calloc((size_t) n, sizeof *res); // the module frees it
	if (!res) return PAM_BUF_ERR;
	for (int i = 0; i < n; i++) {
		int style = msgs[i]->msg_style;
		const char* s = msgs[i]->msg ? msgs[i]->msg : "";
		if (style < PAM_PROMPT_ECHO_OFF || style > PAM_TEXT_INFO) {
			for (int k = 0; k < i; k++)
				if (res[k].resp) auth_wipe(res[k].resp, strlen(res[k].resp));
			free(res);
			return PAM_CONV_ERR;
		}
		if (!child_send(MSG_TEXT, style, s, strnlen(s, AUTH_TEXT_MAX))) _exit(1);
		if (style != PAM_PROMPT_ECHO_OFF && style != PAM_PROMPT_ECHO_ON) continue;
		uint32_t len;
		if (!child_recv(&len, sizeof len) || len > AUTH_SECRET_MAX) _exit(1);
		if (!(res[i].resp = calloc(len + 1, 1)) || !child_recv(res[i].resp, len)) _exit(1);
	}
	*out = res;
	return PAM_SUCCESS;
}
static int child_auth(const char* lib, const char* dir, const char* config, const char* user) {
	void* so = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
	if (!so) return dprintf(2, "pam: cannot load libpam: %s\n", dlerror()), EXIT_START_FAILED;
	int (*start)(const char*, const char*, const struct pam_conv*, const char*, void**) = dlsym(so, "pam_start_confdir");
	int (*auth)(void*, int) = dlsym(so, "pam_authenticate");
	int (*end)(void*, int) = dlsym(so, "pam_end");
	const char* (*text)(void*, int) = dlsym(so, "pam_strerror");
	if (!start || !auth || !end || !text) return dprintf(2, "pam: libpam is too old\n"), EXIT_START_FAILED;
	struct pam_conv conv = {child_conv, NULL};
	void* h = NULL;
	int r = start(config, user, &conv, dir, &h);
	if (r != PAM_SUCCESS) return dprintf(2, "pam: cannot start the conversation: %.200s (%d)\n", text(h, r), r), EXIT_START_FAILED;
	r = auth(h, 0);
	int code = r == PAM_SUCCESS ? EXIT_OK : r == PAM_AUTH_ERR ? EXIT_AUTH_FAILED : r == PAM_MAXTRIES ? EXIT_MAX_TRIES : EXIT_PAM_ERROR;
	if (code == EXIT_PAM_ERROR) dprintf(2, "pam: error while authenticating: %.200s (%d)\n", text(h, r), r);
	end(h, r);
	return code;
}
[[noreturn]] static void child_main(int fd, pid_t parent, const char* dir, const char* config, const char* user) {
	for (int i = 1; i < NSIG; i++) signal(i, SIG_DFL);
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != parent) _exit(1);
	setrlimit(RLIMIT_CORE, &(struct rlimit) {1, 1}); // a crashing module must not dump the password; 0 would still feed a core_pattern pipe
	int s = fcntl(fd, F_DUPFD_CLOEXEC, CHILD_FD + 1), nul = open("/dev/null", O_RDWR | O_CLOEXEC);
	if (s < 0 || nul < 0 || dup2(nul, 0) < 0 || dup2(nul, 1) < 0 || dup3(s, CHILD_FD, O_CLOEXEC) < 0) _exit(1);
	if (close_range(CHILD_FD + 1, ~0U, 0) < 0)
		for (int i = CHILD_FD + 1, n = (int) sysconf(_SC_OPEN_MAX); i < n; i++) close(i);
	int code = child_auth(AUTH_PARAM(pam_lib, "libpam.so.0"), dir, config, user);
	// _exit: atexit handlers and destructors belong to the parent.
	_exit(child_send(MSG_EXIT, code, NULL, 0) ? 0 : 1);
}

// ---- PamContext -----------------------------------------------------------
enum { P_ACTIVE, P_CONFIG, P_DIR, P_USER, P_MESSAGE, P_IS_ERROR, P_REQUIRED, P_VISIBLE, P_NSLOTS };
typedef struct {
	QObj o;
	bool ready, target, running, awaiting; // awaiting: a prompt has not been answered yet
	unsigned gen;                          // changes with every conversation
	pid_t pid;                             // 0 once reaped
	int fd;
	FdSrc* src;
	char* in;
	size_t nin;
} Pam;

static void conv_stop(Pam* p) {
	if (!p->running) return;
	p->running = p->awaiting = false;
	p->gen++;
	loop_del_fd(p->src);
	close(p->fd);
	free(p->in);
	p->in = NULL;
	if (p->pid) {
		loop_unwatch_child(p->pid);
		kill(p->pid, SIGKILL);
		while (waitpid(p->pid, NULL, 0) < 0 && errno == EINTR);
		p->pid = 0;
	}
}
static void context_stop(Pam* p) {
	QObj* o = &p->o;
	if (!p->running) return;
	conv_stop(p);
	p->target = false;
	bool message = str_len(o->v[P_MESSAGE].s), error = o->v[P_IS_ERROR].b, required = o->v[P_REQUIRED].b;
	// All cleared before the first handler runs: it may start the next conversation.
	slot_store(o, P_MESSAGE, v_str(str_new("")));
	slot_store(o, P_IS_ERROR, v_bool(false));
	slot_store(o, P_REQUIRED, v_bool(false));
	auth_update(o, P_ACTIVE, v_bool(false));
	if (message && obj_alive(o)) slot_notify(o, P_MESSAGE);
	if (error && obj_alive(o)) slot_notify(o, P_IS_ERROR);
	if (required && obj_alive(o)) slot_notify(o, P_REQUIRED);
}
static void emit_int(QObj* o, const char* sig, int v) {
	JSValue a = JS_NewInt32(js, v);
	if (obj_alive(o)) emit_name(o, sig, 1, &a);
}
static void finish(Pam* p, int error, int result) {
	obj_ref(&p->o);
	context_stop(p);
	if (error) emit_int(&p->o, "error", error);
	emit_int(&p->o, "completed", result);
	obj_unref(&p->o);
}

static void on_exit_code(Pam* p, int code) {
	switch (code) {
	case EXIT_OK: return finish(p, 0, R_SUCCESS);
	case EXIT_AUTH_FAILED: return finish(p, 0, R_FAILED);
	case EXIT_MAX_TRIES: return finish(p, 0, R_MAX_TRIES);
	case EXIT_START_FAILED: return finish(p, E_START, R_ERROR);
	case EXIT_PAM_ERROR: return finish(p, E_TRY_AUTH, R_ERROR);
	default: return finish(p, E_INTERNAL, R_ERROR);
	}
}
static void on_text(Pam* p, int style, char* text) {
	QObj* o = &p->o;
	unsigned gen = p->gen;
	bool required = style == PAM_PROMPT_ECHO_OFF || style == PAM_PROMPT_ECHO_ON;
	p->awaiting = required;
#define STEP(...) if (obj_alive(o) && p->gen == gen) __VA_ARGS__
	STEP(auth_update_str(o, P_MESSAGE, text));
	STEP(auth_update(o, P_IS_ERROR, v_bool(style == PAM_ERROR_MSG)));
	STEP(auth_update(o, P_VISIBLE, v_bool(style != PAM_PROMPT_ECHO_OFF)));
	STEP(auth_update(o, P_REQUIRED, v_bool(required)));
	STEP(emit_name(o, "pamMessage", 0, NULL));
#undef STEP
	free(text);
}
// Handles the complete messages in the buffer. False: the conversation is over.
static bool handle_input(Pam* p) {
	unsigned gen = p->gen;
	while (p->nin >= sizeof(Head)) {
		Head h;
		memcpy(&h, p->in, sizeof h);
		bool ok = h.type == MSG_EXIT ? !h.len : h.type == MSG_TEXT && h.len <= AUTH_TEXT_MAX && h.arg >= PAM_PROMPT_ECHO_OFF && h.arg <= PAM_TEXT_INFO;
		if (!ok) {
			fail("Unexpected message from the pam subprocess.");
			return finish(p, E_INTERNAL, R_ERROR), false;
		}
		if (p->nin < sizeof h + h.len) return true;
		if (h.type == MSG_EXIT) return on_exit_code(p, h.arg), false;
		char* text = auth_text(p->in + sizeof h, h.len, AUTH_TEXT_MAX);
		p->nin -= sizeof h + h.len;
		memmove(p->in, p->in + sizeof h + h.len, p->nin);
		on_text(p, h.arg, text);
		if (!obj_alive(&p->o) || p->gen != gen) return false;
	}
	return true;
}
// 1: got data, 0: nothing to read, -1: the conversation is over.
static int read_some(Pam* p) {
	ssize_t r = recv(p->fd, p->in + p->nin, IN_MAX - p->nin, MSG_DONTWAIT);
	if (r > 0) {
		p->nin += (size_t) r;
		return handle_input(p) ? 1 : -1;
	}
	if (r < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
	fail("The pam subprocess ended without a result.");
	finish(p, E_INTERNAL, R_ERROR);
	return -1;
}
static void on_readable(void* ud, int fd, uint32_t ev) {
	(void) fd, (void) ev;
	Pam* p = ud;
	obj_ref(&p->o);
	read_some(p);
	obj_unref(&p->o);
}
static void on_child(void* ud, int status) {
	(void) status;
	Pam* p = ud;
	p->pid = 0;
	obj_ref(&p->o);
	int r;
	while ((r = read_some(p)) > 0);
	// No end of file although the child is gone: something it started holds the socket.
	if (!r) {
		fail("The pam subprocess ended without a result.");
		finish(p, E_INTERNAL, R_ERROR);
	}
	obj_unref(&p->o);
}

static char* find_user(const char* name) { // NULL + logged
	size_t n = 16 << 10;
	for (;; n *= 2) {
		char* buf = xmalloc(n);
		struct passwd pw, *res = NULL;
		int e = *name ? getpwnam_r(name, &pw, buf, n, &res) : getpwuid_r(getuid(), &pw, buf, n, &res);
		char* out = res ? xstrdup(res->pw_name) : NULL;
		free(buf);
		if (e == ERANGE && n < 1 << 20) continue;
		if (!out) fail("Cannot start PamContext: %s: %s", *name ? "user not found" : "cannot look up the current user", e ? strerror(e) : "no such user");
		return out;
	}
}
static void conv_start(Pam* p) {
	QObj* o = &p->o;
	if (!p->ready || p->running) return;
	const char *dir = str_c(o->v[P_DIR].s), *config = str_c(o->v[P_CONFIG].s);
	struct stat st;
	char *file = path_join(dir, config), *user = NULL;
	if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) fail("Cannot start PamContext because the config directory %s is not a directory.", dir);
	else if (stat(file, &st) < 0 || !S_ISREG(st.st_mode)) fail("Cannot start PamContext because the config file %s is not a file.", file);
	else user = find_user(str_c(o->v[P_USER].s));
	free(file);
	if (!user) {
		p->target = false;
		return;
	}
	int sv[2];
	pid_t parent = getpid(), pid = -1;
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0) {
		pid = fork();
		if (pid == 0) child_main(sv[1], parent, dir, config, user);
		close(sv[1]);
		if (pid < 0) close(sv[0]);
	}
	free(user);
	if (pid < 0) {
		fail("Failed to create the pam subprocess: %s", strerror(errno));
		p->target = false;
		return finish(p, E_INTERNAL, R_ERROR);
	}
	p->running = true;
	p->awaiting = false;
	p->gen++;
	p->pid = pid;
	p->fd = sv[0];
	p->in = xmalloc(IN_MAX);
	p->nin = 0;
	set_nonblock(p->fd);
	p->src = loop_add_fd(p->fd, EPOLLIN, on_readable, p);
	loop_watch_child(pid, on_child, p); // no time limit: fingerprint readers and security keys wait silently
	auth_update(o, P_ACTIVE, v_bool(true));
}
static void set_target(Pam* p, bool on) {
	if (on == p->target) return;
	p->target = on;
	obj_ref(&p->o);
	if (on) conv_start(p);
	else context_stop(p);
	obj_unref(&p->o);
}

static bool set_active(QObj* o, int slot, const Val* v) {
	(void) slot;
	set_target((Pam*) o, v->b);
	return true;
}
static bool set_text(QObj* o, int slot, const Val* v) {
	if (val_eq(&o->v[slot], v)) return true;
	if (((Pam*) o)->running) return fail("Cannot set %s on PamContext while it is active.", o->type->props[slot].name), true;
	if (slot == P_DIR) { // arrives as a URL resolved against the document
		char* path = url_to_path(str_c(v->s));
		Val d = {.s = str_new(path ? path : str_c(v->s)), .t = T_URL};
		free(path);
		auth_update(o, slot, d);
	} else auth_update(o, slot, val_dup(*v));
	return true;
}
static JSValue m_start(QObj* o, int argc, JSValueConst* argv) {
	(void) argc, (void) argv;
	set_target((Pam*) o, true);
	return JS_NewBool(js, obj_alive(o) && ((Pam*) o)->running);
}
static JSValue m_abort(QObj* o, int argc, JSValueConst* argv) {
	(void) argc, (void) argv;
	set_target((Pam*) o, false);
	return JS_UNDEFINED;
}
static JSValue m_respond(QObj* o, int argc, JSValueConst* argv) {
	Pam* p = (Pam*) o;
	// One answer per prompt: a second one would silently answer the next prompt.
	if (!p->running || !p->awaiting) {
		warn("PamContext response was ignored as this context does not require one.");
		return JS_UNDEFINED;
	}
	size_t n = 0;
	unsigned gen = p->gen;
	char* s = auth_secret(ARG(0), &n);
	if (p->gen != gen || !p->awaiting) { // converting the argument may have run script
		auth_wipe(s, n);
		warn("PamContext response was ignored as this context does not require one.");
		return JS_UNDEFINED;
	}
	bool ok = false;
	if (s) {
		uint32_t len = (uint32_t) n;
		struct iovec v[2] = {{&len, sizeof len}, {s, n}};
		struct msghdr m = {.msg_iov = v, .msg_iovlen = 2};
		ok = sendmsg(p->fd, &m, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t) (sizeof len + n);
		auth_wipe(s, n);
	}
	if (ok) p->awaiting = false;
	else {
		fail("Failed to send the response to the pam subprocess.");
		finish(p, E_INTERNAL, R_ERROR);
	}
	return JS_UNDEFINED;
}

static void pam_init(QObj* o) {
	loop_no_core();
	slot_store(o, P_DIR, (Val) {.s = str_new("/etc/pam.d"), .t = T_URL});
}
static void pam_complete(QObj* o) {
	Pam* p = (Pam*) o;
	p->ready = true;
	obj_ref(o);
	if (p->target) conv_start(p);
	obj_unref(o);
}
static void pam_destroy(QObj* o) { conv_stop((Pam*) o); }

static const PropDef pam_props[] = {
	{P_ACTIVE, "active", T_BOOL, .set = set_active},
	{P_CONFIG, "config", T_STR, .sdef = "login", .set = set_text},
	{P_DIR, "configDirectory", T_URL, .set = set_text},
	{P_USER, "user", T_STR, .set = set_text},
	{P_MESSAGE, "message", T_STR, PF_RO},
	{P_IS_ERROR, "messageIsError", T_BOOL, PF_RO},
	{P_REQUIRED, "responseRequired", T_BOOL, PF_RO},
	{P_VISIBLE, "responseVisible", T_BOOL, PF_RO},
};
static const SigDef pam_sigs[] = {{"completed", "result"}, {"error", "error"}, {"pamMessage", NULL}};
static const MethodDef pam_methods[] = {{"start", m_start, 0}, {"abort", m_abort, 0}, {"respond", m_respond, 1}};
static TypeDef t_pam = {
	.name = "PamContext", .module = MODULE, .size = sizeof(Pam), .nslots = P_NSLOTS,
	PROPS(pam_props), SIGS(pam_sigs), METHODS(pam_methods), .init = pam_init, .complete = pam_complete, .destroy = pam_destroy
};

// ---- Enums ----------------------------------------------------------------
static JSValue result_str(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	double v = js_num(ARG(0));
	return js_str(v == R_SUCCESS ? "Success" : v == R_FAILED ? "Failed" : v == R_ERROR ? "Error occurred while authenticating"
	              : v == R_MAX_TRIES ? "The authentication method has no more attempts available" : "Invalid result");
}
static JSValue error_str(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	double v = js_num(ARG(0));
	return js_str(v == E_START ? "Failed to start the PAM session" : v == E_TRY_AUTH ? "Failed to try authenticating"
	              : v == E_INTERNAL ? "Internal error occurred" : "Invalid error");
}
static const MethodDef result_methods[] = {{"toString", result_str, 1}}, error_methods[] = {{"toString", error_str, 1}};
static TypeDef t_result = {.name = "PamResult", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(result_enums), METHODS(result_methods)};
static TypeDef t_error = {.name = "PamError", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(error_enums), METHODS(error_methods)};

void reg_pam(void) {
	type_register(&t_pam);
	type_register(&t_result);
	type_register(&t_error);
}
