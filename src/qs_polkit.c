// qs_polkit: Quickshell.Services.Polkit, an authentication agent for the session.
//
// One static backend talks to the Authority on the system bus and shows one request at a time to the
// PolkitAgent object that holds it. The password goes to polkit's own helper, which runs PAM as root and
// reports the result to the Authority by itself: nothing here decides whether access is granted.
#include "auth.h"
#include "dbus.h"
#include "loop.h"
#include "shared.h"
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <systemd/sd-login.h>

#define MODULE "Quickshell.Services.Polkit"
#define PK "org.freedesktop.PolicyKit1"
#define PK_PATH "/org/freedesktop/PolicyKit1/Authority"
#define PK_IFACE PK ".Authority"
#define PK_ERR PK ".Error."
#define DEFAULT_PATH "/org/quickshell/PolkitAgent"
#define HELPER_SOCKET "/run/polkit/agent-helper.socket"

enum { MAX_QUEUE = 32, MAX_IDENTITIES = 64, MAX_COOKIE = 2048, MAX_LINE = 4 * AUTH_TEXT_MAX, MAX_QUICK = 3, QUICK_MS = 5000 };

typedef struct { uint32_t id; bool group; } Ident;
typedef struct Req {
	struct Req* next;
	sd_bus_message* call; // answered when the request ends
	char *action, *message, *icon, *cookie;
	Ident ids[MAX_IDENTITIES]; int nids;
} Req;

enum { I_ID, I_STRING, I_DISPLAY, I_GROUP, I_NSLOTS };
typedef struct { QObj o; bool group; char* user; } Identity; // user: login name, NULL when there is none

enum {
	F_MESSAGE, F_ICON, F_ACTION, F_COOKIE, F_IDENTITIES, F_SELECTED, F_REQUIRED, F_PROMPT, F_VISIBLE, F_EXTRA, F_EXTRA_ERROR,
	F_COMPLETED, F_SUCCESSFUL, F_CANCELLED, F_FAILED, F_NSLOTS
};
typedef struct {
	QObj o;
	Req* req;   // NULL once answered
	char* user; // who the helper authenticates
	bool done;
} Flow;

enum { A_PATH, A_REGISTERED, A_ACTIVE, A_FLOW, A_NSLOTS };

static TypeDef t_identity, t_flow, t_agent;

static struct {
	QObj* agent; // the PolkitAgent in charge, borrowed
	sd_bus* bus;
	sd_bus_slot* slot;
	BusWatch* watch;
	char *path, *session, *owner; // owner: unique name of the Authority, NULL when it is not running
	bool asked, announced, registered;
	unsigned epoch; // changes with every setup and teardown
	Req* queue; int nqueue;
	Flow* flow;
} b;

static struct {
	int in, out; // the same descriptor for the socket; valid while src is set
	FdSrc* src;
	pid_t pid;
	Buf buf;
	bool sent;    // a response went out
	int quick;    // failures in a row that came at once
	double since;
	unsigned gen; // changes whenever a session starts or ends
} h;

// ---- Helpers ----------------------------------------------------------------
typedef struct { int slot; Val v; } Put;
// Stores everything first, so that a handler of the first change already sees the others.
static void put(QObj* o, Put* p, int n) {
	bool changed[8] = {0};
	for (int i = 0; i < n; i++) {
		if (obj_alive(o) && !val_eq(&o->v[p[i].slot], &p[i].v)) slot_store(o, p[i].slot, p[i].v), changed[i] = true;
		else if (p[i].v.t != T_OBJ) val_free(&p[i].v); // objects are borrowed
	}
	if (!obj_alive(o)) return;
	obj_ref(o);
	for (int i = 0; i < n; i++)
		if (changed[i] && obj_alive(o)) slot_notify(o, p[i].slot);
	obj_unref(o);
}
#define PUT(o, ...) put(o, (Put[]) {__VA_ARGS__}, (int) (sizeof((Put[]) {__VA_ARGS__}) / sizeof(Put)))

static void signal0(QObj* o, const char* name) {
	if (obj_alive(o)) emit_name(o, name, 0, NULL);
}

static void req_answer(Req* r, const char* error) { // NULL: authenticated
	if (!r || !r->call) return;
	bus_system(); // outside a bus callback this gets the reply sent
	if (error) sd_bus_reply_method_errorf(r->call, error, "%s", !strcmp(error, PK_ERR "Cancelled") ? "Authentication was cancelled" : "Authentication failed");
	else sd_bus_reply_method_return(r->call, "");
	sd_bus_message_unref(r->call);
	r->call = NULL;
}
static void req_free(Req* r) {
	if (!r) return;
	if (r->call) sd_bus_message_unref(r->call);
	free(r->action);
	free(r->message);
	free(r->icon);
	if (r->cookie) auth_wipe(r->cookie, strlen(r->cookie));
	free(r);
}
static void queue_cancel(void) {
	Req* r = b.queue;
	b.queue = NULL;
	b.nqueue = 0;
	while (r) {
		Req* next = r->next;
		req_answer(r, PK_ERR "Cancelled");
		req_free(r);
		r = next;
	}
}

static void agent_show(void) {
	PUT(b.agent, {A_FLOW, v_obj(b.flow ? &b.flow->o : NULL)}, {A_ACTIVE, v_bool(b.flow != NULL)});
}

// ---- Helper process ---------------------------------------------------------
static void advance(void* ud);
static void flow_end(Flow* f, const char* error, bool by_authority);
static void session_start(void* ud);
static void session_lost(void* ud);

static void session_stop(bool interrupt) {
	h.gen++;
	loop_defer_cancel(session_start, &h);
	loop_defer_cancel(session_lost, &h);
	if (h.src) {
		loop_del_fd(h.src);
		h.src = NULL;
		close(h.out);
		if (h.in != h.out) close(h.in);
	}
	if (h.pid > 0) {
		loop_unwatch_child(h.pid); // the loop still reaps it: never wait for a setuid program here
		if (interrupt) kill(h.pid, SIGTERM);
		h.pid = 0;
	}
	buf_free(&h.buf);
	h.buf = (Buf) {0};
}

static void session_failed(bool interrupt) {
	Flow* f = b.flow;
	h.quick = !h.sent && now_ms() - h.since < QUICK_MS ? h.quick + 1 : 0;
	session_stop(interrupt);
	if (!f || f->done) return;
	unsigned g = h.gen;
	obj_ref(&f->o);
	PUT(&f->o, {F_REQUIRED, v_bool(false)}, {F_FAILED, v_bool(true)});
	if (h.gen == g) signal0(&f->o, "authenticationFailed");
	// A handler may have cancelled the request or chosen another identity.
	if (h.gen == g && b.flow == f && !f->done) {
		if (h.quick >= MAX_QUICK) {
			warn("Polkit: the authentication helper keeps failing, giving up on this request.");
			flow_end(f, PK_ERR "Failed", false);
		} else loop_defer(session_start, &h);
	}
	obj_unref(&f->o);
}
static void session_lost(void* ud) {
	(void) ud;
	session_failed(true);
}

// False when the helper does not take the data. If it is gone, what it wrote before still counts.
static bool session_write(const char* s, size_t n) {
	ssize_t k;
	do k = write(h.in, s, n);
	while (k < 0 && errno == EINTR);
	return k == (ssize_t) n || (k < 0 && (errno == EPIPE || errno == ECONNRESET));
}

// Text as g_strescape leaves it.
static char* unescape(const char* s, size_t n) {
	char* d = xmalloc(n + 1);
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] != '\\' || i + 1 == n) { d[k++] = s[i]; continue; }
		char c = s[++i];
		if (c >= '0' && c <= '7') {
			int v = c - '0';
			for (int j = 0; j < 2 && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '7'; j++) v = v * 8 + (s[++i] - '0');
			d[k++] = (char) v;
			continue;
		}
		static const char from[] = "bfnrtv", to[] = "\b\f\n\r\t\v";
		const char* p = memchr(from, c, sizeof from - 1);
		d[k++] = p ? to[p - from] : c;
	}
	char* t = auth_text(d, k, AUTH_TEXT_MAX);
	free(d);
	return t;
}

static void on_line(const char* s, size_t n) {
	static const char* const words[] = {"PAM_PROMPT_ECHO_OFF", "PAM_PROMPT_ECHO_ON", "PAM_ERROR_MSG", "PAM_TEXT_INFO"};
	Flow* f = b.flow;
	if (n == 7 && !memcmp(s, "SUCCESS", 7)) {
		session_stop(false);
		return flow_end(f, NULL, false);
	}
	if (n == 7 && !memcmp(s, "FAILURE", 7)) return session_failed(false);
	for (int i = 0; i < LEN(words); i++) {
		size_t k = strlen(words[i]);
		if (n < k || memcmp(s, words[i], k) || (n > k && s[k] != ' ')) continue;
		char* t = n > k ? unescape(s + k + 1, n - k - 1) : xstrdup("");
		if (i < 2) PUT(&f->o, {F_REQUIRED, v_bool(true)}, {F_PROMPT, v_str(str_new(t))}, {F_VISIBLE, v_bool(i == 1)});
		else PUT(&f->o, {F_EXTRA, v_str(str_new(t))}, {F_EXTRA_ERROR, v_bool(i == 2)});
		free(t);
		return;
	}
	warn("Polkit: the authentication helper sent something unexpected.");
	session_failed(true);
}

// Handles what the helper wrote. The session may be over afterwards.
static void session_read(void) {
	unsigned g = h.gen;
	for (int round = 0; round < 32; round++) {
		char t[4096];
		ssize_t n = read(h.out, t, sizeof t);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EAGAIN) return;
		if (n <= 0) return session_failed(true);
		buf_add(&h.buf, t, (size_t) n);
		size_t at = 0;
		for (char* nl; (nl = memchr(h.buf.d + at, '\n', h.buf.n - at));) {
			size_t end = (size_t) (nl - h.buf.d);
			on_line(h.buf.d + at, end - at);
			if (h.gen != g) return;
			at = end + 1;
		}
		h.buf.n -= at;
		memmove(h.buf.d, h.buf.d + at, h.buf.n);
		if (h.buf.n > MAX_LINE) {
			warn("Polkit: the authentication helper sent an overlong line.");
			return session_failed(true);
		}
	}
}
static void on_out(void* ud, int fd, uint32_t events) {
	(void) ud, (void) fd, (void) events;
	session_read();
}
static void on_exit_(void* ud, int status) {
	(void) ud, (void) status;
	h.pid = 0;
	unsigned g = h.gen;
	session_read(); // the verdict may still be in the pipe
	if (h.gen == g) session_failed(false);
}

static int helper_connect(const char* path) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	if (!path || !*path || strlen(path) >= sizeof a.sun_path) return -1;
	strcpy(a.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd >= 0 && connect(fd, (struct sockaddr*) &a, sizeof a) < 0) close(fd), fd = -1;
	return fd;
}
static const char* helper_program(void) {
	static const char* const paths[] = {
		"/usr/lib/polkit-1/polkit-agent-helper-1", "/usr/libexec/polkit-agent-helper-1", "/usr/lib/policykit-1/polkit-agent-helper-1",
		"/run/wrappers/bin/polkit-agent-helper-1"};
	for (int i = 0; i < LEN(paths); i++)
		if (!access(paths[i], X_OK)) return paths[i];
	return paths[0];
}
static void session_start(void* ud) {
	(void) ud;
	Flow* f = b.flow;
	session_stop(true);
	if (!f || f->done) return;
	h.since = now_ms();
	h.sent = false;
	Buf hello = {0};
	int fd = helper_connect(AUTH_PARAM(helper_socket, HELPER_SOCKET));
	if (fd >= 0) {
		h.in = h.out = fd;
		buf_printf(&hello, "%s\n", f->user);
	} else {
		const char* argv[] = {AUTH_PARAM(helper_bin, helper_program()), f->user, NULL};
		pid_t pid = spawn(&(SpawnOpts) {.argv = argv, .in = &h.in, .out = &h.out});
		if (pid < 0) {
			warn("Polkit: cannot start %s: %s", argv[0], strerror(-pid));
			loop_defer(session_lost, &h);
			return;
		}
		h.pid = pid;
		set_nonblock(h.in);
		set_nonblock(h.out);
		loop_watch_child(pid, on_exit_, NULL);
	}
	h.src = loop_add_fd(h.out, EPOLLIN, on_out, NULL);
	buf_printf(&hello, "%s\n", f->req->cookie);
	if (!session_write(hello.d, hello.n)) loop_defer(session_lost, &h);
	explicit_bzero(hello.d, hello.n);
	buf_free(&hello);
}

// ---- Requests ---------------------------------------------------------------
// Answers and closes the current request. error NULL: authenticated.
static void flow_end(Flow* f, const char* error, bool by_authority) {
	if (!f || f->done) return;
	f->done = true;
	session_stop(true);
	bool cancelled = error && !strcmp(error, PK_ERR "Cancelled");
	req_answer(f->req, error);
	req_free(f->req);
	f->req = NULL;
	obj_ref(&f->o);
	PUT(&f->o, {F_REQUIRED, v_bool(false)}, {F_COMPLETED, v_bool(true)}, {F_SUCCESSFUL, v_bool(!error)}, {F_CANCELLED, v_bool(cancelled)});
	if (!error) signal0(&f->o, "authenticationSucceeded");
	else if (by_authority) signal0(&f->o, "authenticationRequestCancelled");
	if (b.flow == f) {
		b.flow = NULL;
		agent_show();
		if (obj_alive(&f->o)) retain_destroy(&f->o);
	}
	obj_unref(&f->o);
	loop_defer(advance, &b);
}

static Identity* identity_new(QObj* parent, Ident id) {
	Identity* o = (Identity*) obj_new(&t_identity, parent);
	char buf[16 << 10], num[16];
	const char *name = NULL, *full = NULL;
	struct passwd pw, *u = NULL;
	struct group gr, *g = NULL;
	o->group = id.group;
	if (id.group) {
		if (!getgrgid_r(id.id, &gr, buf, sizeof buf, &g) && g) name = g->gr_name;
	} else if (!getpwuid_r(id.id, &pw, buf, sizeof buf, &u) && u) {
		name = u->pw_name;
		o->user = xstrdup(name);
		if (u->pw_gecos) u->pw_gecos[strcspn(u->pw_gecos, ",")] = 0, full = u->pw_gecos;
	}
	snprintf(num, sizeof num, "%u", id.id);
	if (!name) name = num;
	slot_store(&o->o, I_ID, v_real(id.id));
	slot_store(&o->o, I_STRING, v_str(str_new(name)));
	slot_store(&o->o, I_DISPLAY, v_str(str_new(full && *full ? full : name)));
	slot_store(&o->o, I_GROUP, v_bool(id.group));
	return o;
}
static void identity_destroy(QObj* o) { free(((Identity*) o)->user); }

// Shows the next request, if none is shown.
static void advance(void* ud) {
	(void) ud;
	while (!b.flow && b.queue && obj_alive(b.agent)) {
		Req* r = b.queue;
		b.queue = r->next;
		b.nqueue--;
		r->next = NULL;
		Flow* f = (Flow*) obj_new(&t_flow, NULL);
		Identity* first = NULL;
		for (int i = 0; i < r->nids; i++) {
			Identity* id = identity_new(&f->o, r->ids[i]);
			list_append(&f->o, F_IDENTITIES, &id->o);
			if (!first && id->user) first = id;
		}
		if (!first) {
			warn("Polkit: request without a user to authenticate as, cancelled.");
			req_answer(r, PK_ERR "Cancelled");
			req_free(r);
			obj_destroy(&f->o);
			continue;
		}
		f->req = r;
		f->user = xstrdup(first->user);
		slot_store(&f->o, F_MESSAGE, v_str(str_new(r->message)));
		slot_store(&f->o, F_ICON, v_str(str_new(r->icon)));
		slot_store(&f->o, F_ACTION, v_str(str_new(r->action)));
		slot_store(&f->o, F_COOKIE, v_str(str_new(r->cookie)));
		slot_store(&f->o, F_SELECTED, v_obj(&first->o));
		h.quick = 0;
		b.flow = f;
		loop_defer(session_start, &h);
		agent_show();
		if (b.flow == f && !f->done) signal0(b.agent, "authenticationRequestStarted");
	}
}

static JSValue m_submit(QObj* o, int argc, JSValueConst* argv) {
	Flow* f = (Flow*) o;
	if (b.flow != f || f->done || !h.src || !o->v[F_REQUIRED].b) {
		warn("AuthFlow.submit: no response is required now.");
		return JS_UNDEFINED;
	}
	size_t n = 0;
	unsigned gen = h.gen;
	char* s = auth_secret(ARG(0), &n);
	if (h.gen != gen || !o->v[F_REQUIRED].b) { // converting the argument may have run script
		auth_wipe(s, n);
		warn("AuthFlow.submit: no response is required now.");
		return JS_UNDEFINED;
	}
	if (!s || n > PIPE_BUF - 1 || memchr(s, '\n', n) || memchr(s, 0, n)) {
		warn("AuthFlow.submit: the response is too long or has a line break or a NUL character in it.");
		auth_wipe(s, s ? n + 1 : 0);
		return JS_UNDEFINED;
	}
	s[n] = '\n';
	bool ok = session_write(s, n + 1);
	auth_wipe(s, n + 1);
	h.sent = true;
	if (!ok) loop_defer(session_lost, &h);
	PUT(o, {F_REQUIRED, v_bool(false)}, {F_PROMPT, v_str(str_new(""))}, {F_VISIBLE, v_bool(false)});
	return JS_UNDEFINED;
}
static JSValue m_cancel(QObj* o, int argc, JSValueConst* argv) {
	(void) argc, (void) argv;
	if (b.flow == (Flow*) o) flow_end((Flow*) o, PK_ERR "Cancelled", false);
	return JS_UNDEFINED;
}
static bool selected_set(QObj* o, int slot, const Val* v) {
	Flow* f = (Flow*) o;
	Identity* id = v ? (Identity*) v->o : NULL;
	if (!id || !obj_alive(&id->o) || !obj_isa(&id->o, &t_identity) || id->o.parent != o) {
		warn("AuthFlow.selectedIdentity: not one of the identities of this request.");
		return true;
	}
	if (o->v[slot].o == &id->o) return true;
	if (!id->user) {
		warn("AuthFlow.selectedIdentity: %s", id->group ? "cannot authenticate as a group." : "this user does not exist.");
		return true;
	}
	free(f->user);
	f->user = xstrdup(id->user);
	bool live = b.flow == f && !f->done;
	if (live) {
		h.quick = 0;
		session_stop(true);
		loop_defer(session_start, &h);
	}
	if (live) PUT(o, {slot, v_obj(&id->o)}, {F_REQUIRED, v_bool(false)});
	else PUT(o, {slot, v_obj(&id->o)});
	return true;
}
static void flow_destroy(QObj* o) {
	Flow* f = (Flow*) o;
	if (b.flow == f) { // destroyed from QML: the same as cancelling
		f->done = true;
		session_stop(true);
		req_answer(f->req, PK_ERR "Cancelled");
		b.flow = NULL;
		agent_show();
		loop_defer(advance, &b);
	}
	req_free(f->req);
	f->req = NULL;
	free(f->user);
	f->user = NULL;
}

// ---- Authority --------------------------------------------------------------
static bool from_authority(sd_bus_message* m) {
	const char* s = sd_bus_message_get_sender(m);
	return b.owner && s && !strcmp(s, b.owner);
}

static int read_identities(sd_bus_message* m, Req* r) {
	int e = sd_bus_message_enter_container(m, 'a', "(sa{sv})");
	while (e >= 0 && (e = sd_bus_message_enter_container(m, 'r', "sa{sv}")) > 0) {
		const char *kind, *key, *type;
		if ((e = sd_bus_message_read(m, "s", &kind)) < 0) return e;
		bool group = !strcmp(kind, "unix-group"), known = group || !strcmp(kind, "unix-user"), found = false;
		uint32_t id = 0;
		if ((e = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return e;
		while ((e = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			if ((e = sd_bus_message_read(m, "s", &key)) < 0) return e;
			if ((e = sd_bus_message_peek_type(m, NULL, &type)) < 0) return e;
			if (known && !strcmp(key, group ? "gid" : "uid") && !strcmp(type, "u")) {
				if ((e = sd_bus_message_read(m, "v", "u", &id)) < 0) return e;
				found = true;
			} else if ((e = sd_bus_message_skip(m, "v")) < 0) return e;
			if ((e = sd_bus_message_exit_container(m)) < 0) return e;
		}
		if (e < 0 || (e = sd_bus_message_exit_container(m)) < 0 || (e = sd_bus_message_exit_container(m)) < 0) return e;
		for (int i = 0; i < r->nids; i++)
			if (r->ids[i].id == id && r->ids[i].group == group) found = false;
		if (found && r->nids < MAX_IDENTITIES) r->ids[r->nids++] = (Ident) {id, group};
	}
	return e < 0 ? e : sd_bus_message_exit_container(m);
}

static char* text(const char* s) { return auth_text(s, strlen(s), AUTH_TEXT_MAX); }

static int on_begin(sd_bus_message* m, void* ud, sd_bus_error* error) {
	(void) ud;
	if (!from_authority(m)) return sd_bus_error_set(error, PK_ERR "NotAuthorized", "Only the polkit authority can do this");
	const char *action, *message, *icon, *cookie;
	int e = sd_bus_message_read(m, "sss", &action, &message, &icon);
	if (e < 0 || (e = sd_bus_message_skip(m, "a{ss}")) < 0 || (e = sd_bus_message_read(m, "s", &cookie)) < 0) return e;
	if (!*cookie || strlen(cookie) > MAX_COOKIE || strchr(cookie, '\n')) return sd_bus_error_set(error, PK_ERR "Failed", "Invalid cookie");
	bool dup = b.flow && b.flow->req && !strcmp(b.flow->req->cookie, cookie);
	for (Req* q = b.queue; q; q = q->next) dup |= !strcmp(q->cookie, cookie);
	if (dup) return sd_bus_error_set(error, PK_ERR "Failed", "This request is already pending");
	if (b.nqueue >= MAX_QUEUE) return sd_bus_error_set(error, PK_ERR "Failed", "Too many pending requests");
	Req* r = xcalloc(1, sizeof *r);
	if ((e = read_identities(m, r)) < 0) {
		req_free(r);
		return e;
	}
	r->action = text(action);
	r->message = text(message);
	r->icon = text(icon);
	r->cookie = xstrdup(cookie);
	r->call = sd_bus_message_ref(m);
	Req** at = &b.queue;
	while (*at) at = &(*at)->next;
	*at = r;
	b.nqueue++;
	loop_defer(advance, &b);
	return 1;
}

static int on_cancel(sd_bus_message* m, void* ud, sd_bus_error* error) {
	(void) ud;
	if (!from_authority(m)) return sd_bus_error_set(error, PK_ERR "NotAuthorized", "Only the polkit authority can do this");
	const char* cookie;
	int e = sd_bus_message_read(m, "s", &cookie);
	if (e < 0) return e;
	if (b.flow && b.flow->req && !strcmp(b.flow->req->cookie, cookie)) {
		sd_bus_reply_method_return(m, "");
		flow_end(b.flow, PK_ERR "Cancelled", true);
		return 1;
	}
	for (Req** at = &b.queue; *at; at = &(*at)->next) {
		Req* r = *at;
		if (strcmp(r->cookie, cookie)) continue;
		*at = r->next;
		b.nqueue--;
		req_answer(r, PK_ERR "Cancelled");
		req_free(r);
		return sd_bus_reply_method_return(m, "");
	}
	return sd_bus_error_set(error, PK_ERR "Failed", "No such request");
}

static const sd_bus_vtable agent_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("BeginAuthentication", "sssa{ss}sa(sa{sv})", "", on_begin, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("CancelAuthentication", "s", "", on_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};

static void set_registered(bool on) {
	b.registered = on;
	PUT(b.agent, {A_REGISTERED, v_bool(on)});
}
static void on_registered(void* ud, sd_bus_message* m, const char* error) {
	(void) ud, (void) m;
	if (error) {
		b.announced = false;
		warn("Polkit: cannot register the authentication agent: %s", error);
		return;
	}
	set_registered(true);
}
static void on_ignored(void* ud, sd_bus_message* m, const char* error) { (void) ud, (void) m, (void) error; }

static void on_owner(void* ud, const char* owner) {
	(void) ud;
	if (b.owner && !strcmp(b.owner, owner)) return;
	bool first = !b.asked;
	b.asked = true;
	if (b.owner) {
		char* next = xstrdup(owner); // the handlers below may drop the watch the string belongs to
		unsigned epoch = b.epoch;
		free(b.owner);
		b.owner = NULL;
		b.announced = false;
		bus_cancel(&b);
		queue_cancel();
		if (b.flow) flow_end(b.flow, PK_ERR "Cancelled", true);
		if (b.epoch == epoch) set_registered(false);
		if (b.epoch == epoch && *next) on_owner(NULL, next);
		free(next);
		return;
	}
	if (!*owner) {
		if (first) bus_call(b.bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "StartServiceByName", on_ignored, NULL, "su", PK, 0u);
		return;
	}
	b.owner = xstrdup(owner);
	const char* lang = getenv("LANG");
	b.announced = true;
	bus_call(b.bus, b.owner, PK_PATH, PK_IFACE, "RegisterAuthenticationAgent", on_registered, &b, "(sa{sv})ss",
		"unix-session", 1, "session-id", "s", b.session, lang && *lang ? lang : "en_US.UTF-8", b.path);
}

static char* find_session(void) {
	const char* fixed = AUTH_PARAM(session, NULL);
	if (fixed) return xstrdup(fixed);
	char* s = NULL;
	if (sd_pid_get_session(0, &s) < 0 && sd_uid_get_display(getuid(), &s) < 0) return NULL;
	return s;
}

static void setup(QObj* agent, const char* path) {
	loop_no_core();
	b.epoch++;
	b.agent = agent;
	b.path = xstrdup(path);
	b.asked = false;
	if (!(b.bus = bus_system())) return;
	if (!(b.session = find_session())) {
		warn("Polkit: not in a login session, the authentication agent is not registered.");
		return;
	}
	int e = sd_bus_add_object_vtable(b.bus, &b.slot, path, PK ".AuthenticationAgent", agent_vtable, NULL);
	if (e < 0) {
		warn("Polkit: cannot serve %s: %s", path, strerror(-e));
		return;
	}
	b.watch = bus_watch_name(b.bus, PK, on_owner, NULL);
}
// Everything but the current flow goes first: closing that runs handlers.
static void teardown(void) {
	b.epoch++;
	b.agent = NULL;
	loop_defer_cancel(advance, &b);
	session_stop(true);
	queue_cancel();
	if (b.flow) req_answer(b.flow->req, PK_ERR "Cancelled");
	bus_cancel(&b);
	if (b.owner && b.announced)
		bus_call(b.bus, b.owner, PK_PATH, PK_IFACE, "UnregisterAuthenticationAgent", on_ignored, NULL, "(sa{sv})s",
			"unix-session", 1, "session-id", "s", b.session, b.path);
	if (b.slot) sd_bus_slot_unref(b.slot);
	b.slot = NULL;
	bus_unwatch(b.watch);
	b.watch = NULL;
	free(b.path);
	free(b.session);
	free(b.owner);
	b.path = b.session = b.owner = NULL;
	b.announced = b.registered = false;
	if (b.flow) flow_end(b.flow, PK_ERR "Cancelled", false);
}

// ---- PolkitAgent ------------------------------------------------------------
static QObj* top(QObj* o) {
	while (o->parent) o = o->parent;
	return o;
}
static bool path_set(QObj* o, int slot, const Val* v) {
	const char *old = str_c(o->v[slot].s), *now = str_c(v->s);
	if (!strcmp(old, now)) return true;
	if (*old) warn("PolkitAgent: cannot change path after it has been set.");
	else slot_store(o, slot, v_str(str_ref(v->s)));
	return true;
}
static void announce(void* o) { // a new tree took over with a request already open
	if (b.agent == o && b.flow && !b.flow->done) signal0(o, "authenticationRequestStarted");
}
static void agent_complete(QObj* o) {
	if (!*str_c(o->v[A_PATH].s)) slot_store(o, A_PATH, v_str(str_new(DEFAULT_PATH)));
	const char* path = str_c(o->v[A_PATH].s);
	QObj* old = b.agent;
	if (old && top(old) == top(o)) {
		warn("PolkitAgent: only one agent can be active, this one is ignored.");
		return;
	}
	if (!sd_bus_object_path_is_valid(path)) {
		warn("PolkitAgent: %s is not a valid path.", path);
		return;
	}
	if (old && !strcmp(b.path, path)) { // reload: the open requests stay
		b.agent = o;
		PUT(old, {A_FLOW, v_obj(NULL)}, {A_ACTIVE, v_bool(false)}, {A_REGISTERED, v_bool(false)});
		if (b.agent != o) return;
		PUT(o, {A_FLOW, v_obj(b.flow ? &b.flow->o : NULL)}, {A_ACTIVE, v_bool(b.flow != NULL)}, {A_REGISTERED, v_bool(b.registered)});
		if (b.flow) loop_defer(announce, o);
		return;
	}
	if (old) {
		teardown();
		PUT(old, {A_FLOW, v_obj(NULL)}, {A_ACTIVE, v_bool(false)}, {A_REGISTERED, v_bool(false)});
		if (!obj_alive(o) || b.agent) return;
	}
	setup(o, path);
}
static void agent_destroy(QObj* o) {
	loop_defer_cancel(announce, o);
	if (b.agent == o) teardown();
}

static const PropDef identity_props[] = {
	{I_ID, "id", T_REAL, PF_RO}, {I_STRING, "string", T_STR, PF_RO}, {I_DISPLAY, "displayName", T_STR, PF_RO}, {I_GROUP, "isGroup", T_BOOL, PF_RO}};
static TypeDef t_identity = {
	.name = "Identity", .fl = TF_UNCREATABLE, .size = sizeof(Identity), .nslots = I_NSLOTS, PROPS(identity_props), .destroy = identity_destroy
};

static const PropDef flow_props[] = {
	{F_MESSAGE, "message", T_STR, PF_RO},
	{F_ICON, "iconName", T_STR, PF_RO},
	{F_ACTION, "actionId", T_STR, PF_RO},
	{F_COOKIE, "cookie", T_STR, PF_RO},
	{F_IDENTITIES, "identities", T_LIST, PF_RO},
	{F_SELECTED, "selectedIdentity", T_OBJ, .set = selected_set},
	{F_REQUIRED, "isResponseRequired", T_BOOL, PF_RO},
	{F_PROMPT, "inputPrompt", T_STR, PF_RO},
	{F_VISIBLE, "responseVisible", T_BOOL, PF_RO},
	{F_EXTRA, "supplementaryMessage", T_STR, PF_RO},
	{F_EXTRA_ERROR, "supplementaryIsError", T_BOOL, PF_RO},
	{F_COMPLETED, "isCompleted", T_BOOL, PF_RO},
	{F_SUCCESSFUL, "isSuccessful", T_BOOL, PF_RO},
	{F_CANCELLED, "isCancelled", T_BOOL, PF_RO},
	{F_FAILED, "failed", T_BOOL, PF_RO},
};
static const SigDef flow_sigs[] = {{"authenticationSucceeded", NULL}, {"authenticationFailed", NULL}, {"authenticationRequestCancelled", NULL}};
static const MethodDef flow_methods[] = {{"submit", m_submit, 1}, {"cancelAuthenticationRequest", m_cancel, 0}};
static TypeDef t_flow = {
	.name = "AuthFlow", .module = MODULE, .fl = TF_UNCREATABLE, .size = sizeof(Flow), .nslots = F_NSLOTS,
	PROPS(flow_props), SIGS(flow_sigs), METHODS(flow_methods), .destroy = flow_destroy
};

static const PropDef agent_props[] = {
	{A_PATH, "path", T_STR, PF_SILENT, .set = path_set},
	{A_REGISTERED, "isRegistered", T_BOOL, PF_RO},
	{A_ACTIVE, "isActive", T_BOOL, PF_RO},
	{A_FLOW, "flow", T_OBJ, PF_RO},
};
static const SigDef agent_sigs[] = {{"authenticationRequestStarted", NULL}};
static TypeDef t_agent = {
	.name = "PolkitAgent", .module = MODULE, .size = sizeof(QObj), .nslots = A_NSLOTS,
	PROPS(agent_props), SIGS(agent_sigs), .complete = agent_complete, .destroy = agent_destroy
};

void reg_polkit(void) {
	type_register(&t_identity);
	type_register(&t_flow);
	type_register(&t_agent);
}
