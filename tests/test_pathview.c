// PathView dragged and flicked through the window's pointer dispatch.
#include "host.h"
#include "scene.h"
#include "modules.h"
static int fails;
#define CHECK(c) ((c) ? (void) 0 : (void) (fails++, printf("FAIL line %d: %s (off %g idx %g log %s)\n", __LINE__, #c, num("aoff"), num("aidx"), text())))
static struct WinInput* in;
static QObj* o;
static double t;
static double num(const char* n) {
	JSValue v = obj_get(o, n);
	double d = JS_IsBool(v) ? JS_ToBool(js, v) : js_num(v);
	JS_FreeValue(js, v);
	return d;
}
static char* text(void) {
	static char* s;
	free(s);
	JSValue v = obj_get(o, "log");
	s = js_cstr(v);
	JS_FreeValue(js, v);
	return s;
}
static void clear(void) { obj_set(o, "log", js_str("")); }
static void ptr(int kind, double x, double y, double dt) { win_pointer(in, kind, x, y, kind == 1 ? 0 : 1, 0, 0, 0, 0, false, t += dt, false), host_run(2); }
static void line(double x0, double y0, double x1, double y1, int n, double dt) {
	for (int i = 1; i <= n; i++) ptr(1, x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, dt);
}
void __wrap_win_set_cursor(Win* w, int shape) {} // there is no window
int main(void) {
	loop_init(), engine_init(), reg_qtcore(), reg_item(), reg_text(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_shape(), reg_controls(), reg_objmodel(), reg_pathview();
	loop_set_idle(scene_polish);
	o = host_load("tests/scenes/PathViewDrag.qml");
	host_run(50);
	in = win_input_new(NULL, (Item*) o);
	CHECK(num("aoff") == 0 && num("aidx") == 0);
	// a click reaches the delegate
	ptr(1, 110, 30, 20), ptr(0, 110, 30, 20), ptr(2, 110, 30, 20);
	CHECK(num("clicks") == 1 && *text() == 0);
	// direction: to the right the offset grows, the current row goes down; let go after a pause: snaps
	ptr(0, 110, 30, 20), line(110, 30, 250, 30, 14, 20);
	CHECK(num("aoff") > 1.1 && num("aoff") < 1.4 && num("aidx") == 3 && num("amoving") == 1 && num("adragging") == 1);
	ptr(2, 250, 30, 200);
	CHECK(num("adragging") == 0 && num("clicks") == 1);
	host_run(200);
	CHECK(num("aoff") == 1 && num("aidx") == 3 && num("amoving") == 0 && !strcmp(text(), "MDdm"));
	// to the left across zero: wraps around
	ptr(0, 310, 30, 20), line(310, 30, 100, 30, 21, 20), ptr(2, 100, 30, 200), host_run(200);
	CHECK(num("aoff") == 3 && num("aidx") == 1);
	// a flick ends on a row
	clear(), obj_set(o, "maxv", JS_NewFloat64(js, 300));
	ptr(0, 110, 30, 20), line(110, 30, 200, 30, 6, 10), ptr(2, 200, 30, 5);
	CHECK(num("aflicking") == 1 && num("amoving") == 1);
	host_run(3000);
	CHECK(num("aflicking") == 0 && num("amoving") == 0 && fabs(num("aoff") - round(num("aoff"))) < 1e-9 && !strcmp(text(), "MDdFfm"));
	// SnapOneItem: a fast flick goes to the next row only
	obj_set(o, "snap", JS_NewInt32(js, 2)), host_run(20);
	double was = num("aoff");
	ptr(0, 110, 30, 20), line(110, 30, 170, 30, 4, 10), ptr(2, 170, 30, 5), host_run(2000);
	CHECK(fmod(num("aoff") - was + 4, 4) == 1);
	obj_set(o, "inter", JS_FALSE);
	was = num("aoff"), ptr(0, 110, 30, 20), line(110, 30, 250, 30, 7, 20), ptr(2, 250, 30, 200), host_run(100);
	CHECK(num("aoff") == was);
	// closed path, part of the rows shown: over the start point the offset goes on smoothly
	ptr(0, 50, 190, 20), ptr(1, 50, 175, 20), ptr(1, 50, 160, 20); // up the left side, towards the start
	double b0 = num("boff");
	ptr(1, 50, 152, 20), ptr(1, 60, 150, 20), ptr(1, 90, 150, 20);
	CHECK(b0 > 0 && b0 < 1 && num("boff") > b0 && num("boff") < 2);
	ptr(2, 90, 150, 200), host_run(200);
	CHECK(num("boff") == 1 && num("bidx") == 19);
	ptr(0, 150, 300, 20), ptr(1, 170, 300, 20), ptr(1, 230, 300, 20), ptr(2, 230, 300, 200), host_run(100); // farther than dragMargin
	CHECK(num("boff") == 1);
	win_input_free(in), obj_destroy(o), engine_shutdown();
	printf(fails ? "FAIL drag\n" : "ok drag\n");
	return fails != 0;
}
