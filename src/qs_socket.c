// Quickshell.Io: Socket and SocketServer, AF_UNIX stream sockets.
//
// Handlers run inside every emit and may destroy the object, disconnect it or connect it again. Code that
// emits holds a reference and afterwards checks obj_alive and `gen`, which counts connections.
#include "engine_int.h"
#include "loop.h"
#include "stream.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define QUEUE_MAX ((size_t) 16 << 20) // unsent bytes per socket
#define READ_BUDGET (256 << 10)       // bytes per wakeup, so that one peer cannot starve the loop
#define CLIENTS_MAX 256               // per server; more wait in the kernel's backlog
#define RETRY_MS 500
#define RETRY_MAX 60

enum { E_REFUSED = 0, E_CLOSED = 1, E_NOT_FOUND = 2, E_ACCESS = 3, E_RESOURCE = 4, E_TIMEOUT = 5, E_UNKNOWN = -1 }; // QLocalSocket

enum { SK_CONNECTED, SK_PATH, SK_PARSER, SK_NSLOTS };
enum { SS_ACTIVE, SS_PATH, SS_HANDLER, SS_RELOAD, SS_NSLOTS };
typedef struct Server Server;
typedef struct Socket Socket;
struct Socket {
	QObj o;
	int fd;
	FdSrc* src;
	unsigned gen;
	Buf in, out;
	size_t off;    // sent part of `out`
	bool target;   // connect as soon as possible
	bool closing;  // disconnect once `out` is sent
	bool broken;   // the peer takes no more data; what it sent before is still read
	bool full;     // overflow already reported
	bool failing;  // inside the error handlers of a failed connect
	Tmr retry;
	int tries;
	Server* srv;   // accepted by this server
	Socket *prev, *next;
};
struct Server {
	QObj o;
	int fd;
	FdSrc* src;
	unsigned gen;
	bool target;
	char* bound; // path of our socket file
	dev_t dev;
	ino_t ino;
	Socket* clients;
	int nclients;
	Tmr pause;
};

// Relative names live in the temporary directory, like QLocalSocket's.
static bool make_addr(const Str* p, struct sockaddr_un* a) {
	*a = (struct sockaddr_un) {.sun_family = AF_UNIX};
	if (strlen(p->s) != (size_t) str_len(p)) return false;
	const char* tmp = getenv("TMPDIR");
	if (!tmp || !*tmp) tmp = "/tmp";
	int n = p->s[0] == '/' ? snprintf(a->sun_path, sizeof a->sun_path, "%s", p->s)
	                       : snprintf(a->sun_path, sizeof a->sun_path, "%s/%s", tmp, p->s);
	return n > 0 && (size_t) n < sizeof a->sun_path;
}

// ---- Socket ---------------------------------------------------------------
static void on_sock(void* ud, int fd, uint32_t ev);
static void sock_connect(Socket* s);

static void sock_shut(Socket* s) { // no signals
	if (s->fd >= 0) {
		loop_del_fd(s->src);
		close(s->fd);
	}
	s->fd = -1;
	s->src = NULL;
	s->gen++;
	s->closing = s->broken = s->full = false;
	s->off = 0;
	buf_free(&s->out);
	buf_free(&s->in);
}
static void set_connected(Socket* s, bool on) {
	QObj* o = &s->o;
	if (o->v[SK_CONNECTED].b == on) return;
	slot_store(o, SK_CONNECTED, v_bool(on));
	obj_ref(o);
	slot_notify(o, SK_CONNECTED);
	if (obj_alive(o)) emit_name(o, "connectionStateChanged", 0, NULL);
	obj_unref(o);
}
static void sock_open(Socket* s, int fd) { // takes fd
	sock_shut(s);
	timer_stop(&s->retry);
	s->tries = 0;
	s->target = false;
	s->fd = fd;
	s->src = loop_add_fd(fd, EPOLLIN, on_sock, s);
	set_connected(s, true);
}
static void srv_forget(Socket* s);
static void sock_down(Socket* s) { // the connection is over
	QObj* o = &s->o;
	obj_ref(o);
	sock_shut(s);
	set_connected(s, false);
	if (obj_alive(o) && s->fd < 0 && s->target) sock_connect(s);
	if (obj_alive(o) && s->fd < 0 && s->srv && !timer_active(&s->retry)) { // do not collect one dead object per client
		srv_forget(s);
		obj_delete_later(o);
	}
	obj_unref(o);
}
// Never emits, so write() is safe anywhere.
static void sock_flush(Socket* s) {
	while (s->off < s->out.n && !s->broken) {
		ssize_t r = send(s->fd, s->out.d + s->off, s->out.n - s->off, MSG_NOSIGNAL);
		if (r >= 0) s->off += (size_t) r;
		else if (errno == EINTR) continue;
		else if (errno == EAGAIN || errno == ENOBUFS || errno == ENOMEM) break;
		else s->broken = true;
	}
	if (s->broken || s->off == s->out.n) {
		buf_free(&s->out);
		s->off = 0;
		s->full = false;
	} else if (s->off > s->out.n / 2) {
		s->out.n -= s->off;
		memmove(s->out.d, s->out.d + s->off, s->out.n);
		s->off = 0;
	}
	loop_mod_fd(s->src, s->out.n || s->closing ? EPOLLIN | EPOLLOUT : EPOLLIN); // closing: on_sock finishes it
}
static void emit_error(Socket* s, int e) {
	JSValue v = JS_NewInt32(js, e);
	emit_name(&s->o, "error", 1, &v);
}
// False when a handler destroyed the socket or ended this connection. The caller holds a reference.
static bool sock_feed(Socket* s, QObj* par, const char* d, size_t n) {
	unsigned gen = s->gen;
	stream_feed(&s->o, par, &s->in, d, n);
	if (!obj_alive(&s->o)) return false;
	if (s->gen == gen) return true;
	buf_free(&s->in); // the old connection's tail, put back by stream_feed
	return false;
}
static void on_sock(void* ud, int fd, uint32_t ev) {
	Socket* s = ud;
	QObj* o = &s->o;
	unsigned gen = s->gen;
	static char tmp[64 << 10]; // handlers may run a nested loop, but only after the bytes were copied
	obj_ref(o);
	if (ev & EPOLLOUT) sock_flush(s);
	for (int got = 0; got < READ_BUDGET;) {
		if (s->closing && !s->out.n) {
			sock_down(s);
			break;
		}
		ssize_t r = recv(s->fd, tmp, sizeof tmp, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0 && errno == EAGAIN) break;
		if (r <= 0) {
			emit_error(s, r == 0 || errno == ECONNRESET ? E_CLOSED : E_UNKNOWN);
			if (obj_alive(o) && s->gen == gen) sock_down(s);
			break;
		}
		got += (int) r;
		QObj* par = slot_obj(o, SK_PARSER);
		if (par && !sock_feed(s, par, tmp, (size_t) r)) break;
	}
	obj_unref(o);
}

static void on_retry(void* ud) {
	Socket* s = ud;
	if (s->target && s->fd < 0) sock_connect(s);
}
static void retry_later(Socket* s) { timer_start(&s->retry, RETRY_MS, 0, on_retry, s); }
static void sock_connect(Socket* s) {
	QObj* o = &s->o;
	Str* path = o->v[SK_PATH].s;
	if (s->fd >= 0 || !(o->fl & OF_COMPLETE) || !path || !str_len(path)) return;
	if (s->failing) { // `onError: connected = true` must not recurse
		retry_later(s);
		return;
	}
	timer_stop(&s->retry);
	struct sockaddr_un a;
	int e = E_NOT_FOUND, fd = -1;
	const char* why = "invalid or too long path";
	if (make_addr(path, &a)) {
		fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		int r = fd < 0 ? -1 : connect(fd, (struct sockaddr*) &a, sizeof a);
		if (!r) {
			sock_open(s, fd);
			return;
		}
		int err = errno;
		if (fd >= 0) close(fd);
		if (fd >= 0 && err == EAGAIN && s->tries++ < RETRY_MAX) { // a live server with a full backlog
			retry_later(s);
			return;
		}
		e = fd < 0                                     ? E_RESOURCE
		    : err == ENOENT                            ? E_NOT_FOUND
		    : err == ECONNREFUSED || err == EINVAL     ? E_REFUSED
		    : err == EACCES || err == EPERM            ? E_ACCESS
		    : err == EAGAIN                            ? E_TIMEOUT
		                                               : E_UNKNOWN;
		why = strerror(err);
	}
	s->tries = 0;
	warn("Socket: cannot connect to %s: %s", path->s, why);
	obj_ref(o);
	s->failing = true;
	emit_error(s, e);
	s->failing = false;
	obj_unref(o);
}
static bool set_sock_connected(QObj* o, int slot, const Val* v) {
	Socket* s = (Socket*) o;
	s->target = v->b;
	if (v->b) {
		if (s->fd < 0) sock_connect(s);
		return true; // while closing: sock_down connects again
	}
	timer_stop(&s->retry);
	s->tries = 0;
	if (s->fd >= 0) {
		if (s->out.n) s->closing = true;
		else sock_down(s);
	}
	return true;
}
static bool set_sock_path(QObj* o, int slot, const Val* v) {
	Socket* s = (Socket*) o;
	if (s->fd >= 0 || val_eq(&o->v[slot], v)) return true;
	obj_ref(o);
	slot_store(o, slot, val_dup(*v));
	slot_notify(o, slot);
	if (obj_alive(o) && s->target) sock_connect(s);
	obj_unref(o);
	return true;
}
static void sock_parser_changed(QObj* o, int slot) {
	Socket* s = (Socket*) o;
	QObj* par = slot_obj(o, slot);
	if (!par || !s->in.n) return;
	obj_ref(o);
	sock_feed(s, par, NULL, 0);
	obj_unref(o);
}
static JSValue m_sock_write(QObj* o, int argc, JSValueConst* argv) {
	Socket* s = (Socket*) o;
	size_t n;
	const char* d = JS_ToCStringLen(js, &n, ARG(0));
	if (!d) return JS_EXCEPTION;
	if (s->fd >= 0 && !s->closing && !s->broken && n) {
		if (s->out.n - s->off + n > QUEUE_MAX) {
			if (!s->full) warn("Socket.write: the peer is not reading, dropping data");
			s->full = true;
		} else {
			buf_add(&s->out, d, n);
			sock_flush(s);
		}
	}
	JS_FreeCString(js, d);
	return JS_UNDEFINED;
}
static JSValue m_sock_flush(QObj* o, int argc, JSValueConst* argv) {
	Socket* s = (Socket*) o;
	if (s->fd >= 0 && s->out.n) sock_flush(s);
	return JS_UNDEFINED;
}
static void sock_init(QObj* o) { ((Socket*) o)->fd = -1; }
static void sock_complete(QObj* o) {
	if (((Socket*) o)->target) sock_connect((Socket*) o);
}
static void sock_destroy(QObj* o) {
	Socket* s = (Socket*) o;
	s->target = false;
	timer_stop(&s->retry);
	sock_shut(s);
	srv_forget(s);
}

static const PropDef sock_props[] = {
    {SK_CONNECTED, "connected", T_BOOL, .set = set_sock_connected},
    {SK_PATH, "path", T_STR, .set = set_sock_path},
    {SK_PARSER, "parser", T_OBJ, .changed = sock_parser_changed}};
static const SigDef sock_sigs[] = {{"connectionStateChanged", NULL}, {"error", "error"}};
static const MethodDef sock_methods[] = {{"write", m_sock_write, 1}, {"flush", m_sock_flush, 0}};
static TypeDef t_socket = {.name = "Socket", .module = "Quickshell.Io", .size = sizeof(Socket), .nslots = SK_NSLOTS,
    PROPS(sock_props), SIGS(sock_sigs), METHODS(sock_methods), .init = sock_init, .complete = sock_complete,
    .destroy = sock_destroy};

// ---- SocketServer ---------------------------------------------------------
static void srv_listen_events(Server* v) {
	if (v->fd >= 0) loop_mod_fd(v->src, timer_active(&v->pause) || v->nclients >= CLIENTS_MAX ? 0 : EPOLLIN);
}
static void srv_forget(Socket* s) {
	Server* v = s->srv;
	if (!v) return;
	if (s->prev) s->prev->next = s->next;
	else v->clients = s->next;
	if (s->next) s->next->prev = s->prev;
	s->prev = s->next = NULL;
	s->srv = NULL;
	v->nclients--;
	srv_listen_events(v);
}
static void on_pause(void* ud) { srv_listen_events(ud); }
static void srv_accept(Server* v, int c) { // takes c
	QObj* o = &v->o;
	unsigned gen = v->gen;
	QObj* h = slot_obj(o, SS_HANDLER);
	QObj* k = NULL;
	Creation* cr = h ? component_begin(h, o, NULL, JS_UNDEFINED, &k) : NULL;
	if (!cr) {
		close(c);
		return;
	}
	obj_ref(k); // onCompleted may destroy it, or the whole server
	comp_finish(cr);
	bool sock = obj_isa(k, &t_socket);
	if (!sock) warn("SocketServer: handler does not create a Socket, dropping the connection");
	if (!sock || !obj_alive(k) || !obj_alive(o) || v->gen != gen) {
		close(c);
		if (obj_alive(k)) obj_delete_later(k);
		obj_unref(k);
		return;
	}
	Socket* s = (Socket*) k;
	s->srv = v;
	s->next = v->clients;
	if (s->next) s->next->prev = s;
	v->clients = s;
	v->nclients++;
	srv_listen_events(v);
	sock_open(s, c);
	obj_unref(k);
}
static void on_accept(void* ud, int fd, uint32_t ev) {
	Server* v = ud;
	QObj* o = &v->o;
	unsigned gen = v->gen;
	obj_ref(o);
	for (int i = 0; i < 16 && obj_alive(o) && v->gen == gen && v->nclients < CLIENTS_MAX; i++) {
		int c = accept4(v->fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (c >= 0) srv_accept(v, c);
		else if (errno == EAGAIN) break;
		else if (errno != EINTR && errno != ECONNABORTED) { // EMFILE: the connection stays pending, do not spin on it
			warn("SocketServer: accept: %s", strerror(errno));
			timer_start(&v->pause, RETRY_MS, 0, on_pause, v);
			srv_listen_events(v);
			break;
		}
	}
	obj_unref(o);
}

// The file at `a` is a socket and nobody listens on it.
static bool is_stale(const struct sockaddr_un* a, struct stat* st) {
	if (lstat(a->sun_path, st) || !S_ISSOCK(st->st_mode)) return false;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return false;
	bool stale = connect(fd, (const struct sockaddr*) a, sizeof *a) && errno == ECONNREFUSED;
	close(fd);
	return stale;
}
static const char* srv_bind(Server* v, const struct sockaddr_un* a) { // NULL on success
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return strerror(errno);
	struct stat st, now;
	const char* why = NULL;
	// bind() creates the file with the mode of the socket inode: it never exists with wider permissions.
	if (fchmod(fd, 0600)) why = strerror(errno);
	else if (bind(fd, (const struct sockaddr*) a, sizeof *a)) {
		if (errno != EADDRINUSE) why = strerror(errno);
		else if (!is_stale(a, &st)) why = "the path is in use";
		else if (lstat(a->sun_path, &now) || now.st_ino != st.st_ino || now.st_dev != st.st_dev) why = "the path is in use";
		else if (unlink(a->sun_path) || bind(fd, (const struct sockaddr*) a, sizeof *a)) why = strerror(errno);
	}
	if (!why && (listen(fd, 64) || lstat(a->sun_path, &st))) {
		why = strerror(errno);
		unlink(a->sun_path);
	}
	if (why) {
		close(fd);
		return why;
	}
	v->fd = fd;
	v->dev = st.st_dev;
	v->ino = st.st_ino;
	v->bound = xstrdup(a->sun_path);
	return NULL;
}
static void set_active(Server* v, bool on) {
	QObj* o = &v->o;
	if (o->v[SS_ACTIVE].b == on) return;
	slot_store(o, SS_ACTIVE, v_bool(on));
	obj_ref(o);
	slot_notify(o, SS_ACTIVE);
	if (obj_alive(o)) emit_name(o, "activeStatusChanged", 0, NULL);
	obj_unref(o);
}
// While a configuration is reloaded the old one still holds its sockets: servers of the new one wait for them.
static bool reloading;
static Vec(Server*) waiting;
static void srv_start(Server* v) {
	QObj* o = &v->o;
	Str* path = o->v[SS_PATH].s;
	if (v->fd >= 0 || !v->target || !(o->fl & OF_COMPLETE) || !path || !str_len(path) || !slot_obj(o, SS_HANDLER)) return;
	struct sockaddr_un a;
	const char* why = make_addr(path, &a) ? srv_bind(v, &a) : "invalid or too long path";
	if (why && reloading) {
		for (int i = 0; i < waiting.n; i++)
			if (waiting.d[i] == v) return;
		vec_push(&waiting, v);
		return;
	}
	if (why) {
		warn("SocketServer: cannot listen on %s: %s", path->s, why);
		return;
	}
	v->src = loop_add_fd(v->fd, EPOLLIN, on_accept, v);
	set_active(v, true);
}
static void srv_stop(Server* v) { // no signals; may run inside a client's handler
	if (v->fd < 0) return;
	struct stat st;
	if (!lstat(v->bound, &st) && S_ISSOCK(st.st_mode) && st.st_dev == v->dev && st.st_ino == v->ino) unlink(v->bound);
	loop_del_fd(v->src);
	close(v->fd);
	v->fd = -1;
	v->gen++;
	timer_stop(&v->pause);
	free(v->bound);
	v->bound = NULL;
	while (v->clients) {
		Socket* s = v->clients;
		srv_forget(s);
		sock_shut(s);
		slot_store(&s->o, SK_CONNECTED, v_bool(false));
		obj_delete_later(&s->o);
	}
}
static bool srv_set_active(QObj* o, int slot, const Val* val) {
	Server* v = (Server*) o;
	v->target = val->b;
	if (v->target) srv_start(v);
	else {
		srv_stop(v);
		set_active(v, false);
	}
	return true;
}
static bool srv_set_path(QObj* o, int slot, const Val* val) {
	Server* v = (Server*) o;
	if (v->fd >= 0 || val_eq(&o->v[slot], val)) return true;
	obj_ref(o);
	slot_store(o, slot, val_dup(*val));
	slot_notify(o, slot);
	if (obj_alive(o)) srv_start(v);
	obj_unref(o);
	return true;
}
static void srv_handler_changed(QObj* o, int slot) { srv_start((Server*) o); }
static void srv_init(QObj* o) { ((Server*) o)->fd = -1; }
static void srv_complete(QObj* o) { srv_start((Server*) o); }
void servers_reload_begin(void) { reloading = true; }
void servers_reload_end(void) { // the old configuration is gone, or the new one was given up
	reloading = false;
	while (waiting.n) {
		Server* v = waiting.d[0];
		vec_del(&waiting, 0);
		srv_start(v);
	}
	vec_free(&waiting);
}
static void srv_destroy(QObj* o) {
	Server* v = (Server*) o;
	for (int i = waiting.n - 1; i >= 0; i--)
		if (waiting.d[i] == v) vec_del(&waiting, i);
	v->target = false;
	srv_stop(v);
}

static const PropDef srv_props[] = {
    {SS_RELOAD, "reloadableId", T_STR}, {SS_ACTIVE, "active", T_BOOL, .set = srv_set_active},
    {SS_PATH, "path", T_STR, .set = srv_set_path},
    {SS_HANDLER, "handler", T_OBJ, PF_COMP, .changed = srv_handler_changed}};
static const SigDef srv_sigs[] = {{"activeStatusChanged", NULL}};
static TypeDef t_server = {.name = "SocketServer", .module = "Quickshell.Io", .size = sizeof(Server), .nslots = SS_NSLOTS,
    PROPS(srv_props), SIGS(srv_sigs), .init = srv_init, .complete = srv_complete, .destroy = srv_destroy};

void reg_qs_socket(void) {
	type_register(&t_socket);
	type_register(&t_server);
}
