#include "loop.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

struct FdSrc { int fd; uint32_t events; FdFn fn; void* ud; bool dead; };
static int ep = -1, sigfd = -1, inofd = -1;
static Vec(FdSrc*) graveyard;
static Vec(Tmr*) heap; // 1-based through idx
static Vec(struct { DeferFn fn; void* ud; }) defers;
static Vec(struct { pid_t pid; ChildFn fn; void* ud; }) children;
static void (*idle_fn)(void);
static bool quitting;
static int exit_code;

int set_nonblock(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

FdSrc* loop_add_fd(int fd, uint32_t events, FdFn fn, void* ud) {
	FdSrc* s = xcalloc(1, sizeof *s);
	*s = (FdSrc) {fd, events, fn, ud, false};
	struct epoll_event e = {.events = events, .data.ptr = s};
	if (epoll_ctl(ep, EPOLL_CTL_ADD, fd, &e) < 0) warn("epoll add fd %d: %s", fd, strerror(errno));
	return s;
}
void loop_mod_fd(FdSrc* s, uint32_t events) {
	if (!s || s->events == events) return;
	s->events = events;
	struct epoll_event e = {.events = events, .data.ptr = s};
	epoll_ctl(ep, EPOLL_CTL_MOD, s->fd, &e);
}
void loop_del_fd(FdSrc* s) {
	if (!s || s->dead) return;
	epoll_ctl(ep, EPOLL_CTL_DEL, s->fd, NULL);
	s->dead = true; // may still be referenced by the current epoll batch
	vec_push(&graveyard, s);
}

static void heap_set(int i, Tmr* t) {
	heap.d[i] = t;
	t->idx = i + 1;
}
static void sift(int i) {
	Tmr* t = heap.d[i];
	while (i > 0 && heap.d[(i - 1) / 2]->due > t->due) {
		heap_set(i, heap.d[(i - 1) / 2]);
		i = (i - 1) / 2;
	}
	for (;;) {
		int c = 2 * i + 1;
		if (c >= heap.n) break;
		if (c + 1 < heap.n && heap.d[c + 1]->due < heap.d[c]->due) c++;
		if (heap.d[c]->due >= t->due) break;
		heap_set(i, heap.d[c]);
		i = c;
	}
	heap_set(i, t);
}
void timer_stop(Tmr* t) {
	if (!t->idx) return;
	int i = t->idx - 1;
	t->idx = 0;
	Tmr* last = heap.d[--heap.n];
	if (last != t) {
		heap_set(i, last);
		sift(i);
	}
}
void timer_start(Tmr* t, double delay, double interval, TimerFn fn, void* ud) {
	timer_stop(t);
	t->due = now_ms() + MAX(delay, 0);
	t->interval = interval;
	t->fn = fn;
	t->ud = ud;
	vec_push(&heap, t);
	t->idx = heap.n;
	sift(heap.n - 1);
}
static void run_timers(void) {
	double now = now_ms();
	for (int guard = 0; heap.n && heap.d[0]->due <= now && guard < 10000; guard++) {
		Tmr* t = heap.d[0];
		if (t->interval > 0) {
			t->due += t->interval;
			if (t->due < now) t->due = now + t->interval; // don't replay ticks missed during a stall
			sift(0);
		} else timer_stop(t);
		t->fn(t->ud);
	}
}

void loop_defer(DeferFn fn, void* ud) {
	typeof(*defers.d) x = {fn, ud};
	vec_push(&defers, x);
}
void loop_defer_cancel(DeferFn fn, void* ud) {
	for (int i = 0; i < defers.n; i++)
		if (defers.d[i].fn == fn && defers.d[i].ud == ud) defers.d[i].fn = NULL;
}
static void run_defers(void) {
	// Entries queued while running wait for the next pass, so a self-requeuing callback can't starve IO.
	int n = defers.n;
	for (int i = 0; i < n; i++) {
		typeof(*defers.d) x = defers.d[i];
		if (x.fn) x.fn(x.ud);
	}
	if (defers.n > n) memmove(defers.d, defers.d + n, (size_t) (defers.n - n) * sizeof *defers.d);
	defers.n -= n;
}

void loop_watch_child(pid_t pid, ChildFn fn, void* ud) {
	typeof(*children.d) x = {pid, fn, ud};
	vec_push(&children, x);
}
void loop_unwatch_child(pid_t pid) {
	for (int i = 0; i < children.n; i++)
		if (children.d[i].pid == pid) {
			vec_del(&children, i);
			return;
		}
}
static void on_signal(void* ud, int fd, uint32_t ev);
static void more_children(void* ud) { on_signal(NULL, sigfd, 0); }
static void on_signal(void* ud, int fd, uint32_t ev) {
	struct signalfd_siginfo si;
	while (read(fd, &si, sizeof si) == sizeof si) {
		if (si.ssi_signo != SIGCHLD) {
			loop_quit(0);
			continue;
		}
	}
	// All are reaped before any is reported: a handler that starts the next program could keep us here forever.
	struct { pid_t pid; int st; } ended[64];
	int n = 0;
	while (n < LEN(ended) && (ended[n].pid = waitpid(-1, &ended[n].st, WNOHANG)) > 0) n++;
	if (n == LEN(ended)) loop_defer(more_children, NULL);
	for (int k = 0; k < n; k++)
		for (int i = 0; i < children.n; i++)
			if (children.d[i].pid == ended[k].pid) {
				typeof(*children.d) c = children.d[i];
				vec_del(&children, i);
				c.fn(c.ud, ended[k].st);
				break;
			}
}

struct FileWatch { char *path, *dir; const char* base; WatchFn fn; void* ud; int wd, own; bool pending, writes; }; // own: watch of the file itself, -1 if none
static Vec(FileWatch*) watches;
static void fire_watch(void* ud) {
	FileWatch* w = ud;
	w->pending = false;
	w->fn(w->ud);
}
static void drop_wd(int wd) { // unless another watch uses it
	if (wd < 0) return;
	for (int i = 0; i < watches.n; i++)
		if (watches.d[i]->wd == wd || watches.d[i]->own == wd) return;
	inotify_rm_watch(inofd, wd);
}
static void watch_own(FileWatch* w) {
	int old = w->own;
	w->own = -1;
	int wd = inotify_add_watch(inofd, w->path, IN_MODIFY | IN_MASK_ADD);
	if (wd != old) drop_wd(old);
	w->own = wd;
}
static void on_inotify(void* ud, int fd, uint32_t ev) {
	_Alignas(struct inotify_event) char buf[16384];
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		for (char* p = buf; p < buf + n;) {
			struct inotify_event* e = (void*) p;
			p += sizeof *e + e->len;
			for (int i = 0; i < watches.n; i++) {
				FileWatch* w = watches.d[i];
				if (w->own == e->wd && w->own >= 0 && !e->len) {
					if (e->mask & IN_IGNORED) w->own = -1;
					if (!(e->mask & IN_MODIFY) || w->pending) continue;
				} else {
					if (w->wd != e->wd || !e->len || strcmp(w->base, e->name)) continue;
					if (w->writes && e->mask & (IN_CREATE | IN_MOVED_TO)) watch_own(w);
					if (w->pending) continue;
				}
				w->pending = true; // coalesce bursts from one save
				loop_defer(fire_watch, w);
			}
		}
}
FileWatch* watch_file(const char* path, bool writes, WatchFn fn, void* ud) {
	if (inofd < 0) {
		inofd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (inofd < 0) return NULL;
		__attribute__((used)) static FdSrc* src; // `used`: otherwise the store is optimised out and leak checkers complain
		src = loop_add_fd(inofd, EPOLLIN, on_inotify, NULL);
	}
	FileWatch* w = xcalloc(1, sizeof *w);
	char* real = realpath(path, NULL);
	w->path = real ? real : xstrdup(path);
	w->dir = path_dir(w->path);
	w->base = path_base(w->path);
	w->fn = fn;
	w->ud = ud;
	w->wd = inotify_add_watch(inofd, w->dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE | IN_MASK_ADD);
	w->own = -1;
	w->writes = writes;
	if (writes) watch_own(w);
	vec_push(&watches, w);
	return w;
}
void unwatch_file(FileWatch* w) {
	if (!w) return;
	for (int i = 0; i < watches.n; i++)
		if (watches.d[i] == w) {
			vec_del(&watches, i);
			break;
		}
	drop_wd(w->wd);
	if (w->own != w->wd) drop_wd(w->own);
	loop_defer_cancel(fire_watch, w);
	free(w->path);
	free(w->dir);
	free(w);
}

void loop_drain(void) { // at exit: what was put off still has to happen, but nothing may keep us here
	for (int i = 0; i < 100 && defers.n; i++) run_defers();
}
void loop_set_idle(void (*fn)(void)) { idle_fn = fn; }
void loop_init(void) {
	if (ep >= 0) return;
	ep = epoll_create1(EPOLL_CLOEXEC);
	sigset_t m;
	sigemptyset(&m);
	sigaddset(&m, SIGCHLD);
	sigaddset(&m, SIGTERM);
	sigaddset(&m, SIGINT);
	sigaddset(&m, SIGHUP);
	sigprocmask(SIG_BLOCK, &m, NULL);
	signal(SIGPIPE, SIG_IGN);
	sigfd = signalfd(-1, &m, SFD_NONBLOCK | SFD_CLOEXEC);
	extern FdSrc* loop_sigsrc;
	loop_sigsrc = loop_add_fd(sigfd, EPOLLIN, on_signal, NULL);
}
FdSrc* loop_sigsrc; // kept reachable for leak checkers
void loop_iterate(int timeout) {
	run_defers();
	if (idle_fn) idle_fn();
	if (quitting) return;
	if (defers.n) timeout = 0;
	if (heap.n) {
		double d = heap.d[0]->due - now_ms();
		int ms = d <= 0 ? 0 : d > 1e9 ? 1000000000 : (int) d + 1;
		if (timeout < 0 || ms < timeout) timeout = ms;
	}
	struct epoll_event ev[32];
	int n = epoll_wait(ep, ev, 32, timeout);
	for (int i = 0; i < n; i++) {
		FdSrc* s = ev[i].data.ptr;
		if (!s->dead) s->fn(s->ud, s->fd, ev[i].events);
	}
	run_timers();
	for (int i = 0; i < graveyard.n; i++) free(graveyard.d[i]);
	graveyard.n = 0;
}
int loop_run(void) {
	while (!quitting) loop_iterate(-1);
	return exit_code;
}
void loop_quit(int code) {
	quitting = true;
	exit_code = code;
}
bool loop_quitting(void) { return quitting; }

char** start_env;
static bool no_core;
static rlim_t core_soft; // the soft limit before loop_no_core
void loop_no_core(void) {
	struct rlimit r;
	if (no_core || getrlimit(RLIMIT_CORE, &r) < 0) return;
	core_soft = r.rlim_cur;
	r.rlim_cur = 0;
	no_core = !setrlimit(RLIMIT_CORE, &r);
}
void loop_core_back(void) { // in a child, before exec
	struct rlimit r;
	if (!no_core || getrlimit(RLIMIT_CORE, &r)) return;
	r.rlim_cur = core_soft;
	setrlimit(RLIMIT_CORE, &r);
}
static void child_exec(const SpawnOpts* o, int in, int out, int errfd, int report) {
	loop_core_back();
	sigset_t m;
	sigemptyset(&m);
	sigprocmask(SIG_SETMASK, &m, NULL);
	signal(SIGPIPE, SIG_DFL);
	if (in >= 0) dup2(in, 0);
	if (out >= 0) dup2(out, 1);
	if (errfd >= 0) dup2(errfd, 2);
	int e = 0;
	if (o->cwd && *o->cwd && chdir(o->cwd) < 0) e = errno;
	if (!e) {
		if (o->envp) execvpe(o->argv[0], (char* const*) o->argv, o->envp);
		else execvpe(o->argv[0], (char* const*) o->argv, start_env ? start_env : environ);
		e = errno;
	}
	if (write(report, &e, sizeof e) < 0) {}
	_exit(127);
}
pid_t spawn(const SpawnOpts* o) {
	int rep[2], pin[2] = {-1, -1}, pout[2] = {-1, -1}, perr[2] = {-1, -1};
	if (!o->argv || !o->argv[0]) return -EINVAL;
	if (pipe2(rep, O_CLOEXEC) < 0) return -errno;
	int e = 0;
	if ((o->in && pipe2(pin, O_CLOEXEC) < 0) || (o->out && pipe2(pout, O_CLOEXEC) < 0)
	    || (o->err && pipe2(perr, O_CLOEXEC) < 0))
		e = errno;
	pid_t pid = e ? -1 : fork();
	if (pid < 0 && !e) e = errno;
	if (pid == 0) {
		close(rep[0]);
		int nul = -1;
		if (!o->in || o->detach) nul = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (o->detach) {
			setsid();
			pid_t p2 = fork();
			if (p2) _exit(p2 < 0 ? 127 : 0);
		}
		child_exec(o, o->in ? pin[0] : nul, o->out ? pout[1] : o->detach ? nul : -1, o->err ? perr[1] : o->detach ? nul : -1, rep[1]);
	}
	close(rep[1]);
	if (pin[0] >= 0) close(pin[0]);
	if (pout[1] >= 0) close(pout[1]);
	if (perr[1] >= 0) close(perr[1]);
	if (pid > 0) {
		ssize_t r;
		int ce = 0;
		do r = read(rep[0], &ce, sizeof ce);
		while (r < 0 && errno == EINTR);
		if (r == sizeof ce) e = ce;
		if (o->detach || e) waitpid(pid, NULL, 0);
	}
	close(rep[0]);
	if (e) {
		if (pin[1] >= 0) close(pin[1]);
		if (pout[0] >= 0) close(pout[0]);
		if (perr[0] >= 0) close(perr[0]);
		return -e;
	}
	if (o->in) *o->in = pin[1];
	if (o->out) *o->out = pout[0];
	if (o->err) *o->err = perr[0];
	return pid;
}
