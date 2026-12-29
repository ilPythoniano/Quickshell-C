// Image decoding, asynchronous loading, the shared cache and icon theme lookup. Fixtures are made here.
// "test_image slow" also waits for the timed cache eviction.
#include "../src/image.h"
#include "../src/loop.h"
#include <dirent.h>
#include <dlfcn.h>
#include <gif_lib.h>
#include <math.h>
#include <png.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <webp/encode.h>
#include <zlib.h>
#include <jpeglib.h>

static int fails, checks;
static int base; // threads before any load
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); puts(""); } } while (0)
#ifdef __SANITIZE_THREAD__
#define TSAN 1 // glib and librsvg are not instrumented, and its longjmp aborts: no SVG, no corrupt PNG or JPEG
#else
#define TSAN 0
#endif

// Overrides libc's, to simulate a system without librsvg.
static bool no_rsvg;
void* dlopen(const char* file, int mode) {
	static void* (*real)(const char*, int);
	if (!real) *(void**) &real = dlsym(RTLD_NEXT, "dlopen");
	return no_rsvg && file && strstr(file, "librsvg") ? NULL : real(file, mode);
}

static char dir[] = "/tmp/qs-image-XXXXXX";
static char* at(const char* rel) { return xasprintf("%s/%s", dir, rel); }
static void put(const char* rel, const void* d, size_t n) {
	char *p = at(rel), *parent = path_dir(p);
	mkdirs(parent, 0700);
	CHECK(write_file(p, d, n, false) == 0, "%s", p);
	free(parent);
	free(p);
}
static uint32_t rnd(void) {
	static uint32_t s = 12345;
	return s = s * 1664525u + 1013904223u, s ^ s >> 15;
}
static uint32_t px(const Tex* t, int x, int y) {
	uint32_t v;
	memcpy(&v, t->px + y * t->stride + x * 4, 4);
	return v;
}
static bool near(uint32_t a, uint32_t b, int tol) {
	for (int i = 0; i < 32; i += 8)
		if (abs((int) (a >> i & 255) - (int) (b >> i & 255)) > tol) return false;
	return true;
}
static uint32_t pm(const uint8_t* c) {
	uint32_t a = c[3];
	return a << 24 | (c[0] * a + 127) / 255 << 16 | (c[1] * a + 127) / 255 << 8 | (c[2] * a + 127) / 255;
}

// ---- fixtures --------------------------------------------------------------------
static void pattern(uint8_t* p, int w, int h, bool alpha) {
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++, p += 4) {
			p[0] = (uint8_t) (x * 255 / MAX(w - 1, 1));
			p[1] = (uint8_t) (y * 255 / MAX(h - 1, 1));
			p[2] = 90;
			p[3] = alpha ? (uint8_t) (255 - x * 200 / w) : 255;
		}
}
static void png_out(png_structp p, png_bytep d, size_t n) { buf_add(png_get_io_ptr(p), d, n); }
static void png_nop(png_structp p) {}
static Buf mk_png(const uint8_t* rgba, int w, int h, bool lace) {
	Buf b = {0};
	png_structp p = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop i = png_create_info_struct(p);
	png_set_write_fn(p, &b, png_out, png_nop);
	png_set_IHDR(p, i, (unsigned) w, (unsigned) h, 8, PNG_COLOR_TYPE_RGBA, lace ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE, 0, 0);
	png_bytepp rows = xmalloc((size_t) h * sizeof(*rows));
	for (int y = 0; y < h; y++) rows[y] = (png_bytep) rgba + y * w * 4;
	png_set_rows(p, i, rows);
	png_write_png(p, i, 0, NULL);
	png_destroy_write_struct(&p, &i);
	free(rows);
	return b;
}
static Buf mk_png_small(int type, int depth) { // 2x1: palette with tRNS, or grey
	Buf b = {0};
	png_structp p = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop i = png_create_info_struct(p);
	png_set_write_fn(p, &b, png_out, png_nop);
	png_set_IHDR(p, i, 2, 1, depth, type, 0, 0, 0);
	if (type == PNG_COLOR_TYPE_PALETTE) {
		png_set_PLTE(p, i, (png_color[]) {{255, 0, 0}, {0, 0, 255}}, 2);
		png_set_tRNS(p, i, (png_byte[]) {255, 0}, 2, NULL);
	}
	png_write_info(p, i);
	png_write_row(p, depth == 16 ? (png_byte[]) {0x80, 0x80, 0xff, 0xff} : (png_byte[]) {0, 1});
	png_write_end(p, i);
	png_destroy_write_struct(&p, &i);
	return b;
}
static Buf mk_jpeg(const uint8_t* rgba, int w, int h, int mode) { // 0 RGB, 1 CMYK, 2 progressive
	struct jpeg_compress_struct j;
	struct jpeg_error_mgr em;
	j.err = jpeg_std_error(&em);
	jpeg_create_compress(&j);
	unsigned char* out = NULL;
	unsigned long n = 0;
	jpeg_mem_dest(&j, &out, &n);
	j.image_width = (unsigned) w, j.image_height = (unsigned) h;
	j.input_components = 4;
	j.in_color_space = mode == 1 ? JCS_CMYK : JCS_EXT_RGBX;
	jpeg_set_defaults(&j);
	jpeg_set_quality(&j, 100, TRUE);
	if (mode == 2) jpeg_simple_progression(&j);
	jpeg_start_compress(&j, TRUE);
	uint8_t* line = xmalloc((size_t) w * 4);
	while (j.next_scanline < j.image_height) {
		memcpy(line, rgba + (size_t) j.next_scanline * (size_t) w * 4, (size_t) w * 4);
		if (mode == 1) for (int x = 0; x < w; x++) line[x * 4 + 3] = 255; // Adobe-inverted: no black
		jpeg_write_scanlines(&j, &line, 1);
	}
	free(line);
	jpeg_finish_compress(&j);
	jpeg_destroy_compress(&j);
	Buf b = {0};
	buf_add(&b, out, n);
	free(out);
	return b;
}
static Buf mk_webp(const uint8_t* rgba, int w, int h) {
	uint8_t* out;
	size_t n = WebPEncodeLosslessRGBA(rgba, w, h, w * 4, &out);
	Buf b = {0};
	buf_add(&b, out, n);
	WebPFree(out);
	return b;
}
static void le_put(Buf* b, uint32_t v, int n) { for (int i = 0; i < n; i++) buf_putc(b, (char) (v >> i * 8)); }
// Two frames, 100 and 250 ms, played three times. libwebpmux is not a dependency, so the container is made here.
static Buf mk_webp_anim(int w, int h) {
	Buf body = {0};
	buf_puts(&body, "WEBPVP8X");
	le_put(&body, 10, 4);
	le_put(&body, 0x12, 4);
	le_put(&body, (uint32_t) w - 1, 3);
	le_put(&body, (uint32_t) h - 1, 3);
	buf_puts(&body, "ANIM");
	le_put(&body, 6, 4);
	le_put(&body, 0, 4);
	le_put(&body, 3, 2);
	uint8_t* p = xmalloc((size_t) w * (size_t) h * 4);
	for (int f = 0; f < 2; f++) {
		for (int i = 0; i < w * h; i++) memcpy(p + i * 4, f ? "\x00\xff\x00\xff" : "\xff\x00\x00\xff", 4);
		Buf img = mk_webp(p, w, h);
		buf_puts(&body, "ANMF");
		le_put(&body, (uint32_t) img.n - 12 + 16, 4);
		le_put(&body, 0, 3);
		le_put(&body, 0, 3);
		le_put(&body, (uint32_t) w - 1, 3);
		le_put(&body, (uint32_t) h - 1, 3);
		le_put(&body, f ? 250 : 100, 3);
		le_put(&body, 2, 1);
		buf_add(&body, img.d + 12, img.n - 12);
		buf_free(&img);
	}
	free(p);
	Buf b = {0};
	buf_puts(&b, "RIFF");
	le_put(&b, (uint32_t) body.n, 4);
	buf_add(&b, body.d, body.n);
	buf_free(&body);
	return b;
}
static int gif_out(GifFileType* g, const GifByteType* d, int n) { return buf_add(g->UserData, d, (size_t) n), n; }
// 8x8, four frames: red everywhere; green 4x4 corner with `dispose`; blue 2x2 at (6,6); one interlaced row pattern.
static Buf mk_gif(int dispose) {
	Buf b = {0};
	int e;
	GifFileType* g = EGifOpen(&b, gif_out, &e);
	EGifSetGifVersion(g, true);
	ColorMapObject* m = GifMakeMapObject(4, (GifColorType[]) {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {9, 9, 9}});
	EGifPutScreenDesc(g, 8, 8, 2, 0, m);
	EGifPutExtensionLeader(g, APPLICATION_EXT_FUNC_CODE);
	EGifPutExtensionBlock(g, 11, "NETSCAPE2.0");
	EGifPutExtensionBlock(g, 3, "\1\4\0");
	EGifPutExtensionTrailer(g);
	static const struct { int x, y, s, c, delay; } f[] = {{0, 0, 8, 0, 5}, {0, 0, 4, 1, 0}, {6, 6, 2, 2, 30}, {0, 0, 8, -1, 5}};
	for (int i = 0; i < 4; i++) {
		int disp = i == 1 ? dispose : DISPOSE_DO_NOT;
		EGifPutExtension(g, GRAPHICS_EXT_FUNC_CODE, 4, (uint8_t[]) {(uint8_t) (disp << 2 | 1), (uint8_t) f[i].delay, 0, 3});
		EGifPutImageDesc(g, f[i].x, f[i].y, f[i].s, f[i].s, f[i].c < 0, NULL);
		static const int order[] = {0, 4, 2, 6, 1, 3, 5, 7};
		for (int y = 0; y < f[i].s; y++) {
			GifByteType line[8];
			memset(line, f[i].c >= 0 ? f[i].c : order[y] == 5 ? 2 : 3, 8);
			EGifPutLine(g, line, f[i].s);
		}
	}
	EGifCloseFile(g, &e);
	GifFreeMapObject(m);
	return b;
}
static Buf mk_dib(int bpp, bool ico) { // 4x2: red green blue white / black...
	Buf b = {0};
	le_put(&b, 40, 4);
	le_put(&b, 4, 4);
	le_put(&b, ico ? 4 : 2, 4);
	le_put(&b, 1, 2);
	le_put(&b, (uint32_t) bpp, 2);
	for (int i = 0; i < 6; i++) le_put(&b, i == 4 && bpp == 8 ? 4 : 0, 4);
	static const uint32_t c[] = {0xff0000, 0xff00, 0xff, 0xffffff};
	if (bpp == 8) for (int i = 0; i < 4; i++) le_put(&b, c[i], 4);
	for (int y = 1; y >= 0; y--)
		for (int x = 0; x < 4; x++) {
			if (bpp == 8) le_put(&b, y ? 0 : (uint32_t) x, 1);
			else le_put(&b, y ? 0 : c[x], bpp / 8);
		}
	if (ico) le_put(&b, 0, 4), le_put(&b, 0x10, 4); // top row: the last pixel is transparent
	return b;
}
static Buf mk_bmp(int bpp) {
	Buf d = mk_dib(bpp, false), b = {0};
	buf_puts(&b, "BM");
	le_put(&b, (uint32_t) d.n + 14, 4);
	le_put(&b, 0, 4);
	le_put(&b, bpp == 8 ? 70 : 54, 4);
	buf_add(&b, d.d, d.n);
	buf_free(&d);
	return b;
}
static Buf mk_ico(void) { // 4x2 DIB and a 16x16 PNG
	uint8_t p[16 * 16 * 4];
	pattern(p, 16, 16, true);
	Buf dib = mk_dib(32, true), png = mk_png(p, 16, 16, false), b = {0};
	le_put(&b, 0x10000, 4);
	le_put(&b, 2, 2);
	le_put(&b, 4 | 2 << 8, 4), le_put(&b, 1 | 32 << 16, 4), le_put(&b, (uint32_t) dib.n, 4), le_put(&b, 38, 4);
	le_put(&b, 16 | 16 << 8, 4), le_put(&b, 1 | 32 << 16, 4), le_put(&b, (uint32_t) png.n, 4), le_put(&b, 38 + (uint32_t) dib.n, 4);
	buf_add(&b, dib.d, dib.n);
	buf_add(&b, png.d, png.n);
	buf_free(&dib);
	buf_free(&png);
	return b;
}
static const char svg[] = "<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"20\">"
	"<rect width=\"20\" height=\"20\" fill=\"#ff0000\"/><rect x=\"20\" width=\"20\" height=\"20\" fill=\"#0000ff\" fill-opacity=\"0.5\"/></svg>";
static const char svg_vb[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 12\"><rect width=\"24\" height=\"12\"/></svg>";

// ---- decoding --------------------------------------------------------------------
static ImgFrames* dec(const void* d, size_t n, int w, int h, bool anim) {
	char* e = NULL;
	ImgFrames* f = img_decode(d, n, w, h, anim, &e);
	CHECK(f && !e, "%s", e ? e : "?");
	free(e);
	return f;
}
#define SIZE(D, N, W, H, EW, EH) do { \
	ImgFrames* f_ = dec(D, N, W, H, false); \
	if (f_) CHECK(f_->f[0]->w == (EW) && f_->f[0]->h == (EH), "got %dx%d", f_->f[0]->w, f_->f[0]->h); \
	img_frames_free(f_); \
} while (0)
#define REFUSED(D, N, W, H, WHAT) do { \
	char* e_ = NULL; \
	ImgFrames* f_ = img_decode(D, N, W, H, true, &e_); \
	CHECK(!f_ && e_ && strstr(e_, WHAT), "%s", e_ ? e_ : "decoded"); \
	img_frames_free(f_); \
	free(e_); \
} while (0)

static void t_formats(void) {
	enum { W = 60, H = 30 };
	uint8_t p[W * H * 4], q[W * H * 4];
	pattern(p, W, H, true);
	pattern(q, W, H, false);
	struct { const char* name; Buf b; const uint8_t* src; int tol; } v[] = {
		{"png", mk_png(p, W, H, false), p, 0}, {"png interlaced", mk_png(p, W, H, true), p, 0},
		{"jpeg", mk_jpeg(q, W, H, 0), q, 6}, {"jpeg cmyk", mk_jpeg(q, W, H, 1), q, 6}, {"jpeg progressive", mk_jpeg(q, W, H, 2), q, 6},
		{"webp", mk_webp(p, W, H), p, 1},
	};
	for (int i = 0; i < LEN(v); i++) {
		ImgFrames* f = dec(v[i].b.d, v[i].b.n, 0, 0, false);
		if (!f) continue;
		Tex* t = f->f[0];
		CHECK(f->n == 1 && f->w == W && t->w == W && t->h == H && t->opaque == (v[i].src == q), "%s", v[i].name);
		int bad = 0;
		for (int k = 0; k < W * H; k++) bad += !near(px(t, k % W, k / W), pm(v[i].src + k * 4), v[i].tol);
		CHECK(!bad, "%s: %d pixels differ", v[i].name, bad);
		img_frames_free(f);
		SIZE(v[i].b.d, v[i].b.n, 20, 20, 20, 10);
		SIZE(v[i].b.d, v[i].b.n, 200, 200, 60, 30);
		SIZE(v[i].b.d, v[i].b.n, 0, 10, 20, 10);
		SIZE(v[i].b.d, v[i].b.n, 7, 0, 7, 4);
		SIZE(v[i].b.d, v[i].b.n, 1, 1, 1, 1);
		// A smooth picture keeps its colours when reduced.
		if ((f = dec(v[i].b.d, v[i].b.n, 20, 0, false)))
			CHECK(near(px(f->f[0], 10, 5), pm(v[i].src + (16 * W + 31) * 4), 10), "%s: %08x", v[i].name, px(f->f[0], 10, 5));
		img_frames_free(f);
		buf_free(&v[i].b);
	}
	Buf b = mk_png_small(PNG_COLOR_TYPE_PALETTE, 8);
	ImgFrames* f = dec(b.d, b.n, 0, 0, false);
	if (f) CHECK(px(f->f[0], 0, 0) == 0xffff0000 && px(f->f[0], 1, 0) == 0 && !f->f[0]->opaque, "palette");
	img_frames_free(f);
	buf_free(&b);
	b = mk_png_small(PNG_COLOR_TYPE_GRAY, 16);
	f = dec(b.d, b.n, 0, 0, false);
	if (f) CHECK(px(f->f[0], 0, 0) == 0xff808080 && px(f->f[0], 1, 0) == 0xffffffff, "grey 16: %08x", px(f->f[0], 0, 0));
	img_frames_free(f);
	buf_free(&b);
	for (int bpp = 8; bpp <= 32; bpp += 8) {
		if (bpp == 16) continue;
		b = mk_bmp(bpp);
		f = dec(b.d, b.n, 0, 0, false);
		if (f) CHECK(f->h == 2 && px(f->f[0], 0, 0) == 0xffff0000 && px(f->f[0], 2, 0) == 0xff0000ff && px(f->f[0], 3, 0) == 0xffffffff, "bmp %d", bpp);
		img_frames_free(f);
		buf_free(&b);
	}
	b = mk_ico();
	SIZE(b.d, b.n, 0, 0, 16, 16);
	f = dec(b.d, b.n, 4, 4, false);
	if (f) CHECK(f->w == 4 && px(f->f[0], 1, 0) == 0xff00ff00 && px(f->f[0], 3, 0) == 0, "ico mask: %08x", px(f->f[0], 3, 0));
	img_frames_free(f);
	buf_free(&b);
	REFUSED("", 0, 0, 0, "empty");
	REFUSED("just some text, no image", 24, 0, 0, "unknown");
}

static void t_anim(void) {
	for (int mode = DISPOSE_DO_NOT; mode <= DISPOSE_PREVIOUS; mode++) {
		Buf b = mk_gif(mode);
		ImgFrames* f = dec(b.d, b.n, 0, 0, true);
		if (f && f->n == 4) {
			CHECK(f->loops == 5, "%d", f->loops);
			CHECK(f->delay_ms[0] == 50 && f->delay_ms[1] == 100 && f->delay_ms[2] == 300, "delays");
			CHECK(px(f->f[1], 1, 1) == 0xff00ff00 && px(f->f[1], 5, 5) == 0xffff0000, "overlay");
			uint32_t want = mode == DISPOSE_DO_NOT ? 0xff00ff00 : mode == DISPOSE_BACKGROUND ? 0 : 0xffff0000;
			CHECK(px(f->f[2], 1, 1) == want, "disposal %d: %08x", mode, px(f->f[2], 1, 1));
			CHECK(px(f->f[2], 7, 7) == 0xff0000ff && px(f->f[2], 5, 5) == 0xffff0000, "third frame");
			CHECK(px(f->f[3], 7, 5) == 0xff0000ff && px(f->f[3], 7, 4) == 0xffff0000, "interlaced");
			CHECK(f->f[0]->opaque && f->f[2]->opaque == (mode != DISPOSE_BACKGROUND), "opaque");
		} else CHECK(0, "%d frames", f ? f->n : -1);
		img_frames_free(f);
		f = dec(b.d, b.n, 4, 0, false);
		if (f) CHECK(f->n == 1 && f->f[0]->w == 4 && f->w == 8, "still");
		img_frames_free(f);
		f = img_decode(b.d, b.n - 25, 0, 0, true, NULL);
		CHECK(f && f->n >= 1 && f->n < 4, "a cut file keeps the complete frames");
		img_frames_free(f);
		buf_free(&b);
	}
	Buf b = mk_webp_anim(16, 8);
	ImgFrames* f = dec(b.d, b.n, 0, 0, true);
	if (f) CHECK(f->n == 2 && f->loops == 3 && f->delay_ms[0] == 100 && f->delay_ms[1] == 250 && px(f->f[0], 3, 3) == 0xffff0000 && px(f->f[1], 3, 3) == 0xff00ff00, "webp animation, %d frames", f->n);
	img_frames_free(f);
	SIZE(b.d, b.n, 8, 8, 8, 4);
	buf_free(&b);
}

static void t_svg(void) {
	size_t n = strlen(svg);
	pid_t pid = fork();
	if (!pid) {
		no_rsvg = true;
		fails = 0;
		REFUSED(svg, n, 0, 0, "not available");
		fflush(stdout);
		_exit(fails != 0);
	}
	int st;
	waitpid(pid, &st, 0);
	CHECK(st == 0, "without librsvg");
	SIZE(svg, n, 0, 0, 40, 20);
	SIZE(svg, n, 100, 100, 100, 100);
	SIZE(svg, n, 80, 0, 80, 40);
	SIZE(svg, n, 0, 10, 20, 10);
	SIZE(svg_vb, strlen(svg_vb), 0, 0, 24, 12);
	ImgFrames* f = dec(svg, n, 100, 100, false);
	if (f) {
		CHECK(f->w == 40 && f->h == 20 && !f->f[0]->opaque, "intrinsic %dx%d", f->w, f->h);
		CHECK(px(f->f[0], 10, 2) == 0xffff0000 && near(px(f->f[0], 90, 97), 0x80000080, 1), "stretched: %08x %08x", px(f->f[0], 10, 2), px(f->f[0], 90, 97));
	}
	img_frames_free(f);
	REFUSED("<html><body>nothing</body></html>", 33, 0, 0, "SVG");
	const char huge[] = "<svg xmlns='http://www.w3.org/2000/svg' width='900000' height='900000'/>";
	REFUSED(huge, strlen(huge), 0, 0, "size");
	SIZE(huge, strlen(huge), 10, 0, 10, 10);
}

static void t_limits(void) {
	uint8_t p[4 * 4 * 4];
	pattern(p, 4, 4, false);
	Buf b = mk_png(p, 4, 4, true);
	static const uint32_t dims[][2] = {{0x7fffffff, 0x7fffffff}, {16384, 16384}, {16385, 1}, {65536, 65536}, {16384, 4097}};
	for (int i = 0; i < LEN(dims); i++) {
		uint8_t* d = (uint8_t*) b.d + 16;
		for (int k = 0; k < 8; k++) d[k] = (uint8_t) (dims[i][k / 4] >> (24 - k % 4 * 8));
		uint32_t crc = (uint32_t) crc32(0, d - 4, 17);
		for (int k = 0; k < 4; k++) d[13 + k] = (uint8_t) (crc >> (24 - k * 8));
		REFUSED(b.d, b.n, 0, 0, "");
		REFUSED(b.d, b.n, 8, 8, "");
	}
	buf_free(&b);
	b = mk_gif(1);
	memset(b.d + 6, 0xff, 4);
	REFUSED(b.d, b.n, 0, 0, "size");
	buf_free(&b);
	CHECK(!tex_from_rgba(p, 4, 4, 11, false) && !tex_from_rgba(p, 4, 4, 15, true) && !tex_from_rgba(p, -1, 4, 16, true) && !tex_from_rgba(p, 1 << 30, 4, 16, true), "strides");
}

// Whatever happens to a file, the decoder answers with an image or with an error.
static void mutate(const char* name, Buf b, int flips, int cuts) {
	int ok = 0, no = 0;
	for (int i = 0; i < flips + cuts; i++) {
		size_t n = i < cuts ? b.n * (size_t) i / (size_t) cuts : b.n;
		char* d = xmalloc(n + 1); // exact size, so that ASan sees every overread
		memcpy(d, b.d, n);
		char* t = realloc(d, MAX(n, 1));
		for (int k = i < cuts ? 0 : 1 + (int) (rnd() % 6); k > 0; k--) {
			size_t pos = rnd() % (rnd() & 1 ? n : MIN(n, 64));
			if (rnd() & 1) t[pos] ^= (char) (1 << rnd() % 8);
			else t[pos] = (char) (rnd() & 1 ? 0xff : rnd());
		}
		char* e = NULL;
		int s = (int) (rnd() % 3) * 9;
		ImgFrames* f = img_decode(t, n, s, s, true, &e);
		CHECK(!f != !e, "%s", name);
		for (int k = 0; f && k < f->n; k++) CHECK(f->f[k] && f->f[k]->w > 0 && f->f[k]->w <= 16384, "%s", name);
		f ? ok++ : no++;
		img_frames_free(f);
		free(e);
		free(t);
	}
	CHECK(no > 0, "%s", name);
	printf("  %-10s %4d decoded %4d refused\n", name, ok, no);
	buf_free(&b);
}
static void t_fuzz(void) {
	uint8_t p[24 * 16 * 4];
	pattern(p, 24, 16, true);
	mutate("png", mk_png(p, 24, 16, false), 1500, 200);
	mutate("png lace", mk_png(p, 24, 16, true), 800, 100);
	mutate("jpeg", mk_jpeg(p, 24, 16, 0), 1500, 200);
	mutate("jpeg prog", mk_jpeg(p, 24, 16, 2), 1500, 200);
	mutate("webp", mk_webp(p, 24, 16), 1500, 200);
	mutate("webp anim", mk_webp_anim(24, 16), 1500, 200);
	mutate("gif", mk_gif(3), 3000, 200);
	mutate("bmp", mk_bmp(8), 1500, 50);
	mutate("ico", mk_ico(), 1500, 200);
	Buf b = {0};
	buf_puts(&b, svg);
	mutate("svg", b, 600, 100);
}

static void t_scale(void) {
	for (int round = 0; round < 60; round++) {
		int w = 1 + (int) (rnd() % 40), h = 1 + (int) (rnd() % 40), dw = 1 + (int) (rnd() % (unsigned) w), dh = 1 + (int) (rnd() % (unsigned) h), bad = 0;
		uint8_t* p = xmalloc((size_t) (w * h) * 4);
		for (int i = 0; i < w * h * 4; i++) p[i] = (uint8_t) rnd();
		Tex *s = tex_from_rgba(p, w, h, w * 4, true), *d = tex_scaled(s, dw, dh);
		for (int y = 0; y < dh; y++)
			for (int x = 0; x < dw; x++) {
				double x0 = (double) x * w / dw, x1 = (double) (x + 1) * w / dw, y0 = (double) y * h / dh, y1 = (double) (y + 1) * h / dh, sum[4] = {0};
				for (int v = (int) y0; v < h && v < y1; v++)
					for (int u = (int) x0; u < w && u < x1; u++) {
						double k = (fmin(u + 1, x1) - fmax(u, x0)) * (fmin(v + 1, y1) - fmax(v, y0));
						for (int c = 0; c < 4; c++) sum[c] += k * (px(s, u, v) >> c * 8 & 255);
					}
				uint32_t want = 0, got = px(d, x, y), a = got >> 24;
				for (int c = 0; c < 4; c++) want |= (uint32_t) (sum[c] / ((x1 - x0) * (y1 - y0)) + .5) << c * 8;
				bad += !near(want, got, 1) || (got >> 16 & 255) > a || (got >> 8 & 255) > a || (got & 255) > a;
			}
		CHECK(!bad, "%dx%d to %dx%d: %d", w, h, dw, dh, bad);
		Tex* up = tex_scaled(d, w + 3, 2);
		CHECK(up && up->w == w + 3 && up->h == 2, "mixed scaling");
		tex_unref(up);
		tex_unref(s);
		tex_unref(d);
		free(p);
	}
	uint8_t rgb[] = {255, 0, 0, 0, 255, 0, 0, 0};
	Tex *t = tex_from_rgba(rgb, 2, 1, 6, false), *big = tex_scaled(t, 8, 8), *a = tex_new(8, 8, TEX_A8);
	CHECK(px(t, 1, 0) == 0xff00ff00 && t->opaque, "packed rgb");
	CHECK(px(big, 0, 0) == 0xffff0000 && px(big, 7, 7) == 0xff00ff00 && near(px(big, 4, 4), 0xff708f00, 20), "enlarged: %08x", px(big, 4, 4));
	memset(a->px, 200, 64);
	Tex* half = tex_scaled(a, 3, 12);
	CHECK(half && half->fmt == TEX_A8 && half->px[0] == 200 && half->px[half->stride * 11 + 2] == 200, "A8");
	tex_unref(t);
	tex_unref(big);
	tex_unref(a);
	tex_unref(half);
}

// ---- loading ---------------------------------------------------------------------
typedef struct Got { int calls, w, h, iw, ih; uint64_t id; uint32_t first, second; char err[200]; Tex* keep; bool hold; ImgReq *self, *kill; const char* then; struct Got* sub; } Got;
static void on_img(void* ud, Tex* t, int iw, int ih, const char* error) {
	Got* g = ud;
	g->calls++;
	g->iw = iw, g->ih = ih;
	CHECK(!t == !!error, "either an image or an error");
	if (t) {
		g->w = t->w, g->h = t->h, g->id = t->id;
		g->first = px(t, 0, 0), g->second = px(t, t->w - 1, 0);
		if (g->hold) g->keep = tex_ref(t);
	} else snprintf(g->err, sizeof(g->err), "%s", error);
	img_cancel(g->self); // allowed, without effect
	img_cancel(g->kill);
	g->self = g->kill = NULL;
	if (g->then) g->sub->self = img_load(g->then, 0, 0, true, true, on_img, g->sub);
}
static void wait_calls(const int* n, int want) {
	for (double end = now_ms() + 20000; *n < want && now_ms() < end;) loop_iterate(20);
	CHECK(*n == want, "%d of %d", *n, want);
}
static void spin(double ms) { for (double end = now_ms() + ms; now_ms() < end;) loop_iterate(5); }
static int threads(void) {
	int n = 0;
	DIR* d = opendir("/proc/self/task");
	while (readdir(d)) n++;
	closedir(d);
	return n - 2;
}
static Got sync_load(const char* url, int w, int h) {
	Got g = {0};
	CHECK(!img_load(url, w, h, false, true, on_img, &g) && g.calls == 1, "%s", url);
	return g;
}

static void t_load(void) {
	uint8_t p[60 * 30 * 4];
	pattern(p, 60, 30, true);
	Buf b = mk_png(p, 60, 30, false);
	put("a #1.jpg", b.d, b.n); // the name lies about the format
	put("cut.png", b.d, TSAN ? 4 : b.n / 2);
	char *path = at("a #1.jpg"), *cut = at("cut.png"), *esc = url_encode_path(path), *url = xasprintf("file://%s?t=1", esc), *none = at("none.png"), *fifo = at("fifo");
	Got g = {0}, g2 = {0}, g3 = {0};
	g.self = img_load(path, 20, 20, true, true, on_img, &g);
	g2.self = img_load(path, 20, 20, true, true, on_img, &g2);
	g3.self = img_load(url, 0, 0, true, true, on_img, &g3);
	CHECK(g.self && g2.self && g3.self && !g.calls, "asynchronous");
	wait_calls(&g.calls, 1);
	wait_calls(&g2.calls, 1);
	wait_calls(&g3.calls, 1);
	CHECK(g.w == 20 && g.h == 10 && g.iw == 60 && g.ih == 30, "%dx%d", g.w, g.h);
	CHECK(g.id == g2.id && g3.w == 60 && g3.id != g.id, "shared by url and size: %s", g3.err);
	CHECK(threads() <= base + 2, "%d threads", threads());
	Got c = sync_load(path, 20, 20);
	CHECK(c.id == g.id && c.iw == 60, "cached");
	Got u = {0};
	CHECK(!img_load(path, 20, 20, false, false, on_img, &u) && u.id != g.id, "uncached");

	// Errors arrive like images do.
	Got e1 = {0}, e2 = {0};
	img_load(none, 0, 0, true, true, on_img, &e1);
	img_load(cut, 0, 0, true, true, on_img, &e2);
	wait_calls(&e1.calls, 1);
	wait_calls(&e2.calls, 1);
	CHECK(strstr(e1.err, "No such file") && strstr(e2.err, TSAN ? "unknown" : "PNG"), "%s / %s", e1.err, e2.err);
	mkfifo(fifo, 0600);
	CHECK(strstr(sync_load(fifo, 0, 0).err, "regular"), "fifo");
	CHECK(sync_load("https://example.org/a.png", 0, 0).err[0] && sync_load("image://nothing/1", 0, 0).err[0] && sync_load("", 0, 0).err[0], "bad urls");

	// data: urls, base64 and percent-encoded
	Buf d = {0};
	buf_puts(&d, "data:image/png;base64,");
	static const char al[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	for (size_t i = 0; i < b.n; i += 3) {
		uint32_t v = 0;
		for (size_t k = 0; k < 3; k++) v = v << 8 | (i + k < b.n ? (uint8_t) b.d[i + k] : 0);
		for (int k = 0; k < 4; k++) buf_putc(&d, i + (size_t) k > b.n ? '=' : al[v >> (18 - k * 6) & 63]);
	}
	CHECK(sync_load(d.d, 0, 0).w == 60, "base64");
	buf_free(&d);
	buf_puts(&d, "data:,");
	for (size_t i = 0; i < b.n; i++) buf_printf(&d, "%%%02x", (uint8_t) b.d[i]);
	CHECK(sync_load(d.d, 0, 0).w == 60, "percent");
	buf_free(&d);

	// A callback that starts a load, cancels itself and cancels a neighbour waiting for the same file.
	Got victim = {0}, sub = {0}, act = {.then = cut, .sub = &sub};
	act.self = img_load(path, 31, 0, true, true, on_img, &act);
	act.kill = img_load(path, 31, 0, true, true, on_img, &victim);
	wait_calls(&act.calls, 1);
	wait_calls(&sub.calls, 1);
	CHECK(!victim.calls && sub.err[0], "re-entrant cancel");
	buf_free(&b);

	// Cancel queued and running decodes of a slow file.
	enum { N = 2500 };
	uint8_t* big = xmalloc((size_t) N * N * 4);
	for (size_t i = 0; i < (size_t) N * N * 4; i++) big[i] = (uint8_t) rnd();
	b = mk_png(big, N, N, false);
	put("big.png", b.d, b.n);
	free(big);
	buf_free(&b);
	char* bigp = at("big.png");
	Got slow[8] = {0};
	ImgReq* r[8];
	for (int round = 0; round < 6; round++) {
		for (int i = 0; i < 8; i++) r[i] = img_load(bigp, 100 + i, 0, true, i & 1, on_img, &slow[i]);
		if (round) usleep((unsigned) round * 4000);
		for (int i = 7; i >= 0; i--)
			if (i != 3 || round < 5) img_cancel(r[i]);
	}
	wait_calls(&slow[3].calls, 1);
	spin(50);
	for (int i = 0; i < 8; i++) CHECK(slow[i].calls == (i == 3), "request %d ran %d times", i, slow[i].calls);
	CHECK(slow[3].w == 103, "%d", slow[3].w);
	spin(4000);
	CHECK(threads() == base, "%d threads left when idle", threads() - base);
	Got again = {0};
	img_load(path, 11, 0, true, true, on_img, &again);
	wait_calls(&again.calls, 1);
	CHECK(again.w == 11, "the pool restarts");
	free(path);
	free(cut);
	free(esc);
	free(url);
	free(none);
	free(fifo);
	free(bigp);
}

static void t_cache(bool slow) {
	enum { N = 1024 }; // 4 MiB decoded
	uint8_t* p = xcalloc(N * N, 4);
	Buf b = mk_png(p, N, N, false);
	free(p);
	put("m.png", b.d, b.n);
	buf_free(&b);
	char* path = at("m.png");
	Got a = sync_load(path, 1000, 0);
	CHECK(sync_load(path, 1000, 0).id == a.id, "unused entries stay for a while");
	for (int i = 1; i < 5; i++) sync_load(path, 1000 + i, 0);
	Got held = {.hold = true};
	img_load(path, 1000, 0, false, true, on_img, &held);
	CHECK(held.id != a.id, "the oldest unused one went first");
	for (int i = 1; i < 8; i++) sync_load(path, 1000 + i, 0);
	CHECK(sync_load(path, 1000, 0).id == held.id, "a referenced one is not evicted");
	CHECK(held.keep && held.keep->refs == 2, "%d references", held.keep ? held.keep->refs : -1);
	tex_unref(held.keep);
	if (slow) {
		Got s = sync_load(path, 1000, 0);
		spin(32000);
		CHECK(sync_load(path, 1000, 0).id != s.id, "timed eviction");
	}
	free(path);
}

static void t_registered(void) {
	uint8_t p[8 * 4 * 4];
	pattern(p, 8, 4, false);
	Tex* t = tex_from_rgba(p, 8, 4, 32, true);
	char *a = img_register("qsimage", t), *b = img_register("image://grab/", t);
	CHECK(starts_with(a, "image://qsimage/") && starts_with(b, "image://grab/") && t->refs == 3, "%s %s", a, b);
	char *sub = xasprintf("%s/7", a), *other = xasprintf("%s7", a);
	CHECK(sync_load(a, 0, 0).id == t->id && sync_load(sub, 0, 0).id == t->id && sync_load(other, 0, 0).err[0], "lookup");
	Got g = sync_load(b, 4, 4);
	CHECK(g.w == 4 && g.h == 2 && g.iw == 8, "%dx%d", g.w, g.h);
	img_unregister(a);
	img_unregister(a);
	img_unregister(b);
	CHECK(sync_load(a, 0, 0).err[0] && t->refs == 1, "gone, %d references", t->refs);
	free(a);
	free(b);
	free(sub);
	free(other);
	tex_unref(t);
}

// ---- icons -----------------------------------------------------------------------
static void icon(const char* rel, int size) {
	uint8_t* p = xcalloc((size_t) size * (size_t) size, 4);
	for (int i = 0; i < size * size; i++) memcpy(p + i * 4, "\x10\x20\x30\xff", 4);
	Buf b = mk_png(p, size, size, false);
	put(rel, b.d, b.n);
	buf_free(&b);
	free(p);
}
#define FIND(NAME, SIZE_, SCALE, WANT) do { \
	char* f_ = icon_find(NAME, SIZE_, SCALE); \
	const char* w_ = WANT; \
	CHECK(w_ ? f_ && ends_with(f_, w_) : !f_, "%s@%d: got %s", NAME, SIZE_, f_ ? f_ : "nothing"); \
	free(f_); \
} while (0)

static void t_icons(void) {
	static const char index[] = "# comment\n[Icon Theme]\nName=T\nInherits=parent, T ,../evil\nDirectories=16,48 , scal,t22,../../x,/etc,16x2\r\n\n"
		"[16]\nSize=16\nType=Fixed\n[48]\nSize=48\nType=Fixed\n[scal]\nSize=64\nMinSize=60\nMaxSize=512\nType=Scalable\n[t22]\nSize=22\nThreshold=3\n"
		"[16x2]\nSize=16\nScale=2\nType=Fixed\n[../../x]\nSize=100\n";
	static const char parent[] = "[Icon Theme]\nInherits=T,hicolor\nDirectories=24\n[24]\nSize=24\n";
	static const char hic[] = "[48x48/apps]\nSize=48\n[Icon Theme]\nDirectories=48x48/apps\n";
	put("home/.local/share/icons/T/index.theme", index, strlen(index));
	put("sys/icons/parent/index.theme", parent, strlen(parent));
	put("sys/icons/hicolor/index.theme", hic, strlen(hic));
	put("cfg/gtk-3.0/settings.ini", "[Settings]\ngtk-icon-theme-name = T\n", 35);
	static const struct { const char* f; int s; } files[] = {
		{"home/.local/share/icons/T/16/app.png", 16}, {"home/.local/share/icons/T/48/app.png", 48}, {"home/.local/share/icons/T/16x2/app.png", 32},
		{"sys/icons/T/t22/app.png", 22}, {"sys/icons/T/48/system.png", 48}, {"sys/icons/parent/24/par.png", 24}, {"sys/icons/parent/24/app-tool.png", 24},
		{"sys/icons/hicolor/48x48/apps/hi.png", 48}, {"sys/icons/hicolor/48x48/apps/app-long-name.png", 48}, {"sys/icons/loose.png", 8},
		{"sys/pixmaps/pix.png", 32}, {"home/.icons/homeicon.png", 8}, {"home/x/secret.png", 8}, {"home/.local/x/secret.png", 8}, {"tray/tray.png", 24},
	};
	for (int i = 0; i < LEN(files); i++) icon(files[i].f, files[i].s);
	put("home/.local/share/icons/T/scal/app.svg", svg, strlen(svg));
	CHECK(!strcmp(icon_theme(), "T"), "theme from settings.ini: %s", icon_theme());
	FIND("app", 16, 1, "/T/16/app.png");
	FIND("app", 16, 2, "/T/16x2/app.png");
	FIND("app", 48, 1, "home/.local/share/icons/T/48/app.png");
	FIND("app", 25, 1, "sys/icons/T/t22/app.png");
	FIND("app", 128, 1, "/scal/app.svg");
	FIND("app", 40, 1, "/48/app.png");
	FIND("app", 2000, 1, "/scal/app.svg");
	FIND("system", 16, 1, "sys/icons/T/48/system.png");
	FIND("par", 99, 1, "/parent/24/par.png");
	FIND("hi", 16, 1, "/hicolor/48x48/apps/hi.png");
	FIND("app-long-name", 16, 1, "/app-long-name.png"); // the full name anywhere beats "app" in the theme
	FIND("par-foo-bar", 16, 1, "/par.png");
	FIND("pix", 16, 1, "sys/pixmaps/pix.png");
	FIND("pix.png", 16, 1, "sys/pixmaps/pix.png");
	FIND("loose", 16, 1, "sys/icons/loose.png");
	FIND("homeicon", 16, 1, "/.icons/homeicon.png");
	FIND("secret", 16, 1, NULL);
	FIND("../16/app", 16, 1, NULL);
	FIND("16/app", 16, 1, NULL);
	FIND("..", 16, 1, NULL);
	FIND("", 16, 1, NULL);
	FIND("-", 16, 1, NULL);
	FIND("/nonexistent/app.png", 16, 1, NULL);
	char *abs = at("sys/pixmaps/pix.png"), *tray = at("tray");
	FIND(abs, 16, 1, abs);

	Got g = sync_load("image://icon/app", 0, 0);
	CHECK(g.iw == g.w && (TSAN || g.first == 0xffff0000), "default size 100x100, aspect kept: %dx%d %08x", g.w, g.h, g.first);
	if (!TSAN) CHECK(g.w == 100 && g.h == 50, "%dx%d", g.w, g.h);
	g = sync_load("image://icon/app", 32, 32);
	CHECK(g.w == 22 || g.w == 32, "%d", g.w);
	uint64_t id = g.id;
	Got f = {0};
	img_load("image://icon/nope?fallback=hi", 24, 24, true, true, on_img, &f);
	wait_calls(&f.calls, 1);
	CHECK(f.w == 24 && f.first == 0xff102030, "fallback %dx%d", f.w, f.h);
	char* u = xasprintf("image://icon/tray?path=%s", tray);
	CHECK(sync_load(u, 64, 64).w == 24, "path");
	free(u);
	u = xasprintf("image://icon/sub/../tray?fallback=nope&path=%s", tray);
	CHECK(sync_load(u, 64, 64).w == 24, "path uses only the last component");
	free(u);
	u = xasprintf("image://icon/%s", abs);
	CHECK(sync_load(u, 16, 16).w == 16, "absolute");
	free(u);
	g = sync_load("image://icon/no%2Fpe", 31, 0);
	CHECK(g.w == 32 && g.h == 32 && g.first == 0xff000000 && g.second == 0xffd900d8 && !g.err[0], "missing: %dx%d %08x %08x", g.w, g.h, g.first, g.second);
	icon_set_theme("parent");
	CHECK(!strcmp(icon_theme(), "parent"), "%s", icon_theme());
	icon_set_theme(icon_theme());
	CHECK(sync_load("image://icon/app", 32, 32).id != id, "theme changes are not hidden by the cache");
	FIND("par", 16, 1, "/par.png");
	icon_set_theme("../../x");
	FIND("hi", 16, 1, "/hi.png");
	setenv("QS_ICON_THEME", "parent", 1);
	icon_set_theme(NULL);
	CHECK(!strcmp(icon_theme(), "parent"), "%s", icon_theme());
	free(abs);
	free(tray);
}

int main(int argc, char** argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!mkdtemp(dir)) return 1;
	static const char* const env[][2] = {{"HOME", "home"}, {"XDG_CONFIG_HOME", "cfg"}, {"XDG_DATA_HOME", "home/.local/share"}, {"XDG_DATA_DIRS", "sys"}};
	for (int i = 0; i < LEN(env); i++) {
		char* p = at(env[i][1]);
		mkdirs(p, 0700);
		setenv(env[i][0], p, 1);
		free(p);
	}
	unsetenv("QS_ICON_THEME");
	loop_init();
	base = threads() + TSAN; // its runtime starts one of its own with the first
	t_formats();
	t_anim();
	if (!TSAN) t_svg();
	if (!TSAN) t_limits();
	t_scale();
	t_icons();
	t_registered();
	t_load();
	t_cache(argc > 1 && !strcmp(argv[1], "slow"));
	if (!TSAN) t_fuzz();
	pid_t pid = fork();
	if (!pid) execlp("rm", "rm", "-rf", "--", dir, NULL), _exit(1);
	waitpid(pid, NULL, 0);
	printf("image: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
