// loop: single-threaded epoll event loop with timers, child processes and file watches.
#pragma once
#include "base.h"
#include <sys/epoll.h>
#include <sys/types.h>

typedef void (*FdFn)(void* ud, int fd, uint32_t events);
typedef struct FdSrc FdSrc;
FdSrc* loop_add_fd(int fd, uint32_t events, FdFn fn, void* ud);
void loop_mod_fd(FdSrc* s, uint32_t events);
void loop_del_fd(FdSrc* s); // does not close the fd

typedef void (*TimerFn)(void* ud);
typedef struct Tmr { double due; double interval; TimerFn fn; void* ud; int idx; } Tmr; // embed; zero-init
void timer_start(Tmr* t, double delay_ms, double interval_ms, TimerFn fn, void* ud); // restarts if running
void timer_stop(Tmr* t);
static inline bool timer_active(const Tmr* t) { return t->idx > 0; }

typedef void (*DeferFn)(void* ud);
void loop_defer(DeferFn fn, void* ud);
void loop_defer_cancel(DeferFn fn, void* ud); // only calls of that function
void loop_drain(void);

typedef void (*ChildFn)(void* ud, int status);
void loop_watch_child(pid_t pid, ChildFn fn, void* ud);
void loop_unwatch_child(pid_t pid); // still reaped

// Watches a path through its parent directory, so replace-by-rename and late creation are seen.
typedef void (*WatchFn)(void* ud);
typedef struct FileWatch FileWatch;
FileWatch* watch_file(const char* path, bool writes, WatchFn fn, void* ud); // writes: also tell of writes while the writer has it open
void unwatch_file(FileWatch* w);

// Called before every sleep until it returns; used to flush rendering and protocol buffers.
void loop_set_idle(void (*fn)(void));
void loop_init(void);
int loop_run(void);
void loop_iterate(int timeout_ms);
void loop_quit(int code);
bool loop_quitting(void);

typedef struct {
	const char* const* argv;
	const char* cwd;           // NULL = inherit
	char* const* envp;         // NULL = inherit
	int *in, *out, *err;       // non-NULL → pipe created, parent end returned
	bool detach;               // double-fork, own session, no pipes
} SpawnOpts;
pid_t spawn(const SpawnOpts* o); // -errno on failure (including exec failure)
void loop_no_core(void); // passwords pass through here: no core dumps of this process; spawned programs keep the old limit
void loop_core_back(void);
extern char** start_env; // the environment for programs we start; NULL: the current one
int set_nonblock(int fd);
