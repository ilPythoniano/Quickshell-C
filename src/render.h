// render: a flat display list and the backends that draw it.
//
// Coordinates are logical pixels, transformed by the command's matrix, then by the surface scale.
// Colours are 0xAARRGGBB, not premultiplied. The list owns nothing except its arrays: textures, glyph
// runs and paths are refcounted by the list while it references them.
#pragma once
#include "base.h"

typedef struct { float a, b, c, d, tx, ty; } Mat; // x' = a*x + c*y + tx, y' = b*x + d*y + ty
typedef struct { float x, y, w, h; } RectF;
typedef struct { int x, y, w, h; } RectI;
static inline Mat mat_id(void) { return (Mat) {1, 0, 0, 1, 0, 0}; }
Mat mat_mul(Mat a, Mat b); // apply b first, then a
bool mat_invert(Mat m, Mat* out);
RectF mat_bounds(Mat m, RectF r);

// Pixels: premultiplied ARGB32 (native endian, like WL_SHM_FORMAT_ARGB8888), or A8 masks.
typedef enum { TEX_ARGB, TEX_A8 } TexFmt;
typedef struct Tex {
	int refs, w, h, stride; // stride in bytes
	TexFmt fmt;
	uint8_t* px;
	uint32_t gen;  // bump after changing px so backends re-upload
	uint64_t id;   // unique, for backend caches
	bool opaque;
} Tex;
Tex* tex_new(int w, int h, TexFmt fmt); // zeroed; NULL when w*h is unreasonable (> 16384 per side / 256 MiB)
Tex* tex_ref(Tex* t);
void tex_unref(Tex* t);

typedef struct { float pos; uint32_t color; } GradStop;
typedef enum { GRAD_NONE, GRAD_LINEAR, GRAD_RADIAL, GRAD_CONIC } GradKind;
typedef struct Grad { // points in the command's local coordinates
	int refs;
	GradKind kind;
	float x0, y0, x1, y1; // linear: start/end. radial: centre, focal. conic: centre
	float r0, r1;         // radial radii; conic: r0 = start angle in degrees
	int n;
	GradStop s[];
} Grad;
Grad* grad_new(GradKind k, int nstops);
Grad* grad_ref(Grad* g);
void grad_unref(Grad* g);

typedef enum { PATH_MOVE, PATH_LINE, PATH_CUBIC, PATH_CLOSE } PathOp;
typedef struct Path {
	int refs;
	Vec(uint8_t) ops;
	Vec(float) pts; // 2, 2, 6, 0 floats per op
	uint64_t id;    // unique per content; reassigned by path_touch
} Path;
Path* path_new(void);
Path* path_ref(Path* p);
void path_unref(Path* p);
void path_move(Path* p, float x, float y);
void path_line(Path* p, float x, float y);
void path_quad(Path* p, float cx, float cy, float x, float y);
void path_cubic(Path* p, float x1, float y1, float x2, float y2, float x, float y);
void path_arc(Path* p, float cx, float cy, float rx, float ry, float start_deg, float sweep_deg, bool connect);
void path_svg_arc(Path* p, float rx, float ry, float xrot_deg, bool large, bool sweep, float x, float y);
void path_rrect(Path* p, RectF r, const float radii[4]);
void path_close(Path* p);
void path_touch(Path* p);
bool path_parse_svg(Path* p, const char* d); // SVG path data
RectF path_bounds(const Path* p);

typedef enum { CAP_FLAT, CAP_SQUARE, CAP_ROUND } CapStyle;
typedef enum { JOIN_MITER, JOIN_BEVEL, JOIN_ROUND } JoinStyle;
typedef struct {
	float width; // 0 = fill
	CapStyle cap;
	JoinStyle join;
	float miter;
	bool evenodd;      // fill rule
	const float* dash; // copied into the list
	int ndash;
	float dash_off;
} StrokeOpts;

// One positioned glyph; `tex` is an A8 mask (or ARGB for colour glyphs) already rasterised at the final
// device size, (x, y) its top-left corner in *device pixels relative to the run origin*.
typedef struct { Tex* tex; float x, y; } GlyphPos;
typedef struct GlyphRun {
	int refs, n;
	uint64_t id;
	float scale; // device scale the masks were made for
	RectF bounds; // logical, relative to the origin
	GlyphPos g[];
} GlyphRun;
GlyphRun* run_new(int n);
GlyphRun* run_ref(GlyphRun* r);
void run_unref(GlyphRun* r);

typedef enum { FILTER_NEAREST, FILTER_LINEAR } Filter;
typedef struct {
	float blur;          // gaussian sigma in logical px, 0 = none
	float saturation, contrast, brightness; // 0 = unchanged, like MultiEffect (-1..1)
	float colorize;      // 0..1 mix toward `colorize_color`, preserving luminance
	uint32_t colorize_color;
	bool shadow;
	float shadow_x, shadow_y, shadow_blur, shadow_opacity;
	float shadow_scale;  // about the middle of the layer; 0 = 1
	uint32_t shadow_color;
	Tex* mask;           // optional: multiply by the mask's alpha, stretched over the layer rect
	bool mask_inverted;
} LayerFx;

typedef struct DList DList;
DList* dl_new(void);
void dl_free(DList* l);
void dl_clear(DList* l);
// State applies to the following commands.
void dl_set_matrix(DList* l, Mat m);
// Clips nest. Rounded clips are antialiased. radii may be NULL (rectangular).
void dl_push_clip(DList* l, RectF r, const float radii[4]);
void dl_pop_clip(DList* l);
// Group: contents are composited as one image with the opacity / effects. `r` bounds the contents
// (effects may paint outside it).
void dl_push_layer(DList* l, RectF r, float opacity, const LayerFx* fx);
void dl_pop_layer(DList* l);
// radii: top-left, top-right, bottom-right, bottom-left. The border is drawn inside the rect.
void dl_rrect(DList* l, RectF r, const float radii[4], uint32_t fill, const Grad* grad, float border, uint32_t border_color);
void dl_image(DList* l, Tex* t, RectF src, RectF dst, float opacity, Filter f); // src in texels
void dl_mask(DList* l, Tex* a8, RectF dst, uint32_t color); // tinted A8 texture
void dl_glyphs(DList* l, GlyphRun* run, float x, float y, uint32_t color);
void dl_path(DList* l, Path* p, uint32_t color, const Grad* grad, const StrokeOpts* o);

bool dl_equal(const DList* a, const DList* b);
// Device-pixel rectangle covering every difference; empty (w == 0) when identical.
RectI dl_damage(const DList* old, const DList* cur, float scale, int w, int h);

// ---- CPU backend ----------------------------------------------------------
// Draws into premultiplied ARGB, only inside `clip` (device px), which it clears first.
void cpu_render(const DList* l, uint32_t* px, int w, int h, int stride_px, float scale, RectI clip, uint32_t clear);
Tex* cpu_render_tex(const DList* l, int w, int h, float scale); // grabToImage, tests
bool tex_write_png(const Tex* t, const char* path);

// ---- Vulkan backend -------------------------------------------------------
// libvulkan is dlopen'd. vk_init fails cleanly (returns false, no output beyond a debug log) when no
// usable device exists, and the caller falls back to the CPU backend.
struct wl_display;
struct wl_surface;
typedef struct VkSurf VkSurf;
bool vk_init(struct wl_display* d);
void vk_shutdown(void);
VkSurf* vk_surface_new(struct wl_surface* s, int w, int h, bool transparent);
void vk_surface_free(VkSurf* s);
void vk_surface_resize(VkSurf* s, int w, int h); // device px
// Draws and presents without blocking on vsync. false: surface lost, or not ready — retry next frame.
bool vk_surface_render(VkSurf* s, const DList* l, float scale, RectI damage, uint32_t clear);
void vk_trim(void); // drop caches not used recently
Tex* vk_render_tex(const DList* l, int w, int h, float scale); // offscreen, for tests
