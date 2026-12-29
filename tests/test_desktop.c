// DesktopEntries over a private data directory. The argument vectors are those of the original's parseExecString, but for "" (kept here).
#include "host.h"
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void reg_desktop(void);
static char top[] = "/tmp/qs-desktop-XXXXXX";
static int fails, checks;
static QObj* root;
static const char* at(const char* rel) {
	static char b[4][256];
	static int i;
	i = (i + 1) % 4;
	snprintf(b[i], sizeof b[i], "%s/%s", top, rel);
	return b[i];
}
static void put(const char* rel, const char* text) {
	if (write_file(at(rel), text, strlen(text), false)) perror(rel), exit(2);
}
static char* eval(const char* code) {
	JSValue f = obj_get(root, "ev"), self = obj_js(root), a = js_str(code), r = js_callv(f, self, 1, (JSValueConst*) &a);
	char* s = js_cstr(r);
	JS_FreeValue(js, r), JS_FreeValue(js, a), JS_FreeValue(js, self), JS_FreeValue(js, f);
	return s;
}
static void is(int line, const char* code, const char* want, double ms) {
	double end = now_ms() + ms;
	char* s = eval(code);
	while (strcmp(s, want) && now_ms() < end) free(s), host_run(20), s = eval(code);
	checks++;
	if (strcmp(s, want)) fails++, printf("FAIL line %d: %s is '%.300s', expected '%s'\n", line, code, s, want);
	free(s);
}
#define IS(code, want) is(__LINE__, code, want, 0)
#define WAIT(code, want) is(__LINE__, code, want, 5000)
#define APP(name, rest) "[Desktop Entry]\nType=Application\nName=" name "\n" rest

static const struct { const char *exec, *want; } vecs[] = {
	{"prog --name %c %i --opt \"\" end %k", "[\"prog\",\"--name\",\"--opt\",\"\",\"end\"]"},
	{"firefox %u", "[\"firefox\"]"},
	{"/usr/bin/env FOO=bar app --flag=%f x", "[\"/usr/bin/env\",\"FOO=bar\",\"app\",\"--flag=\",\"x\"]"},
	{"\"/opt/My App/run\" --new-window %U", "[\"/opt/My App/run\",\"--new-window\"]"},
	{"sh -c \"echo \\\\\"hi\\\\\" \\\\$HOME\"", "[\"sh\",\"-c\",\"echo \\\"hi\\\" $HOME\"]"},
	{"app 100%% %%f", "[\"app\",\"100%\",\"%f\"]"},
	{"\"run %f 5%%\" tail", "[\"run %f 5%%\",\"tail\"]"},
	{"app 'single quoted' \"double 'inner'\"", "[\"app\",\"single quoted\",\"double inner\"]"},
	{"app a\\ b c\\\\d", "[\"app\",\"a b\",\"c\\\\d\"]"},
	{"app \"tab\\\\tx\" \"sp\\sx\\ny\"", "[\"app\",\"tabtx\",\"sp x\\ny\"]"},
	{"app \"back\\\\\\\\slash\" \"one\\\\x\"", "[\"app\",\"back\\\\slash\",\"onex\"]"},
	{"app pre\"mid dle\"post   spaced", "[\"app\",\"premid dlepost\",\"spaced\"]"},
	{"app %\xc3\xa8%d-%n end%", "[\"app\",\"-\",\"end\"]"},
	{"app \"it's\" done", "[\"app\",\"its done\"]"},
	{"app \"unclosed arg %u", "[\"app\",\"unclosed arg %u\"]"},
	{"app '' \"\" x\"\"y %f", "[\"app\",\"\",\"\",\"xy\"]"},
	{"app ; rm -rf $HOME && `id` | cat > /x * ~ #", "[\"app\",\";\",\"rm\",\"-rf\",\"$HOME\",\"&&\",\"`id`\",\"|\",\"cat\",\">\",\"/x\",\"*\",\"~\",\"#\"]"},
	{"  lead \"\" %F", "[\"lead\",\"\"]"},
};
static char* hostile(bool actions) { // just below the size that is refused
	enum { MAX = (1 << 20) - 100 };
	Buf b = {0};
	buf_puts(&b, APP("Hostile", ""));
	if (actions) {
		buf_puts(&b, "Actions=");
		for (int i = 0; b.n < MAX / 2; i++) buf_printf(&b, "a%d;", i);
		for (int i = 0; b.n < MAX; i++) buf_printf(&b, "\n[Desktop Action a%d]\nName=n", i);
	} else
		for (int i = 0; b.n < MAX; i++) buf_printf(&b, "K%d=v\n", i);
	return b.d;
}
int main(void) {
	if (!mkdtemp(top)) return 2;
	unsetenv("LC_ALL"), unsetenv("LC_MESSAGES"), setenv("LANG", "it_IT.UTF-8", 1);
	setenv("XDG_DATA_HOME", at("home"), 1), setenv("XDG_DATA_DIRS", at("late/share"), 1);
	mkdirs(at("home/applications/sub"), 0755);
	put("home/applications/a.desktop", APP("A", "Name[it]=Aa\nName[de]=Ah\nComment=x\\ny\nActions=one;none;two;\nIcon=pic\nCategories=X;Y;\n[Other]\nName=no\n[Desktop Action two]\nName=Two\nExec=t %u 2\n[Desktop Action one]\nName=One\n"));
	put("home/applications/spaced.desktop", "[Desktop Entry]\n Type = Application \n Name\t=  Spaced out \nNoDisplay = true\nExec = run  me\n");
	put("home/applications/hidden.desktop", APP("H", "Hidden=true\n"));
	put("home/applications/sub/deep.desktop", APP("Deep", ""));
	if (symlink(".", at("home/applications/l1")) || symlink(".", at("home/applications/l2")) || symlink("..", at("home/applications/sub/up"))) return 2;
	for (int i = 0; i < LEN(vecs); i++) {
		char name[64], text[512];
		snprintf(name, sizeof name, "home/applications/v%02d.desktop", i), snprintf(text, sizeof text, APP("V", "NoDisplay=true\nExec=%s\n"), vecs[i].exec);
		put(name, text);
	}
	for (int i = 0; i < 2; i++) {
		char* t = hostile(i);
		put(i ? "home/applications/acts.desktop" : "home/applications/keys.desktop", t);
		free(t);
	}
	put("T.qml", "import QtQml\nimport Quickshell\nQtObject {\n	property var e\n	property var a1\n	function ev(s) { try { return String(eval(s)) } catch (x) { return String(x) } }\n}\n");
	loop_init();
	engine_init();
	reg_qtcore();
	reg_desktop();
	root = host_load(at("T.qml"));
	clock_t c = clock();
	IS("DesktopEntries.applications.values.map(e => e.id).join()", "a,acts,keys,sub-deep");
	double cpu = (double) (clock() - c) / CLOCKS_PER_SEC;
	checks++;
	if (cpu > 1) fails++, printf("FAIL the scan took %.1f s\n", cpu);
	IS("e = DesktopEntries.byId('a'); [e.name,e.comment,e.icon,e.categories.join('+'),e.actions.map(a => a.id + '=' + a.name + '=' + JSON.stringify(a.command)).join('+')].join()", "Aa,x\\ny,pic,X+Y,one=One=[]+two=Two=[\"t\",\"2\"]");
	IS("DesktopEntries.byId('spaced').name + '|' + DesktopEntries.byId('spaced').command", "Spaced out|run,me");
	IS("DesktopEntries.byId('acts').actions.length", "64");
	for (int i = 0; i < LEN(vecs); i++) {
		char code[80];
		snprintf(code, sizeof code, "JSON.stringify(DesktopEntries.byId('v%02d').command)", i);
		is(__LINE__, code, vecs[i].want, 0);
	}
	// entries belong to the module
	IS("DesktopEntries.byId('a').destroy()", "Error: Invalid attempt to destroy() an indestructible object");
	IS("DesktopEntries.applications.destroy()", "Error: Invalid attempt to destroy() an indestructible object");
	host_run(20);
	IS("DesktopEntries.byId('a').name + DesktopEntries.applications.values.length", "Aa4");
	// changes, and a directory that was not there at the start
	IS("e = DesktopEntries.byId('a'); a1 = e.actions[0]; ''", "");
	put("home/applications/a.desktop", APP("B", "Actions=one\n[Desktop Action one]\nName=Uno\n"));
	WAIT("DesktopEntries.byId('a').name", "B");
	IS("[DesktopEntries.byId('a') === e, e.actions.length, e.actions[0] === a1, a1.name].join()", "true,1,true,Uno");
	mkdirs(at("late"), 0755);
	host_run(150);
	mkdirs(at("late/share/applications"), 0755);
	host_run(150);
	put("late/share/applications/z.desktop", APP("Z", ""));
	put("late/share/applications/a.desktop", APP("Lower", "")); // the first directory wins
	WAIT("DesktopEntries.applications.values.map(e => e.id).join()", "a,acts,keys,sub-deep,z");
	IS("DesktopEntries.byId('a').name", "B");
	unlink(at("late/share/applications/z.desktop"));
	WAIT("DesktopEntries.byId('z')", "null");
	obj_destroy(root);
	engine_shutdown();
	char* rm[] = {"rm", "-rf", "--", top, NULL};
	if (!fork()) execvp("rm", rm), _exit(1);
	printf("desktop: %d checks, %d failures\n", checks, fails);
	return fails != 0;
}
