// Presentation through Vulkan: the same scenario drawn by the CPU and by the Vulkan backend must look the same in
// the compositor. Runs only inside the private GPU compositor of tests/with-sway-gpu.sh, which it starts itself.
#include "wl_int.h"
#include <dirent.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c, ...) \
	({ \
		checks++; \
		if (!(c)) { \
			fails++; \
			printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); \
			__VA_OPT__(printf(__VA_ARGS__);) \
			putchar('\n'); \
		} \
	})
#define UNTIL(c, ms) ({ for (double _e = now_ms() + (ms); !(c) && now_ms() < _e && !loop_quitting();) loop_iterate(5); (c); })
static void pump(double ms) { for (double e = now_ms() + ms; now_ms() < e && !loop_quitting();) loop_iterate(5); }

// Mesa and the loader keep caches for the life of the process.
const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:libvulkan_\nleak:libvulkan.so\nleak:libgallium\nleak:libVkLayer_\n"; }
const char* __lsan_default_options(void);
const char* __lsan_default_options(void) { return "print_suppressions=0"; }

typedef struct {
	WlSurf* s;
	int w, h, want_h, step, frames;
	bool back;       // the opaque picture behind the bar
	double slowest;  // ms spent in one wl_surf_present
	DList *cur, *prev;
} Win;
static void rr(DList* l, float x, float y, float w, float h, float r, uint32_t c, float border, uint32_t bc) {
	dl_rrect(l, (RectF) {x, y, w, h}, (float[]) {r, r, r, r}, c, NULL, border, bc);
}
static void draw(Win* v) {
	DList* l = v->prev ? v->prev : dl_new();
	v->prev = v->cur, v->cur = l;
	dl_clear(l);
	float w = (float) v->w, h = (float) v->h, x = 20 + (float) v->step * 37;
	if (v->back) {
		Grad* g = grad_new(GRAD_LINEAR, 2);
		g->x1 = w, g->y1 = h, g->s[0] = (GradStop) {0, 0xff204080}, g->s[1] = (GradStop) {1, 0xffe0a030};
		dl_rrect(l, (RectF) {0, 0, w, h}, NULL, 0, g, 0, 0);
		grad_unref(g);
		rr(l, x, h / 2, 120, 90, 18, 0xffc03050, 3, 0xffffffff);
	} else {
		rr(l, 4, 4, w - 8, h - 8, 10, 0x90181828, 1, 0x80ffffff); // translucent, transparent corners
		for (int i = 0; i < 20; i++) rr(l, 30 + (float) i * 60, 10, 40, h - 20, 5, 0xff000000u | (uint32_t) (i * 0x0b1d07 + 0x304050), 0, 0);
		LayerFx fx = {.shadow = true, .shadow_y = 2, .shadow_blur = 4, .shadow_opacity = .8f, .shadow_color = 0xff000000};
		dl_push_layer(l, (RectF) {x, 8, 50, h - 16}, .9f, &fx); // what moves reaches outside its own rectangle
		rr(l, x, 8, 50, h - 16, 8, 0xff40e0a0, 2, 0xff102030);
		dl_pop_layer(l);
	}
	double t = now_ms();
	wl_surf_present(v->s, v->cur, v->prev == v->cur ? NULL : v->prev, v->w, v->h, 0, v->back);
	v->slowest = MAX(v->slowest, now_ms() - t);
}
static void c_configure(void* u, int w, int h) {
	Win* v = u;
	v->w = w, v->h = h ? h : v->want_h;
}
static void c_closed(void* u) {}
static void c_frame(void* u) {
	Win* v = u;
	v->frames++;
	draw(v);
}
static void c_scale(void* u, double s) {}
static void c_output(void* u, WlOut* o, bool in) {}
static const WlSurfCb cb = {.configure = c_configure, .closed = c_closed, .frame = c_frame, .scale = c_scale, .output = c_output};
static LayerOpts lbar = {.layer = 2, .ns = "bar", .anchors = EDGE_TOP | EDGE_LEFT | EDGE_RIGHT};
static const LayerOpts lback = {.layer = 0, .ns = "back", .anchors = 15, .exclusive_zone = -1};

static void win_open(Win* v, const LayerOpts* o) {
	v->s = wl_surf_layer(o, &cb, v);
	int f = v->frames;
	CHECK(UNTIL(v->frames > f, 3000));
}
static void win_free(Win* v) {
	wl_surf_free(v->s);
	dl_free(v->cur);
	dl_free(v->prev);
	v->s = NULL, v->cur = v->prev = NULL;
}
static void frames(Win* v, int n) {
	for (int i = 0; i < n; i++) {
		int f = v->frames;
		v->step++;
		wl_surf_request_frame(v->s);
		CHECK(UNTIL(v->frames > f, 3000));
	}
}
static void sway(const char* c) {
	char b[256];
	snprintf(b, sizeof b, "swaymsg -q %s", c);
	CHECK(system(b) == 0, "%s", c);
}

typedef struct { int w, h; uint8_t* px; } Shot;
static Shot capture(const char* name) { // through grim, independent of our own code
	char cmd[512], path[300];
	const char* out = getenv("SHOT_OUT"); // directory for pictures
	snprintf(path, sizeof path, "%s/%s.ppm", out ? out : getenv("QS_PRIVATE_SWAY"), name);
	snprintf(cmd, sizeof cmd, "grim -t ppm -o HEADLESS-1 '%s'", path);
	pump(120);
	Shot s = {0};
	int max;
	FILE* f = system(cmd) == 0 ? fopen(path, "rb") : NULL;
	if (f && fscanf(f, "P6 %d %d %d", &s.w, &s.h, &max) == 3 && fgetc(f) >= 0) {
		size_t n = (size_t) s.w * (size_t) s.h * 3;
		s.px = xmalloc(n);
		if (fread(s.px, 1, n, f) != n) free(s.px), s.px = NULL;
	}
	if (f) fclose(f);
	CHECK(s.px, "grim: %s", name);
	return s;
}

enum { SHOTS = 6 };
static const char* const names[SHOTS] = {"moved", "resized", "scaled", "hidden", "recreated", "lost"};
// `lost`: the device goes away under open surfaces, which must continue with shared memory.
static void scenario(bool vulkan, Shot o[SHOTS]) {
	char name[64];
	int n = 0;
#define SHOOT() (snprintf(name, sizeof name, "%s-%s", names[n], vulkan ? "vk" : "cpu"), o[n++] = capture(name))
#define BACKEND(v) CHECK(!(v).s->vk == !vulkan, "wrong backend after %d pictures", n)
	Win back = {.back = true}, bar = {.want_h = 40};
	wl_use_vulkan = vulkan;
	lbar.h = 40;
	win_open(&back, &lback);
	win_open(&bar, &lbar);
	frames(&bar, 11), frames(&back, 7); // more than there are images, each step damaging another place
	BACKEND(bar), BACKEND(back);
	SHOOT();

	for (int h = 41; h <= 64; h++) { // a new swapchain at almost every frame
		lbar.h = h;
		wl_surf_layer_update(bar.s, &lbar);
		CHECK(UNTIL(bar.h == h, 3000));
		if (h % 5 == 0) frames(&bar, 1);
	}
	frames(&bar, 6);
	BACKEND(bar);
	SHOOT();

	sway("output HEADLESS-1 scale 1.25");
	CHECK(UNTIL(bar.w == 1024 && back.h == 576, 3000), "%d %d", bar.w, back.h);
	frames(&bar, 6), frames(&back, 6);
	BACKEND(bar), BACKEND(back);
	SHOOT();
	sway("output HEADLESS-1 scale 1");
	CHECK(UNTIL(bar.w == 1280 && back.h == 720, 3000));
	frames(&bar, 1);

	// No frame callbacks: presenting anyway must neither block nor use up the images.
	sway("output HEADLESS-1 power off");
	pump(100);
	bar.slowest = 0;
	for (int i = 0; i < 12; i++) {
		bar.step++;
		draw(&bar);
		pump(20);
	}
	CHECK(bar.slowest < 500, "%.1f ms", bar.slowest);
	BACKEND(bar);
	sway("output HEADLESS-1 power on");
	pump(100);
	frames(&bar, 1);
	SHOOT();

	win_free(&bar);
	frames(&back, 2);
	bar.step = 3;
	win_open(&bar, &lbar);
	frames(&bar, 6);
	BACKEND(bar);
	SHOOT();

	if (vulkan) vk_shutdown();
	frames(&bar, 1), frames(&back, 1);
	CHECK(UNTIL(!bar.s->vk && !back.s->vk, 3000));
	pump(100);
	frames(&bar, 3), frames(&back, 3);
	SHOOT();
	printf("%s: slowest present %.2f ms bar, %.2f ms background\n", vulkan ? "vulkan" : "cpu", bar.slowest, back.slowest);
	win_free(&bar);
	win_free(&back);
	pump(50);
}

static int fds(void) {
	int n = 0;
	DIR* d = opendir("/proc/self/fd");
	while (d && readdir(d)) n++;
	if (d) closedir(d);
	return n;
}
static uint32_t live_objects(void) { // ids are reused, so once every gap is filled the highest one counts them
	struct wl_callback* c[128];
	uint32_t top = 0;
	pump(50);
	wl_display_roundtrip(wl_dpy());
	for (int i = 0; i < LEN(c); i++) c[i] = wl_display_sync(wl_dpy()), top = MAX(top, wl_proxy_get_id((struct wl_proxy*) c[i]));
	for (int i = 0; i < LEN(c); i++) wl_callback_destroy(c[i]);
	wl_display_roundtrip(wl_dpy());
	return top - LEN(c);
}
static void churn(void) { // everything a surface owns goes with it
	int f = 0;
	uint32_t o = 0;
	wl_use_vulkan = true;
	for (int i = 0; i < 12; i++) {
		if (i == 2) live_objects(), f = fds(), o = live_objects(); // the first count leaves an id of its own
		Win v = {.want_h = 30 + i};
		lbar.h = 30 + i;
		win_open(&v, &lbar);
		frames(&v, 5);
		CHECK(v.s->vk);
		win_free(&v);
	}
	int f1 = fds();
	uint32_t o1 = live_objects();
	CHECK(f1 <= f && o1 <= o, "%d -> %d file descriptors, %u -> %u wayland objects", f, f1, o, o1);
}
static int wakes;
static void idle(void) {
	wakes++;
	wl_flush();
}
static void quiet(void) { // an unchanging surface costs nothing
	Win v = {.want_h = 40};
	lbar.h = 40;
	win_open(&v, &lbar);
	frames(&v, 3);
	pump(3500); // past the trim
	wakes = 0;
	loop_iterate(400);
	loop_iterate(400);
	CHECK(wakes <= 3, "%d", wakes);
	frames(&v, 2);
	CHECK(v.s->vk);
	win_free(&v);
}

int main(int argc, char** argv) {
	if (!getenv("QS_GPU_SWAY")) {
		execlp("sh", "sh", "tests/with-sway-gpu.sh", argv[0], NULL);
		perror("tests/with-sway-gpu.sh");
		return 1;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (getenv("QS_DEBUG")) log_level = LOG_DEBUG;
	loop_init();
	loop_set_idle(idle);
	if (!wl_init()) return 1;
	if (!vk_init(wl_dpy())) {
		vk_shutdown();
		if (!vk_init(NULL)) return puts("SKIP: no Vulkan device"), 0;
		puts("FAIL: Vulkan draws but cannot present");
		return 1;
	}
	Shot a[SHOTS] = {0}, b[SHOTS] = {0};
	churn();
	quiet();
	scenario(false, a);
	scenario(true, b);
	for (int i = 0; i < SHOTS; i++) {
		int max = 0, off = 0, at = 0, n = a[i].w * a[i].h * 3;
		CHECK(a[i].w == b[i].w && a[i].h == b[i].h && n > 0);
		for (int k = 0; a[i].px && b[i].px && a[i].w == b[i].w && a[i].h == b[i].h && k < n; k++) {
			int d = abs(a[i].px[k] - b[i].px[k]);
			off += d > 0;
			if (d > max) max = d, at = k / 3;
		}
		// Levels of 255; see test_vk.c for where the difference comes from.
		CHECK(max <= 4, "%s: %d at (%d, %d)", names[i], max, at % MAX(a[i].w, 1), at / MAX(a[i].w, 1));
		printf("%-9s max difference %d, %.2f%% of the channels differ\n", names[i], max, 100. * off / MAX(n, 1));
		free(a[i].px);
		free(b[i].px);
	}
	CHECK(!loop_quitting());
	printf("test_vk_surface: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
