// qs_greetd: Quickshell.Services.Greetd. A client of the greetd daemon: requests and replies are a 32-bit native
// endian length followed by JSON, and every request gets exactly one reply, in order.
#include "auth.h"
#include "loop.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MODULE "Quickshell.Services.Greetd"
#define LOG_CAT "quickshell.service.greetd"
#define fail(...) log_msg(LOG_ERROR, LOG_CAT, __VA_ARGS__)
#define debug(...) log_msg(LOG_DEBUG, LOG_CAT, __VA_ARGS__) // never the contents of a request

enum { S_INACTIVE, S_AUTHENTICATING, S_READY, S_LAUNCHING, S_LAUNCHED };
static const EnumDef state_enums[] = {
	{"Inactive", S_INACTIVE}, {"Authenticating", S_AUTHENTICATING}, {"ReadyToLaunch", S_READY}, {"Launching", S_LAUNCHING}, {"Launched", S_LAUNCHED}};

enum {
	REPLY_MAX = AUTH_TEXT_MAX * 6 + 1024, // the longest text we show with every byte escaped
	QUEUE_MAX = 1024,                     // requests: a server that asks without reading the answers is cut off
	RETRY_MS = 100, RETRY_MAX = 50,
};

// ---- Connection -----------------------------------------------------------
// One per process, opened on first use. It outlives the Greetd object, which is replaced on reload.
enum { G_AVAILABLE, G_STATE, G_USER, G_NSLOTS };
typedef struct { char* d; size_t n, off; } Frame;
static struct {
	QObj* self;
	bool opened, available;
	bool target;   // wanted once connected
	bool required; // a prompt has not been answered yet
	bool retried, quit;
	int state;
	unsigned gen;  // changes when a session starts or ends
	Str* user;
	int pending, cancelled; // replies owed to us, and how many of the first ones belong to a cancelled session
	FdSrc* src;             // NULL: not connected
	int fd, tries;
	Tmr retry;
	Vec(Frame) out;
	uint32_t len; // reply being received
	char* body;
	size_t got;   // including the length
} c;

static void signal_js(const char* sig, int argc, JSValue* argv) { // takes the arguments
	if (obj_alive(c.self)) emit_name(c.self, sig, argc, argv);
	for (int i = 0; i < argc; i++) JS_FreeValue(js, argv[i]);
}
static void set_state(int state) {
	c.state = state;
	if (obj_alive(c.self)) auth_update(c.self, G_STATE, v_int(state));
}
static void set_available(bool on) {
	c.available = on;
	if (obj_alive(c.self)) auth_update(c.self, G_AVAILABLE, v_bool(on));
}
static void set_inactive(void) {
	c.target = c.required = false;
	c.gen++;
	set_state(S_INACTIVE);
}

// ---- Requests -------------------------------------------------------------
static void out_clear(void) {
	for (int i = 0; i < c.out.n; i++) auth_wipe(c.out.d[i].d, c.out.d[i].n);
	vec_free(&c.out);
}
// Requests are sent from script, so a broken connection is only reported later, when the end of file is read.
static void give_up(void) {
	out_clear();
	shutdown(c.fd, SHUT_RDWR);
}
static void flush(void) {
	while (c.out.n) {
		Frame* f = c.out.d;
		ssize_t r = send(c.fd, f->d + f->off, f->n - f->off, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0 && errno == EAGAIN) break;
		if (r < 0) {
			give_up();
			break;
		}
		f->off += (size_t) r;
		if (f->off < f->n) continue;
		auth_wipe(f->d, f->n);
		vec_del(&c.out, 0);
	}
	loop_mod_fd(c.src, EPOLLIN | (c.out.n ? EPOLLOUT : 0u));
}

// Frames are written into a block of the final size: growing one would leave copies of a secret behind.
static char* put_raw(char* p, const char* s) {
	size_t n = strlen(s);
	memcpy(p, s, n);
	return p + n;
}
static size_t json_max(size_t n) { return n * 6 + 3; } // quotes and a comma
static char* put_json(char* p, const char* s, size_t n) {
	static const char hex[] = "0123456789abcdef";
	*p++ = '"';
	for (size_t i = 0; i < n; i++) {
		unsigned char u = (unsigned char) s[i];
		if (u < 0x20) {
			p = put_raw(p, "\\u00");
			*p++ = hex[u >> 4];
			*p++ = hex[u & 15];
			continue;
		}
		if (u == '"' || u == '\\') *p++ = '\\';
		*p++ = (char) u;
	}
	*p++ = '"';
	return p;
}
enum { FRAME_EXTRA = 128 }; // the length and the fixed parts of any request
static char* frame_new(size_t payload) { return (char*) xmalloc(payload + FRAME_EXTRA) + sizeof(uint32_t); }
static void frame_send(char* body, char* end) { // takes the frame
	uint32_t n = (uint32_t) (end - body);
	Frame f = {body - sizeof n, n + sizeof n, 0};
	memcpy(f.d, &n, sizeof n);
	c.pending++;
	vec_push(&c.out, f);
	if (c.out.n > QUEUE_MAX) {
		fail("Greetd does not read our requests, closing the connection.");
		give_up();
	}
	flush();
}
static void send_plain(const char* json) {
	char* b = frame_new(strlen(json));
	frame_send(b, put_raw(b, json));
}

static void set_active(bool on) {
	c.target = on;
	if (!c.src || on == (c.state != S_INACTIVE)) return;
	if (!on) {
		debug("Cancelling the session.");
		send_plain("{\"type\":\"cancel_session\"}");
		// Replies come in order: drop those of the old session and the one to this request.
		c.cancelled = c.pending;
		return set_inactive();
	}
	if (!str_len(c.user)) {
		c.target = false;
		return fail("Cannot activate greetd with unset user.");
	}
	debug("Creating a session.");
	size_t n = (size_t) str_len(c.user);
	char *b = frame_new(json_max(n)), *p = put_raw(b, "{\"type\":\"create_session\",\"username\":");
	p = put_json(p, str_c(c.user), n);
	frame_send(b, put_raw(p, "}"));
	c.gen++;
	set_state(S_AUTHENTICATING);
}

// ---- Replies --------------------------------------------------------------
static void disconnected(const char* why) {
	loop_del_fd(c.src);
	close(c.fd);
	c.src = NULL;
	out_clear();
	free(c.body);
	c.body = NULL;
	c.got = 0;
	c.pending = c.cancelled = 0;
	int state = c.state;
	unsigned gen = c.gen;
	c.target = c.required = false;
	set_available(false);
	if (state == S_LAUNCHED) return; // nothing more is expected from greetd
	fail("Lost the connection to greetd: %s", why);
	if (state == S_INACTIVE) return;
	signal_js("error", 1, (JSValue[]) {js_str(why)});
	if (c.gen == gen) set_inactive();
}

static char* field(JSValueConst o, const char* k) { // "" unless it is a string
	JSValue v = js_prop(o, k);
	char* s = JS_IsString(v) ? js_cstr(v) : xstrdup("");
	JS_FreeValue(js, v);
	char* out = auth_text(s, strlen(s), AUTH_TEXT_MAX);
	free(s);
	return out;
}
static bool on_success(void) {
	unsigned gen = c.gen;
	if (c.state == S_AUTHENTICATING) {
		set_state(S_READY);
		if (c.gen == gen && c.state == S_READY) signal_js("readyToLaunch", 0, NULL);
	} else if (c.state == S_LAUNCHING) {
		set_state(S_LAUNCHED);
		signal_js("launched", 0, NULL);
		if (c.quit) loop_quit(0);
	} else return false;
	return true;
}
static bool on_error(JSValueConst msg) {
	if (c.state == S_INACTIVE || c.state == S_LAUNCHED) return false;
	unsigned gen = c.gen;
	char *type = field(msg, "error_type"), *text = field(msg, "description");
	bool known = true;
	if (!strcmp(type, "error") && !c.retried && c.state == S_AUTHENTICATING && !strcmp(text, "a session is already being configured")) {
		debug("A session was already in progress, cancelling it and starting a new one.");
		c.retried = true; // once per createSession, or a stubborn server keeps us busy forever
		set_active(false);
		set_active(true);
	} else if (!strcmp(type, "auth_error")) {
		signal_js("authFailure", 1, (JSValue[]) {js_str(text)});
		if (c.gen == gen) set_active(false);
	} else if (!strcmp(type, "error")) {
		log_msg(LOG_WARN, LOG_CAT, "Greetd error occurred: %.200s", text);
		signal_js("error", 1, (JSValue[]) {js_str(text)});
		if (c.gen == gen) set_inactive();
	} else known = false;
	free(type);
	free(text);
	return known;
}
static bool on_auth_message(JSValueConst msg) {
	if (c.state != S_AUTHENTICATING) return false;
	char* type = field(msg, "auth_message_type");
	bool secret = !strcmp(type, "secret"), required = secret || !strcmp(type, "visible"), error = !strcmp(type, "error");
	bool known = required || error || !strcmp(type, "info");
	free(type);
	if (!known) return false;
	unsigned gen = c.gen;
	c.required = required;
	char* text = field(msg, "auth_message");
	signal_js("authMessage", 4, (JSValue[]) {js_str(text), JS_NewBool(js, error), JS_NewBool(js, required), JS_NewBool(js, !secret)});
	free(text);
	// The handler may have cancelled the session: an answer now would go to the next one.
	if (!required && c.gen == gen) send_plain("{\"type\":\"post_auth_message_response\"}");
	return true;
}
static void on_reply(const char* s, size_t n) {
	bool asked = c.pending > 0;
	if (asked) c.pending--;
	if (c.cancelled) {
		c.cancelled--;
		return debug("Discarding the response to a cancelled session.");
	}
	JSValue msg = js_json_parse(s, n);
	char* type = field(msg, "type");
	debug("Received a greetd response of %zu bytes.", n);
	bool ok = asked && (!strcmp(type, "success") ? on_success() : !strcmp(type, "error") ? on_error(msg)
	                    : !strcmp(type, "auth_message") && on_auth_message(msg));
	free(type);
	JS_FreeValue(js, msg);
	if (ok) return;
	fail("Received an unexpected greetd response of %zu bytes.", n);
	set_active(false);
}
static void on_io(void* ud, int fd, uint32_t ev) { // at most one reply per call: handlers may do anything
	(void) ud;
	if (ev & EPOLLOUT) flush();
	if (!(ev & ~(uint32_t) EPOLLOUT)) return;
	for (;;) {
		bool head = c.got < sizeof c.len;
		char* at = head ? (char*) &c.len + c.got : c.body + (c.got - sizeof c.len);
		ssize_t r = recv(fd, at, (head ? 0 : (size_t) c.len) + sizeof c.len - c.got, MSG_DONTWAIT);
		if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
		if (r <= 0) return disconnected(r ? strerror(errno) : "the connection was closed");
		c.got += (size_t) r;
		if (c.got < sizeof c.len) continue;
		if (head) {
			if (c.len > REPLY_MAX) return disconnected("the response is too long");
			c.body = xmalloc((size_t) c.len + 1);
		}
		if (c.got < sizeof c.len + c.len) continue;
		char* body = c.body;
		size_t n = c.len;
		c.body = NULL;
		c.got = 0;
		on_reply(body, n);
		free(body);
		return;
	}
}

static void conn_open(void* ud) {
	(void) ud;
	const char *path = getenv("GREETD_SOCK"), *why = "the path is too long";
	if (!path || !*path) return;
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	if (strlen(path) < sizeof a.sun_path) {
		strcpy(a.sun_path, path);
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd >= 0 && !connect(fd, (struct sockaddr*) &a, sizeof a)) {
			c.fd = fd;
			c.src = loop_add_fd(fd, EPOLLIN, on_io, NULL);
			set_available(true);
			if (c.target) set_active(true);
			return;
		}
		int e = errno;
		if (fd >= 0) close(fd);
		if (fd >= 0 && e == EAGAIN && c.tries++ < RETRY_MAX) { // a live server with a full backlog
			timer_start(&c.retry, RETRY_MS, 0, conn_open, NULL);
			return set_available(true);
		}
		why = strerror(e);
	}
	c.target = false;
	fail("Cannot connect to greetd: %s", why);
	set_available(false);
}

// ---- Greetd ---------------------------------------------------------------
static JSValue m_create(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	char *raw = js_cstr(ARG(0)), *user = auth_text(raw, strlen(raw), AUTH_TEXT_MAX);
	free(raw);
	if (!c.available) {
		free(user);
		return fail("Greetd is not available."), JS_UNDEFINED;
	}
	str_unref(c.user);
	c.user = str_new(user);
	free(user);
	if (obj_alive(c.self)) auth_update(c.self, G_USER, v_str(str_ref(c.user)));
	c.retried = false;
	set_active(true);
	return JS_UNDEFINED;
}
static JSValue m_cancel(QObj* o, int argc, JSValueConst* argv) {
	(void) o, (void) argc, (void) argv;
	set_active(false);
	return JS_UNDEFINED;
}
static JSValue m_respond(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	size_t n = 0;
	char* s = c.required ? auth_secret(ARG(0), &n) : NULL;
	// Converting the argument may have run script.
	if (!c.required) fail("Cannot respond to greetd as a response is not currently required.");
	else if (!s) fail("The response is too long.");
	else {
		c.required = false;
		char *b = frame_new(json_max(n)), *p = put_raw(b, "{\"type\":\"post_auth_message_response\",\"response\":");
		p = put_json(p, s, n);
		frame_send(b, put_raw(p, "}"));
	}
	auth_wipe(s, n);
	return JS_UNDEFINED;
}

typedef Vec(char*) Texts;
static size_t texts_read(Texts* t, JSValueConst list) { // returns the space they need as JSON
	size_t need = 0;
	for (int i = 0, n = js_len(list); i < n; i++) {
		JSValue v = js_at(list, i);
		char* raw = js_cstr(v);
		vec_push(t, auth_text(raw, strlen(raw), SIZE_MAX / 2));
		need += json_max(strlen(t->d[i]));
		free(raw);
		JS_FreeValue(js, v);
	}
	return need;
}
static char* put_texts(char* p, Texts* t) { // frees them
	*p++ = '[';
	for (int i = 0; i < t->n; i++) {
		if (i) *p++ = ',';
		p = put_json(p, t->d[i], strlen(t->d[i]));
		free(t->d[i]);
	}
	vec_free(t);
	*p++ = ']';
	return p;
}
static JSValue m_launch(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	Texts cmd = {0}, env = {0};
	size_t need = texts_read(&cmd, ARG(0)) + texts_read(&env, ARG(1));
	bool ready = c.state == S_READY && c.src, list = JS_IsArray(ARG(0)), ok = ready && list && need < INT32_MAX;
	if (!ready) fail("Cannot call launch() as state is not currently ReadyToLaunch.");
	else if (!list) fail("The command must be a list of strings.");
	else if (!ok) fail("The command and environment are too long.");
	char *b = frame_new(ok ? need : need + 1), *p = put_raw(b, "{\"type\":\"start_session\",\"cmd\":");
	p = put_texts(p, &cmd);
	p = put_raw(p, ",\"env\":");
	p = put_texts(p, &env);
	p = put_raw(p, "}");
	if (!ok) return free(b - sizeof(uint32_t)), JS_UNDEFINED;
	c.quit = JS_IsUndefined(ARG(2)) || JS_ToBool(js, ARG(2)) > 0;
	frame_send(b, p);
	set_state(S_LAUNCHING);
	return JS_UNDEFINED;
}

static void greetd_init(QObj* o) {
	c.self = o;
	loop_no_core();
	if (!c.opened) {
		c.opened = true;
		conn_open(NULL);
	}
	slot_store(o, G_AVAILABLE, v_bool(c.available));
	slot_store(o, G_STATE, v_int(c.state));
	slot_store(o, G_USER, v_str(str_ref(c.user)));
}
static void greetd_destroy(QObj* o) {
	if (c.self == o) c.self = NULL;
}

static const PropDef greetd_props[] = {
	{G_AVAILABLE, "available", T_BOOL, PF_RO},
	{G_STATE, "state", T_INT, PF_RO},
	{G_USER, "user", T_STR, PF_RO},
};
static const SigDef greetd_sigs[] = {
	{"authMessage", "message,error,responseRequired,echoResponse"}, {"authFailure", "message"}, {"readyToLaunch", NULL}, {"launched", NULL}, {"error", "error"}};
static const MethodDef greetd_methods[] = {
	{"createSession", m_create, 1}, {"cancelSession", m_cancel, 0}, {"respond", m_respond, 1}, {"launch", m_launch, 1}};
static TypeDef t_greetd = {
	.name = "Greetd", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = G_NSLOTS,
	PROPS(greetd_props), SIGS(greetd_sigs), METHODS(greetd_methods), .init = greetd_init, .destroy = greetd_destroy
};

static JSValue state_str(QObj* o, int argc, JSValueConst* argv) {
	(void) o;
	static const char* const names[] = {"Inactive", "Authenticating", "Ready to Launch", "Launching", "Launched"};
	double v = js_num(ARG(0));
	for (int i = 0; i < LEN(names); i++)
		if (v == i) return js_str(names[i]);
	return js_str("Invalid");
}
static const MethodDef state_methods[] = {{"toString", state_str, 1}};
static TypeDef t_state = {.name = "GreetdState", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(state_enums), METHODS(state_methods)};

void reg_greetd(void) {
	type_register(&t_greetd);
	type_register(&t_state);
}
