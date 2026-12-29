// image: decoding, asynchronous loading with a shared cache, icon theme lookup.
#pragma once
#include "render.h"

// Decoded frames; one entry unless animated. Limits: 16384 px per side, 256 MiB decoded in total.
typedef struct { int n; Tex** f; int* delay_ms; int w, h; /* intrinsic size */ int loops; } ImgFrames;
// want_w/want_h: sourceSize in device px (0 = intrinsic, one of them 0 = keep aspect). SVG is rasterised at
// that size; bitmaps are downscaled with an area filter, never upscaled. All frames only if `anim`.
ImgFrames* img_decode(const void* data, size_t len, int want_w, int want_h, bool anim, char** error);
ImgFrames* img_decode_file(const char* path, int want_w, int want_h, bool anim, char** error);
void img_frames_free(ImgFrames* f);

// Asynchronous loading on a small worker pool; the callback runs on the main thread. `url` is a path,
// file://, data:, or image://icon/<name>?fallback=<name>&path=<dir>. Results are shared by (url, size)
// while referenced. The returned request can be cancelled until the callback has run.
typedef struct ImgReq ImgReq;
typedef void (*ImgFn)(void* ud, Tex* t, int intrinsic_w, int intrinsic_h, const char* error); // t borrowed
ImgReq* img_load(const char* url, int want_w, int want_h, bool async, bool cache, ImgFn fn, void* ud); // NULL when already delivered
// How an SVG fills a box given by both dimensions; bitmaps keep their aspect ratio anyway.
typedef enum { IMG_EXACT, IMG_FIT, IMG_COVER } ImgAspect;
ImgReq* img_load_as(const char* url, int want_w, int want_h, ImgAspect as, bool async, bool cache, ImgFn fn, void* ud);
void img_cancel(ImgReq* r);
// In-memory images addressable by url ("image://qsimage/..." and friends). Takes a reference.
char* img_register(const char* prefix, Tex* t); // returns a unique url (malloc'd)
void img_unregister(const char* url);
Tex* tex_from_rgba(const uint8_t* rgba, int w, int h, int stride, bool has_alpha); // non-premultiplied input
Tex* tex_scaled(Tex* t, int w, int h);

// Icon themes (freedesktop spec, all XDG data dirs, inheritance, hicolor, pixmaps).
void icon_set_theme(const char* name);  // default: $QS_ICON_THEME, then gtk/kde settings, then hicolor
const char* icon_theme(void);
char* icon_find(const char* name, int size, int scale); // path or NULL; absolute paths pass through
