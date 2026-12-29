// Files as they are while somebody edits them: whatever is on the disk gives an error or an object, and never stops the program.
#include "host.h"
#include <sys/stat.h>

static char top[] = "/tmp/qs-loader-XXXXXX";
static int fails, checks;
static const char* at(const char* rel) {
	static char b[256];
	snprintf(b, sizeof b, "%s/%s", top, rel);
	return b;
}
static void put(const char* rel, const char* text) {
	char* dir = path_dir(at(rel));
	mkdirs(dir, 0755);
	free(dir);
	if (write_file(at(rel), text, strlen(text), false)) perror(rel), exit(2);
}
// Loads a file as a new configuration would, and lets everything of it go again. `want`: part of the error, or what `r` holds.
static void load(int line, const char* rel, bool good, const char* want) {
	void* old = docs_stash();
	char *e = NULL, *s = NULL;
	Doc* d = doc_load(at(rel), &e);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (o) {
		host_run(5);
		JSValue v = obj_get(o, "r");
		s = js_cstr(v);
		JS_FreeValue(js, v);
	}
	checks++;
	if (!!o != good || !strstr(o ? s : e ? e : "", want)) fails++, printf("FAIL line %d: %s gives %s '%s', expected '%s'\n", line, rel, o ? "an object with" : "the error", o ? s : e ? e : "", want);
	obj_destroy(o);
	host_run(5);
	docs_drop(docs_stash());
	docs_restore(old);
	free(s);
	free(e);
}
#define GOOD(rel, want) load(__LINE__, rel, true, want)
#define BAD(rel, want) load(__LINE__, rel, false, want)
#define ITEM(body) "import QtQuick\nItem { property var r: 'ok'\n" body " }\n"

int main(void) {
	if (!mkdtemp(top)) return 2;
	shell_root = xstrdup(top);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	alarm(60); // a read that waits for ever
	put("Ok.qml", ITEM(""));
	GOOD("Ok.qml", "ok");
	BAD("None.qml", "No such file");
	put("Half.qml", "import QtQuick\nItem {\n	Item {");
	BAD("Half.qml", "Half.qml:3");
	put("Empty.qml", "");
	BAD("Empty.qml", "expected a root object");

	// not files
	put("pipes/x", "");
	mkfifo(at("pipes/Foo.qml"), 0600), mkfifo(at("pipes/a.js"), 0600), mkfifo(at("half/x"), 0600);
	mkdirs(at("pipes/Dir.qml"), 0755);
	put("Pipe1.qml", "import \"pipes\"\nFoo { }\n");
	BAD("Pipe1.qml", "Foo.qml: Invalid argument");
	put("Pipe2.qml", "import \"pipes/a.js\" as A\n" ITEM(""));
	BAD("Pipe2.qml", "Pipe2.qml:1: Script pipes/a.js unavailable");
	put("Pipe3.qml", "import \"pipes\"\nDir { }\n");
	BAD("Pipe3.qml", "Dir");
	put("mapped/Real.qml", ITEM(""));
	mkfifo(at("mapped/qmldir"), 0600);
	put("Pipe4.qml", "import \"mapped\"\nReal { }\n");
	GOOD("Pipe4.qml", "ok");

	// what contains itself
	put("Self.qml", ITEM("Self { }"));
	BAD("Self.qml", "Self is instantiated recursively");
	put("Ping.qml", ITEM("Pong { }")), put("Pong.qml", ITEM("Item { Ping { } }"));
	BAD("Ping.qml", "instantiated recursively");
	put("Loop.qml", "Loop { }"), put("Aa.qml", "Bb { }"), put("Bb.qml", "Aa { }");
	BAD("Loop.qml", "instantiated recursively");
	put("Ask.qml", ITEM("Component.onCompleted: r = String(Aa.Foo) + String(Loop.Foo)"));
	GOOD("Ask.qml", "undefinedundefined");
	put("One.qml", "pragma Singleton\n" ITEM("property QtObject o: One { }"));
	put("Two.qml", ITEM("Component.onCompleted: r = String(One)"));
	GOOD("Two.qml", "null");
	put("Made.qml", ITEM("One { }"));
	BAD("Made.qml", "Composite Singleton Type One is not creatable");
	put("Inside.qml", ITEM("property bool deeper: true; property Component c: Component { Inside { deeper: false } }\nComponent.onCompleted: if (deeper) r = c.createObject(null).r + '!'"));
	GOOD("Inside.qml", "ok!");

	// a file that does not load is not skipped for another of that name
	put("good/Foo.qml", ITEM("")), put("half/Foo.qml", "import QtQuick\nItem {");
	put("Mask.qml", "import \"good\"\nimport \"half\"\nFoo { }\n");
	BAD("Mask.qml", "Foo.qml:2");
	put("Mask2.qml", "import \"half\"\nimport \"good\"\nFoo { }\n");
	GOOD("Mask2.qml", "ok");

	// scripts load with the document
	put("bad.js", "function f( {\n"), put("fine.js", "let n = 5\nfunction f() { return ++n }\n");
	put("Script1.qml", "import QtQuick\nimport \"bad.js\" as Bad\nItem { }\n");
	BAD("Script1.qml", "Script1.qml:2: Script bad.js unavailable");
	put("Script2.qml", "import \"none.js\" as None\n" ITEM(""));
	BAD("Script2.qml", "Script2.qml:1: Script none.js unavailable");
	put("needs.js", ".import \"none.js\" as N\n"), put("Script3.qml", "import \"needs.js\" as A\n" ITEM(""));
	BAD("Script3.qml", "needs.js:1: Script none.js unavailable");
	put("p.js", ".import \"q.js\" as Q\nvar t = typeof Q\nfunction f() { return Q.g() + t }\n"), put("q.js", ".import \"p.js\" as P\nvar t = typeof P\nfunction g() { return t }\n");
	put("Script4.qml", "import \"p.js\" as A\n" ITEM("Component.onCompleted: r = A.f()"));
	GOOD("Script4.qml", "object"); // Qt refuses this
	put("throws.js", "var a = 1\nthrow new Error('no')\n"), put("Script5.qml", "import \"throws.js\" as A\n" ITEM("Component.onCompleted: r = 'a' + A.a"));
	GOOD("Script5.qml", "a1");
	put("Script6.qml", "import \"fine.js\" as A\n" ITEM("property Component c: Item { property int n: A.f() }\nComponent.onCompleted: { const k = c.createObject(this); k.destroy(); r = k.n + ' ' + A.f() }"));
	GOOD("Script6.qml", "6 7");

	// imports of what is not there
	put("Dir1.qml", "import QtQuick\nimport \"nothere\"\nItem { }\n");
	BAD("Dir1.qml", "Dir1.qml:2: \"nothere\": no such directory");
	put("Dir2.qml", "import qs.nothere\nimport QtQuick\nItem { }\n");
	BAD("Dir2.qml", "Dir2.qml:1: module \"qs.nothere\" is not installed");
	put("State.qml", "pragma Singleton\n" ITEM("property int hits: 0")); // one instance, however it is reached
	put("in/User.qml", "import QtQuick\nimport qs\nItem { function hit() { return ++State.hits } }\n");
	put("in/Other.qml", "import QtQuick\nimport \"..\"\nItem { function hit() { return ++State.hits } }\n");
	put("Same.qml", "import \"in\"\nimport \"./in/../in\" as X\n" ITEM("User { id: u } X.Other { id: v }\nComponent.onCompleted: r = 'hits ' + (++State.hits) + u.hit() + v.hit()"));
	GOOD("Same.qml", "hits 123");

	free(shell_root), shell_root = NULL;
	engine_shutdown();
	char* rm[] = {"rm", "-rf", "--", top, NULL};
	if (!fork()) execvp("rm", rm), _exit(1);
	printf("loader: %d checks, %d failures\n", checks, fails);
	return fails != 0;
}
