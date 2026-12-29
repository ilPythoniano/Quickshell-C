// TextInput through its input handlers: keys, mouse, input method, undo, and no password left in freed memory.
// With -DWRAP and --wrap for the functions below, also the clipboard, the blinking and the input method state.
#include "host.h"
#include "font.h"
#include "scene.h"
#include "wl.h"
#if defined(__SANITIZE_ADDRESS__)
// the runtime has these, but not every compiler ships <sanitizer/allocator_interface.h>
int __sanitizer_install_malloc_and_free_hooks(void (*m)(const volatile void*, size_t), void (*f)(const volatile void*));
size_t __sanitizer_get_allocated_size(const volatile void* p);
#endif
extern TypeDef t_textinput, t_textedit;
static int fails, checks;
#define CHECK(c) (checks++, (c) ? 0 : (fails++, printf("FAIL line %d: %s\n", __LINE__, #c)))
#define TEXT(s) CHECK(!strcmp(get(ed, "text"), s))

static uint16_t needle[6] = {'h', 'u', 'n', 't', 'e', 'r'};
static int leaked;
static bool watching;
#if defined(__SANITIZE_ADDRESS__)
static void on_malloc(const volatile void* p, size_t n) {}
static void on_free(const volatile void* p) { // the block is still readable here
	if (!watching || !p) return;
	watching = false;
	size_t n = __sanitizer_get_allocated_size(p);
	if (memmem((const void*) p, n, needle, sizeof needle) || memmem((const void*) p, n, "hunter", 6)) leaked++;
	watching = true;
}
#endif

static Item* ed;
static char* get(Item* it, const char* name) { // valid until the fourth next call
	static char* s[4];
	static int i;
	JSValue v = obj_get(&it->o, name);
	free(s[i = (i + 1) % 4]);
	s[i] = js_cstr(v);
	JS_FreeValue(js, v);
	return s[i];
}
static int num(const char* name) { return atoi(get(ed, name)); }
static bool on(const char* name) { return !strcmp(get(ed, name), "true"); }
static void put(const char* name, JSValue v) { obj_set(&ed->o, name, v); }
static void fresh_as(TypeDef* t, const char* text) {
	if (ed) obj_destroy(&ed->o);
	ed = item_new(t, NULL);
	put("text", js_str(text));
	put("activeFocusOnPress", JS_FALSE);
}
static void fresh(const char* text) { fresh_as(&t_textinput, text); }
static bool key(int k, int mods, const char* text) {
	KeyEvent e = {.key = k, .mods = mods, .text = text, .down = true};
	return ed->vt->key(ed, &e);
}
static void type(const char* s) {
	for (; *s; s++) key(*s, 0, (char[2]) {*s, 0});
}
static void mouse_at(int kind, double x, double y, int button, int mods, int clicks, double time) {
	PtrEvent e = {.kind = kind, .x = x, .wx = x, .y = y, .wy = y, .button = button, .buttons = kind == 2 ? 0 : button, .mods = mods, .clicks = clicks, .time = time};
	if (kind == 0) CHECK(ed->vt->press(ed, &e));
	else if (kind == 1) ed->vt->move(ed, &e);
	else ed->vt->release(ed, &e);
}
static void mouse(int kind, double x, int button, int mods, int clicks, double time) { mouse_at(kind, x, 5, button, mods, clicks, time); }
static void focus(bool in) {
	set_bool(&ed->o, IT_FOCUS, in), set_bool(&ed->o, IT_ACTIVEFOCUS, in);
	ed->vt->focus(ed, in);
}
static int n_accepted, n_finished, n_edited;
static void count(void* ud, QObj* o, int argc, JSValueConst* argv) { ++*(int*) ud; }

// ---- TextEdit: the expected values are real Qt's ----
enum { K_TAB = 0x01000001, K_BACK = 0x01000003, K_RET, K_DEL = 0x01000007, K_HOME = 0x01000010, K_END, K_LEFT, K_UP, K_RIGHT, K_DOWN };
enum { C = MOD_CTRL, S = MOD_SHIFT, UNDO = 2, REDO = 1 };
static char logged[512];
static void note(void* ud, QObj* o, int argc, JSValueConst* argv) {
	size_t n = strlen(logged);
	char* a = argc && *(char*) ud == 'l' ? js_cstr(argv[0]) : NULL;
	snprintf(logged + n, sizeof logged - n, "%s%s%s,", (char*) ud, a ? " " : "", a ? a : "");
	free(a);
}
static void watch(void) {
	obj_connect(&ed->o, sig_find(&ed->o, "cursorPositionChanged"), note, "cp");
	obj_connect(&ed->o, sig_find(&ed->o, "textEdited"), note, "ed");
	obj_connect(&ed->o, sig_find(&ed->o, "linkActivated"), note, "la");
	obj_connect(&ed->o, sig_find(&ed->o, "linkHovered"), note, "lh");
	*logged = 0;
}
static bool log_is(const char* want) { // and starts over
	bool ok = !strcmp(logged, want);
	if (!ok) printf("signals: got %s, Qt %s\n", logged, want);
	return *logged = 0, ok;
}
static bool is(const char* text, int cur, int a, int b, int hist) { // text NULL and hist -1: not looked at
	int h = on("canUndo") * UNDO + on("canRedo"), c = num("cursorPosition"), s = num("selectionStart"), e = num("selectionEnd");
	const char* t = get(ed, "text");
	bool ok = (!text || !strcmp(t, text)) && c == cur && s == a && e == b && (hist < 0 || h == hist);
	if (!ok) printf("got '%s' c=%d s=%d,%d h=%d, Qt '%s' c=%d s=%d,%d h=%d\n", t, c, s, e, h, text ? text : "", cur, a, b, hist);
	return ok;
}
#define IS(text, cur, hist) CHECK(is(text, cur, cur, cur, hist))
#define SEL(text, cur, a, b, hist) CHECK(is(text, cur, a, b, hist))
#define AT(cur) IS(NULL, cur, -1)
static void go(int pos) { put("cursorPosition", JS_NewInt32(js, pos)); }
static void set(const char* text) { put("text", js_str(text)); }
static double call(const char* name, int argc, int a, int b, const char* part) { // part: a member of the result
	JSValue f = obj_get(&ed->o, name), self = obj_js(&ed->o), args[2] = {JS_NewInt32(js, a), JS_NewInt32(js, b)}, r = js_callv(f, self, argc, args);
	double x = part ? js_prop_num(r, part, -1) : 0;
	JS_FreeValue(js, r), JS_FreeValue(js, f), JS_FreeValue(js, self);
	return x;
}
static double clock_ = 10000;
static void press(double x, double y, int mods, int clicks) { mouse_at(0, x, y, 1, mods, clicks, clock_ += clicks == 2 ? 50 : 5000); }
static void drag(double x, double y) { mouse_at(1, x, y, 1, 0, 1, clock_ += 10); }
static void drop(double x, double y) { mouse_at(2, x, y, 1, 0, 1, clock_ += 10); }
static void click(double x, double y, int mods, int clicks) { press(x, y, mods, clicks), drop(x, y); }
static void third(double x, double y) { mouse_at(0, x, y, 1, 0, 1, clock_ += 50); }

static void te_keys(void) {
	fresh_as(&t_textedit, "hello world\nab\nlonger line\nend"), focus(true), CHECK(on("cursorVisible"));
	go(8), key(K_DOWN, 0, NULL), AT(14); // the wanted column survives a short line
	key(K_DOWN, 0, NULL), AT(24), key(K_DOWN, 0, NULL), AT(30), CHECK(!key(K_DOWN, 0, NULL)), AT(30);
	key(K_UP, 0, NULL), AT(24), key(K_UP, 0, NULL), key(K_UP, 0, NULL), AT(8), CHECK(!key(K_UP, 0, NULL)), AT(8);
	key(K_DOWN, S, NULL), SEL(NULL, 14, 8, 14, -1), key(K_DOWN, 0, NULL), AT(24), key(K_UP, S, NULL), key(K_UP, 0, NULL), AT(8);
	go(3), key(K_UP, 0, NULL), AT(3), key(K_UP, S, NULL), AT(3);
	go(28), key(K_DOWN, 0, NULL), AT(28), key(K_DOWN, S, NULL), SEL(NULL, 30, 28, 30, -1);
	go(16), key(K_END, 0, NULL), AT(26), key(K_HOME, S, NULL), SEL(NULL, 15, 15, 26, -1);
	key(K_END, C, NULL), AT(30), key(K_HOME, C | S, NULL), SEL(NULL, 0, 0, 30, -1), go(0), AT(0);
	key(0x01000017, 0, NULL), AT(0), key(0x01000016, 0, NULL), AT(0); // page down, page up
	go(12), key(K_LEFT, 0, NULL), AT(11), key(K_RIGHT, 0, NULL), AT(12), key(K_RIGHT, C, NULL), AT(14), key(K_RIGHT, C, NULL), AT(15);
	key(K_LEFT, C, NULL), key(K_LEFT, C, NULL), IS("hello world\nab\nlonger line\nend", 12, 0);

	watch(), set("abc"), CHECK(log_is("cp,")), go(1), type("xy"), IS("axybc", 3, UNDO), CHECK(log_is("cp,cp,ed,cp,ed,"));
	key(K_RET, 0, "\r"), IS("axy\nbc", 4, UNDO), key(K_TAB, 0, "\t"), IS("axy\n\tbc", 5, UNDO), type("z"), IS("axy\n\tzbc", 6, UNDO);
	key('Z', C, NULL), IS("axy\nbc", 4, UNDO | REDO), key('Z', C, NULL), IS("axybc", 3, UNDO | REDO), key('Z', C, NULL), IS("abc", 1, REDO);
	key('Z', C | S, NULL), IS("axybc", 3, UNDO | REDO), key('Z', C | S, NULL), key('Z', C | S, NULL), IS("axy\n\tzbc", 6, UNDO);
	set("abcdef"), go(3), key(K_DEL, 0, NULL), key(K_DEL, 0, NULL), IS("abcf", 3, UNDO), key('Z', C, NULL), IS("abcdef", 5, REDO), key('Z', C | S, NULL), IS("abcf", 3, UNDO);
	key(K_BACK, 0, NULL), key(K_BACK, 0, NULL), IS("af", 1, UNDO), key('Z', C, NULL), IS("abcdef", 5, REDO);
	call("select", 2, 1, 3, NULL), type("Q"), IS("aQdef", 2, UNDO), key('Z', C, NULL), IS("abcdef", 3, REDO), key('Z', C | S, NULL), IS("aQdef", 2, UNDO);
	set("abcdef"), call("select", 2, 4, 2, NULL), key(K_DEL, 0, NULL), key('Z', C, NULL), IS("abcdef", 4, REDO);
	set("one two  three"), go(9), key(K_BACK, C, NULL), IS("one three", 4, UNDO), go(0), key(K_DEL, C, NULL), IS("three", 0, UNDO);
	set("one\ntwo"), key(K_RET, S, "\r"), IS("\none\ntwo", 1, UNDO), CHECK(num("lineCount") == 3 && num("length") == 8);
	key(0x01000002, S, NULL), IS("\none\ntwo", 1, UNDO), key(0x01000000, 0, "\x1b"), IS("\none\ntwo", 1, UNDO);
	set("one\ntwo"), put("overwriteMode", JS_TRUE), go(3), type("Y"), IS("oneY\ntwo", 4, UNDO), go(0), type("X"), IS("XneY\ntwo", 1, UNDO), put("overwriteMode", JS_FALSE);
	set("ab"), go(1), type("x"), key(K_LEFT, 0, NULL), key(K_RIGHT, 0, NULL), type("y"), key('Z', C, NULL), IS("ab", 1, REDO);
	set("ab\ncd"), go(4), key(K_BACK, 0, NULL), key(K_BACK, 0, NULL), IS("abd", 2, UNDO), key('Z', C, NULL), IS("ab\nd", 3, UNDO | REDO);

	set("one two"), go(0), put("readOnly", JS_TRUE), CHECK(!on("cursorVisible")), go(0); // read only
	key(K_DOWN, 0, NULL), key(K_RIGHT, S, NULL), type("n"), IS("one two", 0, 0), key('A', C, NULL), SEL("one two", 7, 0, 7, 0);
	put("selectByKeyboard", JS_TRUE), go(2), key(K_RIGHT, 0, NULL), AT(3), key(K_RIGHT, S, NULL), SEL("one two", 4, 3, 4, 0), CHECK(!on("cursorVisible"));
	put("selectByKeyboard", JS_FALSE), put("readOnly", JS_FALSE), IS("one two", 7, 0), CHECK(on("cursorVisible"));
	go(5), key(K_HOME, 0, NULL), AT(5), key(K_RIGHT, S, NULL), AT(5), key('A', C, NULL), SEL(NULL, 7, 0, 7, -1), go(3), type("z"), IS("onez two", 4, UNDO);
	put("selectByKeyboard", JS_TRUE);

	put("wrapMode", JS_NewInt32(js, 4)), put("width", JS_NewInt32(js, 40)), set("aaaa bbbb cccc"), CHECK(num("lineCount") == 3);
	static const int wrap[][5] = {{0, 4, 0, 5, 0}, {2, 4, 0, 7, 2}, {4, 4, 0, 9, 4}, {5, 9, 5, 10, 0}, {7, 9, 5, 12, 2}, {10, 14, 10, 10, 5}, {12, 14, 10, 12, 7}}; // position; after End, Home, Down, Up
	for (int i = 0; i < 7; i++) {
		const int* w = wrap[i];
		go(w[0]), key(K_END, 0, NULL), AT(w[1]), key(K_END, 0, NULL), AT(w[1]), key(K_HOME, 0, NULL), AT(w[2]);
		go(w[0]), key(K_END, S, NULL), SEL(NULL, w[1], w[0], w[1], -1);
		go(w[0]), key(K_DOWN, 0, NULL), AT(w[3]), go(w[0]), key(K_UP, 0, NULL), AT(w[4]);
	}
}
static void te_mouse(void) {
	fresh_as(&t_textedit, "one two three\nfour five\nsix"), put("width", JS_NewInt32(js, 300)), put("height", JS_NewInt32(js, 100)), focus(true), watch();
	click(30, 5, 0, 1), AT(6), click(60, 5, S, 1), SEL(NULL, 11, 6, 11, -1);
	press(2, 5, 0, 1), drag(30, 5), SEL(NULL, 6, 0, 6, -1), drag(10, 20), SEL(NULL, 16, 0, 16, -1), drag(10, 95), SEL(NULL, 27, 0, 27, -1), drop(10, 95), SEL(NULL, 27, 0, 27, -1);
	click(200, 5, 0, 1), AT(13), click(5, 90, 0, 1), AT(27), click(8, 35, 0, 1), AT(26);
	static const struct { double y; int c, wa, wb, ba, bb; } dbl[] = {{5, 6, 4, 7, 0, 14}, {20, 16, 14, 18, 14, 24}, {35, 26, 24, 27, 24, 27}};
	for (int i = 0; i < 3; i++) {
		double x = i ? 8 : 30, y = dbl[i].y;
		click(x, y, 0, 1), AT(dbl[i].c), click(x, y, 0, 2), SEL(NULL, dbl[i].wb, dbl[i].wa, dbl[i].wb, -1);
		third(x, y), SEL(NULL, dbl[i].bb, dbl[i].ba, dbl[i].bb, -1), drag(x + 1, y), SEL(NULL, dbl[i].bb, dbl[i].ba, dbl[i].bb, -1), drop(x + 1, y);
		click(x, y, 0, 1), AT(dbl[i].c);
	}
	static const struct { bool blocks; double from, y; int want[18][2]; } drags[] = { // cursor and anchor every 5 pixels, 30 for blocks
	    {0, 5, 5, {{7,4},{0,7},{0,7},{0,7},{0,7},{7,4},{7,4},{7,4},{7,4},{13,4},{13,4},{13,4},{13,4},{13,4},{13,4},{13,4},{13,4},{13,4}}},
	    {0, 5, 20, {{13,4},{18,4},{18,4},{18,4},{18,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4},{23,4}}},
	    {0, 5, 35, {{23,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4},{27,4}}},
	    {0, 20, 5, {{23,19},{0,23},{0,23},{0,23},{0,23},{4,23},{4,23},{4,23},{4,23},{8,23},{8,23},{8,23},{8,23},{8,23},{8,23},{8,23},{8,23},{8,23}}},
	    {0, 20, 20, {{8,23},{14,23},{14,23},{14,23},{14,23},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19},{23,19}}},
	    {0, 20, 35, {{23,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19},{27,19}}},
	    {1, 5, 5, {{14,0},{14,0},{14,0}}},
	    {1, 5, 20, {{14,0},{24,0},{24,0}}},
	    {1, 5, 35, {{27,0},{27,0},{27,0}}},
	    {1, 20, 5, {{0,24},{0,24},{0,24}}},
	    {1, 20, 20, {{24,14},{24,14},{24,14}}},
	    {1, 20, 35, {{24,14},{27,14},{27,14}}},
	};
	for (size_t i = 0; i < sizeof drags / sizeof *drags; i++) {
		double y = drags[i].from, x = y < 10 ? 30 : 35;
		if (drags[i].y < 10) {
			click(x, y, 0, 1), press(x, y, 0, 2);
			if (drags[i].blocks) drop(x, y), third(x, y);
		}
		for (int k = 0; k < (drags[i].blocks ? 3 : 18); k++) {
			drag(k * (drags[i].blocks ? 30 : 5), drags[i].y);
			int c = drags[i].want[k][0], a = drags[i].want[k][1];
			if (!is(NULL, c, MIN(a, c), MAX(a, c), -1)) printf("  drag %d, step %d\n", (int) i, k), CHECK(!"drag");
		}
		if (drags[i].y > 30) drop(x, y);
	}
}
static void te_links(void) {
	fresh_as(&t_textedit, ""), put("width", JS_NewInt32(js, 300)), focus(true), put("textFormat", JS_NewInt32(js, 1));
	set("go <a href='u1'>link</a> plain <a href='u2'>two</a>"), watch();
	double x = call("positionToRectangle", 1, 5, 0, "x"), y = call("positionToRectangle", 1, 14, 0, "x") + 6;
	PtrEvent h = {.x = x, .y = 5};
	ed->vt->hover(ed, &h, 1), CHECK(!strcmp(get(ed, "hoveredLink"), "u1") && ed->vt->cursor(ed) == 13), h.x += 1, ed->vt->hover(ed, &h, 0), CHECK(log_is("lh u1,"));
	h.x = 4, ed->vt->hover(ed, &h, 0), CHECK(!*get(ed, "hoveredLink")), CHECK(log_is("lh ,"));
	h.x = y, ed->vt->hover(ed, &h, 0), h.x = x, ed->vt->hover(ed, &h, 0), ed->vt->hover(ed, &h, -1), CHECK(log_is("lh u2,lh u1,lh ,"));
	for (int ro = 0; ro < 2; ro++) {
		put("readOnly", JS_NewBool(js, ro)), *logged = 0;
		click(x, 5, 0, 1), SEL(NULL, 7, 3, 7, -1), CHECK(log_is(ro ? "cp,la u1," : "cp,la u1,"));
		click(x, 5, 0, 1), SEL(NULL, 7, 3, 7, -1), CHECK(log_is("cp,la u1,")), click(4, 5, 0, 1), AT(1), CHECK(log_is("cp,"));
		click(y, 5, 0, 1), SEL(NULL, 17, 14, 17, -1), CHECK(log_is("cp,la u2,"));
		press(x, 5, 0, 1), drag(x + 6, 5), drop(x + 6, 5), SEL(NULL, 6, 5, 6, -1), CHECK(log_is("cp,cp,")); // drags do not follow links
		press(2, 5, 0, 1), drag(x, 5), drop(x, 5), SEL(NULL, 5, 0, 5, -1), CHECK(log_is("cp,cp,"));
		click(x, 5, S, 1), SEL(NULL, 7, 3, 7, -1), CHECK(log_is("la u1,"));
		click(x, 5, 0, 1), click(x, 5, 0, 2), SEL(NULL, 7, 3, 7, -1), CHECK(log_is("cp,la u1,cp,cp,"));
		PtrEvent right = {.kind = 0, .x = x, .y = 5, .button = 2, .buttons = 2, .clicks = 1, .time = clock_ += 5000};
		CHECK(!ed->vt->press(ed, &right)), SEL(NULL, 7, 3, 7, -1), CHECK(log_is(""));
	}
	put("selectByMouse", JS_FALSE), go(0), *logged = 0, click(x, 5, 0, 1), SEL(NULL, 7, 3, 7, -1), CHECK(log_is("la u1,"));
	put("readOnly", JS_FALSE), go(0), *logged = 0, click(x, 5, 0, 1), SEL(NULL, 7, 3, 7, -1), CHECK(log_is("cp,la u1,"));
}
#define AT_XY(px, py) CHECK((scene_polish(), cur->o.v[IT_X].d == (px)) && cur->o.v[IT_Y].d == (py))
static void te_delegate(void) {
	QObj* root = host_load("tests/qml/EditsDelegate.qml");
	JSValue v = obj_get(root, "edit"), d = obj_get(root, "made");
	Item *mine = ed, *cur;
	ed = as_item(js_obj(v));
	put("cursorVisible", JS_TRUE);
	JS_FreeValue(js, d), d = obj_get(root, "made"), cur = as_item(js_obj(d));
	CHECK(cur && slot_obj(&cur->o, IT_PARENT) == &ed->o);
	if (cur) {
		AT_XY(3, 3), CHECK(item_w(cur) == 3 && item_h(cur) == 15);
		key(K_DOWN, 0, NULL), AT_XY(3, 18), key(K_END, 0, NULL), scene_polish();
		double x = cur->o.v[IT_X].d;
		CHECK(x > 20), type("w"), scene_polish(), CHECK(cur->o.v[IT_X].d > x);
		key(K_RET, 0, "\r"), AT_XY(3, 33), click(4, 8, 0, 1), AT_XY(3, 3);
	}
	JS_FreeValue(js, v), JS_FreeValue(js, d);
	ed = mine, obj_destroy(root);
}
static void late_font(void) { // a family that fontconfig does not know, until it is loaded
	size_t n = 0;
	char *d = read_file("/usr/share/fonts/liberation/LiberationMono-Regular.ttf", &n), path[] = "/tmp/test_edit-XXXXXX";
	CHECK(d);
	if (!d) return;
	static const char from[] = "\0L\0i\0b\0e\0r\0a\0t\0i\0o\0n\0 \0M", ascii[] = "Liberation M"; // "Mono" would fall back to a monospaced font
	for (size_t i = 0; i + sizeof from < n; i++) {
		if (!memcmp(d + i, from, sizeof from - 1)) d[i + 1] = 'Q', d[i + sizeof from - 2] = 'Q';
		if (!memcmp(d + i, ascii, sizeof ascii - 1)) d[i] = 'Q', d[i + sizeof ascii - 2] = 'Q';
	}
	int fd = mkstemp(path);
	CHECK(fd >= 0 && write(fd, d, n) == (ssize_t) n), close(fd), free(d);
	Item* two[2];
	double before[2];
	for (int i = 0; i < 2; i++) {
		if (i) ed = NULL; // both stay alive
		fresh_as(i ? &t_textedit : &t_textinput, "iiiiiiiiii"), two[i] = ed;
		JSValue f = obj_get(&ed->o, "font");
		CHECK(JS_SetPropertyStr(js, f, "family", js_str("Qiberation Qono")) > 0), JS_FreeValue(js, f);
		scene_polish(), before[i] = atof(get(ed, "contentWidth"));
	}
	char* family = font_load_file(path);
	CHECK(family && !strcmp(family, "Qiberation Qono"));
	for (int i = 0; i < 2; i++) CHECK(atof(get(two[i], "contentWidth")) == before[i]);
	edit_fonts_changed();
	for (int i = 0; i < 2; i++) {
		ed = two[i], CHECK(atof(get(ed, "contentWidth")) > before[i] * 1.5);
		go(10), CHECK(call("positionToRectangle", 1, 10, 0, "x") == atof(get(ed, "contentWidth")));
	}
	unlink(path);
	obj_destroy(&two[0]->o), ed = two[1];
	free(family);
}

#ifdef WRAP
static char clip[2][64];
static int frames, ime = -1;
void __wrap_wl_clipboard_set(const char* s, bool primary) { snprintf(clip[primary], sizeof clip[0], "%s", s); }
typedef struct { void (*fn)(void*, const char*); void* ud; bool primary; } Ask;
static void answer(void* ud) {
	Ask a = *(Ask*) ud;
	free(ud);
	a.fn(a.ud, clip[a.primary]);
}
void __wrap_wl_clipboard_get(bool primary, void (*fn)(void*, const char*), void* ud) {
	Ask* a = xmalloc(sizeof *a);
	*a = (Ask) {fn, ud, primary};
	loop_defer(answer, a);
}
void __wrap_win_schedule(Win* w) { frames++; }
void __wrap_win_text_cursor(Win* w, bool enabled, RectF r) { ime = enabled; }
static void wrapped(void) {
	fresh("one two");
	key('A', MOD_CTRL, "\x01"), key('C', MOD_CTRL, "\x03");
	CHECK(!strcmp(clip[0], "one two"));
	key(0x01000011, 0, NULL), key('V', MOD_CTRL, "\x16");
	TEXT("one two"); // answered later
	loop_iterate(0);
	TEXT("one twoone two");
	key('Z', MOD_CTRL, NULL), TEXT("one two");
	key('A', MOD_CTRL, NULL), key('X', MOD_CTRL, NULL), TEXT("");
	put("text", js_str("mid"));
	strcpy(clip[1], "PRI"); // middle click pastes the primary selection where it is
	mouse(0, 0, 4, 0, 1, 10), mouse(2, 0, 4, 0, 1, 20), loop_iterate(0);
	TEXT("PRImid");
	mouse(0, 0, 1, 0, 2, 5000), mouse(2, 0, 1, 0, 1, 5010);
	CHECK(!strcmp(clip[1], "PRImid")); // selecting fills it
	CHECK(!on("canPaste")), loop_iterate(0);
	CHECK(on("canPaste"));
	put("echoMode", JS_NewInt32(js, 2)); // passwords never get there
	strcpy(clip[0], "-"), strcpy(clip[1], "-");
	key('A', MOD_CTRL, NULL), key('C', MOD_CTRL, NULL), key('X', MOD_CTRL, NULL);
	mouse(0, 0, 1, 0, 2, 9000), mouse(2, 0, 1, 0, 1, 9010);
	CHECK(!strcmp(clip[0], "-") && !strcmp(clip[1], "-"));
	TEXT("PRImid");
	key('V', MOD_CTRL, NULL); // the object goes away before the answer
	obj_destroy(&ed->o), ed = NULL;
	loop_iterate(0);

	fresh("x");
	ed->win = (Win*) &frames; // only handed to the wrapped functions
	focus(true), scene_polish(), CHECK(ime == 1);
	frames = 0, host_run(1200);
	CHECK(frames >= 2 && frames <= 3);
	put("echoMode", JS_NewInt32(js, 2)), scene_polish(), CHECK(ime == 0);
	focus(false), scene_polish();
	frames = 0, host_run(700);
	CHECK(frames == 0);
	focus(true), CHECK(on("cursorVisible"));
	put("readOnly", JS_TRUE), CHECK(!on("cursorVisible")), scene_polish();
	frames = 0, host_run(700);
	CHECK(frames == 0);
	ed->win = NULL;
}
static void te_wrapped(void) {
	fresh_as(&t_textedit, "one\ntwo"), focus(true), go(2);
	*clip[0] = 0, key('C', C, "\x03"), CHECK(!*clip[0]); // nothing selected
	call("select", 2, 1, 5, NULL), key('C', C, "\x03"), CHECK(!strcmp(clip[0], "ne\nt")), SEL("one\ntwo", 5, 1, 5, 0);
	key(K_END, C, NULL), key('V', C, "\x16"), IS("one\ntwo", 7, 0), loop_iterate(0), IS("one\ntwone\nt", 11, UNDO), CHECK(num("lineCount") == 3);
	key('Z', C, NULL), IS("one\ntwo", 7, REDO);
	call("select", 2, 2, 4, NULL), key('X', C, "\x18"), CHECK(!strcmp(clip[0], "e\n")), IS("ontwo", 2, UNDO), key('Z', C, NULL), CHECK(!strcmp(get(ed, "text"), "one\ntwo"));
	strcpy(clip[0], "\xc3\xa9\r\nz"), key('A', C, NULL), key('V', C, NULL), loop_iterate(0), IS("\xc3\xa9\nz", 3, UNDO); // replaces the selection
	key(K_DEL, S, NULL), CHECK(!strcmp(get(ed, "text"), "\xc3\xa9\nz")), key(0x01000006, S, NULL), loop_iterate(0);
	set("one two\nthree"), *clip[1] = 0, strcpy(clip[0], "-");
	press(2, 5, 0, 1), drag(10, 20), drop(10, 20), CHECK(!strncmp(clip[1], "one two\nt", 9) && !strcmp(clip[0], "-")); // the mouse fills the primary selection only
	strcpy(clip[1], "P\nQ"), mouse_at(0, 0, 5, 4, 0, 1, clock_ += 5000), mouse_at(2, 0, 5, 4, 0, 1, clock_ += 10), loop_iterate(0);
	CHECK(!strcmp(get(ed, "text"), "P\nQone two\nthree"));
	put("readOnly", JS_TRUE), strcpy(clip[0], "-"), call("select", 2, 0, 3, NULL);
	key('X', C, NULL), key('V', C, NULL), loop_iterate(0), CHECK(!strcmp(get(ed, "text"), "P\nQone two\nthree") && !strcmp(clip[0], "-"));
	key('C', C, NULL), CHECK(!strcmp(clip[0], "P\nQ"));
}
#endif

int main(void) {
	loop_init(), engine_init(), reg_qtcore(), reg_item(), reg_text(), reg_input();
	enum { LEFT = 0x01000012, UP, RIGHT, END = 0x01000011, HOME = 0x01000010, BACK = 0x01000003, RET = 0x01000004, DEL = 0x01000007 };

	fresh("");
	obj_connect(&ed->o, sig_find(&ed->o, "accepted"), count, &n_accepted);
	obj_connect(&ed->o, sig_find(&ed->o, "editingFinished"), count, &n_finished);
	obj_connect(&ed->o, sig_find(&ed->o, "textEdited"), count, &n_edited);
	type("hello big world");
	TEXT("hello big world"), CHECK(n_edited == 15);
	key('Z', MOD_CTRL, "\x1a"), TEXT(""); // one typing run is one step
	key('Z', MOD_CTRL | MOD_SHIFT, NULL), TEXT("hello big world");
	key(LEFT, MOD_CTRL, NULL), CHECK(num("cursorPosition") == 10);
	key(BACK, 0, "\b"), key(BACK, 0, "\b"), TEXT("hello biworld");
	key(DEL, 0, "\x7f"), TEXT("hello biorld");
	key('Z', MOD_CTRL, NULL), TEXT("hello biworld");
	key('Z', MOD_CTRL, NULL), TEXT("hello big world"), CHECK(num("cursorPosition") == 10);
	key(HOME, 0, NULL), CHECK(!key(LEFT, 0, NULL)); // nothing to move: left to key navigation
	CHECK(!key(UP, 0, NULL));
	key(RIGHT, MOD_CTRL | MOD_SHIFT, NULL), CHECK(!strcmp(get(ed, "selectedText"), "hello "));
	key(RIGHT, 0, NULL), CHECK(num("cursorPosition") == 6 && num("selectionStart") == 6);
	key(LEFT, MOD_SHIFT, NULL), type("_"), TEXT("hello_big world");
	key('Z', MOD_CTRL, NULL), TEXT("hello big world"), CHECK(!strcmp(get(ed, "selectedText"), " "));
	key(END, MOD_SHIFT, NULL), key(BACK, 0, "\b"), CHECK(num("length") < 15);
	key(BACK, MOD_CTRL, "\b"), TEXT("");
	CHECK(!key(RET, 0, "\r") && n_accepted == 1 && n_finished == 1);
	CHECK(!key('S', MOD_CTRL, "\x13")); // unknown shortcuts pass through
	key('a', 0, "a\xf0\x9f\x98\x80"), CHECK(num("length") == 3);
	key(BACK, 0, "\b"), TEXT("a");
	put("overwriteMode", JS_TRUE), key(HOME, 0, NULL), type("bc"), TEXT("bc");
	put("readOnly", JS_TRUE), type("x"), key(BACK, 0, "\b"), TEXT("bc");
	CHECK(!on("canUndo"));

	fresh("alpha beta gamma"); // mouse
	Item* it = ed;
	JSValue at = JS_NewInt32(js, 8), f = obj_get(&it->o, "positionToRectangle"), self = obj_js(&it->o), r = js_callv(f, self, 1, &at);
	double x = js_prop_num(r, "x", -1);
	JS_FreeValue(js, r), JS_FreeValue(js, f), JS_FreeValue(js, self);
	mouse(0, x, 1, 0, 1, 1000), CHECK(num("cursorPosition") == 8);
	mouse(1, 0, 1, 0, 1, 1010), CHECK(num("selectionStart") == 0 && num("selectionEnd") == 8 && num("cursorPosition") == 0);
	mouse(2, 0, 1, 0, 1, 1020);
	mouse(0, x, 1, 0, 1, 3000), mouse(2, x, 1, 0, 1, 3010), mouse(0, x, 1, 0, 2, 3100), CHECK(!strcmp(get(ed, "selectedText"), "beta"));
	mouse(1, 0, 1, 0, 1, 3110), CHECK(!strcmp(get(ed, "selectedText"), "alpha beta")); // by words
	mouse(2, 0, 1, 0, 1, 3120), mouse(0, x, 1, 0, 1, 3200), CHECK(num("selectionStart") == 0 && num("selectionEnd") == 16);
	mouse(2, x, 1, 0, 1, 3210);
	mouse(0, x, 1, 0, 1, 5000), mouse(2, x, 1, 0, 1, 5010), mouse(0, x, 1, 0, 2, 5100), mouse(2, x, 1, 0, 1, 5110), mouse(0, x, 1, 0, 1, 5200), CHECK(num("selectionStart") == 0 && num("selectionEnd") == 16); // triple
	mouse(2, x, 1, 0, 1, 5210), mouse(0, 0, 1, 0, 1, 7000), mouse(2, 0, 1, 0, 1, 7010), mouse(0, x, 1, MOD_SHIFT, 1, 9000), CHECK(num("selectionStart") == 0 && num("selectionEnd") == 8);
	mouse(2, x, 1, 0, 1, 9010);

	fresh("ab"); // input method
	put("cursorPosition", JS_NewInt32(js, 1));
	ed->vt->text_input(ed, "ni", NULL, 0, 0);
	TEXT("ab"), CHECK(!strcmp(get(ed, "preeditText"), "ni") && !strcmp(get(ed, "displayText"), "anib") && on("inputMethodComposing") && num("length") == 2);
	ed->vt->text_input(ed, NULL, "你", 0, 0);
	TEXT("a你b"), CHECK(!*get(ed, "preeditText") && num("cursorPosition") == 2 && !on("inputMethodComposing"));
	ed->vt->text_input(ed, NULL, "x", 3, 1), TEXT("ax"); // lengths in bytes
	ed->vt->text_input(ed, "pre", NULL, 0, 0), focus(false), TEXT("axpre");

	fresh("");
	put("maximumLength", JS_NewInt32(js, 3)), type("abcdef"), TEXT("abc");
	fresh("");
	put("inputMask", js_str("99-99;_")), type("1234"), TEXT("12-34"), CHECK(on("acceptableInput"));
	key(BACK, 0, "\b"), CHECK(!strcmp(get(ed, "displayText"), "12-3_"));

	fresh("sel"); // selection and focus
	focus(true), key('A', MOD_CTRL, NULL);
	set_bool(&ed->o, IT_ACTIVEFOCUS, false), ed->vt->focus(ed, false), CHECK(num("selectionEnd") == 3 && num("selectionStart") == 0); // only the window lost it
	focus(true), focus(false), CHECK(num("selectionStart") == num("selectionEnd"));

	fresh(""); // password
	put("echoMode", JS_NewInt32(js, 2));
#if defined(__SANITIZE_ADDRESS__)
	CHECK(__sanitizer_install_malloc_and_free_hooks(on_malloc, on_free));
	char* probe = xstrdup("xxhunterxx");
	watching = true;
	free(probe);
	CHECK(leaked == 1); // the detector works
	leaked = 0;
#endif
	type("hunter2"), scene_polish();
	key('Z', MOD_CTRL, NULL), key('Y', MOD_CTRL, NULL), key(LEFT, 0, NULL), key(DEL, 0, NULL), type("3"), scene_polish();
	key('A', MOD_CTRL, NULL), key(BACK, 0, "\b"), key('Z', MOD_CTRL, NULL);
	ed->vt->text_input(ed, NULL, "4", 0, 0);
	CHECK(num("length") == 1), scene_polish();
	key('Z', MOD_CTRL, NULL), CHECK(num("length") == 7);
	CHECK(!strcmp(get(ed, "displayText"), "●●●●●●●"));
	obj_destroy(&ed->o), ed = NULL;
	watching = false;
	CHECK(leaked == 0);
	fresh("old"), put("echoMode", JS_NewInt32(js, 3));
	CHECK(!strcmp(get(ed, "displayText"), "●●●")), type("n"), CHECK(!strcmp(get(ed, "displayText"), "n"));
	focus(false), CHECK(!strcmp(get(ed, "displayText"), "●"));
#ifdef WRAP
	wrapped();
	te_wrapped();
#endif
	te_keys(), te_mouse(), te_links(), te_delegate(), late_font();
	fresh("bye"), put("echoMode", JS_NewInt32(js, 0));
	KeyEvent paste = {.key = 'V', .mods = MOD_CTRL, .down = true};
	ed->vt->key(ed, &paste); // no clipboard here: the request must outlive the object
	obj_destroy(&ed->o), ed = NULL;
	loop_iterate(0);
	for (int i = 0; i < 4; i++) fresh("x"), get(ed, "text");
	obj_destroy(&ed->o);
	engine_shutdown();
	printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "ok test_edit", checks, fails);
	return fails != 0;
}
