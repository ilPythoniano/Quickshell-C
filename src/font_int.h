// font_int: shared by font.c (faces, fallback, masks), text_layout.c and richtext.c.
#pragma once
#include "font.h"
#include <hb.h>

typedef struct Face Face;
typedef struct Font { // a face at a size; refcounted by layouts
	int refs, px64;   // 26.6 pixel size
	Face* face;
	bool bold, oblique; // synthesised
	bool color;
	hb_font_t* hb;
	float asc, desc;
	uint32_t used;
} Font;
typedef struct FontSet FontSet; // a request and its fallback chain
FontSet* fontset_get(const char* family, int weight, bool italic);
Font* fontset_font(FontSet* s, uint32_t cp, bool emoji, int px64); // cp 0: primary. New reference
void font_unref(Font* f);
int spec_px64(const FontSpec* s);
bool font_bounds(Font* f, uint32_t gid, float* x0, float* y0, float* x1, float* y1); // px, y down, whole pixels
typedef struct { Tex* tex; int left, top; } Mask; // borrowed; tex NULL when blank
Mask font_mask(Font* f, uint32_t gid, float scale, int sub);
void font_lines(Font* f, float* ul_pos, float* ul_thick);

enum { DECO_UL = 1, DECO_ST = 2, DECO_OL = 4 };
typedef struct {
	Str* family;
	float px;
	int weight;
	uint32_t color;
	int link, img; // -1: none
	bool italic, has_color;
	uint8_t deco;
} Style;
typedef struct { int start, end; float indent, rindent, top, bottom; int marker; int align; bool rule, rtl, br; } Para; // marker -1 none, 0 bullet, >0 number
typedef struct { Tex* t; float w, h; } DocImg;
typedef struct {
	Buf text;
	Vec(struct { int at; Style s; }) st; // style from byte `at` on
	Vec(Para) pa;
	Vec(char*) links;
	Vec(DocImg) imgs;
	Vec(Str*) strs;
	bool rich;
} Doc;
void doc_parse(Doc* d, const char* s, int len, TextFmt fmt, const TextOpts* o, const Style* base);
bool might_be_rich(const char* s, int len);
