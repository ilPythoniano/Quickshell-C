#include "font_int.h"
#include <fontconfig/fontconfig.h>
#include <fontconfig/fcfreetype.h>
#include <hb-ot.h>
#include <math.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

struct Face {
	int refs, index;
	uint32_t serial;
	char* file;
	FT_Face ft;
	hb_face_t* hb;
	int cur; // size currently set, 26.6
	float ratio; // strike → requested size
};
struct FontSet {
	char* family;
	int weight;
	bool italic;
	FcPattern* first;
	FcFontSet* sorted; // built on the first character the primary lacks
	uint32_t used;
	struct { uint32_t key; int idx; } memo[64];
};
typedef struct Gl { struct Gl* next; uint32_t serial, gid; int size; uint8_t flags; uint32_t used; Mask m; } Gl;

static FT_Library ft;
static FcConfig* fc;
static Vec(Face*) faces;
static Vec(Font*) fonts;
static Vec(FontSet*) sets;
static Gl* tab[1024];
static size_t mask_bytes;
static uint32_t tick, serials, trim_mark;
enum { MASK_MAX = 4 << 20 };

static void init(void) {
	if (ft) return;
	if (FT_Init_FreeType(&ft)) {
		err("FreeType initialisation failed");
		abort();
	}
	fc = FcInitLoadConfigAndFonts();
}

static Face* face_open(const char* file, int index) {
	for (int i = 0; i < faces.n; i++)
		if (faces.d[i]->index == index && !strcmp(faces.d[i]->file, file)) return faces.d[i]->refs++, faces.d[i];
	FT_Face f;
	if (FT_New_Face(ft, file, index, &f)) return NULL;
	Face* r = xcalloc(1, sizeof *r);
	*r = (Face) {.refs = 1, .index = index, .serial = ++serials, .file = xstrdup(file), .ft = f, .ratio = 1};
	hb_blob_t* b = hb_blob_create_from_file(file); // mmap'd
	r->hb = hb_face_create(b, (unsigned) index & 0xffff);
	hb_blob_destroy(b);
	vec_push(&faces, r);
	return r;
}
static void face_unref(Face* f) {
	if (--f->refs) return;
	for (int i = 0; i < faces.n; i++)
		if (faces.d[i] == f) {
			vec_del(&faces, i);
			break;
		}
	hb_face_destroy(f->hb);
	FT_Done_Face(f->ft);
	free(f->file);
	free(f);
}
static bool face_size(Face* f, int px64) {
	if (f->cur == px64) return true;
	if (FT_IS_SCALABLE(f->ft)) {
		if (FT_Set_Char_Size(f->ft, px64, px64, 72, 72)) return false;
		f->ratio = 1;
	} else {
		int best = -1;
		for (int i = 0; i < f->ft->num_fixed_sizes; i++) {
			long y = f->ft->available_sizes[i].y_ppem, b = best < 0 ? 0 : f->ft->available_sizes[best].y_ppem;
			if (best < 0 || (y >= px64 ? b < px64 || y < b : y > b)) best = i;
		}
		if (best < 0 || FT_Select_Size(f->ft, best) || f->ft->available_sizes[best].y_ppem <= 0) return false;
		f->ratio = (float) px64 / (float) f->ft->available_sizes[best].y_ppem;
	}
	f->cur = px64;
	return true;
}

// Unhinted advance truncated to 1/64 px, which is what Qt lays text out with.
static hb_position_t h_adv(hb_font_t* h, void* ud, hb_codepoint_t g, void* u2) {
	Font* f = ud;
	FT_Fixed a = 0;
	if (FT_IS_SCALABLE(f->face->ft)) {
		if (FT_Get_Advance(f->face->ft, g, FT_LOAD_NO_SCALE, &a)) return 0;
		return (hb_position_t) (FT_MulDiv(a, FT_DivFix(f->px64, MAX(f->face->ft->units_per_EM, 1)), 64) >> 10); // FreeType's linearHoriAdvance
	}
	if (!face_size(f->face, f->px64) || FT_Load_Glyph(f->face->ft, g, FT_LOAD_COLOR)) return 0;
	return (hb_position_t) ((float) f->face->ft->glyph->advance.x * f->face->ratio);
}

static Font* font_new(Face* face, int px64, bool bold, bool oblique) { // consumes the face reference
	for (int i = 0; i < fonts.n; i++) {
		Font* f = fonts.d[i];
		if (f->face == face && f->px64 == px64 && f->bold == bold && f->oblique == oblique) {
			face_unref(face);
			f->used = ++tick;
			return f->refs++, f;
		}
	}
	if (fonts.n > 64) font_trim(); // a font size animation must not accumulate
	Font* f = xcalloc(1, sizeof *f);
	*f = (Font) {.refs = 1, .px64 = px64, .face = face, .bold = bold, .oblique = oblique, .used = ++tick};
	FT_Face t = face->ft;
	f->color = FT_HAS_COLOR(t);
	hb_font_t* base = hb_font_create(face->hb);
	hb_font_set_scale(base, px64, px64);
	if (face->index >> 16) hb_font_set_var_named_instance(base, (unsigned) (face->index >> 16) - 1);
	hb_ot_font_set_funcs(base);
	f->hb = hb_font_create_sub_font(base);
	hb_font_destroy(base);
	static hb_font_funcs_t* fn;
	if (!fn) {
		fn = hb_font_funcs_create();
		hb_font_funcs_set_glyph_h_advance_func(fn, h_adv, NULL, NULL);
		hb_font_funcs_make_immutable(fn);
	}
	hb_font_set_funcs(f->hb, fn, f, NULL);
	if (FT_IS_SCALABLE(t)) {
		int64_t a = t->ascender, d = -t->descender, em = MAX(t->units_per_EM, 1);
		TT_OS2* os = FT_Get_Sfnt_Table(t, FT_SFNT_OS2);
		if (os && os->version != 0xffff && (os->fsSelection & 128)) a = os->sTypoAscender, d = -os->sTypoDescender; // USE_TYPO_METRICS
		else if (os && os->version != 0xffff && (os->usWinAscent || os->usWinDescent)) a = os->usWinAscent, d = os->usWinDescent;
		f->asc = (float) (a * px64 / em) / 64;
		f->desc = (float) (d * px64 / em) / 64;
	} else if (face_size(face, px64)) {
		f->asc = floorf((float) t->size->metrics.ascender * face->ratio) / 64;
		f->desc = floorf((float) -t->size->metrics.descender * face->ratio) / 64;
	}
	vec_push(&fonts, f);
	return f;
}
void font_unref(Font* f) { if (f) f->refs--; } // reclaimed by font_trim

static FcPattern* pattern(const char* family, int weight, bool italic) {
	FcPattern* p = FcPatternCreate();
	char* list = xstrdup(family);
	char* save = NULL;
	for (char* t = strtok_r(list, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
		while (*t == ' ' || *t == '"' || *t == '\'') t++;
		size_t n = strlen(t);
		while (n && strchr(" \"'", t[n - 1])) t[--n] = 0;
		if (*t) FcPatternAddString(p, FC_FAMILY, (const FcChar8*) t);
	}
	free(list);
	FcPatternAddInteger(p, FC_WEIGHT, FcWeightFromOpenType(weight));
	FcPatternAddInteger(p, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
	FcPatternAddBool(p, FC_VARIABLE, FcFalse); // named instances instead
	FcConfigSubstitute(fc, p, FcMatchPattern);
	FcDefaultSubstitute(p);
	return p;
}
static void set_free(FontSet* s) {
	if (s->first) FcPatternDestroy(s->first);
	if (s->sorted) FcFontSetDestroy(s->sorted);
	free(s->family);
	free(s);
}
FontSet* fontset_get(const char* family, int weight, bool italic) {
	init();
	weight = weight <= 0 ? 400 : CLAMP(weight, 1, 1000);
	for (int i = 0; i < sets.n; i++) {
		FontSet* s = sets.d[i];
		if (s->weight == weight && s->italic == italic && !strcmp(s->family, family)) return s->used = ++tick, s;
	}
	if (sets.n >= 32) {
		int o = 0;
		for (int i = 1; i < sets.n; i++)
			if (sets.d[i]->used < sets.d[o]->used) o = i;
		set_free(sets.d[o]);
		vec_del(&sets, o);
	}
	FontSet* s = xcalloc(1, sizeof *s);
	*s = (FontSet) {.family = xstrdup(family), .weight = weight, .italic = italic, .used = ++tick};
	FcPattern* p = pattern(family, weight, italic);
	FcResult r;
	s->first = FcFontMatch(fc, p, &r);
	FcPatternDestroy(p);
	vec_push(&sets, s);
	return s;
}
static Font* open_pattern(FontSet* s, FcPattern* p, int px64) {
	FcChar8* file;
	int index = 0, w = FC_WEIGHT_REGULAR, sl = 0;
	if (!p || FcPatternGetString(p, FC_FILE, 0, &file)) return NULL;
	FcPatternGetInteger(p, FC_INDEX, 0, &index);
	FcPatternGetInteger(p, FC_WEIGHT, 0, &w);
	FcPatternGetInteger(p, FC_SLANT, 0, &sl);
	Face* f = face_open((const char*) file, index);
	if (!f) return NULL;
	bool out = FT_IS_SCALABLE(f->ft) && !FT_HAS_COLOR(f->ft);
	return font_new(f, px64, out && s->weight >= 600 && FcWeightToOpenType(w) < 600, out && s->italic && sl == 0);
}
static bool has_cp(FcPattern* p, uint32_t cp) {
	FcCharSet* cs;
	return p && FcPatternGetCharSet(p, FC_CHARSET, 0, &cs) == FcResultMatch && FcCharSetHasChar(cs, cp);
}
static bool is_color(FcPattern* p) {
	FcBool b = FcFalse;
	return FcPatternGetBool(p, FC_COLOR, 0, &b) == FcResultMatch && b;
}
Font* fontset_font(FontSet* s, uint32_t cp, bool emoji, int px64) {
	FcPattern* p = s->first;
	if (cp && (emoji ? !(has_cp(p, cp) && is_color(p)) : !has_cp(p, cp))) {
		uint32_t key = cp << 1 | emoji;
		int slot = (int) ((cp ^ cp >> 6) % 64);
		if (s->memo[slot].key != key) {
			if (!s->sorted) {
				FcPattern* q = pattern(s->family, s->weight, s->italic);
				FcResult r;
				s->sorted = FcFontSort(fc, q, FcFalse, NULL, &r);
				FcPatternDestroy(q);
			}
			int hit = -1;
			for (int i = 0; s->sorted && i < s->sorted->nfont; i++) {
				if (!has_cp(s->sorted->fonts[i], cp)) continue;
				if (hit < 0) hit = i;
				if (!emoji || is_color(s->sorted->fonts[i])) {
					hit = i;
					break;
				}
			}
			s->memo[slot].key = key;
			s->memo[slot].idx = hit;
		}
		int i = s->memo[slot].idx;
		if (i >= 0 && !(emoji && has_cp(p, cp) && !is_color(s->sorted->fonts[i]))) {
			Font* f = open_pattern(s, s->sorted->fonts[i], px64);
			if (f) return f;
		}
	}
	return open_pattern(s, p, px64);
}

int spec_px64(const FontSpec* s) {
	float px = s->px > 0 ? s->px : s->pt > 0 ? s->pt * 96 / 72 : 13.333f;
	return (int) lroundf(CLAMP(px, 1, 2000) * 64);
}

static bool outline(Font* f, uint32_t gid, int px64, int flags) {
	Face* a = f->face;
	if (!face_size(a, px64) || FT_Load_Glyph(a->ft, gid, flags)) return false;
	FT_GlyphSlot g = a->ft->glyph;
	if (g->format != FT_GLYPH_FORMAT_OUTLINE) return true;
	if (f->bold) FT_Outline_Embolden(&g->outline, px64 / 24);
	if (f->oblique) FT_Outline_Transform(&g->outline, &(FT_Matrix) {0x10000, 0x0366a, 0, 0x10000});
	return true;
}
bool font_bounds(Font* f, uint32_t gid, float* x0, float* y0, float* x1, float* y1) {
	if (!outline(f, gid, f->px64, FT_IS_SCALABLE(f->face->ft) ? FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP : FT_LOAD_COLOR)) return false;
	FT_GlyphSlot g = f->face->ft->glyph;
	FT_BBox b;
	if (g->format == FT_GLYPH_FORMAT_OUTLINE) {
		if (!g->outline.n_points) return false;
		FT_Outline_Get_CBox(&g->outline, &b);
	} else b = (FT_BBox) {g->bitmap_left * 64, (g->bitmap_top - (int) g->bitmap.rows) * 64, (g->bitmap_left + (int) g->bitmap.width) * 64, g->bitmap_top * 64};
	float r = f->face->ratio / 64;
	*x0 = floorf((float) b.xMin * r), *x1 = ceilf((float) b.xMax * r);
	*y0 = -ceilf((float) b.yMax * r), *y1 = -floorf((float) b.yMin * r);
	return true;
}

static void gl_free(Gl** pp) {
	Gl* g = *pp;
	*pp = g->next;
	if (g->m.tex) {
		mask_bytes -= (size_t) (g->m.tex->stride * g->m.tex->h);
		tex_unref(g->m.tex);
	}
	mask_bytes -= sizeof *g;
	free(g);
}
static void sweep(uint32_t older) {
	for (int i = 0; i < LEN(tab); i++)
		for (Gl** p = &tab[i]; *p;)
			if ((*p)->used < older) gl_free(p);
			else p = &(*p)->next;
}
static Tex* from_bitmap(FT_Bitmap* b, float ratio) {
	int w = (int) b->width, h = (int) b->rows;
	bool color = b->pixel_mode == FT_PIXEL_MODE_BGRA;
	int dw = MAX(1, (int) lroundf((float) w * ratio)), dh = MAX(1, (int) lroundf((float) h * ratio)), n = color ? 4 : 1;
	if (!w || !h || !b->buffer || w > 8192 || h > 8192 || dw > 8192 || dh > 8192) return NULL;
	Tex* t = tex_new(dw, dh, color ? TEX_ARGB : TEX_A8);
	if (!t) return NULL;
	for (int y = 0; y < dh; y++)
		for (int x = 0; x < dw; x++) { // box filter; the identity when ratio is 1
			int sx = x * w / dw, ex = MAX(sx + 1, (x + 1) * w / dw), sy = y * h / dh, ey = MAX(sy + 1, (y + 1) * h / dh);
			for (int c = 0; c < n; c++) {
				uint32_t sum = 0;
				for (int v = sy; v < ey; v++) {
					const uint8_t* s = b->buffer + v * b->pitch;
					for (int u = sx; u < ex; u++)
						sum += b->pixel_mode == FT_PIXEL_MODE_MONO ? (s[u / 8] >> (7 - u % 8) & 1 ? 255u : 0u) : s[u * n + c];
				}
				t->px[y * t->stride + x * n + c] = (uint8_t) (sum / (uint32_t) ((ex - sx) * (ey - sy)));
			}
		}
	return t;
}
Mask font_mask(Font* f, uint32_t gid, float scale, int sub) {
	int size = CLAMP((int) lroundf((float) f->px64 * scale), 64, 2000 * 64);
	uint8_t fl = (uint8_t) (sub | f->bold << 2 | f->oblique << 3);
	uint32_t h = (gid * 2654435761u ^ f->face->serial * 40503u ^ (uint32_t) size * 97u ^ fl) % LEN(tab);
	for (Gl* g = tab[h]; g; g = g->next)
		if (g->serial == f->face->serial && g->gid == gid && g->size == size && g->flags == fl) return g->used = ++tick, g->m;
	Gl* g = xcalloc(1, sizeof *g);
	*g = (Gl) {.serial = f->face->serial, .gid = gid, .size = size, .flags = fl, .used = ++tick};
	int load = f->color ? FT_LOAD_COLOR | FT_LOAD_NO_HINTING : FT_IS_SCALABLE(f->face->ft) ? FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP : FT_LOAD_DEFAULT;
	if (outline(f, gid, size, load)) {
		FT_GlyphSlot s = f->face->ft->glyph;
		if (s->format == FT_GLYPH_FORMAT_OUTLINE && sub) FT_Outline_Translate(&s->outline, sub * 16, 0);
		if (s->format == FT_GLYPH_FORMAT_BITMAP || !FT_Render_Glyph(s, FT_RENDER_MODE_NORMAL)) {
			float r = f->face->ratio;
			g->m = (Mask) {from_bitmap(&s->bitmap, r), (int) lroundf((float) s->bitmap_left * r), (int) lroundf((float) s->bitmap_top * r)};
		}
	}
	g->next = tab[h];
	tab[h] = g;
	mask_bytes += sizeof *g + (g->m.tex ? (size_t) (g->m.tex->stride * g->m.tex->h) : 0);
	if (mask_bytes > MASK_MAX) { // drop the older half, never the one being returned
		uint32_t lo = tick;
		for (int i = 0; i < LEN(tab); i++)
			for (Gl* k = tab[i]; k; k = k->next) lo = MIN(lo, k->used);
		sweep(lo + (tick - lo + 1) / 2);
	}
	return g->m;
}
void font_trim(void) {
	sweep(trim_mark);
	for (int i = fonts.n - 1; i >= 0; i--) {
		Font* f = fonts.d[i];
		if (f->refs || f->used >= trim_mark + 1) continue;
		hb_font_destroy(f->hb);
		face_unref(f->face);
		free(f);
		vec_del(&fonts, i);
	}
	trim_mark = tick;
}

void font_lines(Font* f, float* pos, float* thick) {
	FT_Face t = f->face->ft;
	float k = (float) f->px64 / 64 / (float) MAX(t->units_per_EM, 1);
	*thick = FT_IS_SCALABLE(t) ? MAX(1, roundf((float) t->underline_thickness * k)) : 1;
	*pos = FT_IS_SCALABLE(t) ? (float) -t->underline_position * k : 1;
}
FontMetrics font_metrics(const FontSpec* s) {
	Font* f = fontset_font(fontset_get(str_c(s->family), s->weight, s->italic), 0, false, spec_px64(s));
	if (!f) return (FontMetrics) {0};
	FT_Face t = f->face->ft;
	int64_t em = MAX(t->units_per_EM, 1);
	TT_OS2* os = FT_IS_SCALABLE(t) ? FT_Get_Sfnt_Table(t, FT_SFNT_OS2) : NULL;
	float thick, q = 1.0f / 64;
	FontMetrics m = {.ascent = f->asc, .descent = f->desc, .height = f->asc + f->desc, .strikeout = f->asc / 3};
	m.line_spacing = m.height;
	m.xheight = os && os->sxHeight > 0 ? (float) (os->sxHeight * (int64_t) f->px64 / em) * q : f->asc / 2;
	m.avg_width = os && os->xAvgCharWidth > 0 ? (float) (os->xAvgCharWidth * (int64_t) f->px64 / em) * q : m.xheight;
	m.max_width = FT_IS_SCALABLE(t) ? roundf((float) (t->max_advance_width * (int64_t) f->px64 / em) * q) : m.height;
	font_lines(f, &m.underline, &thick);
	font_unref(f);
	return m;
}
char* app_font_family(void) {
	FontSpec s = {.weight = 400};
	return font_resolved_family(&s);
}
char* font_resolved_family(const FontSpec* s) {
	FontSet* fs = fontset_get(str_c(s->family), s->weight, s->italic);
	FcChar8* n;
	return fs->first && !FcPatternGetString(fs->first, FC_FAMILY, 0, &n) ? xstrdup((char*) n) : NULL;
}
char* font_load_file(const char* path) {
	init();
	int n = 0;
	FcPattern* p = FcFreeTypeQuery((const FcChar8*) path, 0, NULL, &n);
	FcChar8* fam;
	char* r = NULL;
	if (p && !FcPatternGetString(p, FC_FAMILY, 0, &fam) && FcConfigAppFontAddFile(fc, (const FcChar8*) path)) r = xstrdup((char*) fam);
	if (p) FcPatternDestroy(p);
	if (r) { // every earlier match and fallback decision may change
		for (int i = 0; i < sets.n; i++) set_free(sets.d[i]);
		sets.n = 0;
	}
	return r;
}
