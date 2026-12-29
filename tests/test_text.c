// Text: metrics against values measured with Qt 6.12 (only when the font is installed), layout, editing, rich text, fuzzing.
// With QS_TEST_OUT=<dir> the sample sheet is written there.
#include "font.h"
#include "image.h"
#include <math.h>

// Minimal stand-ins so the test also links without the renderer and image modules; real definitions win.
#define WEAK __attribute__((weak))
struct DList { uint32_t* px; int w, h; float s; int glyphs, rects, images; uint64_t ids; };
WEAK Tex* tex_new(int w, int h, TexFmt f) {
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return NULL;
	Tex* t = xcalloc(1, sizeof *t);
	*t = (Tex) {.refs = 1, .w = w, .h = h, .stride = f == TEX_A8 ? w : w * 4, .fmt = f};
	t->px = xcalloc((size_t) h, (size_t) t->stride);
	return t;
}
WEAK Tex* tex_ref(Tex* t) { return t->refs++, t; }
WEAK void tex_unref(Tex* t) { if (t && !--t->refs) free(t->px), free(t); }
WEAK GlyphRun* run_new(int n) {
	static uint64_t id;
	GlyphRun* r = xcalloc(1, sizeof *r + (size_t) n * sizeof(GlyphPos));
	r->refs = 1, r->n = n, r->id = ++id;
	return r;
}
WEAK void run_unref(GlyphRun* r) {
	if (!r || --r->refs) return;
	for (int i = 0; i < r->n; i++) tex_unref(r->g[i].tex);
	free(r);
}
static bool stub; // our DList is in use
WEAK DList* dl_new(void) {
	DList* l = xcalloc(1, sizeof *l);
	l->s = 1, stub = true;
	return l;
}
WEAK void dl_free(DList* l) { free(l->px), free(l); }
WEAK bool dl_equal(const DList* a, const DList* b) { return a->ids == b->ids && a->glyphs == b->glyphs; }
WEAK Tex* cpu_render_tex(const DList* l, int w, int h, float s) { return NULL; }
WEAK bool tex_write_png(const Tex* t, const char* p) { return false; }
WEAK void dl_rrect(DList* l, RectF r, const float q[4], uint32_t c, const Grad* g, float b, uint32_t bc) {
	l->rects++;
	for (int y = (int) (r.y * l->s); y < (int) ((r.y + r.h) * l->s + 0.5f); y++)
		for (int x = (int) (r.x * l->s); x < (int) ((r.x + r.w) * l->s); x++)
			if (l->px && x >= 0 && y >= 0 && x < l->w && y < l->h) l->px[y * l->w + x] = c;
}
WEAK void dl_image(DList* l, Tex* t, RectF s, RectF d, float o, Filter f) { l->images++; }
WEAK void dl_glyphs(DList* l, GlyphRun* r, float x, float y, uint32_t col) {
	l->glyphs += r->n, l->ids = l->ids * 31 + r->id;
	for (int i = 0; l->px && i < r->n; i++) {
		const Tex* t = r->g[i].tex;
		int ox = (int) lroundf(x * l->s + r->g[i].x), oy = (int) lroundf(y * l->s + r->g[i].y);
		for (int v = 0; v < t->h; v++)
			for (int u = 0; u < t->w; u++) {
				int px = ox + u, py = oy + v;
				if (px < 0 || py < 0 || px >= l->w || py >= l->h) continue;
				uint8_t* d = (uint8_t*) &l->px[py * l->w + px];
				const uint8_t* s = t->px + v * t->stride + u * (t->fmt == TEX_A8 ? 1 : 4);
				int a = t->fmt == TEX_A8 ? s[0] : s[3];
				for (int k = 0; k < 4; k++) {
					int sv = t->fmt == TEX_A8 ? (int) (col >> (k * 8) & 255) * a / 255 : s[k];
					d[k] = (uint8_t) MIN(255, sv + d[k] * (255 - a) / 255);
				}
			}
	}
}
WEAK ImgFrames* img_decode_file(const char* p, int w, int h, bool a, char** e) {
	ImgFrames* f = xcalloc(1, sizeof *f);
	*f = (ImgFrames) {.n = 1, .w = 60, .h = 30, .f = xmalloc(sizeof(Tex*))};
	f->f[0] = tex_new(60, 30, TEX_ARGB);
	return f;
}
WEAK void img_frames_free(ImgFrames* f) {
	if (!f) return;
	for (int i = 0; i < f->n; i++) tex_unref(f->f[i]);
	free(f->f), free(f->delay_ms), free(f);
}
#undef WEAK

static int fails, checks;
#define OK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); puts(""); } } while (0)
#define EQ(a, b) do { float _a = (a), _b = (b); OK(fabsf(_a - _b) < 0.02f, "%g, want %g", (double) _a, (double) _b); } while (0)

static Str* fam;
static TextOpts opt(void) { return (TextOpts) {.font = {.family = fam, .px = 14}, .width = -1, .height = -1, .elide = ELIDE_NONE, .color = 0xffffffff}; }
static TextInfo lay(const char* s, TextOpts o) {
	TextLayout* t = text_layout(s, -1, &o);
	TextInfo i = text_info(t);
	text_layout_free(t);
	return i;
}
#define LAY(s, ...) ({ TextOpts o = opt(); __VA_ARGS__; lay(s, o); })
static bool installed(const char* f) {
	Str* s = str_new(f);
	char* r = font_resolved_family(&(FontSpec) {.family = s});
	bool ok = r && !strcmp(r, f);
	free(r);
	str_unref(s);
	return ok;
}
#define WH(i, a, b) do { TextInfo _i = (i); EQ(_i.width, a); EQ(_i.height, b); } while (0)

static const char L[] = "The quick brown fox jumps over the lazy dog and keeps running";
static void qt_values(void) {
	static const struct { const char* f; float px, w, h, asc, desc, xh, avg, max; } q[] = {
		{"FreeSans", 11, 133.734375f, 14, 9.890625f, 3.296875f, 5.765625f, 7.234375f, 25}, {"FreeSans", 24, 292.140625f, 29, 21.59375f, 7.1875f, 12.578125f, 15.765625f, 54},
		{"JetBrainsMono Nerd Font", 13, 202.71875f, 18, 13.25f, 3.890625f, 7.15625f, 7.796875f, 8}, {"JetBrainsMono Nerd Font", 24, 374.15625f, 32, 24.46875f, 7.1875f, 13.203125f, 14.40625f, 14},
		{"Iosevka Nerd Font", 14, 181.59375f, 18, 13.5f, 3.984375f, 7.28125f, 7.53125f, 14}, {"FreeMono", 16, 249.4375f, 16, 12.796875f, 3.1875f, 6.671875f, 9.59375f, 10},
		{"Adwaita Sans", 11, 139.125f, 14, 10.65625f, 2.640625f, 6, 7.046875f, 30}, {"Adwaita Sans", 16, 202.546875f, 20, 15.5f, 3.859375f, 8.734375f, 10.25f, 43}};
	for (int i = 0; i < LEN(q); i++) {
		if (!installed(q[i].f)) continue;
		Str* f = str_new(q[i].f);
		WH(LAY("Hello World, AVATAR fi 123", o.font.family = f, o.font.px = q[i].px), q[i].w, q[i].h);
		FontMetrics m = font_metrics(&(FontSpec) {.family = f, .px = q[i].px});
		EQ(m.ascent, q[i].asc); EQ(m.descent, q[i].desc); EQ(m.xheight, q[i].xh); EQ(m.avg_width, q[i].avg); OK(fabsf(m.max_width - q[i].max) <= 1, "hinted in Qt");
		str_unref(f);
	}
	if (!installed("Adwaita Sans")) return;
	WH(LAY(L), 423.96875f, 17);
	WH(LAY(L, o.width = 100, o.wrap = WRAP_WORD), 97.859375f, 85);
	WH(LAY(L, o.width = 100, o.wrap = WRAP_ANYWHERE), 99.984375f, 85);
	WH(LAY(L, o.width = 100, o.wrap = WRAP_AUTO), 97.859375f, 85);
	OK(fabsf(LAY(L, o.width = 100, o.elide = ELIDE_RIGHT).width - 94.25f) < 1, "Qt also kerns the ellipsis");
	WH(LAY(L, o.width = 100, o.elide = ELIDE_LEFT), 98.578125f, 17);
	WH(LAY(L, o.width = 100, o.wrap = WRAP_WORD, o.elide = ELIDE_RIGHT, o.max_lines = 2), 93.5625f, 34);
	OK(LAY(L, o.width = 100, o.height = 40, o.wrap = WRAP_WORD, o.elide = ELIDE_RIGHT).height == 34, "height limit");
	WH(LAY("a\nb", o.line_height = 1.5f), 8.5625f, 51);
	WH(LAY("a\nb", o.line_height = 30, o.line_height_fixed = true), 8.5625f, 60);
	WH(LAY("a\tb"), 88.5625f, 17);
	WH(LAY(L, o.font.letter_spacing = 2), 545.96875f, 17);
	WH(LAY(L, o.font.caps = 1), 517.640625f, 17);
	WH(LAY("abc", o.font.caps = 3), 20.71875f, 17);
	WH(LAY("hello world", o.font.caps = 4), 78.21875f, 17);
	WH(LAY("a b c", o.font.word_spacing = 5), 42.28125f, 17);
	WH(LAY(L, o.font.weight = 700), 434.796875f, 17);
	WH(LAY(L, o.font.italic = true), 424.921875f, 17);
	WH(LAY("f", o.font.italic = true), 7.21875f, 17);
	WH(LAY("weight", o.font.weight = 100), 42.734375f, 17);
	WH(LAY("weight", o.font.weight = 900), 48.46875f, 17);
	WH(LAY("abc   ", o.width = 30, o.wrap = WRAP_WORD), 24.40625f, 17);
	WH(LAY("supercalifragilistic", o.width = 50, o.wrap = WRAP_WORD), 121.4375f, 17);
	WH(LAY("supercalifragilistic", o.width = 50, o.wrap = WRAP_AUTO), 49.203125f, 51);
	WH(LAY("one two three four five six", o.width = 80, o.wrap = WRAP_WORD, o.align = ALIGN_JUSTIFY), 80, 51);
	WH(LAY("<b>Hi</b> there<br>x", o.fmt = FMT_STYLED), 52.359375f, 34);
	WH(LAY("<h1>Big</h1>text", o.fmt = FMT_AUTO), 43.78125f, 51);
	WH(LAY("<h1>Big</h1>text", o.fmt = FMT_RICH), 43.78125f, 63);
	WH(LAY("one<p>two</p>three", o.fmt = FMT_STYLED), 34.1875f, 51);
	WH(LAY("one<p>two</p>three", o.fmt = FMT_RICH), 34.1875f, 75);
	WH(LAY("a<ul><li>one<li>two</ul>b", o.fmt = FMT_RICH), 64.8125f, 92);
	WH(LAY("<font size=\"5\">x</font>", o.fmt = FMT_STYLED), 11.453125f, 26);
	WH(LAY("a   b\n c", o.fmt = FMT_STYLED), 32.28125f, 17);
	WH(LAY("a &amp; &lt; &eacute;", o.fmt = FMT_STYLED), 46.09375f, 17);
	WH(LAY("- a\n- b", o.fmt = FMT_MARKDOWN), 48.5625f, 40);
	WH(LAY("a\n\nb", o.fmt = FMT_MARKDOWN), 8.5625f, 40);
	WH(LAY("**b** *i* `c` [l](http://x)", o.fmt = FMT_MARKDOWN), 36.25f, 17);
	WH(LAY("\u05e9\u05dc\u05d5\u05dd"), 30.921875f, 18);
	WH(LAY("\u0627\u0644\u0633\u0644\u0627\u0645"), 41.953125f, 17);
	if (installed("JetBrainsMono Nerd Font") && installed("AurulentSansM Nerd Font")) {
		TextInfo i = LAY("\uf015");
		WH(i, 15.390625f, 19); EQ(i.baseline, 14.640625f);
		WH(LAY("\U000F0493"), 12.390625f, 19);
	}
}

static int nsel;
static float wsel;
static void sel(void* ud, RectF r) { nsel++, wsel += r.w; }
static void general(void) {
	TextOpts o = opt();
	float n = text_advance(&o.font, L, -1);
	OK(n > 0, "advance");
	for (int e = 0; e < 3; e++)
		for (float w = 0; w < n; w += 13) {
			TextInfo i = LAY(L, o.width = w, o.elide = (Elide) e);
			OK(i.lines == 1 && i.truncated && (i.width <= w || w < 14), "elide %d at %g gives %g", e, (double) w, (double) i.width);
		}
	OK(!LAY(L, o.width = n + 1, o.elide = ELIDE_RIGHT).truncated, "fits");
	OK(LAY("a\nb\nc").lines == 3 && LAY("").lines == 1 && LAY("").height > 0, "line counts");
	OK(LAY("a\nb\nc", o.width = 100, o.max_lines = 2).lines == 2, "max_lines");
	// Every cluster edge must survive offset → x → offset.
	static const char* const tx[] = {L, "caffè e\u0301 fi", "one two\nthree", "abc \u05e9\u05dc\u05d5\u05dd def 12", "\xff\xfe ok \xc3"};
	for (int k = 0; k < LEN(tx); k++) {
		o = opt();
		o.width = 120, o.wrap = WRAP_AUTO;
		TextLayout* t = text_layout(tx[k], -1, &o);
		int len = (int) strlen(tx[k]);
		for (int i = 0; i < text_info(t).lines; i++) {
			LineInfo l = text_line(t, i);
			for (float x = 0; x < l.w; x += 3) {
				int off = text_hit(t, l.x + x, l.y + 1);
				RectF c = text_cursor_rect(t, off);
				OK(off >= l.start && off <= l.end && off <= len, "hit range %d", off);
				OK(c.y == l.y && (text_hit(t, c.x, c.y + 1) == off || k == 3), "text %d line %d offset %d ↔ %d", k, i, off, text_hit(t, c.x, c.y + 1));
			}
		}
		text_layout_free(t);
	}
	o = opt();
	TextLayout* t = text_layout(L, -1, &o);
	nsel = 0, wsel = 0;
	text_selection_rects(t, 4, 9, sel, NULL);
	OK(nsel == 1 && fabsf(wsel - text_advance(&o.font, "quick", 5)) < 0.6f, "selection %g", (double) wsel);
	// The same position gives the same runs (no damage); masks survive trimming while referenced.
	DList *d = dl_new(), *e = dl_new();
	text_draw(t, d, 0.3f, 2, 1, ~0u);
	OK(!dl_equal(d, e) && (!stub || d->glyphs > 40), "something is drawn");
	font_trim(), font_trim();
	text_draw(t, e, 0.3f, 2, 1, ~0u);
	OK(dl_equal(d, e), "stable runs");
	dl_free(d), dl_free(e);
	text_layout_free(t);
	o.fmt = FMT_STYLED;
	t = text_layout("go <a href=\"http://x/?a=1&amp;b\">there</a>", -1, &o);
	const char* u = text_link_at(t, text_info(t).width - 3, 5);
	OK(u && !strcmp(u, "http://x/?a=1&b") && !text_link_at(t, 1, 5), "link %s", u ? u : "-");
	text_layout_free(t);
	OK(LAY("a < b > c", o.fmt = FMT_AUTO).width == LAY("a < b > c").width, "not markup");
	OK(LAY("<b>x", o.fmt = FMT_AUTO).width < LAY("<b>x").width, "markup");
	const char* tw = "/usr/lib/firefox/fonts/TwemojiMozilla.ttf";
	if (file_exists(tw)) {
		char* f = font_load_file(tw);
		OK(f, "load");
		free(f);
		OK(LAY("\U0001F600").width > 10, "emoji");
		OK(LAY("\U0001F468\u200d\U0001F469\u200d\U0001F467").width < 1.5f * LAY("\U0001F600").width, "ZWJ sequence is one glyph");
	}
	OK(!font_load_file("/dev/null"), "bad font");
}

static void ppm(const char* path, DList* l) {
	FILE* f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", l->w, l->h);
	for (int i = 0; i < l->w * l->h; i++) fputc(l->px[i] >> 16 & 255, f), fputc(l->px[i] >> 8 & 255, f), fputc(l->px[i] & 255, f);
	fclose(f);
}
static void sheet(const char* dir) {
	DList* l = dl_new();
	if (stub) {
		l->w = l->h = 900, l->s = 1.5f, l->px = xmalloc(900 * 900 * 4);
		for (int i = 0; i < 900 * 900; i++) l->px[i] = 0xff202428;
	} else dl_rrect(l, (RectF) {0, 0, 600, 600}, (float[4]) {0}, 0xff202428, NULL, 0, 0);
	static const struct { const char* s; TextFmt f; } t[] = {{L, 0}, {"Icons \uf015 \uf0f3 \U000F0493 emoji \U0001F600 \u2764\ufe0f \U0001F468\u200d\U0001F469\u200d\U0001F467 \u2192 \u2713", 0},
		{"English \u05e9\u05dc\u05d5\u05dd 123 \u0627\u0644\u0633\u0644\u0627\u0645 end", 0},
		{"<h2>Title</h2>Some <b>bold</b>, <i>italic</i>, <u>under</u>, <s>strike</s>, <font color=\"#ff8080\">red</font>, <a href=\"x\">link</a>, <code>code()</code><ul><li>first item<li>second item<ol><li>nested<li>more</ol></ul>after <img src=\"/x.png\" width=20 height=20>", FMT_RICH},
		{"## Markdown\n\nA **bold** `mono` ~~old~~ text\n\n1. one\n2. two\n\n> quoted\n\n---\nend", FMT_MARKDOWN}, {"Justified text that wraps over a few lines so that the spaces have to grow in all but the last one of them.", 0}};
	float y = 6;
	for (int i = 0; i < LEN(t); i++) {
		TextOpts o = opt();
		o.fmt = t[i].f, o.width = i == 5 ? 220 : 560, o.wrap = WRAP_WORD, o.align = i == 5 ? ALIGN_JUSTIFY : ALIGN_LEFT, o.link_color = 0xff66aaff;
		TextLayout* x = text_layout(t[i].s, -1, &o);
		text_draw(x, l, 10, y, 1.5f, 0xffe8e8e8);
		y += text_info(x).height + 8;
		text_layout_free(x);
	}
	char* p = path_join(dir, stub ? "text.ppm" : "text.png");
	if (stub) ppm(p, l);
	else {
		Tex* x = cpu_render_tex(l, 900, 900, 1.5f);
		OK(x && tex_write_png(x, p), "sheet");
		tex_unref(x);
	}
	free(p);
	dl_free(l);
}
static void fuzz(int rounds) {
	static const char* const seed[] = {"<h1 align=center>A</h1><p style=\"color:#f00;font-size:20px\">x<ul><li>a<li>b</ul><img src='a' width=9 height=9>&amp;&#x41;<font size=+2 color='red'>z</font><!-- c --><a href=\"q\">l</a><pre>\n x</pre>",
		"# h\n\n- a\n- **b** _c_ `d`\n1. x\n> q\n```\ncode\n```\n[l](u) ![i](p)\n---\n~~s~~", "\u05e9\u05dc a\t\u0627\u0644 12 e\u0301 \U0001F468\u200d\U0001F469 \uf015 \xff\xc3 long long text"};
	srand(7);
	for (int r = 0; r < rounds; r++) {
		char* s = xstrdup(seed[r % LEN(seed)]);
		int n = (int) strlen(s);
		for (int k = rand() % 9; k >= 0; k--) {
			int i = rand() % n, j = rand() % n;
			if (rand() & 1) s[i] = (char) ("<>&;\"'/=#*_`[]()\n -"[rand() % 19]);
			else if (rand() & 1) s[i] = (char) rand();
			else memmove(s + MIN(i, j), s + MAX(i, j), (size_t) (n - MAX(i, j)));
		}
		TextOpts o = opt();
		o.fmt = (TextFmt) (rand() % 5), o.width = (float) (rand() % 200 - 10), o.height = (float) (rand() % 90 - 10), o.wrap = (Wrap[]) {0, 1, 3, 4}[rand() % 4];
		o.elide = (Elide) (rand() % 4), o.max_lines = rand() % 4, o.align = (HAlign) (1 << rand() % 4), o.font.caps = rand() % 5;
		TextLayout* t = text_layout(s, n, &o);
		DList* d = dl_new();
		text_draw(t, d, 1.3f, 0.2f, 1.25f, ~0u);
		dl_free(d);
		int h = text_hit(t, (float) (rand() % 200), (float) (rand() % 90));
		text_cursor_rect(t, h), text_selection_rects(t, 0, h, sel, NULL), text_link_at(t, 5, 5);
		text_layout_free(t);
		free(s);
	}
	char* deep = xmalloc(300001);
	for (int i = 0; i < 100000; i++) memcpy(deep + i * 3, "<b>", 3);
	deep[300000] = 0;
	OK(LAY(deep, o.fmt = FMT_RICH).lines == 1, "deep nesting");
	free(deep);
}
int main(void) {
	fam = str_new("Adwaita Sans");
	qt_values();
	general();
	if (getenv("QS_TEST_OUT")) sheet(getenv("QS_TEST_OUT"));
	fuzz(6000);
	str_unref(fam);
	printf("text: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
