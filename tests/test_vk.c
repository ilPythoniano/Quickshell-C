// The Vulkan backend against the CPU one, on test_render.c's scenes.
#define main render_main
#include "test_render.c"
#undef main

// Channel levels out of 255. The CPU rounds after each step (coverage, tint, opacity, every box of a blur), the
// GPU once per blend, so a pixel may differ by a level or two per blend: 3 is the most seen, in single operations
// and nested fuzz scenes alike, and the worst scene mean is .12. Misplaced or missing pixels are off by tens.
#define MAX_DIFF 4
#define MEAN_DIFF .2

typedef struct { int max, x, y; double mean; uint32_t cpu, vk; } Diff;
static Diff compare(const Tex* a, const Tex* b) {
	Diff d = {0};
	long sum = 0;
	for (int y = 0; y < a->h; y++) for (int x = 0; x < a->w * 4; x++) {
		int v = abs(a->px[y * a->stride + x] - b->px[y * b->stride + x]);
		sum += v;
		if (v > d.max) d.max = v, d.x = x / 4, d.y = y, d.cpu = px(a, x / 4, y), d.vk = px(b, x / 4, y);
	}
	d.mean = (double) sum / (a->w * 4.0 * a->h);
	return d;
}
static Diff both(const char* name, const DList* l, int w, int h, float scale) {
	Tex *c = cpu_render_tex(l, w, h, scale), *v = vk_render_tex(l, w, h, scale);
	CHECK(v, "%s: vk_render_tex failed", name);
	Diff d = {.max = 255};
	if (v) d = compare(c, v);
	const char* out = getenv("RENDER_OUT"); // directory for pictures
	if (out && v) {
		char *p = xasprintf("%s/%s-cpu.png", out, name), *q = xasprintf("%s/%s-vk.png", out, name);
		tex_write_png(c, p), tex_write_png(v, q);
		free(p), free(q);
	}
	tex_unref(c), tex_unref(v);
	return d;
}
static void scene(const char* name, const DList* l, int w, int h, float scale) {
	Diff d = both(name, l, w, h, scale);
	printf("%-10s x%.2f: max %d at %d,%d (cpu %08x, vulkan %08x), mean %.4f\n", name, scale, d.max, d.x, d.y, d.cpu, d.vk, d.mean);
	CHECK(d.max <= MAX_DIFF && d.mean <= MEAN_DIFF, "%s differs", name);
}

static void fuzz_vk(int rounds) {
	Diff worst = {0};
	double mean = 0;
	int bad = 0;
	for (int t = 0; t < rounds; t++) {
		Op a[24];
		int n = 4 + rnd(20);
		for (int i = 0; i < n; i++) a[i] = op_rand(), a[i].what = rnd(8);
		DList* l = build(a, n);
		Diff d = both("fuzz", l, VIEW, VIEW, (float[]) {1, 1, 1.25f, 1.5f}[rnd(4)]);
		if (d.max > MAX_DIFF || d.mean > MEAN_DIFF) bad++;
		if (d.max > worst.max) worst = d;
		mean = MAX(mean, d.mean);
		dl_free(l);
	}
	printf("fuzz: %d scenes, max %d at %d,%d (cpu %08x, vulkan %08x), worst mean %.4f\n", rounds, worst.max, worst.x, worst.y, worst.cpu, worst.vk, mean);
	CHECK(!bad, "%d scenes differ", bad);
}
static void ops_vk(int rounds) { // one operation over a background
	for (int what = 0; what < 8; what++) {
		int max = 0;
		for (int t = 0; t < rounds; t++) {
			Op a[2] = {{.x = -4, .y = -4, .w = 99, .h = 99, .c = 0xff607080}, op_rand()};
			a[1].op = 0, a[1].what = what;
			DList* l = build(a, 2);
			Diff d = both("op", l, VIEW, VIEW, (float[]) {1, 1, 1.25f, 1.5f}[rnd(4)]);
			max = MAX(max, d.max);
			dl_free(l);
		}
		CHECK(max <= MAX_DIFF, "operation %d: max %d", what, max);
	}
}

static void bench_vk(const char* name, DList* l, int w, int h) {
	bench(name, l, w, h);
	double enc = 1e9, gpu = 1e9;
	for (int i = 0; i < 50; i++) {
		double e, g;
		tex_unref(vk_render_tex(l, w, h, 1));
		vk_times(&e, &g);
		enc = MIN(enc, e), gpu = MIN(gpu, g);
	}
	printf("bench: %s: vulkan cpu side %.3f ms, gpu %.3f ms\n", name, enc, gpu);
	dl_free(l);
}
static void mem(const char* when) {
	size_t n;
	char* s = read_file("/proc/self/smaps_rollup", &n);
	const char *r = s ? strstr(s, "Rss:") : NULL, *p = s ? strstr(s, "Pss:") : NULL;
	if (r && p) printf("memory %s: RSS %d kB, PSS %d kB\n", when, atoi(r + 4), atoi(p + 4));
	free(s);
}

int main(void) {
	art_init();
	mem("before vk_init");
	if (!vk_init(NULL)) {
		puts("SKIP: no usable Vulkan 1.3 device, CPU/Vulkan comparison NOT run");
		art_free();
		return 0;
	}
	mem("after vk_init");
	DList* l;
	for (int i = 0; i < 3; i++) {
		float s = (float[]) {1, 1.25f, 2}[i];
		scene("sheet", l = sheet(), (int) (480 * s), (int) (360 * s), s), dl_free(l);
	}
	mem("after the first scenes");
	scene("bar", l = panel(60, 1920, 40), 1920, 40, 1), dl_free(l);
	scene("panel", l = panel(400, 400, 900), 400, 900, 1), dl_free(l);
	ops_vk(150);
	fuzz_vk(1500);
	bench_vk("bar 1920x40", panel(60, 1920, 40), 1920, 40);
	bench_vk("panel 400x900", panel(400, 400, 900), 400, 900);
	vk_trim();
	vk_shutdown();
	CHECK(vk_init(NULL), "no second start");
	scene("again", l = sheet(), 480, 360, 1), dl_free(l);
	vk_shutdown();
	path_cache_trim(0);
	art_free();
	printf("test_vk: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
