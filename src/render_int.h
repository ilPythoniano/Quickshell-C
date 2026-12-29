// render_int: what render.c shares with the two backends. Not for other modules.
// Both backends take every geometric decision (snapping, bounds, clip relevance, blur kernels) from here,
// so they cover the same pixels and dl_damage can bound them.
#pragma once
#include "render.h"

typedef uint64_t u64;

typedef enum { C_RRECT, C_IMAGE, C_MASK, C_GLYPHS, C_PATH, C_CLIP, C_LAYER, C_POP_CLIP, C_POP_LAYER } CmdOp;
typedef struct Cmd {
	// Hashed as raw bytes from here to `h`, so padding must stay zeroed.
	uint8_t op, filter, rounded, pad;
	uint32_t color;       // fill / tint
	Mat m;
	RectF r;              // rect, clip, layer or destination; glyphs and paths: local bounds
	float u[4];           // corner radii, image source rect, or glyph origin
	uint32_t color2;      // border
	float f;              // border width or opacity
	u64 h;                // content hash of the whole command, referenced objects included
	u64 oh;               // hash of the referenced object alone (path + stroke: the mask cache key)
	int link;             // clip/layer: index of the matching pop; 0 while open
	int x;                // layer: fx index, path: stroke index, -1 = none
	union { void* obj; Tex* tex; GlyphRun* run; Path* path; };
	Grad* grad;
} Cmd;
typedef struct { StrokeOpts o; int dash; } Stroke; // dash: first index in DList.dashes

struct DList {
	Vec(Cmd) c;
	Vec(LayerFx) fx;
	Vec(Stroke) st;
	Vec(float) dashes;
	Vec(int) open;
	Mat m;
};

u64 hash_mix(u64 a, u64 b);
u64 hash_bytes(const void* p, size_t n, u64 seed);
u64 grad_hash(const Grad* g);

// ---- device geometry -------------------------------------------------------
static inline bool ri_empty(RectI r) { return r.w <= 0 || r.h <= 0; }
RectI ri_and(RectI a, RectI b);
RectI ri_or(RectI a, RectI b);
static inline RectI ri_grow(RectI r, int n) { return (RectI) {r.x - n, r.y - n, r.w + 2 * n, r.h + 2 * n}; }
int f2i(float v);   // truncation that is defined for NaN and huge values
int snap(float v);  // first pixel whose centre is at or after v: Qt's non-antialiased edge rule
RectI ri_outer(RectF r); // pixels touched by r
static inline Mat mat_dev(float scale, Mat m) { return (Mat) {m.a * scale, m.b * scale, m.c * scale, m.d * scale, m.tx * scale, m.ty * scale}; }
static inline float mat_scale(Mat m) { float d = m.a * m.d - m.b * m.c; return __builtin_sqrtf(d < 0 ? -d : d); }

// A rounded rect ready for per-pixel coverage: `inv` maps device points to a space where distances are in
// device pixels and the rect is axis-aligned.
typedef struct {
	Mat inv;
	float x0, y0, x1, y1;
	float rad[4]; // tl, tr, br, bl
	bool axis;    // inv is the identity
	bool rounded;
} RR;
bool rr_make(RR* o, Mat dev, RectF r, const float rad[4], bool rounded); // false: degenerate
RR rr_inset(const RR* o, float b);
RectI rr_bounds(const RR* o, Mat dev, RectF r);
float rr_cov(const RR* o, float px, float py); // coverage of the pixel centred there; mirrored in quad.frag
bool rr_covers(const RR* o, RectI b);          // every pixel of b has full coverage
static inline bool rr_crisp(const RR* o) { return o->axis && !o->rounded; }

// Texture sampling for one destination rect.
typedef struct {
	Mat t;                 // device point -> texels
	float u0, v0, u1, v1;  // sample clamp, texels
	bool fetch;            // 1:1: texel = pixel - (ox, oy)
	int ox, oy;
	RR rr;
	RectI b;
} ImgMap;
bool img_map(ImgMap* o, Mat dev, const Tex* t, RectF src, RectF dst);
bool cmd_img(ImgMap* o, const Cmd* c, Mat dev); // C_IMAGE, C_MASK

bool run_direct(const GlyphRun* g, Mat dev);     // masks can be blitted 1:1
static inline int glyph_pos(float origin, float off) { return snap(origin + off); }
Mat run_mat(const GlyphRun* g, const Cmd* c, Mat dev); // run pixels -> device, when not direct

RectI cmd_bounds(const Cmd* c, Mat dev); // device pixels a drawing command may touch, unclipped

// ---- clips -----------------------------------------------------------------
typedef struct { RR rr; int up; } SoftClip; // antialiased; up: next outer one or -1
typedef struct {
	Vec(SoftClip) s;
	Vec(struct { RectI hard; int top; }) save;
	RectI hard; // pixels drawing is limited to
	int top;    // innermost soft clip of the current target, -1 = none
} Clips;
void clips_reset(Clips* c, RectI hard);
void clips_push(Clips* c, const Cmd* cmd, float scale);
void clips_push_target(Clips* c, RectI hard); // new layer target: outer soft clips apply to its composite
void clips_pop(Clips* c);

// ---- layers ----------------------------------------------------------------
typedef struct {
	bool any, color, blur, shadow, mask;
	int r[3], sr[3];       // box radii for blur and shadow
	int spread, sspread;   // sums of those
	int dx, dy;
	float ss, scx, scy;    // shadow scale (0: none) and its centre
} FxDev;
FxDev fx_dev(const LayerFx* f, Mat dev);
RectI fx_out(const FxDev* f, RectI b);  // pixels affected by content in b
RectI fx_shade(const FxDev* f, RectI b); // the part of the shadow image that lands in b
RectI fx_need(const FxDev* f, RectI b); // content needed to produce b
void blur_boxes(float sigma, int r[3]);
#define FX_MAX_SPREAD 384
typedef struct { bool plain, single; float opacity; RectI b; FxDev fx; } LayerInfo;
// plain: draws straight into the parent. single: one drawing command, whose alpha can take the opacity.
LayerInfo layer_info(const DList* l, int i, float scale);

// ---- path masks ------------------------------------------------------------
// A8 coverage of a path command over (part of) `need`. The caller owns a reference to the result.
Tex* path_mask(const DList* l, const Cmd* c, Mat dev, RectI need, RectI* at);
void path_cache_trim(double older_than_ms);

uint32_t premul(uint32_t c);
static inline uint32_t mul_alpha(uint32_t c, float a) {
	return (c & 0xffffff) | (uint32_t) ((float) (c >> 24) * CLAMP(a, 0.f, 1.f) + 0.5f) << 24;
}

// Ids of destroyed textures, for the Vulkan cache. Off until a backend asks for them.
void tex_dead_enable(bool on);
int tex_dead_take(u64* out, int max);
// Of the last vk_render_tex: CPU time up to the submission, GPU time of the passes (-1: unknown). For tests.
void vk_times(double* encode_ms, double* gpu_ms);
