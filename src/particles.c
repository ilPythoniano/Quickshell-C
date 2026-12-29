// particles: QtQuick.Particles. One flat array of particles per system, motion computed from the start values and the age.
// No sprites; the colour, size and opacity tables and the deformation vectors of ImageParticle are stored only.
#include <math.h>
#include "image.h"
#include "scene.h"

void reg_particles(void);
extern TypeDef t_item;
static TypeDef t_sys, t_itemp, t_imagep, t_emitter, t_trail, t_affector, t_group;

enum { LIVE_MAX = 20000, DELEGATE_MAX = 2000, GROUPS_MAX = 1024, BURSTS_MAX = 1024, NAMES_MAX = 256, TINTS_MAX = 256, TINT_PX = 4 << 20 };
#define LIFE_MAX 600.0 // Emitter.InfiniteLife in seconds
#define SLICE 0.02     // the longest step of an affector

typedef struct P {
	uint32_t gen;
	bool live, autorot, update;
	int16_t group, goal;       // goal: set by GroupGoal, -1 none
	double t, life;            // seconds of the system's clock
	double x, y, vx, vy, ax, ay; // at the time t
	double next;               // when its ParticleGroup lets it go
	float size, endsize, r, g, b, a, rot, rotv, dx[4];
	uint32_t em, claimed, cowner, rowner; // serials: emitter, ItemParticle, ImageParticles that gave colour and rotation
} P;
typedef struct Store { int refs; P* p; int n, cap, hint, live; double now; } Store; // outlives the system while scripts hold particles
static int live_all;
static uint32_t serials;
static JSClassID cls_p;

static uint64_t seed = 0x9e3779b97f4a7c15;
static double rnd_of(uint64_t* s) {
	*s ^= *s << 13, *s ^= *s >> 7, *s ^= *s << 17;
	return (double) (*s >> 11) / 9007199254740992.0;
}
static double rnd(void) { return rnd_of(&seed); }
static double vary(double v) { return (rnd() * 2 - 1) * v; }
static double fin(double v) { return isfinite(v) ? v : 0; }

static void store_unref(Store* s) {
	if (--s->refs) return;
	free(s->p);
	free(s);
}
static double age(const Store* s, const P* p) { return s->now - p->t; }
static double cur_x(const Store* s, const P* p) { double t = age(s, p); return p->x + p->vx * t + .5 * p->ax * t * t; }
static double cur_y(const Store* s, const P* p) { double t = age(s, p); return p->y + p->vy * t + .5 * p->ay * t * t; }
static double cur_vx(const Store* s, const P* p) { return p->vx + p->ax * age(s, p); }
static double cur_vy(const Store* s, const P* p) { return p->vy + p->ay * age(s, p); }
static double cur_size(const Store* s, const P* p) { return p->life > 0 ? p->size + (p->endsize - p->size) * CLAMP(age(s, p) / p->life, 0, 1) : p->size; }
// Changes what the particle does from now on; its past moves along.
static void put(const Store* s, P* p, double x, double y, double vx, double vy, double ax, double ay) {
	double t = age(s, p);
	p->ax = ax, p->ay = ay;
	p->vx = vx - ax * t, p->vy = vy - ay * t;
	p->x = x - p->vx * t - .5 * ax * t * t, p->y = y - p->vy * t - .5 * ay * t * t;
}
static void put_pos(const Store* s, P* p, double x, double y) { put(s, p, x, y, cur_vx(s, p), cur_vy(s, p), p->ax, p->ay); }
static void put_vel(const Store* s, P* p, double vx, double vy) { put(s, p, cur_x(s, p), cur_y(s, p), vx, vy, p->ax, p->ay); }
static void put_acc(const Store* s, P* p, double ax, double ay) { put(s, p, cur_x(s, p), cur_y(s, p), cur_vx(s, p), cur_vy(s, p), ax, ay); }
static bool lives(const Store* s, const P* p) { return p->live && p->life > 0 && (p->life >= LIFE_MAX || p->t + p->life > s->now); }
static P* p_get(Store* s, int i, uint32_t gen) { return i < s->n && s->p[i].live && s->p[i].gen == gen ? &s->p[i] : NULL; }

// ---- Particles in scripts ------------------------------------------------------------------------
typedef struct { Store* st; int i; uint32_t gen; } Handle;
enum { H_IX, H_IY, H_IVX, H_IVY, H_IAX, H_IAY, H_X, H_Y, H_VX, H_VY, H_AX, H_AY, H_T, H_SIZE, H_END, H_LIFE, H_ROT, H_ROTV, H_AUTO, H_UPDATE, H_DX, H_DX2, H_DX3, H_DX4, H_R, H_G, H_B, H_A, H_LEFT, H_CUR };
static P* h_get(JSValueConst v, Handle** out) {
	Handle* h = JS_GetOpaque(v, cls_p);
	if (out) *out = h;
	return h ? p_get(h->st, h->i, h->gen) : NULL;
}
static double* h_dbl(P* p, int k) { return k <= H_IAY ? (double*[]) {&p->x, &p->y, &p->vx, &p->vy, &p->ax, &p->ay}[k] : k == H_T ? &p->t : k == H_LIFE ? &p->life : NULL; }
static float* h_flt(P* p, int k) {
	switch (k) {
	case H_SIZE: return &p->size;
	case H_END: return &p->endsize;
	case H_ROT: return &p->rot;
	case H_ROTV: return &p->rotv;
	case H_R: return &p->r;
	case H_G: return &p->g;
	case H_B: return &p->b;
	case H_A: return &p->a;
	default: return k >= H_DX && k <= H_DX4 ? &p->dx[k - H_DX] : NULL;
	}
}
static JSValue h_read(JSContext* c, JSValueConst self, int k) {
	Handle* h;
	P* p = h_get(self, &h);
	if (!p) return JS_UNDEFINED;
	const Store* s = h->st;
	if (h_dbl(p, k)) return JS_NewFloat64(c, *h_dbl(p, k));
	if (h_flt(p, k)) return JS_NewFloat64(c, *h_flt(p, k));
	switch (k) {
	case H_X: return JS_NewFloat64(c, cur_x(s, p));
	case H_Y: return JS_NewFloat64(c, cur_y(s, p));
	case H_VX: return JS_NewFloat64(c, cur_vx(s, p));
	case H_VY: return JS_NewFloat64(c, cur_vy(s, p));
	case H_AX: return JS_NewFloat64(c, p->ax);
	case H_AY: return JS_NewFloat64(c, p->ay);
	case H_AUTO: return JS_NewBool(c, p->autorot);
	case H_UPDATE: return JS_NewBool(c, p->update);
	case H_LEFT: return JS_NewFloat64(c, p->t + p->life - s->now);
	default: return JS_NewFloat64(c, cur_size(s, p));
	}
}
static JSValue h_write(JSContext* c, JSValueConst self, JSValueConst v, int k) {
	double d;
	if (JS_ToFloat64(c, &d, v)) return JS_EXCEPTION;
	Handle* h;
	P* p = h_get(self, &h);
	if (!p) return JS_UNDEFINED;
	const Store* s = h->st;
	if (k == H_AUTO || k == H_UPDATE) {
		*(k == H_AUTO ? &p->autorot : &p->update) = d != 0;
		return JS_UNDEFINED;
	}
	if (!isfinite(d)) return JS_UNDEFINED;
	if (k >= H_R && k <= H_A) d = CLAMP(d, 0, 1);
	if (h_dbl(p, k)) *h_dbl(p, k) = d;
	else if (h_flt(p, k)) *h_flt(p, k) = (float) d;
	else if (k == H_X) put_pos(s, p, d, cur_y(s, p));
	else if (k == H_Y) put_pos(s, p, cur_x(s, p), d);
	else if (k == H_VX) put_vel(s, p, d, cur_vy(s, p));
	else if (k == H_VY) put_vel(s, p, cur_vx(s, p), d);
	else if (k == H_AX) put_acc(s, p, d, p->ay);
	else if (k == H_AY) put_acc(s, p, p->ax, d);
	return JS_UNDEFINED;
}
static JSValue h_discard(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	P* p = h_get(self, NULL);
	if (p) p->life = 0;
	return JS_UNDEFINED;
}
#define HP(n, k) JS_CGETSET_MAGIC_DEF(n, h_read, h_write, k)
static const JSCFunctionListEntry h_props[] = {HP("initialX", H_IX), HP("initialY", H_IY), HP("initialVX", H_IVX), HP("initialVY", H_IVY), HP("initialAX", H_IAX), HP("initialAY", H_IAY), HP("x", H_X), HP("y", H_Y), HP("vx", H_VX), HP("vy", H_VY),
    HP("ax", H_AX), HP("ay", H_AY), HP("t", H_T), HP("startSize", H_SIZE), HP("endSize", H_END), HP("lifeSpan", H_LIFE), HP("rotation", H_ROT), HP("rotationVelocity", H_ROTV), HP("autoRotate", H_AUTO), HP("update", H_UPDATE),
    HP("xDeformationVectorX", H_DX), HP("xDeformationVectorY", H_DX2), HP("yDeformationVectorX", H_DX3), HP("yDeformationVectorY", H_DX4), HP("red", H_R), HP("green", H_G), HP("blue", H_B), HP("alpha", H_A),
    JS_CGETSET_MAGIC_DEF("lifeLeft", h_read, NULL, H_LEFT), JS_CGETSET_MAGIC_DEF("currentSize", h_read, NULL, H_CUR), JS_CFUNC_DEF("discard", 0, h_discard)};
static void h_fin(JSRuntime* r, JSValueConst v) {
	Handle* h = JS_GetOpaque(v, cls_p);
	if (!h) return;
	store_unref(h->st);
	free(h);
}
static JSValue h_new(Store* s, int i) {
	JSValue v = JS_NewObjectClass(js, (int) cls_p);
	if (JS_IsException(v)) return v;
	Handle* h = xmalloc(sizeof *h);
	*h = (Handle) {s, i, s->p[i].gen};
	s->refs++;
	JS_SetOpaque(v, h);
	return v;
}

// ---- Directions ----------------------------------------------------------------------------------
typedef struct { double x, y; } Pt;
enum { PD_X, PD_Y, PD_XV, PD_YV, PD_NSLOTS };
static const PropDef pd_props[] = {{PD_X, "x", T_REAL}, {PD_Y, "y", T_REAL}, {PD_XV, "xVariation", T_REAL}, {PD_YV, "yVariation", T_REAL}};
enum { AD_ANGLE, AD_MAG, AD_ANGLEV, AD_MAGV, AD_NSLOTS };
static const PropDef ad_props[] = {{AD_ANGLE, "angle", T_REAL}, {AD_MAG, "magnitude", T_REAL}, {AD_ANGLEV, "angleVariation", T_REAL}, {AD_MAGV, "magnitudeVariation", T_REAL}};
enum { TD_X, TD_Y, TD_ITEM, TD_VAR, TD_PROP, TD_MAG, TD_MAGV, TD_NSLOTS };
static const PropDef td_props[] = {{TD_X, "targetX", T_REAL}, {TD_Y, "targetY", T_REAL}, {TD_ITEM, "targetItem", T_OBJ}, {TD_VAR, "targetVariation", T_REAL}, {TD_PROP, "proportionalMagnitude", T_BOOL}, {TD_MAG, "magnitude", T_REAL}, {TD_MAGV, "magnitudeVariation", T_REAL}};
static const PropDef cd_props[] = {{0, "directions", T_LIST}};
static TypeDef t_dir = {.name = "Direction", .size = sizeof(QObj)};
#define DIR(id, n, p, slots, ...) static TypeDef id = {.name = n, .module = "QtQuick.Particles", .super = &t_dir, .size = sizeof(QObj), .nslots = slots, PROPS(p), __VA_ARGS__}
DIR(t_point, "PointDirection", pd_props, PD_NSLOTS);
DIR(t_angle, "AngleDirection", ad_props, AD_NSLOTS);
DIR(t_target, "TargetDirection", td_props, TD_NSLOTS);
DIR(t_cumul, "CumulativeDirection", cd_props, 1, .default_prop = "directions");
static Pt polar(double angle, double mag) { return (Pt) {fin(mag * cos(angle)), fin(mag * sin(angle))}; }
static Pt dir_sample(QObj* d, double x, double y, Item* from, int depth) { // x, y in `from`
	Pt r = {0};
	if (!d || depth > 8) return r;
	const Val* v = d->v;
	if (d->type == &t_point) return (Pt) {fin(v[PD_X].d + vary(v[PD_XV].d)), fin(v[PD_Y].d + vary(v[PD_YV].d))};
	if (d->type == &t_angle) return polar((v[AD_ANGLE].d + vary(v[AD_ANGLEV].d)) * M_PI / 180, v[AD_MAG].d + vary(v[AD_MAGV].d));
	if (d->type == &t_target) {
		Item* it = as_item(slot_obj(d, TD_ITEM));
		double tx = v[TD_X].d, ty = v[TD_Y].d;
		if (it) {
			tx = item_w(it) / 2, ty = item_h(it) / 2;
			item_map(it, from, &tx, &ty);
		}
		tx += vary(v[TD_VAR].d) - x, ty += vary(v[TD_VAR].d) - y;
		return polar(atan2(ty, tx), (v[TD_MAG].d + vary(v[TD_MAGV].d)) * (v[TD_PROP].b ? hypot(tx, ty) : 1));
	}
	if (d->type == &t_cumul) {
		const ObjList* l = v[0].l;
		for (int i = 0; l && i < l->n; i++) {
			Pt q = obj_alive(l->d[i]) ? dir_sample(l->d[i], x, y, from, depth + 1) : (Pt) {0};
			r.x += q.x, r.y += q.y;
		}
	}
	return r;
}

// ---- Shapes --------------------------------------------------------------------------------------
static const PropDef sf_props[] = {{0, "fill", T_BOOL, .def = 1}};
static const PropDef sl_props[] = {{0, "mirrored", T_BOOL}};
static const PropDef sm_props[] = {{0, "source", T_URL}};
static TypeDef t_extruder = {.name = "ParticleExtruder", .module = "QtQuick.Particles", .size = sizeof(QObj), .fl = TF_UNCREATABLE};
#define SHAPE(id, n, p) static TypeDef id = {.name = n, .module = "QtQuick.Particles", .super = &t_extruder, .size = sizeof(QObj), .nslots = 1, PROPS(p)}
SHAPE(t_ellipse, "EllipseShape", sf_props);
SHAPE(t_rect, "RectangleShape", sf_props);
SHAPE(t_line, "LineShape", sl_props);
SHAPE(t_mask, "MaskShape", sm_props); // the image is not looked at: a rectangle
static Pt extrude(QObj* s, double x, double y, double w, double h) {
	double a = rnd(), b = rnd();
	if (s && s->type == &t_ellipse) {
		double r = s->v[0].b ? b : 1;
		return (Pt) {x + w / 2 + r * w / 2 * cos(a * 2 * M_PI), y + h / 2 + r * h / 2 * sin(a * 2 * M_PI)};
	}
	if (s && s->type == &t_line) return (Pt) {x + w * a, y + h * (s->v[0].b ? 1 - a : a)};
	if (s && s->type == &t_rect && !s->v[0].b) {
		int side = (int) (b * 4);
		return side < 2 ? (Pt) {x + w * side, y + h * a} : (Pt) {x + w * a, y + h * (side - 2)};
	}
	return (Pt) {x + w * a, y + h * b};
}
static bool within(QObj* s, double x, double y, double w, double h, double px, double py) {
	if (s && s->type == &t_ellipse) {
		double dx = (px - x - w / 2) / (w / 2), dy = (py - y - h / 2) / (h / 2);
		return dx * dx + dy * dy <= 1;
	}
	return px >= x && px <= x + w && py >= y && py <= y + h;
}

// ---- What belongs to a system: emitters, affectors, painters, groups -----------------------------
typedef struct Sys Sys;
typedef Vec(int) Ids;
typedef struct Elem { Item it; Sys* sys; uint32_t serial; Ids gs, hit; } Elem; // gs: groups, hit: whenCollidingWith
typedef struct Pg { QObj o; Sys* sys; int gid; Vec(struct { int g; double w; }) to; Vec(QObj*) kids; } Pg;
enum { PS_RUNNING = ITEM_NSLOTS, PS_PAUSED, PS_EMPTY, PS_NSLOTS };
struct Sys {
	Item it;
	AnimTick tick;
	double last;
	Store* st;
	Vec(char*) names; // group ids; 0 is the default group ""
	Vec(Elem*) ems, affs, pts;
	Vec(Pg*) states;
};
enum { EL_SYSTEM = ITEM_NSLOTS, EL_GROUPS, EL_NSLOTS };
static void wake(Sys* s);

static int gid_of(Sys* s, const char* name) {
	for (int i = 0; i < s->names.n; i++)
		if (!strcmp(s->names.d[i], name)) return i;
	if (s->names.n >= GROUPS_MAX) return 0;
	vec_push(&s->names, xstrdup(name));
	return s->names.n - 1;
}
static bool has(const Ids* l, int g) {
	for (int i = 0; i < l->n; i++)
		if (l->d[i] == g) return true;
	return false;
}
static void ids_read(Sys* s, const Val* v, Ids* out) {
	out->n = 0;
	if (!s || v->t != T_VAR) return;
	JSValueConst a = val_js(v);
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue e = js_at(a, i);
		char* c = js_cstr(e);
		vec_push(out, gid_of(s, c));
		free(c);
		JS_FreeValue(js, e);
	}
}
static bool names_set(QObj* o, int slot, const Val* v) { // a string or a list of them
	JSValue a = js_array(), j = val_to_js(v);
	if (JS_IsString(j)) js_push(a, JS_DupValue(js, j));
	else if (JS_IsObject(j))
		for (int i = 0, n = MIN(js_len(j), NAMES_MAX); i < n; i++) {
			JSValue e = js_at(j, i);
			char* c = js_cstr(e);
			js_push(a, js_str(c));
			free(c);
			JS_FreeValue(js, e);
		}
	JS_FreeValue(js, j);
	slot_store(o, slot, v_js(a));
	Elem* e = (Elem*) o;
	ids_read(e->sys, &o->v[slot], slot == EL_GROUPS ? &e->gs : &e->hit);
	slot_notify(o, slot);
	return true;
}

static void p_free(Sys* s, int i) {
	Store* st = s->st;
	P* p = &st->p[i];
	for (int k = 0; k < s->ems.n; k++)
		if (s->ems.d[k]->serial == p->em) {
			(*(int*) (s->ems.d[k] + 1))--; // Emitter.live
			break;
		}
	p->live = false;
	p->gen++;
	st->live--, live_all--;
	st->hint = MIN(st->hint, i);
	while (st->n && !st->p[st->n - 1].live) st->n--;
}
static int p_new(Sys* s) { // -1: full
	Store* st = s->st;
	static bool warned;
	if (live_all >= LIVE_MAX) {
		if (!warned) warn("Particles: more than %d are alive, no more are emitted", LIVE_MAX);
		warned = true;
		return -1;
	}
	int i = st->hint;
	while (i < st->n && st->p[i].live) i++;
	if (i == st->n) {
		if (i == st->cap) {
			int cap = MAX(st->cap * 2, 64);
			st->p = xrealloc(st->p, (size_t) cap * sizeof(P));
			memset(st->p + st->cap, 0, (size_t) (cap - st->cap) * sizeof(P));
			st->cap = cap;
		}
		st->n++;
	}
	st->hint = i + 1;
	st->p[i] = (P) {.gen = st->p[i].gen, .live = true, .goal = -1, .next = INFINITY, .r = 1, .g = 1, .b = 1, .a = 1, .dx = {1, 0, 0, 1}};
	st->live++, live_all++;
	return i;
}

// ---- ImageParticle -------------------------------------------------------------------------------
enum { IP_SRC = EL_NSLOTS, IP_SPRITES, IP_STATUS, IP_CTAB, IP_STAB, IP_OTAB, IP_COLOR, IP_CV, IP_RV, IP_GV, IP_BV, IP_ALPHA, IP_AV, IP_ROT, IP_ROTVAR, IP_ROTV, IP_ROTVV, IP_AUTO, IP_XVEC, IP_YVEC, IP_INTERP, IP_ENTRY, IP_BYPASS, IP_NSLOTS };
typedef struct Img {
	Elem e;
	ImgReq* req;
	Tex *tex, *mask;     // mask: alpha * luminance, for tinting
	bool white, colored, had; // white: the image has no colour of its own. colored: `color` was assigned
	Vec(struct { uint32_t c; Tex* t; }) tints; // the image multiplied by a colour
} Img;
enum { LV_PLAIN, LV_COLORED, LV_DEFORMED };
static int ip_level(const Img* q) { // as in Qt: what is not asked for by a property is not looked up in the particles either
	const Val* v = q->e.it.o.v;
	if (v[IP_BYPASS].b || v[IP_AUTO].b || v[IP_ROT].d || v[IP_ROTVAR].d || v[IP_ROTV].d || v[IP_ROTVV].d) return LV_DEFORMED;
	return q->colored || v[IP_CV].d || v[IP_RV].d || v[IP_GV].d || v[IP_BV].d || v[IP_ALPHA].d != 1 || v[IP_AV].d ? LV_COLORED : LV_PLAIN;
}
static float mixed(uint32_t c, double var, uint64_t* s) { return (float) CLAMP(fin((c & 255) / 255. * (1 - var) + rnd_of(s) * var), 0, 1); }
static void ip_color(const Img* q, uint64_t* s, float out[4]) {
	const Val* v = q->e.it.o.v;
	uint32_t c = q->colored ? v[IP_COLOR].c : 0xffffffff;
	out[0] = mixed(c >> 16, v[IP_CV].d + v[IP_RV].d, s);
	out[1] = mixed(c >> 8, v[IP_CV].d + v[IP_GV].d, s);
	out[2] = mixed(c, v[IP_CV].d + v[IP_BV].d, s);
	out[3] = (float) CLAMP(fin(v[IP_ALPHA].d * (c >> 24) / 255. * (1 - v[IP_AV].d) + rnd_of(s) * v[IP_AV].d), 0, 1);
}
static void ip_rotation(const Img* q, uint64_t* s, float out[2]) {
	const Val* v = q->e.it.o.v;
	out[0] = (float) fin(v[IP_ROT].d + (rnd_of(s) * 2 - 1) * v[IP_ROTVAR].d);
	out[1] = (float) fin(v[IP_ROTV].d + (rnd_of(s) * 2 - 1) * v[IP_ROTVV].d);
}
// The first image painter of a group writes its looks into the particle, where scripts can change them.
static void looks_load(Sys* s, P* p) {
	for (int i = 0; i < s->pts.n; i++) {
		Img* q = (Img*) s->pts.d[i];
		if (!obj_isa(&q->e.it.o, &t_imagep) || !has(&q->e.gs, p->group)) continue;
		int lv = ip_level(q);
		if (lv >= LV_COLORED && !p->cowner) {
			float c[4];
			ip_color(q, &seed, c);
			p->r = c[0], p->g = c[1], p->b = c[2], p->a = c[3];
			p->cowner = q->e.serial;
		}
		if (lv >= LV_DEFORMED && !p->rowner) {
			float r[2];
			ip_rotation(q, &seed, r);
			p->rot = r[0], p->rotv = r[1];
			p->autorot = q->e.it.o.v[IP_AUTO].b;
			p->rowner = q->e.serial;
		}
	}
}
static void ip_drop(Img* q) {
	if (q->tex) tex_unref(q->tex);
	if (q->mask) tex_unref(q->mask);
	for (int i = 0; i < q->tints.n; i++) tex_unref(q->tints.d[i].t);
	vec_free(&q->tints);
	q->tex = q->mask = NULL;
}
static void ip_loaded(void* ud, Tex* t, int w, int h, const char* error) {
	Img* q = ud;
	q->req = NULL;
	ip_drop(q);
	if (t) {
		q->tex = tex_ref(t);
		q->white = true;
		if (t->fmt == TEX_ARGB && (q->mask = tex_new(t->w, t->h, TEX_A8)))
			for (int y = 0; y < t->h; y++) {
				const uint32_t* s = (const uint32_t*) (t->px + (size_t) y * (size_t) t->stride);
				for (int x = 0; x < t->w; x++) {
					uint32_t r = s[x] >> 16 & 255, g = s[x] >> 8 & 255, b = s[x] & 255, a = s[x] >> 24;
					q->mask->px[y * q->mask->stride + x] = (uint8_t) ((r * 54 + g * 183 + b * 19) >> 8);
					if (MIN(MIN(r, g), b) + 2 < a) q->white = false;
				}
			}
	} else warn("ImageParticle: %s", error ? error : "cannot load the image");
	item_update(&q->e.it);
	set_int(&q->e.it.o, IP_STATUS, t ? 1 : 3);
}
static void ip_source(QObj* o, int slot) {
	Img* q = (Img*) o;
	if (q->req) img_cancel(q->req);
	q->req = NULL;
	ip_drop(q);
	item_update(&q->e.it);
	const char* url = str_c(o->v[IP_SRC].s);
	if (!*url) return set_int(o, IP_STATUS, 0);
	obj_ref(o);
	ImgReq* r = img_load(url, 0, 0, true, true, ip_loaded, q);
	if (r) {
		q->req = r;
		set_int(o, IP_STATUS, 2);
	}
	obj_unref(o);
}
static bool ip_set_color(QObj* o, int slot, const Val* v) {
	Img* q = (Img*) o;
	bool same = q->colored && o->v[slot].c == v->c;
	q->colored = true;
	if (same) return true;
	slot_store(o, slot, *v);
	slot_notify(o, slot);
	return true;
}
static Tex* ip_tint(Img* q, uint32_t c) { // NULL: use the mask
	const Tex* s = q->tex;
	if (q->white || s->fmt != TEX_ARGB) return NULL;
	for (int i = 0; i < q->tints.n; i++)
		if (q->tints.d[i].c == c) return q->tints.d[i].t;
	if (q->tints.n >= TINTS_MAX || (int64_t) (q->tints.n + 1) * s->w * s->h > TINT_PX) return NULL;
	Tex* t = tex_new(s->w, s->h, TEX_ARGB);
	if (!t) return NULL;
	uint32_t cr = c >> 16 & 255, cg = c >> 8 & 255, cb = c & 255;
	for (int y = 0; y < s->h; y++) {
		const uint32_t* a = (const uint32_t*) (s->px + (size_t) y * (size_t) s->stride);
		uint32_t* b = (uint32_t*) (t->px + (size_t) y * (size_t) t->stride);
		for (int x = 0; x < s->w; x++)
			b[x] = (a[x] & 0xff000000) | ((a[x] >> 16 & 255) * cr + 127) / 255 << 16 | ((a[x] >> 8 & 255) * cg + 127) / 255 << 8 | ((a[x] & 255) * cb + 127) / 255;
	}
	t->opaque = s->opaque;
	vec_push(&q->tints, ((typeof(*q->tints.d)) {c, t}));
	return t;
}
static void ip_paint(Item* it, Paint* pt) {
	Img* q = (Img*) it;
	Sys* s = q->e.sys;
	if (!q->tex || !s) return;
	const Store* st = s->st;
	const Val* v = it->o.v;
	double ox = 0, oy = 0;
	item_map(&s->it, it, &ox, &oy);
	int lv = ip_level(q), entry = v[IP_ENTRY].i;
	bool varied = v[IP_CV].d || v[IP_RV].d || v[IP_GV].d || v[IP_BV].d;
	RectF src = {0, 0, (float) q->tex->w, (float) q->tex->h};
	for (int i = 0; i < st->n; i++) {
		const P* p = &st->p[i];
		if (!lives(st, p) || !has(&q->e.gs, p->group)) continue;
		double sec = age(st, p), t = sec / p->life;
		if (t < 0) continue;
		t = MIN(t, 1);
		double size = p->size + (p->endsize - p->size) * t * t; // not what currentSize says, but what Qt's shader draws
		double in = MIN(t * 10, 1), out = 1 - CLAMP((t - .75) * 4, 0, 1), fade = entry == 1 ? in * out : 1;
		if (entry == 2) size *= in * out;
		double x = cur_x(st, p) + ox, y = cur_y(st, p) + oy;
		if (!(size > 0 && fade > 0) || !(fabs(x) < 1e6 && fabs(y) < 1e6 && size < 1e5)) continue;
		float c[4] = {1, 1, 1, 1}, r[2] = {0, 0};
		uint64_t own = ((uint64_t) p->gen << 32 | (uint32_t) i) * 0x9e3779b97f4a7c15 ^ (uint64_t) q->e.serial * 0xbf58476d1ce4e5b9;
		own |= 1;
		rnd_of(&own);
		if (lv >= LV_COLORED) {
			if (p->cowner && p->cowner != q->e.serial) ip_color(q, &own, c);
			else c[0] = p->r, c[1] = p->g, c[2] = p->b, c[3] = p->a;
		}
		if (lv >= LV_DEFORMED) {
			bool autorot = p->autorot;
			if (p->rowner && p->rowner != q->e.serial) ip_rotation(q, &own, r), autorot = v[IP_AUTO].b;
			else r[0] = p->rot, r[1] = p->rotv;
			r[0] += (float) (r[1] * sec);
			if (autorot) r[0] += (float) (atan2(cur_vy(st, p), cur_vx(st, p)) * 180 / M_PI);
		}
		float a = (float) (c[3] * fade) * pt->alpha, h = (float) size / 2;
		if (a <= 0) continue;
		RectF dst = {(float) x - h, (float) y - h, h * 2, h * 2};
		if (r[0]) {
			float k = r[0] * (float) M_PI / 180, cs = cosf(k), sn = sinf(k);
			dl_set_matrix(pt->l, mat_mul(pt->m, (Mat) {cs, sn, -sn, cs, (float) x, (float) y}));
			dst.x = dst.y = -h;
		}
		uint32_t rgb = (uint32_t) (c[0] * 255 + .5f) << 16 | (uint32_t) (c[1] * 255 + .5f) << 8 | (uint32_t) (c[2] * 255 + .5f);
		if (varied && !q->white) rgb = (rgb >> 4 & 0x0f0f0f) * 17; // few enough tints to keep
		Tex* tint = rgb == 0xffffff ? q->tex : ip_tint(q, rgb);
		if (tint) dl_image(pt->l, tint, src, dst, a, FILTER_LINEAR);
		else dl_mask(pt->l, q->mask ? q->mask : q->tex, dst, (uint32_t) (a * 255 + .5f) << 24 | rgb);
		if (r[0]) dl_set_matrix(pt->l, pt->m);
	}
}
static const ItemVt ip_vt = {.paint = ip_paint};
static void ip_init(QObj* o) { ((Item*) o)->vt = &ip_vt; }
static void ip_destroy(QObj* o) {
	Img* q = (Img*) o;
	if (q->req) img_cancel(q->req);
	q->req = NULL;
	ip_drop(q);
}

// ---- ItemParticle --------------------------------------------------------------------------------
enum { ITP_DELEGATE = EL_NSLOTS, ITP_FADE, ITP_NSLOTS };
typedef struct { int i; uint32_t gen; QObj* item; bool own, frozen; } Rider; // own: made here
typedef struct { Elem e; Vec(Rider) on; Vec(QObj*) wait; bool warned; } Itp;
static const PropDef itpa_props[] = {{0, "particle", T_OBJ, PF_RO}};
static const SigDef itpa_sigs[] = {{"attached", NULL}, {"detached", NULL}};
static TypeDef t_itemp_att = {.name = "ItemParticleAttached", .size = sizeof(QObj), .nslots = 1, PROPS(itpa_props), SIGS(itpa_sigs), .fl = TF_ATTACHED_ONLY};
static void rider_tell(Itp* q, QObj* item, const char* sig) {
	QObj* a = attached_get(item, &t_itemp, true);
	if (!a) return;
	obj_ref(a);
	set_obj(a, 0, &q->e.it.o);
	if (obj_alive(a)) emit_name(a, sig, 0, NULL);
	obj_unref(a);
}
static void rider_off(Itp* q, int k) {
	Rider r = q->on.d[k];
	vec_del(&q->on, k);
	if (obj_alive(r.item)) rider_tell(q, r.item, "detached");
	if (r.own && obj_alive(r.item)) obj_delete_later(r.item);
	obj_unref(r.item);
}
static bool itp_ok(const Itp* q, const Sys* s) { return obj_alive(&q->e.it.o) && obj_alive(&s->it.o) && q->e.sys == s; }
static void itp_prune(Sys* s, Itp* q) { // lets go of items whose particle has died
	for (int k = q->on.n - 1; k >= 0 && itp_ok(q, s); k = MIN(k, q->on.n) - 1) {
		Rider* r = &q->on.d[k];
		P* p = p_get(s->st, r->i, r->gen);
		if (!p || !lives(s->st, p) || p->claimed != q->e.serial || !obj_alive(r->item)) rider_off(q, k);
	}
}
static QObj* itp_make(Itp* q, bool* own) {
	*own = false;
	while (q->wait.n) {
		QObj* w = q->wait.d[0];
		vec_del(&q->wait, 0);
		if (obj_alive(w)) return w;
		obj_unref(w);
	}
	QObj *comp = slot_obj(&q->e.it.o, ITP_DELEGATE), *k = NULL;
	if (!comp) return NULL;
	Creation* cr = component_begin(comp, &q->e.it.o, NULL, JS_UNDEFINED, &k);
	if (!k) {
		if (cr) comp_finish(cr);
		return NULL;
	}
	obj_ref(k);
	if (as_item(k)) item_set_parent((Item*) k, &q->e.it, -1);
	if (cr) comp_finish(cr);
	*own = true;
	return k;
}
static void itp_place(Sys* s, Itp* q, int k) {
	Rider r = q->on.d[k];
	const P* p = p_get(s->st, r.i, r.gen);
	Item* it = as_item(r.item);
	if (!p || !it || !obj_alive(r.item) || r.frozen) return;
	double t = p->life > 0 ? age(s->st, p) / p->life : 1, ox = 0, oy = 0, x = cur_x(s->st, p), y = cur_y(s->st, p);
	item_map(&s->it, &q->e.it, &ox, &oy);
	obj_ref(r.item);
	if (q->e.it.o.v[ITP_FADE].b) set_real(r.item, IT_OPACITY, CLAMP(t < .2 ? t * 5 : t > .8 ? (1 - t) * 5 : 1, 0, 1));
	if (obj_alive(r.item)) item_set_pos(it, x - item_w(it) / 2 + ox, y - item_h(it) / 2 + oy);
	obj_unref(r.item);
}
static void itp_sync(Sys* s, Itp* q) {
	itp_prune(s, q);
	for (int i = 0; itp_ok(q, s) && i < s->st->n; i++) {
		P* p = &s->st->p[i];
		if (p->claimed || !lives(s->st, p) || !has(&q->e.gs, p->group)) continue;
		if (q->on.n >= DELEGATE_MAX) {
			if (!q->warned) warn("ItemParticle: more than %d items, the other particles stay empty", DELEGATE_MAX);
			q->warned = true;
			break;
		}
		uint32_t gen = p->gen;
		bool own;
		QObj* k = itp_make(q, &own);
		if (!k) break;
		p = itp_ok(q, s) ? p_get(s->st, i, gen) : NULL;
		if (!p || p->claimed || !obj_alive(k)) {
			if (own && obj_alive(k)) obj_delete_later(k);
			obj_unref(k);
			continue;
		}
		p->claimed = q->e.serial;
		vec_push(&q->on, ((Rider) {i, gen, k, own, false}));
		obj_ref(k);
		itp_place(s, q, q->on.n - 1);
		if (itp_ok(q, s) && obj_alive(k)) rider_tell(q, k, "attached");
		obj_unref(k);
	}
	for (int k = 0; itp_ok(q, s) && k < q->on.n; k++) itp_place(s, q, k);
}
static int itp_find(Itp* q, JSValueConst v) {
	QObj* o = js_obj(v);
	for (int k = 0; o && k < q->on.n; k++)
		if (q->on.d[k].item == o) return k;
	return -1;
}
static JSValue itp_freeze(QObj* o, int argc, JSValueConst* argv) {
	int k = itp_find((Itp*) o, ARG(0));
	if (k >= 0) ((Itp*) o)->on.d[k].frozen = true;
	return JS_UNDEFINED;
}
static JSValue itp_unfreeze(QObj* o, int argc, JSValueConst* argv) {
	int k = itp_find((Itp*) o, ARG(0));
	if (k >= 0) ((Itp*) o)->on.d[k].frozen = false;
	return JS_UNDEFINED;
}
static JSValue itp_take(QObj* o, int argc, JSValueConst* argv) {
	Itp* q = (Itp*) o;
	QObj* k = js_obj(ARG(0));
	if (!as_item(k) || q->wait.n >= DELEGATE_MAX || itp_find(q, ARG(0)) >= 0) return JS_UNDEFINED;
	obj_ref(k);
	if (JS_ToBool(js, ARG(1)) > 0) vec_ins(&q->wait, 0, k);
	else vec_push(&q->wait, k);
	return JS_UNDEFINED;
}
static JSValue itp_give(QObj* o, int argc, JSValueConst* argv) {
	Itp* q = (Itp*) o;
	int k = itp_find(q, ARG(0));
	if (k < 0) return JS_UNDEFINED;
	q->on.d[k].own = false;
	rider_off(q, k);
	return JS_UNDEFINED;
}
static void itp_clear(Itp* q, bool kill) {
	for (int i = 0; i < q->on.n; i++) {
		if (kill && q->on.d[i].own && obj_alive(q->on.d[i].item)) obj_delete_later(q->on.d[i].item);
		obj_unref(q->on.d[i].item);
	}
	vec_free(&q->on);
}
static void itp_destroy(QObj* o) {
	Itp* q = (Itp*) o;
	itp_clear(q, false);
	for (int i = 0; i < q->wait.n; i++) obj_unref(q->wait.d[i]);
	vec_free(&q->wait);
}

// ---- Emitters ------------------------------------------------------------------------------------
enum { EM_SHAPE = EL_NSLOTS, EM_ENABLED, EM_START, EM_RATE, EM_LIFE, EM_LIFEV, EM_MAX, EM_SIZE, EM_END, EM_SIZEV, EM_VEL, EM_ACC, EM_VFM, EM_NSLOTS };
enum { TR_FOLLOW = EM_NSLOTS, TR_RATE, TR_SHAPE, TR_H, TR_W, TR_NSLOTS };
typedef struct { int n; bool at; double x, y; } Burst;
typedef struct Emitter {
	Elem e;
	int live;                    // read by p_free: keep it right after e
	bool restart, fresh;         // was silent; not used since the system started (startTime applies)
	int cap;                     // immortal particles left to emit, -1 unlimited
	double pulse, last_t, last_em, last_x, last_y;
	Vec(Burst) bursts;
	Vec(struct { uint32_t gen; double last; }) trail; // TrailEmitter: per followed particle
} Emitter;
_Static_assert(offsetof(Emitter, live) == sizeof(Elem), "p_free");
static int sig_emit, sig_follow, sig_affect, sig_affected;

static int state_of(Sys* s, int gid) {
	for (int i = 0; i < s->states.n; i++)
		if (s->states.d[i]->gid == gid) return i;
	return -1;
}
enum { PG_SYSTEM, PG_NAME, PG_DUR, PG_DURV, PG_RANDOM, PG_TO, PG_KIDS, PG_NSLOTS };
static void enter(Sys* s, P* p, int gid) {
	p->group = (int16_t) gid;
	p->claimed = 0;
	int k = state_of(s, gid);
	const Val* v = k < 0 ? NULL : s->states.d[k]->o.v;
	p->next = v && v[PG_DUR].i >= 0 ? s->st->now + MAX(v[PG_DUR].i + vary(v[PG_DURV].i), 0) / 1000 : INFINITY;
}
static int em_count(const Emitter* e) {
	const Val* v = e->e.it.o.v;
	if (v[EM_MAX].i >= 0) return v[EM_MAX].i;
	double n = v[EM_RATE].d * ((double) v[EM_LIFE].i + v[EM_LIFEV].i) / 1000;
	return n >= 0 && n < LIVE_MAX ? (int) n : LIVE_MAX;
}
static bool em_flows(const Emitter* e) { return e->e.it.o.v[EM_ENABLED].b && e->e.it.o.v[EM_RATE].d > 0 && e->cap; }
static bool em_ready(const Emitter* e) { return !obj_isa(&e->e.it.o, &t_trail) && (em_flows(e) || e->pulse > 0 || e->bursts.n); }
// One particle; x, y in the emitter. -1: there is no room.
static int em_emit(Sys* s, Emitter* e, int gid, double t, Pt at, double mvx, double mvy, double ox, double oy) {
	const Val* v = e->e.it.o.v;
	if (v[EM_MAX].i >= 0 && e->live >= v[EM_MAX].i) return -1;
	int i = p_new(s);
	if (i < 0) return -1;
	P* p = &s->st->p[i];
	e->live++;
	p->em = e->e.serial;
	p->t = t;
	p->life = MAX((v[EM_LIFE].i + vary(v[EM_LIFEV].i)) / 1000, 0);
	if (p->life >= LIFE_MAX) {
		p->life = LIFE_MAX;
		if (e->cap < 0) e->cap = em_count(e);
		if (e->cap > 0) e->cap--;
	}
	Item* it = &e->e.it;
	Pt q = dir_sample(slot_obj(&it->o, EM_VEL), at.x, at.y, it, 0), a = dir_sample(slot_obj(&it->o, EM_ACC), at.x, at.y, it, 0);
	p->vx = q.x + mvx, p->vy = q.y + mvy;
	p->ax = a.x, p->ay = a.y;
	p->x = fin(at.x + ox), p->y = fin(at.y + oy);
	double sv = vary(v[EM_SIZEV].d);
	p->size = (float) MAX(fin(v[EM_SIZE].d + sv), 0);
	p->endsize = (float) MAX(fin((v[EM_END].d >= 0 ? v[EM_END].d : v[EM_SIZE].d) + sv), 0);
	enter(s, p, gid);
	looks_load(s, p);
	return i;
}
static JSValue handles(Store* st, const Ids* l) {
	JSValue a = js_array();
	for (int i = 0; i < l->n; i++) js_push(a, h_new(st, l->d[i]));
	return a;
}
static double skip_to(double pt, double end, double ratio) { // the next emission at or after `end`
	double k = ceil((end - pt) / ratio), r = pt + k * ratio;
	return isfinite(r) ? MAX(r, end) : end;
}
static bool em_burst_done(Emitter* e) { // one of the queued particles was dealt with
	if (--e->bursts.d[0].n <= 0) vec_del(&e->bursts, 0);
	return true;
}
static void em_window(Sys* s, Emitter* e) {
	Item* it = &e->e.it;
	const Val* v = it->o.v;
	double time = s->st->now, end = time, ex = fin(v[IT_X].d), ey = fin(v[IT_Y].d);
	bool on = v[EM_ENABLED].b, flows = em_flows(e);
	if (!flows && e->pulse <= 0 && !e->bursts.n) {
		e->restart = true;
		return;
	}
	if (e->restart) {
		e->last_x = ex, e->last_y = ey;
		e->last_t = e->last_em = time;
		if (e->fresh) e->last_em -= MAX(v[EM_START].i, 0) / 1000.;
		e->restart = false;
	}
	e->fresh = false;
	bool pulsing = e->pulse > 0;
	if (pulsing) {
		e->pulse -= time - e->last_t;
		if (e->pulse < 0) {
			if (!on) end += e->pulse;
			e->pulse = 0;
		}
	}
	double ratio = v[EM_RATE].d > 0 ? 1 / v[EM_RATE].d : INFINITY, pt = e->last_em, life = ((double) v[EM_LIFE].i + v[EM_LIFEV].i) / 1000;
	if (!flows && !pulsing) pt = end;
	if (pt + life < end) pt = end - life;
	double from = pt, dt = MAX(end - e->last_t, 1e-6), dex = ex - e->last_x, dey = ey - e->last_y, ox = 0, oy = 0;
	double vfm = fin(v[EM_VFM].d), w = fin(item_w(it)), h = fin(item_h(it));
	item_map(it, &s->it, &ox, &oy);
	QObj* shape = slot_obj(&it->o, EM_SHAPE);
	int gid = gid_of(s, str_c(v[EL_GROUPS].s));
	Ids out = {0};
	while ((pt < end && e->cap && ratio < INFINITY) || e->bursts.n) {
		double bx = -dex + dex * (pt - from) / dt, by = -dey + dey * (pt - from) / dt;
		bool burst = e->bursts.n;
		if (burst) {
			Burst b = e->bursts.d[0];
			bx = b.at ? b.x - ex : 0, by = b.at ? b.y - ey : 0;
		}
		int i = em_emit(s, e, gid, burst ? end : pt, extrude(shape, bx, by, w, h), vfm * dex / dt, vfm * dey / dt, ox, oy);
		if (i >= 0) vec_push(&out, i);
		if (burst) {
			if (i < 0) e->bursts.n = 0;
			else em_burst_done(e);
		} else if (i < 0) pt = skip_to(pt, end, ratio);
		else pt += ratio;
	}
	e->last_em = MIN(MAX(pt, end), end + ratio);
	e->last_t = time;
	e->last_x = ex, e->last_y = ey;
	if (out.n && sig_connected(&it->o, sig_emit)) {
		JSValue a = handles(s->st, &out);
		emit(&it->o, sig_emit, 1, (JSValueConst[]) {a});
		JS_FreeValue(js, a);
	}
	vec_free(&out);
}
static void trail_window(Sys* s, Emitter* e) {
	Item* it = &e->e.it;
	QObj* o = &it->o;
	Store* st = s->st;
	double time = st->now, dt = MAX(time - e->last_t, 0);
	e->last_t = time;
	bool on = o->v[EM_ENABLED].b || e->pulse > 0;
	if (e->pulse > 0) e->pulse = MAX(e->pulse - dt, 0);
	if (!on && !e->bursts.n) return;
	int follow = gid_of(s, str_c(o->v[TR_FOLLOW].s)), gid = gid_of(s, str_c(o->v[EL_GROUPS].s));
	for (int i = 0; obj_alive(&s->it.o) && obj_alive(o) && e->e.sys == s && i < st->n; i++) {
		P* f = &st->p[i];
		if (f->group != follow || !lives(st, f)) continue;
		if (e->trail.n <= i) {
			vec_grow(&e->trail, i + 1 - e->trail.n);
			memset(e->trail.d + e->trail.n, 0, (size_t) (i + 1 - e->trail.n) * sizeof *e->trail.d);
			e->trail.n = i + 1;
		}
		uint32_t fgen = f->gen;
		if (e->trail.d[i].gen != fgen + 1) e->trail.d[i].gen = fgen + 1, e->trail.d[i].last = f->t;
		const Val* v = o->v;
		double ox = 0, oy = 0, w = fin(item_w(it)), h = fin(item_h(it));
		item_map(it, &s->it, &ox, &oy);
		if ((w > 0 || h > 0) && !within(slot_obj(o, EM_SHAPE), ox, oy, w, h, cur_x(st, f), cur_y(st, f))) {
			e->trail.d[i].last = time;
			continue;
		}
		double ratio = on && v[TR_RATE].d > 0 ? 1 / v[TR_RATE].d : INFINITY, life = ((double) v[EM_LIFE].i + v[EM_LIFEV].i) / 1000;
		double pt = MAX(e->trail.d[i].last, f->t), vfm = fin(v[EM_VFM].d);
		if (pt + life < time) pt = time - life;
		Ids out = {0};
		while ((pt < time && e->cap && ratio < INFINITY) || e->bursts.n) {
			bool burst = e->bursts.n;
			f = &st->p[i];
			double a = (burst ? time : pt) - f->t, size = cur_size(st, f), ew = v[TR_W].d < 0 ? size : fin(v[TR_W].d), eh = v[TR_H].d < 0 ? size : fin(v[TR_H].d);
			Pt at = extrude(slot_obj(o, TR_SHAPE), f->x + f->vx * a + .5 * f->ax * a * a - ox - ew / 2, f->y + f->vy * a + .5 * f->ay * a * a - oy - eh / 2, ew, eh);
			int k = em_emit(s, e, gid, burst ? time : pt, at, vfm * f->vx, vfm * f->vy, ox, oy);
			if (k >= 0) vec_push(&out, k);
			if (burst) {
				if (k < 0) e->bursts.n = 0;
				else em_burst_done(e);
			} else if (k < 0) pt = skip_to(pt, time, ratio);
			else pt += ratio;
		}
		e->trail.d[i].last = MIN(pt, time + ratio);
		if (out.n && (sig_connected(o, sig_follow) || sig_connected(o, sig_emit))) {
			JSValue a = handles(st, &out), b = h_new(st, i);
			st->refs++;
			emit(o, sig_follow, 2, (JSValueConst[]) {a, b});
			if (obj_alive(o)) emit(o, sig_emit, 1, (JSValueConst[]) {a});
			JS_FreeValue(js, a);
			JS_FreeValue(js, b);
			bool gone = st->refs == 1;
			store_unref(st);
			if (gone) {
				vec_free(&out);
				return;
			}
		}
		vec_free(&out);
	}
}
static JSValue em_burst(QObj* o, int argc, JSValueConst* argv) {
	Emitter* e = (Emitter*) o;
	double n = js_num(ARG(0)), x = js_num(ARG(1)), y = js_num(ARG(2));
	if (e->bursts.n >= BURSTS_MAX) return JS_UNDEFINED;
	Burst b = {n >= 1 ? (int) MIN(n, LIVE_MAX) : 1, isfinite(x) && isfinite(y), x, y};
	vec_push(&e->bursts, b);
	if (e->e.sys) wake(e->e.sys);
	return JS_UNDEFINED;
}
static JSValue em_pulse(QObj* o, int argc, JSValueConst* argv) {
	Emitter* e = (Emitter*) o;
	double ms = js_num(ARG(0));
	if (o->v[EM_ENABLED].b || !(ms > 0)) return JS_UNDEFINED;
	e->pulse = MIN(ms, 1e9) / 1000;
	if (e->e.sys) wake(e->e.sys);
	return JS_UNDEFINED;
}
static void em_changed(QObj* o, int slot) {
	if (((Elem*) o)->sys) wake(((Elem*) o)->sys);
}
static void em_init(QObj* o) {
	Emitter* e = (Emitter*) o;
	e->cap = -1;
	e->restart = e->fresh = true;
	slot_store(o, EM_VEL, v_obj(obj_new(&t_point, o)));
	slot_store(o, EM_ACC, v_obj(obj_new(&t_point, o)));
	if (!sig_emit) sig_emit = sig_find(o, "emitParticles");
	if (!sig_follow && o->type == &t_trail) sig_follow = sig_find(o, "emitFollowParticles");
}
static void em_destroy(QObj* o) {
	vec_free(&((Emitter*) o)->bursts);
	vec_free(&((Emitter*) o)->trail);
}

// ---- Affectors -----------------------------------------------------------------------------------
enum { AF_HIT = EL_NSLOTS, AF_ENABLED, AF_ONCE, AF_SHAPE, AF_NSLOTS };
enum { AFC_REL = AF_NSLOTS, AFC_POS, AFC_VEL, AFC_ACC, AFC_NSLOTS };
enum { AFA_LEFT = AF_NSLOTS, AFA_ADV, AFA_NSLOTS };
enum { AFT_STR = AF_NSLOTS, AFT_X, AFT_Y, AFT_PARAM, AFT_PROP, AFT_NSLOTS };
enum { AFF_FACTOR = AF_NSLOTS, AFF_THR, AFF_NSLOTS };
enum { AFG_MAG = AF_NSLOTS, AFG_ACC, AFG_ANGLE, AFG_NSLOTS };
enum { AFU_STR = AF_NSLOTS, AFU_SRC, AFU_NSLOTS };
enum { AFW_PACE = AF_NSLOTS, AFW_XV, AFW_YV, AFW_PARAM, AFW_NSLOTS };
enum { AFO_GOAL = AF_NSLOTS, AFO_JUMP, AFO_STATES, AFO_NSLOTS };
enum { PH_POS, PH_VEL, PH_ACC };
typedef struct Aff Aff;
struct Aff {
	Elem e;
	bool (*fn)(Aff* a, Sys* s, P* p, double dt); // true: it changed the particle
	bool step;             // depends on the time: long frames are cut up
	double ox, oy;         // where it is in the system
	QObj* null;            // Affector: the vector standing for "not set"
	Vec(uint32_t) once;    // generation + 1 of the particles done, by slot
};
static bool af_vector(Aff* a, int slot, Pt* out, P* p, Sys* s) {
	QObj* d = slot_obj(&a->e.it.o, slot);
	if (!d || d == a->null) return false;
	*out = dir_sample(d, cur_x(s->st, p), cur_y(s->st, p), &s->it, 0);
	return true;
}
static bool af_custom(Aff* a, Sys* s, P* p, double dt) {
	bool rel = a->e.it.o.v[AFC_REL].b, any = false;
	Pt q;
	if (af_vector(a, AFC_ACC, &q, p, s)) {
		put_acc(s->st, p, rel ? p->ax + q.x * dt : q.x, rel ? p->ay + q.y * dt : q.y);
		any = true;
	}
	if (af_vector(a, AFC_VEL, &q, p, s)) {
		put_vel(s->st, p, rel ? cur_vx(s->st, p) + q.x * dt : q.x, rel ? cur_vy(s->st, p) + q.y * dt : q.y);
		any = true;
	}
	if (af_vector(a, AFC_POS, &q, p, s)) {
		put_pos(s->st, p, rel ? cur_x(s->st, p) + q.x * dt : q.x, rel ? cur_y(s->st, p) + q.y * dt : q.y);
		any = true;
	}
	return any;
}
static bool af_age(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	double left = MAX(v[AFA_LEFT].i, 0) / 1000., x = cur_x(s->st, p), y = cur_y(s->st, p), vx = cur_vx(s->st, p), vy = cur_vy(s->st, p);
	p->t = s->st->now - (p->life - left);
	if (!v[AFA_ADV].b && left > 0) put(s->st, p, x, y, vx, vy, p->ax, p->ay);
	return true;
}
static bool shift(Store* st, P* p, int what, double dx, double dy) {
	if (what == PH_POS) p->x += dx, p->y += dy;
	else if (what == PH_ACC) put_acc(st, p, p->ax + dx, p->ay + dy);
	else put_vel(st, p, cur_vx(st, p) + dx, cur_vy(st, p) + dy);
	return true;
}
static bool af_attract(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	double k = v[AFT_STR].d;
	if (!k) return false;
	double dx = v[AFT_X].d + a->ox - cur_x(s->st, p), dy = v[AFT_Y].d + a->oy - cur_y(s->st, p), r = hypot(dx, dy);
	switch (v[AFT_PROP].i) {
	case 1: k *= MAX(r, 1); break;
	case 2: k *= MAX(r * r, 1); break;
	case 3: k /= MAX(r, 1); break;
	case 4: k /= MAX(r * r, 1); break;
	default: break;
	}
	Pt d = polar(atan2(dy, dx), k * dt);
	return shift(s->st, p, v[AFT_PARAM].i, d.x, d.y);
}
static bool af_friction(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	double k = v[AFF_FACTOR].d, thr = v[AFF_THR].d, vx = cur_vx(s->st, p), vy = cur_vy(s->st, p);
	if (!k || (!vx && !vy)) return false;
	double nx = vx - vx * k * dt, ny = vy - vy * k * dt;
	bool fx = signbit(vx) != signbit(nx), fy = signbit(vy) != signbit(ny);
	if (!thr) {
		if (fx) nx = 0;
		if (fy) ny = 0;
	} else {
		if (hypot(vx, vy) <= thr + 1e-5) return false;
		if (hypot(nx, ny) <= thr + 1e-5 || fx || fy) {
			double m = hypot(vx, vy);
			nx = thr * vx / m, ny = thr * vy / m;
		}
	}
	put_vel(s->st, p, nx, ny);
	return true;
}
static bool af_gravity(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	if (!v[AFG_MAG].d) return false;
	Pt d = polar(v[AFG_ANGLE].d * M_PI / 180, v[AFG_MAG].d * dt);
	return shift(s->st, p, PH_VEL, d.x, d.y);
}
static bool af_wander(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	double d[2] = {vary(v[AFW_PACE].d) * dt, vary(v[AFW_PACE].d) * dt}, lim[2] = {v[AFW_XV].d, v[AFW_YV].d};
	int what = v[AFW_PARAM].i;
	double cur[2] = {what == PH_POS ? cur_x(s->st, p) : what == PH_ACC ? p->ax : cur_vx(s->st, p), what == PH_POS ? cur_y(s->st, p) : what == PH_ACC ? p->ay : cur_vy(s->st, p)};
	for (int i = 0; i < 2; i++)
		if (!(lim[i] > fabs(cur[i] + d[i]))) d[i] = 0;
	return shift(s->st, p, what, d[0], d[1]);
}
static double lattice(int x, int y) {
	uint32_t h = (uint32_t) x * 374761393u + (uint32_t) y * 668265263u;
	h = (h ^ h >> 13) * 1274126177u;
	return (double) ((h ^ h >> 16) & 0xffff) / 65535;
}
static double noise(double x, double y) { // 0..1, smooth, features of about one unit
	double fx = floor(x), fy = floor(y), u = x - fx, w = y - fy;
	int ix = (int) fx, iy = (int) fy;
	u = u * u * (3 - 2 * u), w = w * w * (3 - 2 * w);
	double a = lattice(ix, iy), b = lattice(ix + 1, iy), c = lattice(ix, iy + 1), d = lattice(ix + 1, iy + 1);
	return a + (b - a) * u + (c - a) * w + (a - b - c + d) * u * w;
}
static double field(double x, double y) { return noise(x / 32, y / 32) * .6 + noise(x / 11 + 40, y / 11) * .3 + noise(x / 4, y / 4 + 70) * .1; }
static bool af_turbulence(Aff* a, Sys* s, P* p, double dt) {
	double w = item_w(&a->e.it), h = item_h(&a->e.it), k = a->e.it.o.v[AFU_STR].d * dt, x = cur_x(s->st, p) - a->ox, y = cur_y(s->st, p) - a->oy;
	if (!(w > 0 || h > 0) || !(fabs(x) < 1e6 && fabs(y) < 1e6)) return false;
	double f = field(x, y);
	return shift(s->st, p, PH_VEL, (field(x - 1, y) - f) * k, (f - field(x, y - 1)) * k);
}
static bool af_goal(Aff* a, Sys* s, P* p, double dt) {
	const Val* v = a->e.it.o.v;
	int g = gid_of(s, str_c(v[AFO_GOAL].s));
	if (p->group == g) return false;
	if (!v[AFO_JUMP].b) {
		bool news = p->goal != g;
		p->goal = (int16_t) g;
		return news;
	}
	enter(s, p, g);
	p->goal = -1;
	p->cowner = p->rowner = 0;
	looks_load(s, p);
	return true;
}
static bool collides(Aff* a, const Store* st, int self) {
	const P* p = &st->p[self];
	double x = cur_x(st, p), y = cur_y(st, p), r = cur_size(st, p) / 2;
	for (int i = 0; i < st->n; i++) {
		const P* q = &st->p[i];
		if (i == self || !has(&a->e.hit, q->group) || !lives(st, q)) continue;
		double d = r + cur_size(st, q) / 2;
		if (fabs(cur_x(st, q) - x) < d && fabs(cur_y(st, q) - y) < d) return true;
	}
	return false;
}
static bool af_wants(Aff* a, const Store* st, int i) {
	const P* p = &st->p[i];
	if (!lives(st, p) || (a->e.gs.n && !has(&a->e.gs, p->group))) return false;
	QObj* o = &a->e.it.o;
	if (o->v[AF_ONCE].b && i < a->once.n && a->once.d[i] == p->gen + 1) return false;
	double w = item_w(&a->e.it), h = item_h(&a->e.it);
	if (w && h && !within(slot_obj(o, AF_SHAPE), a->ox, a->oy, w, h, cur_x(st, p), cur_y(st, p))) return false;
	return !a->e.hit.n || collides(a, st, i);
}
static void af_done(Aff* a, int i, uint32_t gen) {
	if (!a->e.it.o.v[AF_ONCE].b) return;
	while (a->once.n <= i) vec_push(&a->once, 0);
	a->once.d[i] = gen + 1;
}
static bool af_ok(const Aff* a, const Sys* s) { return obj_alive(&s->it.o) && obj_alive(&a->e.it.o) && a->e.sys == s; }
static void af_tell(Aff* a, const Store* st, const P* p) {
	JSValue v[2] = {JS_NewFloat64(js, cur_x(st, p)), JS_NewFloat64(js, cur_y(st, p))};
	emit(&a->e.it.o, sig_affected, 2, (JSValueConst*) v);
}
static void af_run(Sys* s, Aff* a, double dt) {
	QObj* o = &a->e.it.o;
	Store* st = s->st;
	const Val* v = o->v;
	if (!v[AF_ENABLED].b) return;
	if (v[AF_ONCE].b) dt = 1; // as if it had worked for a second
	a->ox = a->oy = 0;
	item_map(&a->e.it, &s->it, &a->ox, &a->oy);
	bool hear = sig_connected(o, sig_affected), custom = a->fn == af_custom;
	if (custom && sig_connected(o, sig_affect)) {
		Ids l = {0}, gens = {0};
		for (int i = 0; i < st->n; i++)
			if (af_wants(a, st, i)) {
				vec_push(&l, i);
				vec_push(&gens, (int) st->p[i].gen);
			}
		if (l.n) {
			JSValue arg[2] = {handles(st, &l), JS_NewFloat64(js, dt)};
			emit(o, sig_affect, 2, (JSValueConst*) arg);
			JS_FreeValue(js, arg[0]);
		}
		for (int k = 0; k < l.n && af_ok(a, s); k++) {
			P* p = p_get(st, l.d[k], (uint32_t) gens.d[k]);
			if (!p || !p->update) continue;
			p->update = false;
			af_done(a, l.d[k], p->gen);
			if (hear) af_tell(a, st, p);
		}
		vec_free(&l);
		vec_free(&gens);
		return;
	}
	// Nothing but onAffected: every particle in reach is reported
	bool just = custom && hear;
	for (int i = AFC_POS; custom && i <= AFC_ACC; i++)
		if (slot_obj(o, i) && slot_obj(o, i) != a->null) just = false;
	double real = st->now;
	for (int i = 0; af_ok(a, s) && i < st->n; i++) {
		if (!af_wants(a, st, i)) continue;
		P* p = &st->p[i];
		bool hit = just;
		double left = dt;
		if (a->step && !v[AF_ONCE].b && dt > SLICE * 1.5) {
			st->now = real - dt;
			for (; left > SLICE; left -= SLICE) {
				st->now += SLICE;
				if (p->t <= st->now) hit |= a->fn(a, s, p, SLICE);
			}
			st->now = real;
		}
		if (!just) hit |= a->fn(a, s, p, left);
		if (!hit) continue;
		af_done(a, i, p->gen);
		if (hear) af_tell(a, st, p);
	}
}
static void aff_init(QObj* o) {
	slot_store(o, AF_HIT, v_js(js_array()));
	slot_store(o, AF_SHAPE, v_obj(obj_new(&t_rect, o)));
	if (!sig_affected) sig_affected = sig_find(o, "affected");
}
static void aff_destroy(QObj* o) { vec_free(&((Aff*) o)->once); }
#define AF_INIT(id, f, s) \
	static void id(QObj* o) { \
		((Aff*) o)->fn = f; \
		((Aff*) o)->step = s; \
	}
AF_INIT(age_init, af_age, false)
AF_INIT(attract_init, af_attract, true)
AF_INIT(friction_init, af_friction, true)
AF_INIT(gravity_init, af_gravity, true)
AF_INIT(turb_init, af_turbulence, true)
AF_INIT(wander_init, af_wander, true)
AF_INIT(goal_init, af_goal, false)
static bool af_nothing(Aff* a, Sys* s, P* p, double dt) { return false; }
AF_INIT(sprite_init, af_nothing, false)
static void custom_init(QObj* o) {
	Aff* a = (Aff*) o;
	a->fn = af_custom;
	a->step = true;
	a->null = obj_new(&t_point, o); // a child: lives as long
	for (int i = AFC_POS; i <= AFC_ACC; i++) slot_store(o, i, v_obj(a->null));
	if (!sig_affect) sig_affect = sig_find(o, "affectParticles");
}
static bool gravity_set(QObj* o, int slot, const Val* v) { // magnitude and acceleration are the same
	if (o->v[AFG_MAG].d == v->d) return true;
	slot_store(o, AFG_MAG, *v);
	slot_store(o, AFG_ACC, *v);
	slot_notify(o, AFG_MAG);
	if (obj_alive(o)) slot_notify(o, AFG_ACC);
	return true;
}

// ---- ParticleGroup -------------------------------------------------------------------------------
static int hops(Sys* s, int from, int goal) { // steps along the `to` paths; INT32_MAX: none leads there
	if (from == goal) return 0;
	int n = s->names.n, head = 0, best = INT32_MAX;
	int* dist = xcalloc((size_t) n, sizeof *dist);
	Ids q = {0};
	vec_push(&q, from);
	dist[from] = 1;
	while (head < q.n && best == INT32_MAX) {
		int g = q.d[head++], k = state_of(s, g);
		if (k < 0) continue;
		const Pg* pg = s->states.d[k];
		for (int i = 0; i < pg->to.n; i++) {
			int t = pg->to.d[i].g;
			if (dist[t]) continue;
			dist[t] = dist[g] + 1;
			if (t == goal) best = dist[t] - 1;
			vec_push(&q, t);
		}
	}
	vec_free(&q);
	free(dist);
	return best;
}
static void move_on(Sys* s, P* p) { // its time in the group is over
	int k = state_of(s, p->group), next = p->group;
	const Pg* g = k < 0 ? NULL : s->states.d[k];
	if (g && g->to.n) {
		int best = INT32_MAX;
		if (p->goal >= 0 && p->goal != p->group)
			for (int i = 0; i < g->to.n; i++) {
				int d = hops(s, g->to.d[i].g, p->goal);
				if (d < best) best = d, next = g->to.d[i].g;
			}
		if (best == INT32_MAX) {
			double sum = 0;
			for (int i = 0; i < g->to.n; i++) sum += g->to.d[i].w;
			double r = rnd() * sum;
			for (int i = 0; i < g->to.n && r >= 0; r -= g->to.d[i++].w)
				if (g->to.d[i].w > 0) next = g->to.d[i].g;
		}
	}
	uint32_t claimed = p->claimed;
	bool stays = next == p->group;
	enter(s, p, next);
	if (stays) p->claimed = claimed;
	else {
		p->cowner = p->rowner = 0;
		looks_load(s, p);
	}
}
static void pg_read(Pg* g) {
	g->to.n = 0;
	g->gid = -1;
	if (!g->sys) return;
	g->gid = gid_of(g->sys, str_c(g->o.v[PG_NAME].s));
	JSValueConst m = val_js(&g->o.v[PG_TO]);
	if (!JS_IsObject(m)) return;
	JSPropertyEnum* e;
	uint32_t n;
	if (JS_GetOwnPropertyNames(js, &e, &n, m, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) return js_report("ParticleGroup.to");
	for (uint32_t i = 0; i < n && i < GROUPS_MAX; i++) {
		const char* k = JS_AtomToCString(js, e[i].atom);
		double w = k ? js_prop_num(m, k, 0) : 0;
		if (k) vec_push(&g->to, ((typeof(*g->to.d)) {gid_of(g->sys, k), w > 0 && isfinite(w) ? w : 0}));
		JS_FreeCString(js, k);
	}
	JS_FreePropertyEnum(js, e, n);
}
static void pg_changed(QObj* o, int slot) { pg_read((Pg*) o); }
static void pg_adopt(Pg* g) { // its children work in the system, on this group
	QObj* o = &g->o;
	while (obj_alive(o) && g->sys && g->kids.n) {
		QObj* k = g->kids.d[0];
		vec_del(&g->kids, 0);
		if (obj_alive(k) && (obj_isa(k, &t_emitter) || obj_isa(k, &t_affector) || obj_isa(k, &t_imagep) || obj_isa(k, &t_itemp))) {
			const char* name = str_c(o->v[PG_NAME].s);
			if (obj_isa(k, &t_trail)) set_str(k, TR_FOLLOW, name);
			else if (obj_isa(k, &t_emitter)) set_str(k, EL_GROUPS, name);
			else set_js(k, EL_GROUPS, js_str(name));
			if (obj_alive(k) && g->sys) item_set_parent((Item*) k, &g->sys->it, -1);
			if (obj_alive(k) && g->sys) set_obj(k, EL_SYSTEM, &g->sys->it.o);
		} else if (obj_alive(k)) warn("ParticleGroup: %s has no place in a particle system", k->type->name);
		obj_unref(k);
	}
}
static void pg_append(QObj* o, int slot, QObj* k) {
	Pg* g = (Pg*) o;
	obj_ref(k);
	vec_push(&g->kids, k);
	if (o->fl & OF_COMPLETE) pg_adopt(g);
}
static void pg_system(QObj* o, int slot) {
	Pg* g = (Pg*) o;
	QObj* n = slot_obj(o, PG_SYSTEM);
	Sys* s = n && obj_isa(n, &t_sys) ? (Sys*) n : NULL;
	if (s == g->sys) return;
	for (int i = 0; g->sys && i < g->sys->states.n; i++)
		if (g->sys->states.d[i] == g) {
			vec_del(&g->sys->states, i);
			break;
		}
	g->sys = s;
	if (s) vec_push(&s->states, g);
	pg_read(g);
	if (o->fl & OF_COMPLETE) pg_adopt(g);
}
static void pg_init(QObj* o) {
	slot_store(o, PG_TO, v_js(JS_NewObject(js)));
	((Pg*) o)->gid = -1;
}
static void pg_complete(QObj* o) {
	if (!((Pg*) o)->sys && o->parent && obj_isa(o->parent, &t_sys)) set_obj(o, PG_SYSTEM, o->parent);
	if (obj_alive(o)) pg_adopt((Pg*) o);
}
static void pg_destroy(QObj* o) {
	Pg* g = (Pg*) o;
	for (int i = 0; g->sys && i < g->sys->states.n; i++)
		if (g->sys->states.d[i] == g) {
			vec_del(&g->sys->states, i);
			break;
		}
	g->sys = NULL;
	for (int i = 0; i < g->kids.n; i++) obj_unref(g->kids.d[i]);
	vec_free(&g->kids);
	vec_free(&g->to);
}

// ---- Membership ----------------------------------------------------------------------------------
static void elem_leave(Elem* e) {
	Sys* s = e->sys;
	if (!s) return;
	typeof(&s->ems) l[] = {&s->ems, (void*) &s->affs, (void*) &s->pts};
	for (int k = 0; k < LEN(l); k++)
		for (int i = l[k]->n - 1; i >= 0; i--)
			if (l[k]->d[i] == e) vec_del(l[k], i);
	e->sys = NULL;
}
static void elem_system(QObj* o, int slot) {
	Elem* e = (Elem*) o;
	QObj* n = slot_obj(o, EL_SYSTEM);
	Sys* s = n && obj_isa(n, &t_sys) ? (Sys*) n : NULL;
	if (s == e->sys) return;
	elem_leave(e);
	e->sys = s;
	bool em = obj_isa(o, &t_emitter), aff = obj_isa(o, &t_affector);
	if (em) ((Emitter*) e)->live = 0, ((Emitter*) e)->restart = ((Emitter*) e)->fresh = true, ((Emitter*) e)->trail.n = 0;
	if (em || aff) e->serial = ++serials; // the particles of the old system are not counted here
	if (aff) ((Aff*) e)->once.n = 0;
	if (!s) return;
	if (em) vec_push(&s->ems, e);
	else if (aff) vec_push(&s->affs, e);
	else vec_push(&s->pts, e);
	if (!em) ids_read(s, &o->v[EL_GROUPS], &e->gs);
	if (!em && !aff && !e->gs.n) vec_push(&e->gs, 0);
	if (aff) ids_read(s, &o->v[AF_HIT], &e->hit);
	wake(s);
}
static void elem_init(QObj* o) { ((Elem*) o)->serial = ++serials; }
static void listed_init(QObj* o) { slot_store(o, EL_GROUPS, v_js(js_array())); }
static void elem_complete(QObj* o) {
	Elem* e = (Elem*) o;
	Item* p = e->it.par;
	if (!e->sys && p && obj_isa(&p->o, &t_sys)) set_obj(o, EL_SYSTEM, &p->o);
}
static void elem_destroy(QObj* o) {
	elem_leave((Elem*) o);
	vec_free(&((Elem*) o)->gs);
	vec_free(&((Elem*) o)->hit);
}
static bool painter_groups(QObj* o, int slot, const Val* v) {
	Elem* e = (Elem*) o;
	obj_ref(o);
	names_set(o, slot, v);
	if (obj_alive(o) && e->sys && !e->gs.n) vec_push(&e->gs, 0); // no groups: the default one
	obj_unref(o);
	return true;
}

// ---- ParticleSystem ------------------------------------------------------------------------------
static bool sys_ready(const Sys* s) {
	if (s->st->live || !s->it.o.v[PS_EMPTY].b) return true;
	for (int i = 0; i < s->ems.n; i++)
		if (em_ready((Emitter*) s->ems.d[i])) return true;
	return false;
}
static void sys_tick(void* ud, double now);
static void wake(Sys* s) {
	QObj* o = &s->it.o;
	bool on = o->fl & OF_COMPLETE && !(o->fl & (OF_DEAD | OF_DESTROYING)) && o->v[PS_RUNNING].b && !o->v[PS_PAUSED].b;
	if (!on) return anim_tick_stop(&s->tick);
	if (s->tick.on || !sys_ready(s)) return;
	s->tick.fn = sys_tick;
	s->tick.ud = s;
	s->last = now_ms();
	anim_tick_start(&s->tick);
}
static bool sys_on(const Sys* s) { return obj_alive(&s->it.o) && s->tick.on; }
static void sys_tick(void* ud, double now) {
	Sys* s = ud;
	QObj* o = ud;
	Store* st = s->st;
	double dt = CLAMP(now - s->last, 0, 1000) / 1000;
	s->last = now;
	obj_ref(o);
	st->refs++;
	st->now += dt;
	for (int i = 0; i < s->pts.n; i++) { // frozen items do not age
		Itp* q = (Itp*) s->pts.d[i];
		if (!obj_isa(&q->e.it.o, &t_itemp)) continue;
		for (int k = 0; k < q->on.n; k++) {
			P* p = q->on.d[k].frozen ? p_get(st, q->on.d[k].i, q->on.d[k].gen) : NULL;
			if (p) p->t += dt;
		}
	}
	for (int i = st->n - 1; i >= 0; i--)
		if (i < st->n && st->p[i].live && !lives(st, &st->p[i])) p_free(s, i);
	bool empty = !st->live;
	for (int i = 0; i < st->n; i++)
		if (st->p[i].live && st->p[i].next <= st->now) move_on(s, &st->p[i]);
	for (int i = 0; sys_on(s) && i < s->ems.n; i++) {
		QObj* e = obj_ref(&s->ems.d[i]->it.o);
		if (obj_isa(e, &t_trail)) trail_window(s, (Emitter*) e);
		else em_window(s, (Emitter*) e);
		obj_unref(e);
	}
	for (int i = 0; sys_on(s) && i < s->affs.n; i++) {
		QObj* a = obj_ref(&s->affs.d[i]->it.o);
		af_run(s, (Aff*) a, dt);
		obj_unref(a);
	}
	for (int i = 0; sys_on(s) && i < s->pts.n; i++) {
		QObj* q = obj_ref(&s->pts.d[i]->it.o);
		if (obj_isa(q, &t_itemp)) itp_sync(s, (Itp*) q);
		else {
			Img* m = (Img*) q;
			bool any = false;
			for (int k = 0; k < st->n && !any; k++) any = st->p[k].live && has(&m->e.gs, st->p[k].group);
			if (any || m->had) item_update(&m->e.it);
			m->had = any;
		}
		obj_unref(q);
	}
	if (sys_on(s)) set_bool(o, PS_EMPTY, empty);
	if (sys_on(s) && !sys_ready(s)) anim_tick_stop(&s->tick);
	store_unref(st);
	obj_unref(o);
}
static void sys_reset(Sys* s) {
	QObj* o = &s->it.o;
	Store* st = s->st;
	for (int i = st->n - 1; i >= 0; i--)
		if (i < st->n && st->p[i].live) p_free(s, i);
	for (int i = 0; i < s->ems.n; i++) {
		Emitter* e = (Emitter*) s->ems.d[i];
		e->restart = e->fresh = true;
		e->cap = -1;
	}
	obj_ref(o);
	for (int i = 0; obj_alive(o) && i < s->pts.n; i++) {
		QObj* q = obj_ref(&s->pts.d[i]->it.o);
		if (obj_isa(q, &t_itemp)) itp_prune(s, (Itp*) q);
		else item_update((Item*) q);
		obj_unref(q);
	}
	if (obj_alive(o) && !s->st->live) set_bool(o, PS_EMPTY, true);
	if (obj_alive(o)) wake(s);
	obj_unref(o);
}
static void sys_running(QObj* o, int slot) {
	if (!(o->fl & OF_COMPLETE)) return;
	obj_ref(o);
	set_bool(o, PS_PAUSED, false);
	if (obj_alive(o)) sys_reset((Sys*) o);
	if (obj_alive(o)) wake((Sys*) o);
	obj_unref(o);
}
static void sys_paused(QObj* o, int slot) { wake((Sys*) o); }
static JSValue sys_start(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, PS_RUNNING, true), JS_UNDEFINED; }
static JSValue sys_stop(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, PS_RUNNING, false), JS_UNDEFINED; }
static JSValue sys_restart(QObj* o, int argc, JSValueConst* argv) {
	set_bool(o, PS_RUNNING, false);
	if (obj_alive(o)) set_bool(o, PS_RUNNING, true);
	return JS_UNDEFINED;
}
static JSValue sys_pause(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, PS_PAUSED, true), JS_UNDEFINED; }
static JSValue sys_resume(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, PS_PAUSED, false), JS_UNDEFINED; }
static JSValue sys_reset_js(QObj* o, int argc, JSValueConst* argv) { return sys_reset((Sys*) o), JS_UNDEFINED; }
static void sys_init(QObj* o) {
	Sys* s = (Sys*) o;
	s->st = xcalloc(1, sizeof *s->st);
	s->st->refs = 1;
	gid_of(s, "");
}
static void sys_complete(QObj* o) { wake((Sys*) o); }
static void sys_destroy(QObj* o) {
	Sys* s = (Sys*) o;
	Store* st = s->st;
	anim_tick_stop(&s->tick);
	for (int i = 0; i < s->pts.n; i++)
		if (obj_isa(&s->pts.d[i]->it.o, &t_itemp)) itp_clear((Itp*) s->pts.d[i], true);
		else item_update(&s->pts.d[i]->it);
	for (int i = 0; i < s->ems.n; i++) s->ems.d[i]->sys = NULL;
	for (int i = 0; i < s->affs.n; i++) s->affs.d[i]->sys = NULL;
	for (int i = 0; i < s->pts.n; i++) s->pts.d[i]->sys = NULL;
	for (int i = 0; i < s->states.n; i++) s->states.d[i]->sys = NULL;
	for (int i = 0; i < s->names.n; i++) free(s->names.d[i]);
	vec_free(&s->names);
	vec_free(&s->ems);
	vec_free(&s->affs);
	vec_free(&s->pts);
	vec_free(&s->states);
	live_all -= st->live;
	free(st->p);
	*st = (Store) {.refs = st->refs}; // particles still held by scripts read as gone
	store_unref(st);
}

// ---- Type tables ---------------------------------------------------------------------------------
#define MOD .module = "QtQuick.Particles"
#define REAL(s, n) {s, n, T_REAL}
static const PropDef sys_props[] = {{PS_RUNNING, "running", T_BOOL, .def = 1, .changed = sys_running}, {PS_PAUSED, "paused", T_BOOL, .changed = sys_paused}, {PS_EMPTY, "empty", T_BOOL, PF_RO, .def = 1}};
static const MethodDef sys_methods[] = {{"start", sys_start, 0}, {"stop", sys_stop, 0}, {"restart", sys_restart, 0}, {"pause", sys_pause, 0}, {"resume", sys_resume, 0}, {"reset", sys_reset_js, 0}};
static TypeDef t_sys = {.name = "ParticleSystem", MOD, .super = &t_item, .size = sizeof(Sys), .nslots = PS_NSLOTS, PROPS(sys_props), METHODS(sys_methods), .init = sys_init, .complete = sys_complete, .destroy = sys_destroy};

static const PropDef elem_props[] = {{EL_SYSTEM, "system", T_OBJ, .changed = elem_system}};
static TypeDef t_elem = {.name = "ParticleElement", .super = &t_item, .size = sizeof(Elem), .nslots = EL_GROUPS, PROPS(elem_props), .init = elem_init, .complete = elem_complete, .destroy = elem_destroy};
static const PropDef painter_props[] = {{EL_GROUPS, "groups", T_VAR, .set = painter_groups}};
static TypeDef t_painter = {.name = "ParticlePainter", MOD, .super = &t_elem, .size = sizeof(Elem), .nslots = EL_NSLOTS, PROPS(painter_props), .fl = TF_UNCREATABLE, .init = listed_init};

static const PropDef ip_props[] = {{IP_SRC, "source", T_URL, .changed = ip_source}, {IP_SPRITES, "sprites", T_LIST}, {IP_STATUS, "status", T_INT, PF_RO}, {IP_CTAB, "colorTable", T_URL}, {IP_STAB, "sizeTable", T_URL}, {IP_OTAB, "opacityTable", T_URL},
    {IP_COLOR, "color", T_COLOR, .def = 0xff000000, .set = ip_set_color}, REAL(IP_CV, "colorVariation"), REAL(IP_RV, "redVariation"), REAL(IP_GV, "greenVariation"), REAL(IP_BV, "blueVariation"), {IP_ALPHA, "alpha", T_REAL, .def = 1},
    REAL(IP_AV, "alphaVariation"), REAL(IP_ROT, "rotation"), REAL(IP_ROTVAR, "rotationVariation"), REAL(IP_ROTV, "rotationVelocity"), REAL(IP_ROTVV, "rotationVelocityVariation"), {IP_AUTO, "autoRotation", T_BOOL},
    {IP_XVEC, "xVector", T_OBJ}, {IP_YVEC, "yVector", T_OBJ}, {IP_INTERP, "spritesInterpolate", T_BOOL, .def = 1}, {IP_ENTRY, "entryEffect", T_INT, .def = 1}, {IP_BYPASS, "bypassOptimizations", T_BOOL}};
static const EnumDef ip_enums[] = {{"Null", 0}, {"Ready", 1}, {"Loading", 2}, {"Error", 3}, {"None", 0}, {"Fade", 1}, {"Scale", 2}};
static TypeDef t_imagep = {.name = "ImageParticle", MOD, .super = &t_painter, .size = sizeof(Img), .nslots = IP_NSLOTS, PROPS(ip_props), ENUMS(ip_enums), .init = ip_init, .destroy = ip_destroy};

static const PropDef itp_props[] = {{ITP_DELEGATE, "delegate", T_OBJ, PF_COMP}, {ITP_FADE, "fade", T_BOOL, .def = 1}};
static const MethodDef itp_methods[] = {{"freeze", itp_freeze, 1}, {"unfreeze", itp_unfreeze, 1}, {"take", itp_take, 2}, {"give", itp_give, 1}};
static TypeDef t_itemp = {.name = "ItemParticle", MOD, .super = &t_painter, .size = sizeof(Itp), .nslots = ITP_NSLOTS, PROPS(itp_props), METHODS(itp_methods), .destroy = itp_destroy, .attached = &t_itemp_att};

static const PropDef em_props[] = {{EL_GROUPS, "group", T_STR}, {EM_SHAPE, "shape", T_OBJ}, {EM_ENABLED, "enabled", T_BOOL, .def = 1, .changed = em_changed}, {EM_START, "startTime", T_INT}, {EM_RATE, "emitRate", T_REAL, .def = 10, .changed = em_changed},
    {EM_LIFE, "lifeSpan", T_INT, .def = 1000}, {EM_LIFEV, "lifeSpanVariation", T_INT}, {EM_MAX, "maximumEmitted", T_INT, .def = -1}, {EM_SIZE, "size", T_REAL, .def = 16}, {EM_END, "endSize", T_REAL, .def = -1}, REAL(EM_SIZEV, "sizeVariation"),
    {EM_VEL, "velocity", T_OBJ}, {EM_ACC, "acceleration", T_OBJ}, REAL(EM_VFM, "velocityFromMovement")};
static const SigDef em_sigs[] = {{"emitParticles", "particles"}};
static const MethodDef em_methods[] = {{"burst", em_burst, 3}, {"pulse", em_pulse, 1}};
static const EnumDef em_enums[] = {{"InfiniteLife", 600000}};
static TypeDef t_emitter = {.name = "Emitter", MOD, .super = &t_elem, .size = sizeof(Emitter), .nslots = EM_NSLOTS, PROPS(em_props), SIGS(em_sigs), METHODS(em_methods), ENUMS(em_enums), .init = em_init, .destroy = em_destroy};
static const PropDef tr_props[] = {{TR_FOLLOW, "follow", T_STR}, REAL(TR_RATE, "emitRatePerParticle"), {TR_SHAPE, "emitShape", T_OBJ}, REAL(TR_H, "emitHeight"), REAL(TR_W, "emitWidth")};
static const SigDef tr_sigs[] = {{"emitFollowParticles", "particles,followed"}};
static const EnumDef tr_enums[] = {{"ParticleSize", -2}, {"InfiniteLife", 600000}};
static TypeDef t_trail = {.name = "TrailEmitter", MOD, .super = &t_emitter, .size = sizeof(Emitter), .nslots = TR_NSLOTS, PROPS(tr_props), SIGS(tr_sigs), ENUMS(tr_enums)};

static const PropDef af_props[] = {{EL_GROUPS, "groups", T_VAR, .set = names_set}, {AF_HIT, "whenCollidingWith", T_VAR, .set = names_set}, {AF_ENABLED, "enabled", T_BOOL, .def = 1}, {AF_ONCE, "once", T_BOOL}, {AF_SHAPE, "shape", T_OBJ}};
static const SigDef af_sigs[] = {{"affected", "x,y"}};
static void affector_init(QObj* o) {
	listed_init(o);
	aff_init(o);
}
static TypeDef t_affector = {.name = "ParticleAffector", MOD, .super = &t_elem, .size = sizeof(Aff), .nslots = AF_NSLOTS, PROPS(af_props), SIGS(af_sigs), .fl = TF_UNCREATABLE, .init = affector_init, .destroy = aff_destroy};
static const EnumDef what_enums[] = {{"Position", PH_POS}, {"Velocity", PH_VEL}, {"Acceleration", PH_ACC}};
static const EnumDef attr_enums[] = {{"Constant", 0}, {"Linear", 1}, {"Quadratic", 2}, {"InverseLinear", 3}, {"InverseQuadratic", 4}, {"Position", PH_POS}, {"Velocity", PH_VEL}, {"Acceleration", PH_ACC}};
static const PropDef custom_props[] = {{AFC_REL, "relative", T_BOOL, .def = 1}, {AFC_POS, "position", T_OBJ}, {AFC_VEL, "velocity", T_OBJ}, {AFC_ACC, "acceleration", T_OBJ}};
static const SigDef custom_sigs[] = {{"affectParticles", "particles,dt"}};
static const PropDef age_props[] = {{AFA_LEFT, "lifeLeft", T_INT}, {AFA_ADV, "advancePosition", T_BOOL, .def = 1}};
static const PropDef attr_props[] = {REAL(AFT_STR, "strength"), REAL(AFT_X, "pointX"), REAL(AFT_Y, "pointY"), {AFT_PARAM, "affectedParameter", T_INT, .def = PH_VEL}, {AFT_PROP, "proportionalToDistance", T_INT, .def = 1}};
static const PropDef fric_props[] = {REAL(AFF_FACTOR, "factor"), REAL(AFF_THR, "threshold")};
static const PropDef grav_props[] = {{AFG_MAG, "magnitude", T_REAL, .def = -10, .set = gravity_set}, {AFG_ACC, "acceleration", T_REAL, .def = -10, .set = gravity_set}, {AFG_ANGLE, "angle", T_REAL, .def = 90}};
static const PropDef turb_props[] = {{AFU_STR, "strength", T_REAL, .def = 10}, {AFU_SRC, "noiseSource", T_URL}};
static const PropDef wander_props[] = {REAL(AFW_PACE, "pace"), REAL(AFW_XV, "xVariance"), REAL(AFW_YV, "yVariance"), {AFW_PARAM, "affectedParameter", T_INT, .def = PH_VEL}};
static const PropDef goal_props[] = {{AFO_GOAL, "goalState", T_STR}, {AFO_JUMP, "jump", T_BOOL}};
static const PropDef sprite_props[] = {{AFO_GOAL, "goalState", T_STR}, {AFO_JUMP, "jump", T_BOOL}, {AFO_STATES, "systemStates", T_BOOL}};
#define AFFECTOR(id, n, p, slots, f, ...) static TypeDef id = {.name = n, MOD, .super = &t_affector, .size = sizeof(Aff), .nslots = slots, PROPS(p), .init = f, __VA_ARGS__}
AFFECTOR(t_custom, "Affector", custom_props, AFC_NSLOTS, custom_init, SIGS(custom_sigs));
AFFECTOR(t_age, "Age", age_props, AFA_NSLOTS, age_init);
AFFECTOR(t_attractor, "Attractor", attr_props, AFT_NSLOTS, attract_init, ENUMS(attr_enums));
AFFECTOR(t_friction, "Friction", fric_props, AFF_NSLOTS, friction_init);
AFFECTOR(t_gravity, "Gravity", grav_props, AFG_NSLOTS, gravity_init);
AFFECTOR(t_turbulence, "Turbulence", turb_props, AFU_NSLOTS, turb_init);
AFFECTOR(t_wander, "Wander", wander_props, AFW_NSLOTS, wander_init, ENUMS(what_enums));
AFFECTOR(t_goal, "GroupGoal", goal_props, AFO_STATES, goal_init);
AFFECTOR(t_spritegoal, "SpriteGoal", sprite_props, AFO_NSLOTS, sprite_init); // sprites are not drawn: does nothing

static const PropDef pg_props[] = {{PG_SYSTEM, "system", T_OBJ, .changed = pg_system}, {PG_NAME, "name", T_STR, .changed = pg_changed}, {PG_DUR, "duration", T_INT, .def = -1}, {PG_DURV, "durationVariation", T_INT}, {PG_RANDOM, "randomStart", T_BOOL},
    {PG_TO, "to", T_VAR, .changed = pg_changed}, {PG_KIDS, "particleChildren", T_LIST, .append = pg_append}};
static TypeDef t_group = {.name = "ParticleGroup", MOD, .size = sizeof(Pg), .nslots = PG_NSLOTS, PROPS(pg_props), .default_prop = "particleChildren", .init = pg_init, .complete = pg_complete, .destroy = pg_destroy};

void reg_particles(void) {
	seed ^= (uint64_t) (wall_ms() * 1000);
	JS_NewClassID(rt, &cls_p);
	JS_NewClass(rt, cls_p, &(JSClassDef) {.class_name = "Particle", .finalizer = h_fin});
	JSValue proto = JS_NewObject(js);
	JS_SetPropertyFunctionList(js, proto, h_props, LEN(h_props));
	JS_SetClassProto(js, cls_p, proto);
	TypeDef* t[] = {&t_sys, &t_painter, &t_imagep, &t_itemp, &t_emitter, &t_trail, &t_point, &t_angle, &t_target, &t_cumul, &t_extruder, &t_ellipse, &t_rect, &t_line, &t_mask,
	    &t_affector, &t_custom, &t_age, &t_attractor, &t_friction, &t_gravity, &t_turbulence, &t_wander, &t_goal, &t_spritegoal, &t_group};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
