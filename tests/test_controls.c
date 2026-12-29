// test_controls: Controls driven through the window's pointer and key dispatch.
#include "host.h"
#include <ctype.h>
#include "scene.h"
void reg_controls(void);
void reg_palette(void);
void reg_objmodel(void);
void reg_pathview(void);
void reg_models_extra(void);
void reg_tableview(void);
static int fails;
#define CHECK(c) ((c) ? (void) 0 : (void) (fails++, printf("FAIL line %d: %s\n", __LINE__, #c)))
static struct WinInput* in;
static QObj* o;
static double t;
static void ptr(int kind, double x, double y) { win_pointer(in, kind, x, y, kind == 1 ? 0 : 1, 0, 0, 0, 0, false, t += 20, false), host_run(5); }
static void key(int k) {
	KeyEvent e = {.key = k, .text = "", .down = true};
	win_focus(in, true); // without a window nothing else applies a change of focus
	win_key(in, &e), e.down = false, win_key(in, &e), host_run(5);
}
static double num(const char* n) {
	JSValue v = obj_get(o, n);
	double d = JS_IsBool(v) ? JS_ToBool(js, v) : js_num(v);
	JS_FreeValue(js, v);
	return d;
}
void __wrap_win_set_cursor(Win* w, int shape) {} // there is no window
static bool said(const char* want) { // and forgets it
	JSValue v = obj_get(o, "log");
	char* s = js_cstr(v);
	bool ok = !strcmp(s, want);
	if (!ok) printf("log: %s, expected %s\n", s, want);
	free(s);
	JS_FreeValue(js, v);
	obj_set(o, "log", js_str(""));
	return ok;
}
static void type(const char* s) {
	KeyEvent e = {.key = toupper((unsigned char) *s), .text = s, .down = true};
	win_key(in, &e), host_run(5);
}
static double spot(int i) {
	JSValue a = obj_get(o, "spots"), v = js_at(a, i);
	double d = js_num(v);
	JS_FreeValue(js, v), JS_FreeValue(js, a);
	return d;
}
static void more(void) { // the calendar, SwipeDelegate, SearchField, DoubleSpinBox
	o = host_load("tests/qml/ControlsPointer.qml");
	host_run(50);
	in = win_input_new(NULL, (Item*) o);
	ptr(1, 30, 30), ptr(0, 30, 30), ptr(2, 30, 30);
	CHECK(said("p6;r6;c6;")); // the second column of the second row: Tuesday the 6th
	// a drag uncovers the right side, what is there can be clicked, a click elsewhere closes nothing by itself
	ptr(1, 150, 150), ptr(0, 150, 150);
	for (int x = 140; x >= 85; x -= 5) t += 100, ptr(1, x, 150);
	CHECK(num("pos") < -.5 && num("pos") > -1.01);
	ptr(2, 85, 150), host_run(600);
	CHECK(num("pos") == -1 && num("complete") == 1);
	CHECK(said("done;opened;"));
	ptr(1, 180, 150), ptr(0, 180, 150), ptr(2, 180, 150), host_run(50);
	CHECK(said("under;"));
	// typing, Return, the clear button
	win_focus(in, true);
	ptr(1, 100, 195), ptr(0, 100, 195), ptr(2, 100, 195), host_run(20);
	CHECK(num("finding") == 1);
	type("a"), type("b"), host_run(20);
	key(0x01000004);
	CHECK(said("accepted ab;"));
	ptr(1, 190, 195), ptr(0, 190, 195), ptr(2, 190, 195), host_run(20);
	JSValue q = obj_get(o, "query");
	CHECK(js_len(q) == 0);
	JS_FreeValue(js, q);
	// steps, and no further than the limits
	double x = spot(0), y = spot(1);
	for (int i = 0; i < 5; i++) ptr(1, x, y), ptr(0, x, y), ptr(2, x, y), host_run(20);
	CHECK(num("amount") == 1);
	CHECK(said("v0.25;v0.5;v0.75;v1;"));
	x = spot(2), y = spot(3);
	ptr(1, x, y), ptr(0, x, y), ptr(2, x, y), host_run(20);
	CHECK(num("amount") == .75);
	said("v0.75;");
	// what was typed counts as soon as the focus leaves
	ptr(1, 60, 275), ptr(0, 60, 275), ptr(2, 60, 275), host_run(20);
	key(0x01000011); // End
	type("7"), host_run(20);
	CHECK(num("editing") == 1 && num("typed") == 5);
	obj_set(o, "elsewhere", JS_TRUE), host_run(20);
	CHECK(num("editing") == 0 && num("typed") == 57);
	win_input_free(in), obj_destroy(o);
}
static void takeover(void) {
	static const char* const want[][2] = {{"Mp Mr Mc ", "Mp Mr Mc "}, {"Mp Mr Mc ", "Mp Mr Mc "}, {"Mp Mr Mc ", "Mp Mr Mc "}, {"Mp Mr Mc ", "Mp Mx D+ D- "}, {"Mp Mr Mc ", "Mp Mr Mc "}, {"Mp Mr Mc ", "Mp Mr Mc "},
	    {"Bp Br Bc ", "Bp Bx D+ D- "}, {"Bp Br Bc ", "Bp Br Bc "}, {"Mp Mr Mc ", "Mp Mr Mc "}, {"Mp Mr Mc ", "Mp Mx D+ D- "}, {"T+ It Tt T- ", "T+ T- Tx "}, {"It ", "Ix D+ D- "}, {"It ", "Ix D+ D- "} /* Qt cancels it twice */, {"Mp Mr Mc ", "Mp Mr Mc "},
	    {"Mp Mr Mc ", "Mp Mx D+ D- "}, {NULL, NULL}}; // the last one hovers as well, which the test case in Qt does not
	o = host_load("tests/scenes/Takeover.qml");
	host_run(50);
	in = win_input_new(NULL, (Item*) o);
	for (int i = 0; want[i][0]; i++) {
		double y = i * 40 + 20;
		ptr(1, 100, y), obj_set(o, "log", js_str(""));
		ptr(0, 100, y), ptr(2, 100, y);
		if (!said(want[i][0])) fails++, printf("FAIL click %d\n", i);
		t += 1000, ptr(0, 60, y);
		for (int x = 65; x <= 130; x += 5) ptr(1, x, y);
		ptr(2, 130, y);
		if (!said(want[i][1])) fails++, printf("FAIL drag %d\n", i);
		t += 1000, host_run(5);
	}
	win_input_free(in), obj_destroy(o);
}
static void run(const char* fn, int arg) {
	JSValue self = obj_js(o), f = obj_get(o, fn), a = JS_NewInt32(js, arg);
	JS_FreeValue(js, js_callv(f, self, 1, (JSValueConst*) &a));
	JS_FreeValue(js, f), JS_FreeValue(js, self);
}
static void context_menus(void) {
	static const char* const want[] = {"show a 30,10 / | true 1", "req 30,10 show b 30,10 / | true 1", "creq 30,10 / | false 1", "ma / | false 1", "/ tap | false 1", "inner / | false 1", "show h 30,10 / | true 1", "/ | true 9", "/ | null", "/ | false 1"};
	o = host_load("tests/qml/ContextMenus.qml");
	host_run(50);
	in = win_input_new(NULL, (Item*) o);
	for (int i = 0; i < LEN(want); i++) {
		double y = i * 40 + 10;
		obj_set(o, "log", js_str(""));
		win_pointer(in, 1, 30, y, 0, 0, 0, 0, 0, false, t += 10, false);
		win_pointer(in, 0, 30, y, 2, 0, 0, 0, 0, false, t += 10, false);
		run("slash", 0);
		win_pointer(in, 2, 30, y, 2, 0, 0, 0, 0, false, t += 10, false);
		host_run(80), run("shown", i), host_run(50);
		if (!said(want[i])) fails++, printf("FAIL menu %d\n", i);
	}
	run("entries", 0);
	CHECK(said("Undo,Redo,-+,Cut,Copy,Paste,Delete,-+,Select All+")); // nothing to paste here
	win_input_free(in), obj_destroy(o), host_run(5);
}
static JSValue go_away(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	if (in) win_input_free(in);
	return in = NULL, JS_UNDEFINED;
}
static void vanish(void) { // what was being delivered ends without touching the window again
	static const char* const at[] = {"hover", "enter", "tapped", "press", "move", "release", "click", "wheel", "focus", "key", "shortcut", NULL};
	JSValue g = JS_GetGlobalObject(js);
	js_set(g, "goAway", JS_NewCFunction(js, go_away, "goAway", 0));
	JS_FreeValue(js, g);
	for (int i = 0; at[i]; i++) {
		o = host_load("tests/scenes/Vanish.qml");
		obj_set(o, "at", js_str(at[i]));
		in = win_input_new(NULL, (Item*) o);
		for (int step = 0; step < 8 && in; step++) {
			KeyEvent e = {.key = step == 6 ? 'A' : 0x01000034, .text = step == 6 ? "a" : "", .down = true};
			if (step == 5) win_focus(in, true);
			else if (step > 5) win_key(in, &e);
			else win_pointer(in, (int[]) {1, 0, 1, 2, 3}[step], 50 + 10 * step, 50, step == 1 || step == 3, 0, step == 4 ? 120 : 0, 0, 0, false, t += 20, false);
			loop_iterate(0);
		}
		JSValue v = obj_get(o, "log");
		char* s = js_cstr(v);
		if (in || !strstr(s, at[i])) fails++, printf("FAIL vanish %s: %s\n", at[i], s);
		free(s);
		JS_FreeValue(js, v);
		if (in) win_input_free(in);
		obj_destroy(o), host_run(5);
	}
}
int main(void) {
	loop_init(), engine_init(), reg_qtcore(), reg_item(), reg_palette(), reg_text(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_objmodel(), reg_pathview(), reg_shape(), reg_controls(), reg_models_extra(), reg_tableview();
	loop_set_idle(scene_polish);
	o = host_load("tests/qml/ControlsMouse.qml");
	host_run(50);
	in = win_input_new(NULL, (Item*) o);
	ptr(1, 6, 6), ptr(0, 6, 6), ptr(1, 60, 6), ptr(1, 106.5, 6);
	CHECK(fabs(num("val") - .5) < .01);
	ptr(2, 106.5, 6);
	CHECK(fabs(num("val") - .5) < .01);
	obj_set(o, "vol", JS_NewFloat64(js, .8)); // the binding survived the drag
	CHECK(fabs(num("val") - .8) < .01);
	ptr(1, 13, 63), ptr(0, 13, 63), ptr(2, 13, 63);
	CHECK(num("on") == 1);
	ptr(0, 13, 63), ptr(2, 13, 63);
	CHECK(num("on") == 0);
	ptr(1, 95, 105), ptr(0, 95, 105), ptr(1, 95, 130), ptr(1, 95, 155);
	CHECK(num("cy") > 150 && num("cy") < 260);
	ptr(1, 95, 290);
	CHECK(num("cy") == 300);
	ptr(2, 95, 290);
	// Switch: a click, a drag that comes back, a drag across; RadioButton; wheel over a ScrollView; TabBar; SpinBox
#define TAP(x, y) (ptr(1, x, y), ptr(0, x, y), ptr(2, x, y), host_run(20))
	CHECK(num("sw") == 0 && num("tip") == 0);
	TAP(120, 60);
	CHECK(num("sw") == 1 && num("tip") == 1);
	ptr(0, 150, 60), ptr(1, 135, 60), ptr(1, 126, 60);
	CHECK(num("sw") == 1 && num("swp") < .5);
	ptr(1, 152, 60), ptr(2, 152, 60);
	CHECK(num("sw") == 1 && num("swp") == 1);
	ptr(0, 150, 60), ptr(1, 135, 60), ptr(1, 120, 60), ptr(2, 120, 60);
	CHECK(num("sw") == 0 && num("swp") == 0);
	CHECK(num("radio") == 2);
	TAP(123, 89);
	CHECK(num("radio") == 1 && num("tip") == 0);
	TAP(123, 89);
	CHECK(num("radio") == 1);
	TAP(168, 89);
	CHECK(num("radio") == 2);
	ptr(1, 140, 130);
	CHECK(num("sy") == 0);
	win_pointer(in, 3, 140, 130, 0, 0, 0, 0, -120, false, t += 20, false), host_run(400);
	CHECK(num("sy") > 0 && num("sbar") > 0);
	TAP(170, 175);
	CHECK(num("tab") == 1);
	TAP(181, 196);
	CHECK(num("num") == 1 && num("mods") == 1);
	TAP(181, 208), TAP(181, 208);
	CHECK(num("num") == 0 && num("mods") == 2);
	ptr(1, 180, 230), ptr(0, 180, 230), ptr(1, 165, 230), ptr(1, 145, 230), ptr(1, 125, 230), ptr(2, 125, 230), host_run(400); // SwipeView: one page
	CHECK(num("page") == 1 && num("px") == 80);
	ptr(0, 120, 230), ptr(1, 135, 230), ptr(1, 140, 230), host_run(100), ptr(1, 141, 230), t += 500, ptr(1, 141, 230), ptr(2, 141, 230), host_run(400); // not far enough
	CHECK(num("page") == 1 && num("px") == 80);
	// SplitView: a handle keeps under the pointer, stops at the limits, moves what is on the far side of the item that fills
	CHECK(num("split1") == 40 && num("split3") == 100);
	ptr(1, 465, 40);
	CHECK(num("grips") == 1);
	ptr(0, 465, 40), ptr(1, 475, 40), ptr(1, 485, 40);
	CHECK(num("split1") == 60 && num("split2") == 40 && num("split3") == 80 && num("resizing") == 1 && num("grips") > 100);
	ptr(1, 600, 40);
	CHECK(num("split1") == 90 && num("split3") == 50);
	ptr(1, 400, 40);
	CHECK(num("split1") == 0 && num("split3") == 140);
	ptr(1, 455, 40), ptr(2, 455, 40);
	CHECK(num("split1") == 30 && num("resizing") == 0 && num("grips") >= 200);
	ptr(1, 505, 40), ptr(0, 505, 40), ptr(1, 550, 40), ptr(1, 790, 40), ptr(2, 790, 40); // the one that fills keeps its minimum
	CHECK(num("split1") == 30 && num("split2") == 120 && num("split3") == 30);
	obj_set(o, "fillFirst", JS_TRUE), host_run(20);
	ptr(1, 455, 40), ptr(0, 455, 40), ptr(1, 465, 40), ptr(1, 475, 40), ptr(2, 475, 40);
	CHECK(num("split1") == 50 && num("split2") == 100 && num("split3") == 30);
	// popups: a modeless one closes and lets the press through, a modal one keeps it
	CHECK(num("open1") == 0);
	obj_set(o, "want", JS_NewInt32(js, 1)), host_run(20);
	CHECK(num("open1") == 1);
	ptr(1, 250, 150), ptr(0, 250, 150), ptr(2, 250, 150);
	CHECK(num("open1") == 1 && num("inside") == 1 && num("below") == 0);
	ptr(1, 380, 280), ptr(0, 380, 280), ptr(2, 380, 280);
	CHECK(num("open1") == 0 && num("below") == 1);
	obj_set(o, "want", JS_NewInt32(js, 2)), host_run(20);
	CHECK(num("open2") == 1);
	key(0x01000000);
	CHECK(num("open2") == 0);
	obj_set(o, "want", JS_NewInt32(js, 0)), obj_set(o, "want", JS_NewInt32(js, 2)), host_run(20);
	CHECK(num("open2") == 1);
	ptr(1, 380, 280), ptr(0, 380, 280), ptr(2, 380, 280);
	CHECK(num("open2") == 0 && num("below") == 1);
	obj_set(o, "want", JS_NewInt32(js, 3)), host_run(20); // NoAutoClose
	ptr(0, 380, 280), ptr(2, 380, 280), key(0x01000000);
	CHECK(num("open3") == 1);
	obj_set(o, "want", JS_NewInt32(js, 0));
	// ComboBox: open, choose, open, press the box again
#define CLICK(x, y) (ptr(1, x, y), ptr(0, x, y), ptr(2, x, y), win_focus(in, true), host_run(30))
	win_focus(in, true);
	CLICK(50, 280); // the popup still open does not close, its surroundings stay usable
	CHECK(num("idx") == 0 && num("open4") == 0);
	CLICK(50, 232);
	CHECK(num("open4") == 1 && num("hi") == 0 && num("keys") == 1);
	ptr(1, 50, 268), host_run(20);
	CHECK(num("hi") == 1);
	CLICK(50, 284);
	CHECK(num("open4") == 0 && num("idx") == 2 && num("acts") == 1 && num("stray") == 1 && num("hi") == -1 && num("keys") == 1);
	CLICK(50, 232);
	CHECK(num("open4") == 1 && num("hi") == 2);
	CLICK(50, 232);
	CHECK(num("open4") == 0 && num("idx") == 2 && num("acts") == 1);
	CLICK(50, 232), CLICK(200, 20); // elsewhere
	CHECK(num("open4") == 0 && num("acts") == 1);
	key(0x01000013); // up, closed: the next entry at once
	CHECK(num("idx") == 1 && num("acts") == 2);
	key(0x20), host_run(20), key(0x01000015), key(0x01000004); // space, down, return
	CHECK(num("open4") == 0 && num("idx") == 2 && num("acts") == 3);
	key(0x20), host_run(20), key(0x01000013), key(0x01000000); // escape keeps the entry
	CHECK(num("open4") == 0 && num("idx") == 2 && num("acts") == 3);
	// Menu: an entry, a submenu opened by hovering, the keyboard, at the pointer; Dialog; autoRepeat
#define WANT(n) (obj_set(o, "want", JS_NewInt32(js, 0)), obj_set(o, "want", JS_NewInt32(js, n)), host_run(30))
	WANT(4);
	CHECK(num("open5") == 1 && num("entry") == -1);
	ptr(1, 230, 35), host_run(20);
	CHECK(num("entry") == 0);
	TAP(230, 35);
	CHECK(num("chosen") == 1 && num("open5") == 0);
	WANT(4), ptr(1, 230, 62), host_run(20);
	CHECK(num("entry") == 1 && num("open6") == 0);
	host_run(300);
	CHECK(num("open5") == 1 && num("open6") == 1);
	TAP(320, 62);
	CHECK(num("deep") == 1 && num("chosen") == 1 && num("open5") == 0 && num("open6") == 0);
	WANT(4), key(0x01000015), key(0x01000015), key(0x01000014), host_run(20); // down, down, right
	CHECK(num("open6") == 1);
	key(0x01000012), host_run(20); // left
	CHECK(num("open6") == 0 && num("open5") == 1);
	key(0x01000015), key(0x01000004), host_run(20);
	CHECK(num("chosen") == 11 && num("open5") == 0);
	WANT(4), TAP(390, 290);
	CHECK(num("open5") == 0 && num("chosen") == 11);
	ptr(1, 215, 130), WANT(6);
	CHECK(num("open5") == 1 && num("menux") == 215);
	key(0x01000000), host_run(20);
	CHECK(num("open5") == 0);
	WANT(5);
	CHECK(num("open7") == 1);
	TAP(250, 50);
	CHECK(num("open7") == 0 && num("said") == 1);
	WANT(5), key(0x01000000), host_run(20);
	CHECK(num("open7") == 0 && num("said") == 11);
	ptr(1, 340, 210), ptr(0, 340, 210), host_run(650);
	CHECK(num("shots") >= 2 && num("downs") >= 3 && num("pressx") == 10);
	ptr(2, 340, 210);
	double shots = num("shots");
	host_run(200);
	CHECK(num("shots") == shots);
	// Tumbler: two entries up on the wheel, one back over the end; the strip stops at its ends; the arrow keys
	CHECK(num("spun") == 0 && num("slid") == 0 && num("slide") == 0);
#define DRAG(x, from, to) (ptr(1, x, from), ptr(0, x, from), t += 400, ptr(1, x, ((from) * 3 + (to)) / 4.), t += 400, ptr(1, x, ((from) + (to)) / 2.), t += 400, ptr(1, x, ((from) + (to) * 3) / 4.), t += 400, ptr(1, x, to), t += 400) // too slow for a flick
	DRAG(450, 230, 140);
	CHECK(num("spinning") == 1 && num("spun") == 2);
	ptr(2, 450, 140), host_run(1300);
	CHECK(num("spinning") == 0 && num("spun") == 2 && fabs(num("spin")) < .01);
	DRAG(450, 130, 285), ptr(2, 450, 285), host_run(1300);
	CHECK(num("spun") == 9 && fabs(num("spin")) < .01);
	DRAG(530, 230, 140), ptr(2, 530, 140), host_run(1300);
	CHECK(num("slid") == 2 && fabs(num("slide")) < .01);
	DRAG(530, 110, 280), ptr(2, 530, 280), host_run(1300);
	CHECK(num("slid") == 0 && fabs(num("slide")) < .01);
	// MenuBar: opens on the press, follows the pointer and the arrow keys while it is open
	ptr(1, 650, 10), host_run(20);
	CHECK(num("lit1") == 1 && num("bar1") == 0);
	ptr(1, 700, 10), host_run(20);
	CHECK(num("lit1") == 0 && num("lit2") == 1 && num("bar2") == 0);
	ptr(1, 650, 10), ptr(0, 650, 10), host_run(20);
	CHECK(num("bar1") == 1);
	ptr(2, 650, 10), host_run(20);
	CHECK(num("bar1") == 1 && num("lit1") == 1);
	ptr(1, 700, 10), host_run(20);
	CHECK(num("bar1") == 0 && num("bar2") == 1 && num("lit1") == 0 && num("lit2") == 1);
	ptr(1, 740, 10), host_run(20);
	CHECK(num("bar2") == 0 && num("bar3") == 1);
	win_focus(in, true), key(0x01000014), host_run(20); // right: round to the first
	CHECK(num("bar3") == 0 && num("bar1") == 1);
	key(0x01000012), host_run(20); // left
	CHECK(num("bar1") == 0 && num("bar3") == 1 && num("goAt") == -1);
	key(0x01000015);
	CHECK(num("goAt") == 0);
	key(0x01000000), host_run(20);
	CHECK(num("bar3") == 0 && num("lit1") == 0);
	CLICK(700, 10);
	CHECK(num("bar2") == 1);
	CLICK(700, 10); // the same one again closes, and stays the current one
	CHECK(num("bar2") == 0 && num("lit2") == 1);
	key(0x01000015), host_run(20);
	CHECK(num("bar2") == 1);
	key(0x01000000), CLICK(700, 10), ptr(1, 650, 10), host_run(30); // another one: reaching it is enough
	CHECK(num("bar2") == 0 && num("bar1") == 1);
	CLICK(660, 40);
	CHECK(num("bar1") == 0 && num("picked") == 1 && num("lit1") == 0);
	CLICK(650, 10), CLICK(600, 290);
	CHECK(num("bar1") == 0 && num("picked") == 1);
	// PageIndicator: its marks know when they are pressed
	ptr(1, 654, 214), ptr(0, 654, 214);
	CHECK(num("marked") == 0);
	ptr(1, 678, 214);
	CHECK(num("marked") == 1);
	ptr(2, 678, 214);
	CHECK(num("marked") == -1 && num("page2") == 1);
	// Drawer: dragged open from the edge, half open, dragged closed, closed from outside
#define PULL(y) (t += 400, ptr(1, 700, y), host_run(150))
	double seen = num("presses");
	obj_set(o, "drawable", JS_TRUE);
	ptr(1, 700, 295), ptr(0, 700, 295), PULL(280);
	CHECK(num("shown8") == 0 && num("cancels") == 0 && num("presses") == seen + 1 && num("overs") == num("presses"));
	PULL(274);
	CHECK(num("shown8") == 1 && num("slid1") == 0 && num("cancels") == 1);
	PULL(224);
	CHECK(fabs(num("slid1") - .25) < .001 && num("open8") == 0);
	ptr(2, 700, 224), host_run(400); // not far enough
	CHECK(num("shown8") == 0 && num("slid1") == 0 && num("clicks") == 0 && num("releases") > 0);
	ptr(1, 700, 295), ptr(0, 700, 295), PULL(274), PULL(174), ptr(2, 700, 174), host_run(400); // half, inwards
	CHECK(num("open8") == 1 && num("slid1") == 1);
	ptr(1, 700, 150), ptr(0, 700, 150), PULL(172), PULL(202), ptr(2, 700, 202), host_run(400); // .85: springs back
	CHECK(num("open8") == 1 && num("slid1") == 1);
	ptr(1, 700, 150), ptr(0, 700, 150), PULL(172), PULL(272);
	CHECK(fabs(num("slid1") - .5) < .001);
	ptr(2, 700, 272), host_run(400); // half, outwards
	CHECK(num("shown8") == 0 && num("slid1") == 0);
	ptr(1, 700, 295), ptr(0, 700, 295), ptr(1, 700, 274), ptr(1, 700, 250), ptr(2, 700, 250), host_run(400); // a quick one
	CHECK(num("open8") == 1);
	ptr(1, 700, 50), ptr(0, 700, 50);
	CHECK(num("open8") == 1);
	ptr(2, 700, 50), host_run(400);
	CHECK(num("shown8") == 0 && num("clicks") == 0);
	obj_set(o, "drawable", JS_FALSE);
	ptr(1, 700, 295), ptr(0, 700, 295), PULL(274), PULL(174), ptr(2, 700, 174), host_run(50);
	CHECK(num("shown8") == 0);
	win_input_free(in), obj_destroy(o);
	more();
	takeover();
	context_menus();
	vanish();
	engine_shutdown();
	printf(fails ? "FAIL\n" : "ok controls\n");
	return fails != 0;
}
