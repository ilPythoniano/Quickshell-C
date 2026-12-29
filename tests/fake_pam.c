// A stand-in for libpam. tests/test_auth.c points the PamContext child at it; the config name picks the behaviour.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

struct pam_message { int style; const char* msg; };
struct pam_response { char* resp; int code; };
struct pam_conv { int (*conv)(int, const struct pam_message**, struct pam_response**, void*); void* ud; };
enum { OK = 0, SYSTEM_ERR = 4, AUTH_ERR = 7, AUTHINFO_UNAVAIL = 9, MAXTRIES = 11, CONV_ERR = 19 };
enum { ECHO_OFF = 1, ECHO_ON, ERROR_MSG, TEXT_INFO };
enum { SOCK = 3 }; // the child's end of the socket: for what a sane child would never send
#define SECRET "hunter2-\u00e9\U0001F600"

static struct { struct pam_conv conv; char mode[64], user[128], dir[4096]; } h;

int pam_start_confdir(const char* service, const char* user, const struct pam_conv* conv, const char* dir, void** out);
int pam_start_confdir(const char* service, const char* user, const struct pam_conv* conv, const char* dir, void** out) {
	if (!strcmp(service, "startfail")) return SYSTEM_ERR;
	h.conv = *conv;
	snprintf(h.mode, sizeof h.mode, "%s", service);
	snprintf(h.user, sizeof h.user, "%s", user);
	snprintf(h.dir, sizeof h.dir, "%s", dir);
	*out = &h;
	return OK;
}
int pam_end(void* p, int r);
int pam_end(void* p, int r) { return p != &h || r < 0; }
const char* pam_strerror(void* p, int r);
const char* pam_strerror(void* p, int r) { return "fake error"; }

// Sends one message. Prompts: true when the answer is `want`.
static int say(int style, const char* text, const char* want) {
	const struct pam_message m = {style, text}, *pm = &m;
	struct pam_response* r = NULL;
	if (h.conv.conv(1, &pm, &r, h.conv.ud) != OK || !r) _exit(9);
	int same = want ? r->resp && !strcmp(r->resp, want) : !r->resp;
	free(r->resp);
	free(r);
	return same;
}
static void raw(uint32_t len, int type, int arg, const char* body, size_t n) {
	unsigned char b[64] = {0};
	memcpy(b, &len, 4), b[4] = (unsigned char) type, b[5] = (unsigned char) arg;
	memcpy(b + 8, body, n);
	if (write(SOCK, b, 8 + n) < 0) _exit(9);
}
static _Noreturn void hang(void) {
	for (;;) pause();
}
static int is(const char* mode) { return !strcmp(h.mode, mode); }

int pam_authenticate(void* p, int flags);
int pam_authenticate(void* p, int flags) {
	if (p != &h || flags) return SYSTEM_ERR;
	if (is("probe")) return say(TEXT_INFO, "this is fake-pam", NULL) ? OK : AUTH_ERR;
	if (is("ok") || is("other")) return say(ECHO_OFF, "Password: ", SECRET) ? OK : AUTH_ERR;
	if (is("empty")) return say(ECHO_OFF, "Password: ", "") ? OK : AUTH_ERR;
	if (is("fail")) return AUTH_ERR;
	if (is("lasterror")) return say(ERROR_MSG, "locked", NULL) ? AUTH_ERR : SYSTEM_ERR;
	if (is("maxtries")) return MAXTRIES;
	if (is("autherr")) return AUTHINFO_UNAVAIL;
	if (is("two")) {
		if (!say(ECHO_ON, "Login: ", "bob")) return AUTH_ERR;
		return say(ECHO_OFF, "Password: ", SECRET) ? OK : AUTH_ERR;
	}
	if (is("array")) { // everything in one call
		const struct pam_message m[] = {{TEXT_INFO, "hello"}, {ERROR_MSG, "bad thing"}, {ECHO_ON, "Login: "}, {ECHO_OFF, NULL}};
		const struct pam_message* pm[] = {&m[0], &m[1], &m[2], &m[3]};
		struct pam_response* r = NULL;
		if (h.conv.conv(4, pm, &r, h.conv.ud) != OK) return CONV_ERR;
		int good = !r[0].resp && !r[1].resp && !strcmp(r[2].resp, "bob") && !strcmp(r[3].resp, SECRET);
		free(r[2].resp), free(r[3].resp), free(r);
		return good ? OK : AUTH_ERR;
	}
	if (is("badstyle")) {
		const struct pam_message m = {42, "x"}, *pm = &m;
		struct pam_response* r = NULL;
		return h.conv.conv(1, &pm, &r, h.conv.ud) == CONV_ERR && !r ? OK : AUTH_ERR;
	}
	if (is("child")) { // what the module finds itself in
		char t[8192], fds[256] = "";
		sigset_t s;
		sigprocmask(SIG_SETMASK, NULL, &s);
		int blocked = 0;
		for (int i = 1; i < NSIG; i++) blocked += sigismember(&s, i) == 1;
		for (int i = 0; i < 1024; i++)
			if (fcntl(i, F_GETFD) >= 0) snprintf(fds + strlen(fds), sizeof fds - strlen(fds), "%d,", i);
		pid_t pid = fork();
		if (!pid) abort();
		int st = 0;
		waitpid(pid, &st, 0);
		snprintf(t, sizeof t, "fds=%s blocked=%d signal=%d core=%d user=%s dir=%s", fds, blocked, WTERMSIG(st), !!WCOREDUMP(st), h.user, h.dir);
		say(TEXT_INFO, t, NULL);
		return OK;
	}
	if (is("crash")) say(TEXT_INFO, "before", NULL), raise(SIGSEGV);
	if (is("crashprompt")) say(ECHO_OFF, "Password: ", SECRET), raise(SIGSEGV);
	if (is("quit")) _exit(0);
	if (is("holder")) { // a leftover process keeps the socket open
		if (!fork()) usleep(700000), _exit(0);
		_exit(0);
	}
	if (is("cut")) raw(100, 0, TEXT_INFO, "only this", 9), _exit(0);
	if (is("cuthead")) {
		if (write(SOCK, "\1\0\0", 3) < 0) {}
		_exit(0);
	}
	if (is("stall")) raw(100, 0, TEXT_INFO, "only this", 9), hang();
	if (is("toolong")) raw((16 << 10) + 1, 0, TEXT_INFO, "x", 1), hang();
	if (is("hugelen")) raw(UINT32_MAX, 0, TEXT_INFO, "x", 1), hang();
	if (is("badtype")) raw(0, 7, TEXT_INFO, "", 0), hang();
	if (is("badarg")) raw(0, 0, 9, "", 0), hang();
	if (is("exitbody")) raw(1, 1, 0, "x", 1), hang();
	if (is("badcode")) raw(0, 1, 200, "", 0), hang();
	if (is("bytes")) { // one byte at a time
		static const char m[] = "\5\0\0\0\0\4\0\0hello";
		for (size_t i = 0; i < sizeof m - 1; i++) {
			if (write(SOCK, m + i, 1) < 0) _exit(9);
			usleep(3000);
		}
		return OK;
	}
	if (is("big")) { // the cut at 16384 bytes falls inside a character
		char* t = malloc(100002);
		t[0] = 'x', t[100001] = 0;
		for (int i = 0; i < 50000; i++) memcpy(t + 1 + i * 2, "\xc3\xa9", 2);
		say(ERROR_MSG, t, NULL);
		free(t);
		return OK;
	}
	if (is("garbage")) return say(TEXT_INFO, "a\xff\xc3(b", NULL) ? OK : AUTH_ERR;
	if (is("burst")) {
		for (int i = 0; i < 300; i++) {
			char t[16];
			snprintf(t, sizeof t, "m%d", i);
			say(TEXT_INFO, t, NULL);
		}
		return OK;
	}
	if (is("hang")) {
		signal(SIGTERM, SIG_IGN);
		say(TEXT_INFO, "touch the key", NULL);
		hang();
	}
	if (is("hangafter")) say(ECHO_OFF, "Password: ", SECRET), hang();
	return SYSTEM_ERR;
}
