// font: font matching, shaping, paragraph layout and glyph masks (fontconfig + FreeType + HarfBuzz).
#pragma once
#include "render.h"

typedef struct {
	Str* family;      // NULL = default sans; may be a comma separated list
	float px;         // pixel size; <= 0: use pt
	float pt;         // point size at 96 dpi; both <= 0: 13.333 px
	int weight;       // 100..900, 0 = 400
	bool italic, underline, strikeout, overline;
	float letter_spacing, word_spacing;
	int caps;         // Font.MixedCase=0, AllUppercase=1, AllLowercase=2, SmallCaps=3, Capitalize=4
	Str* features;    // NULL or "tnum=1,liga=0"
} FontSpec;

typedef enum { ELIDE_LEFT, ELIDE_RIGHT, ELIDE_MIDDLE, ELIDE_NONE } Elide; // Qt's values
typedef enum { WRAP_NONE = 0, WRAP_WORD = 1, WRAP_ANYWHERE = 3, WRAP_AUTO = 4 } Wrap; // Text.NoWrap, WordWrap, WrapAnywhere, Wrap
typedef enum { FMT_PLAIN = 0, FMT_RICH = 1, FMT_AUTO = 2, FMT_MARKDOWN = 3, FMT_STYLED = 4 } TextFmt;
typedef enum { ALIGN_LEFT = 1, ALIGN_RIGHT = 2, ALIGN_HCENTER = 4, ALIGN_JUSTIFY = 8 } HAlign;

typedef struct {
	FontSpec font;
	TextFmt fmt;
	float width;       // < 0: unconstrained
	float height;      // < 0: unconstrained; with elide, limits the number of lines
	int max_lines;     // 0 = unlimited
	Elide elide;
	Wrap wrap;
	HAlign align;
	float line_height; // multiplier (or px when line_height_fixed)
	bool line_height_fixed;
	uint32_t color, link_color;
	const char* base_dir; // for <img src>
	float tab;            // distance of tab stops; 0 = 80 px
	bool editor;          // lines break and align as in TextEdit: a glyph's overhang must fit, but does not shift the line
} TextOpts;

typedef struct TextLayout TextLayout; // immutable
TextLayout* text_layout(const char* utf8, int len, const TextOpts* o);
void text_layout_free(TextLayout* t);
typedef struct {
	float width, height;   // content size (what implicitWidth/contentHeight report)
	float baseline;        // of the first line
	int lines;
	bool truncated;
} TextInfo;
TextInfo text_info(const TextLayout* t);
const char* text_plain(const TextLayout* t, int* len); // what byte offsets refer to: no markup, '\n' after each block and forced line
bool text_is_br(const TextLayout* t, int offset); // the '\n' there is a <br>, not the end of a block
char* text_html(const TextLayout* t, const FontSpec* f, int a, int b, bool part); // [a, b) as Qt writes documents; malloc'd. part: a fragment
typedef struct { int start, end; float x, y, w, h, baseline; } LineInfo; // byte offsets in the laid-out text
LineInfo text_line(const TextLayout* t, int i);
// Emits glyph runs, decorations, inline images. `color` overrides the default colour, not explicit ones.
// `scale` is the device scale of the target; masks are cached per (font, glyph, size*scale, subpixel).
void text_draw(TextLayout* t, DList* l, float x, float y, float scale, uint32_t color);
// Editing. Offsets are byte offsets on cluster boundaries.
int text_hit(const TextLayout* t, float x, float y);
RectF text_cursor_rect(const TextLayout* t, int offset);
void text_selection_rects(const TextLayout* t, int a, int b, void (*fn)(void* ud, RectF r), void* ud);
const char* text_link_at(const TextLayout* t, float x, float y); // NULL if none

typedef struct { float ascent, descent, height, leading, line_spacing, xheight, avg_width, max_width, underline, strikeout; } FontMetrics;
FontMetrics font_metrics(const FontSpec* f);
float text_advance(const FontSpec* f, const char* s, int len);
RectF text_tight_bounds(const FontSpec* f, const char* s, int len);
char* font_load_file(const char* path); // family name (malloc'd) or NULL; makes it matchable
char* font_resolved_family(const FontSpec* f);
void font_trim(void); // drop glyph masks not used recently
