// image: decoders, the worker pool and the shared cache. Decoders produce plain pixel buffers and may run
// on any thread; everything that touches a Tex, a request or the cache runs on the main thread.
#include "image.h"
#include "loop.h"
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <gif_lib.h>
#include <math.h>
#include <png.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <jpeglib.h> // needs stdio.h first

enum { MAX_SIDE = 16384, MAX_FRAMES = 2048, MAX_WORKERS = 2, IDLE_SECS = 3, MAX_ENTRIES = 1024 };
#define MAX_BYTES ((size_t) 256 << 20)
#define MAX_UNUSED ((size_t) 8 << 20) // decoded images kept although nothing shows them
#define UNUSED_MS 30000.0

typedef struct { uint32_t* px; int w, h, delay; bool opaque; } Raw;
typedef struct { Vec(Raw) f; int w, h, loops; } RawImg;
typedef struct {
	int ww, wh;
	bool anim, fit; // fit: SVG keeps its aspect ratio inside ww x wh, as QIcon does
	bool cover;     // keep the aspect ratio and cover ww x wh instead
	const int* cancel;
	size_t used;
	char err[200];
} Ctx;

static bool PRINTF(2, 3) fail(Ctx* c, const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(c->err, sizeof(c->err), fmt, ap);
	va_end(ap);
	return false;
}
static bool cancelled(const Ctx* c) { return c->cancel && __atomic_load_n(c->cancel, __ATOMIC_RELAXED); }
static void raw_free(RawImg* o) {
	for (int i = 0; i < o->f.n; i++) free(o->f.d[i].px);
	vec_free(&o->f);
}

static bool check_sides(Ctx* c, int64_t w, int64_t h) {
	if (w > 0 && h > 0 && w <= MAX_SIDE && h <= MAX_SIDE) return true;
	return fail(c, "unsupported image size %lldx%lld", (long long) w, (long long) h);
}
// For decoders that need the whole source image in memory.
static bool check_full(Ctx* c, int64_t w, int64_t h) {
	return check_sides(c, w, h) && ((size_t) w * (size_t) h * 4 <= MAX_BYTES || fail(c, "image too large (%dx%d)", (int) w, (int) h));
}
static uint32_t* pixels(Ctx* c, int w, int h) {
	size_t n = (size_t) w * (size_t) h * 4;
	if (n > MAX_BYTES - c->used) return fail(c, "image too large (%dx%d)", w, h), NULL;
	uint32_t* p = calloc(1, n);
	if (!p) return fail(c, "out of memory"), NULL;
	c->used += n;
	return p;
}

static void target(const Ctx* c, double w, double h, bool vector, int* tw, int* th) {
	double k = c->ww && c->wh ? c->cover ? MAX(c->ww / w, c->wh / h) : MIN(c->ww / w, c->wh / h) : c->ww ? c->ww / w : c->wh ? c->wh / h : 1;
	if (!vector) k = MIN(k, 1);
	*tw = (int) CLAMP(round(w * k), 1, MAX_SIDE);
	*th = (int) CLAMP(round(h * k), 1, MAX_SIDE);
	if (vector && !c->fit && !c->cover && c->ww && c->wh) *tw = c->ww, *th = c->wh;
}

static uint32_t premul(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
	if (a != 255) {
		r = (r * a + 127) / 255;
		g = (g * a + 127) / 255;
		b = (b * a + 127) / 255;
	}
	return a << 24 | r << 16 | g << 8 | b;
}
static void premul_row(uint32_t* d, const uint8_t* s, int n) {
	for (int i = 0; i < n; i++, s += 4) d[i] = premul(s[0], s[1], s[2], s[3]);
}
static bool all_opaque(const uint32_t* p, size_t n) {
	uint32_t a = 0xff000000;
	for (size_t i = 0; i < n; i++) a &= p[i];
	return a == 0xff000000;
}

// ---- row sink: exact box filter, one source row at a time ------------------------
// A source pixel spans dw units of width and a destination pixel sw, so all weights are integers: a column
// sum is at most 255 * 2^14 and a cell 255 * 2^28.
typedef struct { int sw, sh, dw, dh, y, oy; uint32_t *out, *h; uint64_t* acc; } Sink;

static void sink_free(Sink* s) {
	free(s->out);
	free(s->h);
	free(s->acc);
	*s = (Sink) {0};
}
static bool sink_begin(Ctx* c, Sink* s, int sw, int sh, int dw, int dh) {
	*s = (Sink) {.sw = sw, .sh = sh, .dw = dw, .dh = dh};
	if (!(s->out = pixels(c, dw, dh))) return false;
	if (dw != sw || dh != sh) {
		s->h = xcalloc((size_t) dw * 4, sizeof(*s->h));
		s->acc = xcalloc((size_t) dw * 4, sizeof(*s->acc));
	}
	return true;
}
static void sink_acc(Sink* s, uint32_t k) {
	for (int i = 0; i < s->dw * 4; i++) s->acc[i] += (uint64_t) s->h[i] * k;
}
static void sink_add(uint32_t* h, uint32_t p, uint32_t k) {
	h[0] += (p & 255) * k;
	h[1] += (p >> 8 & 255) * k;
	h[2] += (p >> 16 & 255) * k;
	h[3] += (p >> 24) * k;
}
static void sink_put(Sink* s, const uint32_t* row) {
	if (s->y >= s->sh) return;
	if (!s->acc) {
		memcpy(s->out + (size_t) s->y++ * (size_t) s->dw, row, (size_t) s->dw * 4);
		return;
	}
	memset(s->h, 0, (size_t) s->dw * 16);
	uint32_t* h = s->h;
	for (int i = 0, pos = 0, end = s->sw; i < s->sw; i++) {
		int stop = pos + s->dw;
		if (stop <= end) sink_add(h, row[i], (uint32_t) s->dw);
		else {
			sink_add(h, row[i], (uint32_t) (end - pos));
			sink_add(h += 4, row[i], (uint32_t) (stop - end));
			end += s->sw;
		}
		if (stop == end && i + 1 < s->sw) h += 4, end += s->sw;
		pos = stop;
	}
	int pos = s->y++ * s->dh, stop = pos + s->dh, end = (s->oy + 1) * s->sh;
	if (stop < end) return sink_acc(s, (uint32_t) s->dh);
	sink_acc(s, (uint32_t) (end - pos));
	double inv = 1.0 / ((double) s->sw * s->sh);
	uint32_t* d = s->out + (size_t) s->oy++ * (size_t) s->dw;
	for (int i = 0; i < s->dw; i++) {
		uint32_t v[4];
		for (int k = 0; k < 4; k++) v[k] = (uint32_t) ((double) (int64_t) s->acc[i * 4 + k] * inv + .5);
		d[i] = v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0];
	}
	memset(s->acc, 0, (size_t) s->dw * 32);
	if (stop > end) sink_acc(s, (uint32_t) (stop - end));
}
static void sink_end(Sink* s, RawImg* o, int delay) {
	Raw r = {s->out, s->dw, s->dh, delay, all_opaque(s->out, (size_t) s->dw * (size_t) s->dh)};
	vec_push(&o->f, r);
	s->out = NULL;
	sink_free(s);
}

// ---- PNG -------------------------------------------------------------------------
typedef struct { const uint8_t* d; size_t n, at; } Mem;
typedef struct { Ctx* c; Mem m; png_structp p; png_infop i; uint8_t* buf; png_bytepp rows; uint32_t* line; Sink s; jmp_buf jb; } Png;

static void png_fail(png_structp p, png_const_charp msg) {
	Png* g = png_get_error_ptr(p);
	fail(g->c, "PNG: %s", msg);
	longjmp(g->jb, 1);
}
static void png_quiet(png_structp p, png_const_charp msg) {}
static void png_pull(png_structp p, png_bytep out, size_t n) {
	Mem* m = png_get_io_ptr(p);
	if (n > m->n - m->at) png_error(p, "truncated file");
	memcpy(out, m->d + m->at, n);
	m->at += n;
}
// Everything allocated is reachable from `g`, which the caller frees whether this returns or jumps.
static bool png_run(Png* g, RawImg* o) {
	if (setjmp(g->jb)) return false;
	png_structp p = g->p;
	png_set_read_fn(p, &g->m, png_pull);
	png_set_user_limits(p, MAX_SIDE, MAX_SIDE);
	png_read_info(p, g->i);
	int w = (int) png_get_image_width(p, g->i), h = (int) png_get_image_height(p, g->i), tw, th;
	bool lace = png_get_interlace_type(p, g->i) != PNG_INTERLACE_NONE;
	if (!(lace ? check_full : check_sides)(g->c, w, h)) return false;
	png_set_expand(p);
	png_set_scale_16(p);
	png_set_gray_to_rgb(p);
	png_set_filler(p, 255, PNG_FILLER_AFTER);
	if (lace) png_set_interlace_handling(p);
	png_read_update_info(p, g->i);
	if (png_get_rowbytes(p, g->i) != (size_t) w * 4) return fail(g->c, "PNG: unsupported layout");
	target(g->c, w, h, false, &tw, &th);
	if (!sink_begin(g->c, &g->s, w, h, tw, th)) return false;
	size_t stride = (size_t) w * 4;
	if (!(g->buf = calloc(lace ? (size_t) h : 1, stride)) || !(g->line = malloc(stride))) return fail(g->c, "out of memory");
	if (lace) {
		g->rows = xmalloc((size_t) h * sizeof(*g->rows));
		for (int y = 0; y < h; y++) g->rows[y] = g->buf + (size_t) y * stride;
		png_read_image(p, g->rows);
	}
	for (int y = 0; y < h; y++) {
		if (cancelled(g->c)) return false;
		if (!lace) png_read_row(p, g->buf, NULL);
		premul_row(g->line, lace ? g->rows[y] : g->buf, w);
		sink_put(&g->s, g->line);
	}
	o->w = w, o->h = h;
	sink_end(&g->s, o, 0);
	return true;
}
static bool dec_png(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	Png g = {.c = c, .m = {d, n, 0}};
	if (setjmp(g.jb)) return false; // creation can fail too, with nothing allocated yet
	g.p = png_create_read_struct(PNG_LIBPNG_VER_STRING, &g, png_fail, png_quiet);
	g.i = g.p ? png_create_info_struct(g.p) : NULL;
	bool ok = g.i ? png_run(&g, o) : fail(c, "PNG: out of memory");
	if (g.p) png_destroy_read_struct(&g.p, &g.i, NULL);
	free(g.buf);
	free(g.rows);
	free(g.line);
	sink_free(&g.s);
	return ok;
}

// ---- JPEG ------------------------------------------------------------------------
typedef struct {
	struct jpeg_error_mgr em; // first: libjpeg hands it back as cinfo->err
	struct jpeg_progress_mgr pm;
	struct jpeg_decompress_struct j;
	jmp_buf jb;
	Ctx* c;
	uint8_t* buf;
	uint32_t* line;
	Sink s;
} Jpg;

static void jpg_fail(j_common_ptr j) {
	Jpg* g = (Jpg*) j->err;
	char msg[JMSG_LENGTH_MAX];
	j->err->format_message(j, msg);
	fail(g->c, "JPEG: %s", msg);
	longjmp(g->jb, 1);
}
static void jpg_quiet(j_common_ptr j, int level) {}
static void jpg_progress(j_common_ptr j) {
	Jpg* g = (Jpg*) j->err;
	// Tiny files can declare thousands of progressive scans, each one a pass over the whole image.
	if (g->j.input_scan_number > 200) fail(g->c, "JPEG: too many scans");
	else if (!cancelled(g->c)) return;
	longjmp(g->jb, 1);
}
static bool jpg_run(Jpg* g, const uint8_t* d, size_t n, RawImg* o) {
	struct jpeg_decompress_struct* j = &g->j;
	if (setjmp(g->jb)) return false;
	jpeg_create_decompress(j);
	j->progress = &g->pm;
	j->mem->max_memory_to_use = 512L << 20;
	jpeg_mem_src(j, d, (unsigned long) n);
	jpeg_read_header(j, TRUE);
	int w = (int) j->image_width, h = (int) j->image_height, tw, th;
	if (!check_sides(g->c, w, h)) return false;
	target(g->c, w, h, false, &tw, &th);
	bool cmyk = j->jpeg_color_space == JCS_CMYK || j->jpeg_color_space == JCS_YCCK;
	j->out_color_space = cmyk ? JCS_CMYK : JCS_EXT_RGBX;
	// The DCT can produce 1/8, 1/4 or 1/2 of the size almost for free.
	j->scale_denom = 8;
	for (j->scale_num = 1; j->scale_num < 8; j->scale_num *= 2) {
		jpeg_calc_output_dimensions(j);
		if ((int) j->output_width >= tw && (int) j->output_height >= th) break;
	}
	jpeg_start_decompress(j);
	int sw = (int) j->output_width, sh = (int) j->output_height;
	if (j->output_components != 4 || !check_sides(g->c, sw, sh)) return fail(g->c, "JPEG: unsupported layout");
	if (!sink_begin(g->c, &g->s, sw, sh, tw, th)) return false;
	g->buf = xmalloc((size_t) sw * 4);
	g->line = xmalloc((size_t) sw * 4);
	uint8_t inv = j->saw_Adobe_marker ? 0 : 255; // Adobe stores CMYK inverted
	while (j->output_scanline < j->output_height) {
		if (cancelled(g->c)) return false;
		if (!jpeg_read_scanlines(j, &g->buf, 1)) return fail(g->c, "JPEG: truncated file");
		const uint8_t* s = g->buf;
		for (int i = 0; i < sw; i++, s += 4) {
			uint32_t k = cmyk ? s[3] ^ inv : 255;
			g->line[i] = cmyk ? premul((s[0] ^ inv) * k / 255, (s[1] ^ inv) * k / 255, (s[2] ^ inv) * k / 255, 255) : premul(s[0], s[1], s[2], 255);
		}
		sink_put(&g->s, g->line);
	}
	o->w = w, o->h = h;
	sink_end(&g->s, o, 0);
	return true;
}
static bool dec_jpeg(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	Jpg* g = xcalloc(1, sizeof(*g));
	g->c = c;
	g->j.err = jpeg_std_error(&g->em);
	g->em.error_exit = jpg_fail;
	g->em.emit_message = jpg_quiet;
	g->pm.progress_monitor = jpg_progress;
	bool ok = jpg_run(g, d, n, o);
	jpeg_destroy_decompress(&g->j);
	free(g->buf);
	free(g->line);
	sink_free(&g->s);
	free(g);
	return ok;
}

// ---- WebP ------------------------------------------------------------------------
#define WEBP_PREMUL (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ ? MODE_bgrA : MODE_Argb)

static bool dec_webp_anim(Ctx* c, const WebPData* d, RawImg* o) {
	WebPAnimDecoderOptions opt;
	WebPAnimDecoderOptionsInit(&opt);
	opt.color_mode = WEBP_PREMUL;
	WebPAnimDecoder* dec = WebPAnimDecoderNew(d, &opt);
	WebPAnimInfo inf;
	if (!dec || !WebPAnimDecoderGetInfo(dec, &inf)) return WebPAnimDecoderDelete(dec), fail(c, "WebP: invalid file");
	int tw, th, prev = 0, ts;
	target(c, o->w, o->h, false, &tw, &th);
	o->loops = (int) inf.loop_count;
	uint8_t* buf;
	Sink s = {0};
	while (o->f.n < (c->anim ? MAX_FRAMES : 1) && !cancelled(c) && WebPAnimDecoderGetNext(dec, &buf, &ts)) {
		if (!sink_begin(c, &s, o->w, o->h, tw, th)) break;
		for (int y = 0; y < o->h; y++) sink_put(&s, (const uint32_t*) (const void*) buf + (size_t) y * (size_t) o->w);
		sink_end(&s, o, ts - prev);
		prev = ts;
	}
	WebPAnimDecoderDelete(dec);
	return o->f.n || c->err[0] ? o->f.n > 0 : fail(c, "WebP: truncated file");
}
static bool dec_webp(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	WebPDecoderConfig k;
	if (!WebPInitDecoderConfig(&k) || WebPGetFeatures(d, n, &k.input) != VP8_STATUS_OK) return fail(c, "WebP: invalid header");
	if (!check_full(c, k.input.width, k.input.height)) return false;
	o->w = k.input.width, o->h = k.input.height;
	if (k.input.has_animation) return dec_webp_anim(c, &(WebPData) {d, n}, o);
	int tw, th;
	target(c, o->w, o->h, false, &tw, &th);
	uint32_t* px = pixels(c, tw, th);
	if (!px) return false;
	k.options.use_scaling = tw != o->w || th != o->h;
	k.options.scaled_width = tw;
	k.options.scaled_height = th;
	k.output.colorspace = WEBP_PREMUL;
	k.output.is_external_memory = 1;
	k.output.u.RGBA = (WebPRGBABuffer) {(uint8_t*) px, tw * 4, (size_t) tw * (size_t) th * 4};
	VP8StatusCode st = WebPDecode(d, n, &k);
	WebPFreeDecBuffer(&k.output);
	if (st != VP8_STATUS_OK) return free(px), fail(c, "WebP: %s", st == VP8_STATUS_NOT_ENOUGH_DATA ? "truncated file" : "corrupt data");
	vec_push(&o->f, ((Raw) {px, tw, th, 0, !k.input.has_alpha || all_opaque(px, (size_t) tw * (size_t) th)}));
	return true;
}

// ---- GIF -------------------------------------------------------------------------
static int gif_pull(GifFileType* g, GifByteType* out, int n) {
	Mem* m = g->UserData;
	size_t k = MIN((size_t) MAX(n, 0), m->n - m->at);
	memcpy(out, m->d + m->at, k);
	m->at += k;
	return (int) k;
}
typedef struct { GifFileType* g; uint32_t *canvas, *saved; uint8_t* line; int w, h, dispose, trans, delay; RectI last; } Gif;

static bool gif_ext(Gif* s, RawImg* o) {
	int code;
	GifByteType* e;
	if (DGifGetExtension(s->g, &code, &e) == GIF_ERROR) return false;
	bool loop = false;
	while (e) {
		if (code == GRAPHICS_EXT_FUNC_CODE && e[0] >= 4) {
			s->dispose = e[1] >> 2 & 7;
			s->delay = (e[2] | e[3] << 8) * 10;
			s->trans = e[1] & 1 ? e[4] : -1;
		} else if (code == APPLICATION_EXT_FUNC_CODE && e[0] == 11) loop = !memcmp(e + 1, "NETSCAPE2.0", 11);
		else if (loop && e[0] >= 3 && e[1] == 1) {
			int n = e[2] | e[3] << 8; // repetitions after the first pass
			o->loops = n ? n + 1 : 0;
		}
		if (DGifGetExtensionNext(s->g, &e) == GIF_ERROR) return false;
	}
	return true;
}
static void gif_dispose(Gif* s, int mode) {
	for (int y = s->last.y; y < s->last.y + s->last.h; y++) {
		size_t at = (size_t) y * (size_t) s->w + (size_t) s->last.x, n = (size_t) s->last.w * 4;
		if (mode == DISPOSE_BACKGROUND) memset(s->canvas + at, 0, n);
		else if (mode == DISPOSE_PREVIOUS) memcpy(s->canvas + at, s->saved + at, n);
	}
}
static bool gif_frame(Ctx* c, Gif* s) {
	GifImageDesc* im = &s->g->Image;
	const ColorMapObject* map = im->ColorMap ? im->ColorMap : s->g->SColorMap;
	if (!map || !map->Colors) return fail(c, "GIF: no colour table");
	int x0 = MIN(im->Left, s->w), y0 = MIN(im->Top, s->h);
	s->last = (RectI) {x0, y0, MIN(im->Width, s->w - x0), MIN(im->Height, s->h - y0)};
	if (s->dispose == DISPOSE_PREVIOUS) {
		size_t n = (size_t) s->w * (size_t) s->h * 4;
		if (!s->saved && !(s->saved = malloc(n))) return fail(c, "out of memory");
		memcpy(s->saved, s->canvas, n);
	}
	static const uint8_t from[] = {0, 4, 2, 1}, step[] = {8, 8, 4, 2};
	for (int pass = im->Interlace ? 0 : 3, first = pass; pass < 4; pass++) {
		int inc = im->Interlace ? step[pass] : 1;
		for (int y = first == 3 ? 0 : from[pass]; y < im->Height; y += inc) {
			if (cancelled(c) || DGifGetLine(s->g, s->line, im->Width) == GIF_ERROR) return fail(c, "GIF: truncated or corrupt data");
			if (y >= s->last.h) continue;
			uint32_t* d = s->canvas + (size_t) (y0 + y) * (size_t) s->w + x0;
			for (int x = 0; x < s->last.w; x++) {
				int k = s->line[x];
				if (k == s->trans || k >= map->ColorCount) continue;
				GifColorType q = map->Colors[k];
				d[x] = premul(q.Red, q.Green, q.Blue, 255);
			}
		}
	}
	return true;
}
static bool gif_run(Ctx* c, Gif* s, RawImg* o) {
	GifRecordType rec;
	int64_t work = 0;
	int tw = 0, th = 0;
	s->trans = -1;
	o->loops = 1;
	while (o->f.n < (c->anim ? MAX_FRAMES : 1)) {
		if (DGifGetRecordType(s->g, &rec) == GIF_ERROR) return fail(c, "GIF: truncated file");
		if (rec == TERMINATE_RECORD_TYPE) return o->f.n || fail(c, "GIF: no frames");
		if (rec == EXTENSION_RECORD_TYPE && !gif_ext(s, o)) return fail(c, "GIF: corrupt extension");
		if (rec != IMAGE_DESC_RECORD_TYPE) continue;
		if (DGifGetImageDesc(s->g) == GIF_ERROR) return fail(c, "GIF: corrupt frame");
		GifImageDesc* im = &s->g->Image;
		if (im->Left < 0 || im->Top < 0 || !check_full(c, im->Width, im->Height)) return fail(c, "GIF: invalid frame");
		// Highly compressible frames cost far more time than bytes.
		if ((work += (int64_t) im->Width * im->Height) > (int64_t) 2 << 30) return fail(c, "GIF: too much data");
		if (!s->canvas) {
			s->w = s->g->SWidth > 0 ? s->g->SWidth : im->Left + im->Width;
			s->h = s->g->SHeight > 0 ? s->g->SHeight : im->Top + im->Height;
			if (!check_full(c, s->w, s->h)) return false;
			if (!(s->canvas = calloc((size_t) s->w * (size_t) s->h, 4))) return fail(c, "out of memory");
			s->line = xmalloc(MAX_SIDE);
			o->w = s->w, o->h = s->h;
			target(c, s->w, s->h, false, &tw, &th);
		}
		if (!gif_frame(c, s)) return false;
		Sink k;
		if (!sink_begin(c, &k, s->w, s->h, tw, th)) return false;
		for (int y = 0; y < s->h; y++) sink_put(&k, s->canvas + (size_t) y * (size_t) s->w);
		sink_end(&k, o, s->delay < 20 ? 100 : s->delay); // like browsers: "0" means "unspecified"
		gif_dispose(s, s->dispose);
		s->dispose = s->delay = 0;
		s->trans = -1;
	}
	return true;
}
static bool dec_gif(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	Mem m = {d, n, 0};
	int e;
	Gif s = {.g = DGifOpen(&m, gif_pull, &e)};
	if (!s.g) return fail(c, "GIF: invalid header");
	bool ok = gif_run(c, &s, o) || o->f.n; // a damaged tail still leaves the frames before it
	DGifCloseFile(s.g, &e);
	free(s.canvas);
	free(s.saved);
	free(s.line);
	return ok;
}

// ---- BMP, ICO --------------------------------------------------------------------
static uint32_t le(const uint8_t* p, int n) {
	uint32_t v = 0;
	while (n--) v = v << 8 | p[n];
	return v;
}
static uint32_t field(uint32_t v, uint32_t mask) { // scaled to 0..255
	if (!mask) return 0;
	int sh = __builtin_ctz(mask);
	return (uint32_t) ((uint64_t) ((v & mask) >> sh) * 255 / (mask >> sh));
}
// `d` starts at the BITMAPINFOHEADER; pixels at `off`, or right after the palette when it is 0.
static bool dec_dib(Ctx* c, const uint8_t* d, size_t n, size_t off, bool ico, RawImg* o) {
	if (n < 40 || le(d, 4) < 40 || le(d, 4) > n) return fail(c, "BMP: unsupported header");
	size_t hdr = le(d, 4), pal = hdr;
	int64_t w = (int32_t) le(d + 4, 4), h = (int32_t) le(d + 8, 4);
	uint32_t bpp = le(d + 14, 2), comp = le(d + 16, 4), used = le(d + 32, 4);
	bool down = h < 0;
	h = (down ? -h : h) / (ico ? 2 : 1);
	if (!check_full(c, w, h)) return false;
	uint32_t m[4] = {0xff0000, 0xff00, 0xff, ico ? 0xff000000 : 0};
	if (bpp == 16) m[0] = 0x7c00, m[1] = 0x3e0, m[2] = 0x1f, m[3] = 0;
	if ((comp == 3 || comp == 6) && (bpp == 16 || bpp == 32)) {
		int k = comp == 6 || hdr >= 56 ? 4 : 3;
		if (n < 40 + (size_t) k * 4) return fail(c, "BMP: truncated file");
		m[3] = 0;
		for (int i = 0; i < k; i++) m[i] = le(d + 40 + i * 4, 4);
		if (hdr < 52) pal += (size_t) k * 4;
	} else if (comp || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return fail(c, "BMP: unsupported format");
	uint32_t colours = bpp > 8 ? 0 : used && used < 1u << bpp ? used : 1u << bpp;
	if (!off) off = pal + (size_t) colours * 4;
	size_t stride = ((size_t) w * bpp + 31) / 32 * 4, mstride = ((size_t) w + 31) / 32 * 4;
	size_t and = off + stride * (size_t) h;
	if (pal + (size_t) colours * 4 > n || off > n || stride * (size_t) h > n - off) return fail(c, "BMP: truncated file");
	bool masked = ico && and + mstride * (size_t) h <= n, alpha = false;
	if (ico && bpp == 32) // an unused alpha channel is all zero
		for (size_t i = off + 3; i < and && !alpha; i += 4) alpha = d[i] != 0;
	int tw, th;
	Sink s;
	target(c, (double) w, (double) h, false, &tw, &th);
	if (!sink_begin(c, &s, (int) w, (int) h, tw, th)) return false;
	uint32_t* line = xmalloc((size_t) w * 4);
	for (int64_t y = 0; y < h; y++) {
		size_t from = (size_t) (down ? y : h - 1 - y);
		const uint8_t *row = d + off + from * stride, *mask = masked && !alpha ? d + and + from * mstride : NULL;
		for (int64_t x = 0; x < w; x++) {
			uint32_t r, g, b, a = 255;
			if (bpp <= 8) {
				uint32_t k = row[(size_t) x * bpp / 8] >> (8 - bpp - (uint32_t) x * bpp % 8) & ((1u << bpp) - 1);
				const uint8_t* q = k < colours ? d + pal + k * 4 : (const uint8_t*) "\0\0\0";
				b = q[0], g = q[1], r = q[2];
			} else {
				uint32_t v = le(row + (size_t) x * bpp / 8, (int) bpp / 8);
				r = field(v, m[0]), g = field(v, m[1]), b = field(v, m[2]);
				if (m[3] && (alpha || !ico)) a = field(v, m[3]);
			}
			if (mask && mask[x / 8] >> (7 - x % 8) & 1) a = 0;
			line[x] = premul(r, g, b, a);
		}
		sink_put(&s, line);
	}
	free(line);
	o->w = (int) w, o->h = (int) h;
	sink_end(&s, o, 0);
	return true;
}
static bool dec_ico(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	int count = (int) le(d + 4, 2), want = MAX(c->ww, c->wh), best = -1, bw = 0, bb = 0;
	if (!want) want = MAX_SIDE;
	for (int i = 0; i < count && 6 + (size_t) (i + 1) * 16 <= n; i++) {
		const uint8_t* e = d + 6 + i * 16;
		int w = e[0] ? e[0] : 256, bits = (int) le(e + 6, 2);
		size_t len = le(e + 8, 4), at = le(e + 12, 4);
		if (at > n || len > n - at || len < 40) continue;
		// The smallest one that is large enough, else the largest; then the deepest.
		bool better = best < 0 || (w == bw ? bits > bb : bw >= want ? w >= want && w < bw : w > bw);
		if (better) best = i, bw = w, bb = bits;
	}
	if (best < 0) return fail(c, "ICO: no usable image");
	const uint8_t* e = d + 6 + best * 16;
	size_t len = le(e + 8, 4), at = le(e + 12, 4);
	return !memcmp(d + at, "\x89PNG", 4) ? dec_png(c, d + at, len, o) : dec_dib(c, d + at, len, 0, true, o);
}

// ---- SVG -------------------------------------------------------------------------
// librsvg brings in glib, pango and cairo, so it is only loaded once an SVG shows up.
typedef struct { double x, y, w, h; } RsvgRect;
typedef struct { uint32_t domain; int code; char* message; } GErr;
static struct {
	bool ok;
	void* (*open)(const uint8_t* d, size_t n, GErr** e);
	int (*size)(void* h, double* w, double* hh);
	void (*dims)(void* h, int* hw, void* w, int* hh, void* ht, int* hv, RsvgRect* view);
	int (*render)(void* h, void* cr, const RsvgRect* view, GErr** e);
	void (*unref)(void* o);
	void (*err_free)(GErr* e);
	void* (*surface)(uint8_t* px, int fmt, int w, int h, int stride);
	void (*surface_flush)(void* s);
	void (*surface_free)(void* s);
	void* (*create)(void* s);
	void (*scale)(void* cr, double x, double y);
	int (*status)(void* cr);
	void (*destroy)(void* cr);
} rs;
static void rs_load(void) {
	void* h = dlopen("librsvg-2.so.2", RTLD_NOW | RTLD_LOCAL);
	if (!h) return;
	const struct { void* to; const char* name; } sym[] = { // cairo and glib are found through librsvg's own dependencies
		{&rs.open, "rsvg_handle_new_from_data"}, {&rs.size, "rsvg_handle_get_intrinsic_size_in_pixels"},
		{&rs.dims, "rsvg_handle_get_intrinsic_dimensions"}, {&rs.render, "rsvg_handle_render_document"},
		{&rs.unref, "g_object_unref"}, {&rs.err_free, "g_error_free"},
		{&rs.surface, "cairo_image_surface_create_for_data"}, {&rs.surface_flush, "cairo_surface_flush"},
		{&rs.surface_free, "cairo_surface_destroy"}, {&rs.create, "cairo_create"}, {&rs.scale, "cairo_scale"},
		{&rs.status, "cairo_status"}, {&rs.destroy, "cairo_destroy"},
	};
	rs.ok = true;
	for (int i = 0; i < LEN(sym); i++) {
		void* p = dlsym(h, sym[i].name);
		if (!p) rs.ok = false;
		memcpy(sym[i].to, &p, sizeof(p));
	}
}
static bool svg_run(Ctx* c, void* h, RawImg* o) {
	double w = 0, ht = 0;
	if (!rs.size(h, &w, &ht)) { // sizes missing or relative: the viewBox decides
		int hw, hh, has = 0;
		uint8_t len[2][32]; // RsvgLength, not used
		RsvgRect v = {0};
		rs.dims(h, &hw, len[0], &hh, len[1], &has, &v);
		w = has ? v.w : 300;
		ht = has ? v.h : 150;
	}
	if (!(w > 0 && ht > 0 && w <= 1e6 && ht <= 1e6)) return fail(c, "SVG: invalid size");
	if (!c->ww && !c->wh && !check_sides(c, (int64_t) ceil(w), (int64_t) ceil(ht))) return false;
	int tw, th;
	target(c, w, ht, true, &tw, &th);
	uint32_t* px = pixels(c, tw, th);
	if (!px) return false;
	void *s = rs.surface((uint8_t*) px, 0, tw, th, tw * 4), *cr = rs.create(s);
	GErr* e = NULL;
	rs.scale(cr, tw / w, th / ht);
	bool ok = rs.render(h, cr, &(RsvgRect) {0, 0, w, ht}, &e) && !rs.status(cr);
	if (!ok) fail(c, "SVG: %s", e ? e->message : "rendering failed");
	if (e) rs.err_free(e);
	rs.surface_flush(s);
	rs.destroy(cr);
	rs.surface_free(s);
	if (!ok) return free(px), false;
	o->w = (int) CLAMP(round(w), 1, 1e6), o->h = (int) CLAMP(round(ht), 1, 1e6);
	vec_push(&o->f, ((Raw) {px, tw, th, 0, all_opaque(px, (size_t) tw * (size_t) th)}));
	return true;
}
static bool dec_svg(Ctx* c, const uint8_t* d, size_t n, RawImg* o) {
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, rs_load);
	if (!rs.ok) return fail(c, "SVG: librsvg-2.so.2 is not available");
	GErr* e = NULL;
	void* h = rs.open(d, n, &e); // no base URI, so files it references are never read
	if (!h) {
		fail(c, "SVG: %s", e ? e->message : "invalid file");
		if (e) rs.err_free(e);
		return false;
	}
	bool ok = svg_run(c, h, o);
	rs.unref(h);
	return ok;
}

// ---- dispatch --------------------------------------------------------------------
static bool decode(Ctx* c, const void* data, size_t n, RawImg* o) {
	const uint8_t* d = data;
	if (n < 16) return fail(c, n ? "unknown image format" : "empty file");
	if (!memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return dec_png(c, d, n, o);
	if (!memcmp(d, "\xff\xd8\xff", 3)) return dec_jpeg(c, d, n, o);
	if (!memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return dec_webp(c, d, n, o);
	if (!memcmp(d, "GIF8", 4)) return dec_gif(c, d, n, o);
	if (!memcmp(d, "BM", 2)) {
		size_t off = le(d + 10, 4);
		return off > 14 ? dec_dib(c, d + 14, n - 14, off - 14, false, o) : fail(c, "BMP: invalid header");
	}
	if (!memcmp(d, "\0\0\1\0", 4)) return dec_ico(c, d, n, o);
	size_t i = !memcmp(d, "\xef\xbb\xbf", 3) ? 3 : 0;
	while (i < n && strchr(" \t\r\n", d[i]) && d[i]) i++;
	if ((i < n && d[i] == '<') || !memcmp(d, "\x1f\x8b", 2)) return dec_svg(c, d, n, o); // also gzipped
	return fail(c, "unknown image format");
}
static bool decode_file(Ctx* c, const char* path, RawImg* o) {
	size_t n = 0;
	char* d = read_regular(path, MAX_BYTES, &n);
	if (!d) return fail(c, "%s", errno == EINVAL ? "not a regular file" : errno == EFBIG ? "file too large" : strerror(errno));
	bool ok = decode(c, d, n, o);
	free(d);
	return ok;
}

// ---- urls ------------------------------------------------------------------------
static bool decode_data_url(Ctx* c, const char* s, RawImg* o) { // after "data:"
	const char* comma = strchr(s, ',');
	if (!comma) return fail(c, "invalid data url");
	bool b64 = comma - s >= 7 && !memcmp(comma - 7, ";base64", 7);
	size_t n = 0, len = strlen(comma + 1);
	uint8_t* d = xmalloc(len + 1);
	uint32_t acc = 0;
	int bits = 0;
	for (const char* p = comma + 1; *p; p++) {
		int ch = (uint8_t) *p;
		if (ch == '%' && isxdigit((uint8_t) p[1]) && isxdigit((uint8_t) p[2])) {
			ch = (int) strtol((char[]) {p[1], p[2], 0}, NULL, 16);
			p += 2;
		}
		if (!b64) {
			d[n++] = (uint8_t) ch;
			continue;
		}
		int v = ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26 : ch >= '0' && ch <= '9' ? ch - '0' + 52
			: ch == '+' || ch == '-' ? 62 : ch == '/' || ch == '_' ? 63 : -1;
		if (ch == '=') break;
		if (v < 0) continue;
		acc = acc << 6 | (uint32_t) v;
		if ((bits += 6) >= 8) d[n++] = (uint8_t) (acc >> (bits -= 8));
	}
	bool ok = decode(c, d, n, o);
	free(d);
	return ok;
}

static bool missing_icon(Ctx* c, RawImg* o) {
	int w = MAX(c->ww + (c->ww & 1), 2), h = MAX(c->wh + (c->wh & 1), 2);
	uint32_t* px = pixels(c, w, h);
	if (!px) return false;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) px[(size_t) y * (size_t) w + (size_t) x] = (x >= w / 2) != (y >= h / 2) ? 0xffd900d8 : 0xff000000;
	vec_push(&o->f, ((Raw) {px, w, h, 0, true}));
	return true;
}
static bool try_icon(Ctx* c, char* path, RawImg* o) { // takes `path`
	c->used = 0;
	bool ok = path && decode_file(c, path, o);
	free(path);
	return ok;
}
// <name>[?path=<dir>][?fallback=<name>], '&' also separates. *note is set when the icon is missing.
static bool decode_icon(Ctx* c, const char* id, RawImg* o, char** note) {
	static const char* const keys[] = {"path=", "fallback="};
	const char *val[2] = {0}, *end[2] = {0}, *name_end = NULL;
	int cur = -1;
	const char* p = id;
	for (;; p++) {
		int k = -1;
		if (*p == '?' || *p == '&')
			for (int i = 0; i < 2; i++)
				if (starts_with(p + 1, keys[i])) k = i;
		if (*p && k < 0) continue;
		if (cur >= 0) end[cur] = p;
		else name_end = p;
		if (!*p) break;
		cur = k;
		val[k] = p + 1 + strlen(keys[k]);
	}
	char* part[3] = {xstrndup(id, (size_t) (name_end - id)), NULL, NULL};
	for (int i = 0; i < 2; i++)
		if (val[i] && end[i] > val[i]) part[i + 1] = xstrndup(val[i], (size_t) (end[i] - val[i]));
	for (int i = 0; i < 3; i++) {
		char* raw = part[i];
		if (raw) part[i] = url_decode(raw);
		free(raw);
	}
	char *name = part[0], *dir = part[1], *fallback = part[2];
	if (!c->ww && !c->wh) c->ww = c->wh = 100;
	if (!c->ww) c->ww = c->wh;
	if (!c->wh) c->wh = c->ww;
	c->fit = true;
	int size = MIN(c->ww, c->wh);
	bool ok = try_icon(c, icon_find(name, size, 1), o) || (fallback && try_icon(c, icon_find(fallback, size, 1), o));
	const char* base = path_base(name);
	if (!ok && dir && *base && strcmp(base, "..") && strcmp(base, ".")) {
		static const char* const ext[] = {"", ".svg", ".png", ".webp", ".jpg", ".jpeg", ".gif", ".bmp", ".ico"};
		for (int i = 0; !ok && i < LEN(ext); i++) {
			char* f = xasprintf("/%s/%s%s", dir, base, ext[i]);
			ok = file_exists(f) && !is_dir(f) && decode_file(c, f, o);
			free(f);
		}
	}
	if (!ok && !cancelled(c)) {
		*note = xasprintf("Could not load icon \"%s\" at size %dx%d%s%s", id, c->ww, c->wh, c->err[0] ? ": " : "", c->err);
		ok = missing_icon(c, o);
	}
	if (ok) o->w = o->f.d[0].w, o->h = o->f.d[0].h; // icons have no size of their own
	for (int i = 0; i < 3; i++) free(part[i]);
	return ok;
}

#define ICON_URL "image://icon/"
static bool decode_url(Ctx* c, const char* url, RawImg* o, char** note) {
	if (starts_with(url, ICON_URL)) return decode_icon(c, url + strlen(ICON_URL), o, note);
	if (starts_with(url, "data:")) return decode_data_url(c, url + 5, o);
	if (starts_with(url, "image://")) return fail(c, "no such image");
	char* path;
	if (starts_with(url, "file:")) {
		char* cut = xstrndup(url, strcspn(url, "?#")); // a query is only there to defeat caching
		path = url_to_path(cut);
		free(cut);
	} else if (strstr(url, "://")) return fail(c, "unsupported url");
	else path = xstrdup(url);
	bool ok = path ? decode_file(c, path, o) : fail(c, "invalid url");
	free(path);
	return ok;
}

// ---- textures --------------------------------------------------------------------
// Takes over the pixels instead of copying them; tex_unref releases px with free().
static Tex* adopt(Raw* r) {
	Tex* t = tex_new(1, 1, TEX_ARGB);
	if (!t) return NULL;
	free(t->px);
	t->px = (uint8_t*) r->px;
	t->w = r->w, t->h = r->h;
	t->stride = r->w * 4;
	t->opaque = r->opaque;
	r->px = NULL;
	return t;
}

static ImgFrames* frames(Ctx* c, bool ok, RawImg* o, char** error) {
	if (error) *error = ok ? NULL : xstrdup(c->err);
	ImgFrames* f = NULL;
	if (ok) {
		f = xcalloc(1, sizeof(*f));
		*f = (ImgFrames) {.n = o->f.n, .w = o->w, .h = o->h, .loops = o->loops};
		f->f = xcalloc((size_t) f->n, sizeof(*f->f));
		f->delay_ms = xcalloc((size_t) f->n, sizeof(*f->delay_ms));
		for (int i = 0; i < f->n; i++) {
			f->f[i] = adopt(&o->f.d[i]);
			f->delay_ms[i] = o->f.d[i].delay;
		}
	}
	raw_free(o);
	return f;
}
static Ctx ctx_new(int w, int h, bool anim) { return (Ctx) {.ww = CLAMP(w, 0, MAX_SIDE), .wh = CLAMP(h, 0, MAX_SIDE), .anim = anim}; }
ImgFrames* img_decode(const void* data, size_t len, int w, int h, bool anim, char** error) {
	Ctx c = ctx_new(w, h, anim);
	RawImg o = {0};
	return frames(&c, decode(&c, data, len, &o), &o, error);
}
ImgFrames* img_decode_file(const char* path, int w, int h, bool anim, char** error) {
	Ctx c = ctx_new(w, h, anim);
	RawImg o = {0};
	return frames(&c, decode_file(&c, path, &o), &o, error);
}
void img_frames_free(ImgFrames* f) {
	if (!f) return;
	for (int i = 0; i < f->n; i++) tex_unref(f->f[i]);
	free(f->f);
	free(f->delay_ms);
	free(f);
}

Tex* tex_from_rgba(const uint8_t* rgba, int w, int h, int stride, bool has_alpha) {
	// Notification and tray senders describe opaque images as packed RGB rows.
	int bpp = !has_alpha && stride < (int64_t) w * 4 ? 3 : 4;
	if (!rgba || w <= 0 || h <= 0 || stride < (int64_t) w * bpp) return NULL;
	Tex* t = tex_new(w, h, TEX_ARGB);
	if (!t) return NULL;
	t->opaque = true;
	for (int y = 0; y < h; y++) {
		const uint8_t* s = rgba + (size_t) y * (size_t) stride;
		uint32_t* d = (uint32_t*) (void*) (t->px + (size_t) y * (size_t) t->stride);
		for (int x = 0; x < w; x++, s += bpp) d[x] = premul(s[0], s[1], s[2], has_alpha ? s[3] : 255);
		if (has_alpha) t->opaque = t->opaque && all_opaque(d, (size_t) w);
	}
	return t;
}

static uint32_t lerp(uint32_t a, uint32_t b, uint32_t k) { // k in 0..256
	uint32_t lo = ((a & 0xff00ff) * (256 - k) + (b & 0xff00ff) * k + 0x800080) >> 8 & 0xff00ff;
	uint32_t hi = ((a >> 8 & 0xff00ff) * (256 - k) + (b >> 8 & 0xff00ff) * k + 0x800080) & 0xff00ff00;
	return lo | hi;
}
static uint32_t* enlarge(const uint32_t* s, int sw, int sh, int w, int h) { // bilinear
	uint32_t* o = malloc((size_t) w * (size_t) h * 4);
	for (int y = 0; o && y < h; y++) {
		int64_t fy = CLAMP(((int64_t) (2 * y + 1) * sh * 128) / h - 128, 0, (int64_t) (sh - 1) * 256);
		const uint32_t *a = s + (fy >> 8) * sw, *b = fy >> 8 < sh - 1 ? a + sw : a;
		for (int x = 0; x < w; x++) {
			int64_t fx = CLAMP(((int64_t) (2 * x + 1) * sw * 128) / w - 128, 0, (int64_t) (sw - 1) * 256);
			int i = (int) (fx >> 8), j = MIN(i + 1, sw - 1);
			uint32_t k = (uint32_t) fx & 255;
			o[(size_t) y * (size_t) w + (size_t) x] = lerp(lerp(a[i], a[j], k), lerp(b[i], b[j], k), (uint32_t) fy & 255);
		}
	}
	return o;
}
Tex* tex_scaled(Tex* t, int w, int h) {
	if (!t || (t->w == w && t->h == h)) return tex_ref(t);
	Tex* o = tex_new(w, h, t->fmt); // also validates the size
	if (!o) return NULL;
	Ctx c = {0};
	Sink s;
	uint32_t* line = xmalloc((size_t) t->w * 4);
	int mw = MIN(w, t->w), mh = MIN(h, t->h);
	if (sink_begin(&c, &s, t->w, t->h, mw, mh)) {
		for (int y = 0; y < t->h; y++) {
			const uint8_t* row = t->px + (size_t) y * (size_t) t->stride;
			if (t->fmt == TEX_ARGB) memcpy(line, row, (size_t) t->w * 4);
			else for (int x = 0; x < t->w; x++) line[x] = row[x];
			sink_put(&s, line);
		}
		if (mw != w || mh != h) {
			uint32_t* big = enlarge(s.out, mw, mh, w, h);
			free(s.out);
			s.out = big;
		}
	}
	free(line);
	for (int y = 0; s.out && y < h; y++) {
		const uint32_t* from = s.out + (size_t) y * (size_t) w;
		uint8_t* to = o->px + (size_t) y * (size_t) o->stride;
		if (t->fmt == TEX_ARGB) memcpy(to, from, (size_t) w * 4);
		else for (int x = 0; x < w; x++) to[x] = (uint8_t) from[x];
	}
	o->opaque = t->opaque;
	if (!s.out) tex_unref(o), o = NULL;
	sink_free(&s);
	return o;
}

// ---- in-memory images --------------------------------------------------------------
typedef struct { char* url; Tex* t; } Mapped;
static Vec(Mapped) mapped;

char* img_register(const char* prefix, Tex* t) { // "qsimage" and "image://qsimage/" are the same
	static unsigned serial;
	const char *scheme = starts_with(prefix, "image://") ? "" : "image://", *sep = ends_with(prefix, "/") ? "" : "/";
	char* url = xasprintf("%s%s%s%u", scheme, prefix, sep, ++serial);
	vec_push(&mapped, ((Mapped) {xstrdup(url), tex_ref(t)}));
	return url;
}
static int mapped_find(const char* url) { // whatever follows the id, such as a change counter, is ignored
	for (int i = 0; i < mapped.n; i++)
		if (starts_with(url, mapped.d[i].url) && strchr("/?#", url[strlen(mapped.d[i].url)])) return i;
	return -1;
}
void img_unregister(const char* url) {
	int i = url ? mapped_find(url) : -1;
	if (i < 0) return;
	Mapped m = mapped.d[i];
	vec_del(&mapped, i);
	free(m.url);
	tex_unref(m.t);
}

// ---- cache -------------------------------------------------------------------------
typedef struct { char* key; Tex* t; int w, h; double used; } Entry;
static Vec(Entry) cache; // least recently used first
static Tmr cache_tmr;

static bool in_use(const Tex* t) { return __atomic_load_n(&t->refs, __ATOMIC_ACQUIRE) > 1; }
static size_t tex_bytes(const Tex* t) { return (size_t) t->stride * (size_t) t->h; }
static void cache_drop(int i) {
	Entry e = cache.d[i];
	vec_del(&cache, i);
	free(e.key);
	tex_unref(e.t);
}
static void cache_trim(double older_than) {
	size_t unused = 0;
	for (int i = 0; i < cache.n; i++)
		if (!in_use(cache.d[i].t)) unused += tex_bytes(cache.d[i].t);
	for (int i = 0; i < cache.n;) {
		const Entry* e = &cache.d[i];
		if (in_use(e->t) || (unused <= MAX_UNUSED && cache.n <= MAX_ENTRIES && e->used > older_than)) {
			i++;
			continue;
		}
		unused -= tex_bytes(e->t);
		cache_drop(i);
	}
	while (cache.n > MAX_ENTRIES) cache_drop(0); // still shown somewhere: only the sharing is lost
}
// One shot after each burst of loads, so that an idle shell never wakes up for it.
static void cache_tick(void* ud) {
	cache_trim(now_ms() - UNUSED_MS + 1000);
	for (int i = 0; i < cache.n; i++)
		if (!in_use(cache.d[i].t)) return timer_start(&cache_tmr, UNUSED_MS, 0, cache_tick, NULL);
}
static void cache_settle(void) {
	cache_trim(-1);
	if (cache.n) timer_start(&cache_tmr, UNUSED_MS, 0, cache_tick, NULL);
}
static Entry* cache_get(const char* key) {
	for (int i = cache.n - 1; i >= 0; i--) {
		if (strcmp(cache.d[i].key, key)) continue;
		Entry e = cache.d[i];
		vec_del(&cache, i);
		e.used = now_ms();
		vec_push(&cache, e);
		return &cache.d[cache.n - 1];
	}
	return NULL;
}

// ---- requests ----------------------------------------------------------------------
typedef struct Job {
	struct Job* next; // in the queue or the done list
	char *url, *key;  // key NULL: not shared
	Ctx c;
	int stop;         // atomic; set once nobody waits any more
	bool ok;
	RawImg out;
	char* note;
	ImgReq* reqs;     // main thread only, like `delivering`
	bool delivering;
} Job;
struct ImgReq { Job* job; ImgReq* next; ImgFn fn; void* ud; bool running; };

static struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	Job *head, *tail, *done;
	int threads, idle, queued, fd;
	FdSrc* src;
} pool = {.mu = PTHREAD_MUTEX_INITIALIZER, .fd = -1};
static Vec(Job*) flying; // jobs that can still be joined

static void job_run(Job* j) {
	j->ok = decode_url(&j->c, j->url, &j->out, &j->note);
}
static void job_free(Job* j) {
	raw_free(&j->out);
	free(j->url);
	free(j->key);
	free(j->note);
	free(j);
}
static void job_unlist(Job* j) {
	for (int i = flying.n - 1; i >= 0; i--)
		if (flying.d[i] == j) vec_del(&flying, i);
}

static void* worker(void* ud) {
	pthread_setname_np(pthread_self(), "qs-image");
	pthread_mutex_lock(&pool.mu);
	for (;;) {
		struct timespec until;
		clock_gettime(CLOCK_MONOTONIC, &until);
		until.tv_sec += IDLE_SECS;
		int e = 0;
		pool.idle++;
		while (!pool.head && e != ETIMEDOUT) e = pthread_cond_timedwait(&pool.cv, &pool.mu, &until);
		pool.idle--;
		Job* j = pool.head;
		if (!j) break;
		if (!(pool.head = j->next)) pool.tail = NULL;
		pool.queued--;
		pthread_mutex_unlock(&pool.mu);
		job_run(j);
		if (__atomic_load_n(&j->stop, __ATOMIC_RELAXED)) raw_free(&j->out), j->ok = false;
		pthread_mutex_lock(&pool.mu);
		j->next = pool.done;
		pool.done = j;
		(void) !write(pool.fd, &(uint64_t) {1}, 8);
	}
	pool.threads--;
	pthread_mutex_unlock(&pool.mu);
	return NULL;
}

// The texture for a finished job, one reference for the caller.
static Tex* job_tex(Job* j) {
	if (j->note) warn("%s", j->note);
	Tex* t = j->ok ? adopt(&j->out.f.d[0]) : NULL;
	if (!t || !j->key || cache_get(j->key)) return t;
	vec_push(&cache, ((Entry) {xstrdup(j->key), tex_ref(t), j->out.w, j->out.h, now_ms()}));
	return t;
}
static const char* job_error(const Job* j) { return j->ok ? NULL : j->c.err[0] ? j->c.err : "cannot load image"; }

static void on_done(void* ud, int fd, uint32_t events) {
	uint64_t n;
	(void) !read(fd, &n, 8);
	pthread_mutex_lock(&pool.mu);
	Job *list = pool.done, *in_order = NULL;
	pool.done = NULL;
	pthread_mutex_unlock(&pool.mu);
	for (Job* next; list; list = next) {
		next = list->next;
		list->next = in_order;
		in_order = list;
	}
	for (Job *j = in_order, *next; j; j = next) {
		next = j->next;
		job_unlist(j);
		j->delivering = true;
		Tex* t = j->reqs ? job_tex(j) : NULL;
		// A callback may cancel other requests of this job, or start new ones.
		for (ImgReq* r; (r = j->reqs);) {
			j->reqs = r->next;
			r->running = true;
			r->fn(r->ud, t, t ? j->out.w : 0, t ? j->out.h : 0, job_error(j));
			free(r);
		}
		tex_unref(t);
		job_free(j);
	}
	cache_settle();
}

static void submit(Job* j) {
	if (pool.fd < 0) {
		pthread_condattr_t a;
		pthread_condattr_init(&a);
		pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
		pthread_cond_init(&pool.cv, &a);
		pthread_condattr_destroy(&a);
		pool.fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		pool.src = loop_add_fd(pool.fd, EPOLLIN, on_done, NULL);
	}
	pthread_mutex_lock(&pool.mu);
	if (pool.tail) pool.tail->next = j;
	else pool.head = j;
	pool.tail = j;
	pool.queued++;
	if (pool.queued > pool.idle && pool.threads < MAX_WORKERS) {
		// The loop reads signals from a signalfd: they must stay blocked in every thread.
		sigset_t all, old;
		sigfillset(&all);
		pthread_sigmask(SIG_SETMASK, &all, &old);
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		pthread_t th;
		if (!pthread_create(&th, &at, worker, NULL)) pool.threads++;
		pthread_attr_destroy(&at);
		pthread_sigmask(SIG_SETMASK, &old, NULL);
	}
	if (!pool.threads) { // no thread to be had: decode here, deliver from the loop as usual
		pool.head = pool.tail = NULL;
		pool.queued = 0;
		job_run(j);
		j->next = pool.done;
		pool.done = j;
		(void) !write(pool.fd, &(uint64_t) {1}, 8);
	}
	pthread_cond_signal(&pool.cv);
	pthread_mutex_unlock(&pool.mu);
}

static ImgReq* attach(Job* j, ImgFn fn, void* ud) {
	ImgReq *r = xcalloc(1, sizeof(*r)), **at = &j->reqs;
	*r = (ImgReq) {.job = j, .fn = fn, .ud = ud};
	while (*at) at = &(*at)->next;
	*at = r;
	return r;
}

ImgReq* img_load(const char* url, int want_w, int want_h, bool async, bool use_cache, ImgFn fn, void* ud) { return img_load_as(url, want_w, want_h, IMG_EXACT, async, use_cache, fn, ud); }
ImgReq* img_load_as(const char* url, int want_w, int want_h, ImgAspect as, bool async, bool use_cache, ImgFn fn, void* ud) {
	int w = CLAMP(want_w, 0, MAX_SIDE), h = CLAMP(want_h, 0, MAX_SIDE), m = mapped_find(url);
	if (m >= 0) {
		Tex* src = tex_ref(mapped.d[m].t);
		Ctx c = {.ww = w, .wh = h, .fit = as == IMG_FIT, .cover = as == IMG_COVER};
		int tw, th;
		target(&c, src->w, src->h, false, &tw, &th);
		Tex* t = tex_scaled(src, tw, th);
		fn(ud, t, src->w, src->h, t ? NULL : "image too large");
		tex_unref(t);
		tex_unref(src);
		return NULL;
	}
	// The same icon url means another file after a theme change.
	char* key = use_cache ? xasprintf("%dx%d%c %s %s", w, h, "=<>"[as], starts_with(url, ICON_URL) ? icon_theme() : "", url) : NULL;
	Entry* e = key ? cache_get(key) : NULL;
	if (e) {
		Tex* t = tex_ref(e->t);
		free(key);
		fn(ud, t, e->w, e->h, NULL);
		tex_unref(t);
		return NULL;
	}
	for (int i = 0; key && async && i < flying.n; i++) {
		if (strcmp(flying.d[i]->key, key)) continue;
		free(key);
		return attach(flying.d[i], fn, ud);
	}
	Job* j = xcalloc(1, sizeof(*j));
	j->url = xstrdup(url);
	j->key = key;
	j->c = ctx_new(w, h, false);
	j->c.fit = as == IMG_FIT;
	j->c.cover = as == IMG_COVER;
	j->c.cancel = &j->stop;
	if (async) {
		icon_theme(); // reads the environment, which only the main thread may do
		if (key) vec_push(&flying, j);
		ImgReq* r = attach(j, fn, ud);
		submit(j);
		return r;
	}
	job_run(j);
	Tex* t = job_tex(j);
	fn(ud, t, t ? j->out.w : 0, t ? j->out.h : 0, job_error(j));
	tex_unref(t);
	job_free(j);
	cache_settle();
	return NULL;
}

void img_cancel(ImgReq* r) {
	if (!r || r->running) return; // inside its own callback: on_done frees it
	Job* j = r->job;
	for (ImgReq** at = &j->reqs; *at; at = &(*at)->next) {
		if (*at != r) continue;
		*at = r->next;
		break;
	}
	free(r);
	if (j->reqs || j->delivering) return;
	job_unlist(j);
	bool waiting = false;
	pthread_mutex_lock(&pool.mu);
	Job* prev = NULL;
	for (Job* q = pool.head; q; prev = q, q = q->next) {
		if (q != j) continue;
		if (prev) prev->next = j->next;
		else pool.head = j->next;
		if (pool.tail == j) pool.tail = prev;
		pool.queued--;
		waiting = true;
		break;
	}
	pthread_mutex_unlock(&pool.mu);
	if (waiting) job_free(j);
	else __atomic_store_n(&j->stop, 1, __ATOMIC_RELAXED); // running or done: on_done frees it
}
