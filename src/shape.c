// shape: QtQuick.Shapes, and the Path elements shared with PathView and PathAnimation.
#include "scene.h"
#include "modules.h"
#include "pathview.h"
#include <math.h>

// ---- Path elements ------------------------------------------------------------------------------
static void element_changed(QObj* o, int slot);
static TypeDef t_pathel = {.name = "PathElement", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE};
#define EL(sl, n, ...) {sl, n, T_REAL, .changed = element_changed, ##__VA_ARGS__}
enum { PE_X, PE_Y, PE_RX, PE_RY, PE_NSLOTS }; // relativeX/Y: NaN until set, then used instead of x/y
static const PropDef curve_props[] = {EL(PE_X, "x"), EL(PE_Y, "y"), EL(PE_RX, "relativeX", .def = NAN), EL(PE_RY, "relativeY", .def = NAN)};
static TypeDef t_pathcurve0 = {.name = "Curve", .super = &t_pathel, .size = sizeof(QObj), .nslots = PE_NSLOTS, PROPS(curve_props), .fl = TF_UNCREATABLE};
static TypeDef t_pathmove = {.name = "PathMove", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PE_NSLOTS};
static TypeDef t_pathline = {.name = "PathLine", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PE_NSLOTS};
static TypeDef t_pathcurve = {.name = "PathCurve", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PE_NSLOTS};
enum { PQ_CX = PE_NSLOTS, PQ_CY, PQ_RCX, PQ_RCY, PQ_NSLOTS };
static const PropDef quad_props[] = {EL(PQ_CX, "controlX"), EL(PQ_CY, "controlY"), EL(PQ_RCX, "relativeControlX", .def = NAN), EL(PQ_RCY, "relativeControlY", .def = NAN)};
static TypeDef t_pathquad = {.name = "PathQuad", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PQ_NSLOTS, PROPS(quad_props)};
enum { PC_1X = PE_NSLOTS, PC_1Y, PC_2X, PC_2Y, PC_R1X, PC_R1Y, PC_R2X, PC_R2Y, PC_NSLOTS };
static const PropDef cubic_props[] = {EL(PC_1X, "control1X"), EL(PC_1Y, "control1Y"), EL(PC_2X, "control2X"), EL(PC_2Y, "control2Y"),
    EL(PC_R1X, "relativeControl1X", .def = NAN), EL(PC_R1Y, "relativeControl1Y", .def = NAN), EL(PC_R2X, "relativeControl2X", .def = NAN), EL(PC_R2Y, "relativeControl2Y", .def = NAN)};
static TypeDef t_pathcubic = {.name = "PathCubic", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PC_NSLOTS, PROPS(cubic_props)};
enum { PA_RX = PE_NSLOTS, PA_RY, PA_LARGE, PA_DIR, PA_ROT, PA_NSLOTS };
static const PropDef arc_props[] = {EL(PA_RX, "radiusX"), EL(PA_RY, "radiusY"), {PA_LARGE, "useLargeArc", T_BOOL, .changed = element_changed}, {PA_DIR, "direction", T_INT, .changed = element_changed}, EL(PA_ROT, "xAxisRotation")};
static const EnumDef arc_enums[] = {{"Clockwise", 0}, {"Counterclockwise", 1}};
static TypeDef t_patharc = {.name = "PathArc", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PA_NSLOTS, PROPS(arc_props), ENUMS(arc_enums)};
enum { PG_CX = PE_NSLOTS, PG_CY, PG_RX, PG_RY, PG_START, PG_SWEEP, PG_MOVE, PG_NSLOTS };
static const PropDef angle_props[] = {EL(PG_CX, "centerX"), EL(PG_CY, "centerY"), EL(PG_RX, "radiusX"), EL(PG_RY, "radiusY"), EL(PG_START, "startAngle"), EL(PG_SWEEP, "sweepAngle"), {PG_MOVE, "moveToStart", T_BOOL, .def = 1, .changed = element_changed}};
static TypeDef t_pathangle = {.name = "PathAngleArc", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PG_NSLOTS, PROPS(angle_props)};
enum { PS_PATH = PE_NSLOTS, PS_NSLOTS };
static const PropDef svg_props[] = {{PS_PATH, "path", T_STR, .changed = element_changed}};
static TypeDef t_pathsvg = {.name = "PathSvg", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PS_NSLOTS, PROPS(svg_props)};
static const PropDef poly_props[] = {{PS_PATH, "path", T_VAR, .changed = element_changed}}, multi_props[] = {{PS_PATH, "paths", T_VAR, .changed = element_changed}};
static TypeDef t_pathpoly = {.name = "PathPolyline", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PS_NSLOTS, PROPS(poly_props)};
static TypeDef t_pathmulti = {.name = "PathMultiline", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PS_NSLOTS, PROPS(multi_props)};
enum { PR_W = PE_NSLOTS, PR_H, PR_R, PR_TL, PR_TR, PR_BL, PR_BR, PR_ADJ, PR_NSLOTS };
static const PropDef rect_props[] = {EL(PR_W, "width"), EL(PR_H, "height"), EL(PR_R, "radius"), EL(PR_TL, "topLeftRadius", .def = -1), EL(PR_TR, "topRightRadius", .def = -1), EL(PR_BL, "bottomLeftRadius", .def = -1), EL(PR_BR, "bottomRightRadius", .def = -1), EL(PR_ADJ, "strokeAdjustment")};
static TypeDef t_pathrect = {.name = "PathRectangle", .module = "QtQuick", .super = &t_pathcurve0, .size = sizeof(QObj), .nslots = PR_NSLOTS, PROPS(rect_props)};
enum { PP_NAME, PP_VALUE, PP_NSLOTS };
static const PropDef attr_props[] = {{PP_NAME, "name", T_STR, .changed = element_changed}, {PP_VALUE, "value", T_REAL, .changed = element_changed}};
static TypeDef t_pathattr = {.name = "PathAttribute", .module = "QtQuick", .super = &t_pathel, .size = sizeof(QObj), .nslots = PP_NSLOTS, PROPS(attr_props)};
static TypeDef t_pathpercent = {.name = "PathPercent", .module = "QtQuick", .super = &t_pathel, .size = sizeof(QObj), .nslots = PP_NSLOTS, PROPS(attr_props)};

// ---- Path ------------------------------------------------------------------------------------------
enum { PT_SX, PT_SY, PT_ELS, PT_CLOSED, PT_SCALE, PT_NSLOTS };
typedef struct { QObj o; Path* path; bool dirty; uint8_t given; /* bit 0: startX, 1: startY */ Vec(int) ends; } PathObj;
static JSValue path_closed(QObj* o, int slot);
static void els_append(QObj* o, int slot, QObj* c) {
	if (!obj_isa(c, &t_pathel)) {
		warn("%s: %s is not a path element", o->type->name, c->type->name);
		return;
	}
	obj_set_parent(c, o);
	list_insert(o, slot, o->v[slot].l ? o->v[slot].l->n : 0, c); // list_append would call this hook again
	element_changed(c, 0);
}
static void path_destroy(QObj* o) {
	path_unref(((PathObj*) o)->path);
	vec_free(&((PathObj*) o)->ends);
}
static void path_changed(QObj* o, int slot);
static bool start_set(QObj* o, int slot, const Val* v) { // an animation starts from the item's position when none is given
	((PathObj*) o)->given |= (uint8_t) (1 << (slot - PT_SX));
	if (o->v[slot].d == v->d) return true;
	o->v[slot].d = v->d;
	path_changed(o, slot);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static const SigDef path_sigs[] = {{"changed", NULL}};
static JSValue scale_get(QObj* o, int slot) {
	const Val* v = slot_get(o, slot);
	return JS_IsUndefined(val_js(v)) ? js_make_size(1, 1) : val_to_js(v);
}
static const PropDef path_props[] = {{PT_SX, "startX", T_REAL, .set = start_set}, {PT_SY, "startY", T_REAL, .set = start_set}, {PT_ELS, "pathElements", T_LIST, .append = els_append}, {PT_CLOSED, "closed", T_BOOL, PF_RO, .js_get = path_closed},
    {PT_SCALE, "scale", T_VAR, .changed = path_changed, .js_get = scale_get}};
static const MethodDef path_methods[] = {{"pointAtPercent", path_point_at, 1}};
static TypeDef t_path = {.name = "Path", .module = "QtQuick", .size = sizeof(PathObj), .nslots = PT_NSLOTS, PROPS(path_props), SIGS(path_sigs), METHODS(path_methods), .default_prop = "pathElements", .destroy = path_destroy};

typedef struct { float x, y; } Pt;
static Pt at(const QObj* e, int x, int y, int rx, int ry, Pt cur) {
	return (Pt) {isnan(e->v[rx].d) ? (float) e->v[x].d : cur.x + (float) e->v[rx].d, isnan(e->v[ry].d) ? (float) e->v[y].d : cur.y + (float) e->v[ry].d};
}
static Pt end_of(const QObj* e, Pt cur) { return at(e, PE_X, PE_Y, PE_RX, PE_RY, cur); }
static bool js_pt(JSValueConst arr, int i, Pt* out) {
	JSValue p = js_at(arr, i);
	double x = js_prop_num(p, "x", NAN), y = js_prop_num(p, "y", NAN);
	JS_FreeValue(js, p);
	*out = (Pt) {(float) x, (float) y};
	return isfinite(x) && isfinite(y);
}
static void polyline(Path* p, JSValueConst arr, Pt* cur) {
	int n = js_len(arr);
	for (int i = 0; i < n; i++) {
		Pt q;
		if (!js_pt(arr, i, &q)) continue;
		if (i) path_line(p, q.x, q.y);
		else path_move(p, q.x, q.y);
		*cur = q;
	}
}
static Pt last_point(const Path* p, Pt cur) { // after SVG data and arcs
	int k = p->pts.n;
	for (int i = p->ops.n - 1; i >= 0; i--) {
		if (p->ops.d[i] != PATH_CLOSE) {
			if (i == p->ops.n - 1) return k >= 2 ? (Pt) {p->pts.d[k - 2], p->pts.d[k - 1]} : cur;
			k -= p->ops.d[i] == PATH_CUBIC ? 6 : 2;
			if (p->ops.d[i] == PATH_MOVE) return (Pt) {p->pts.d[k], p->pts.d[k + 1]};
		}
	}
	return cur;
}
static Path* path_build(QObj* o) {
	PathObj* po = (PathObj*) o;
	if (po->path && !po->dirty) return po->path;
	po->dirty = false;
	path_unref(po->path);
	Path* p = po->path = path_new();
	Pt cur = {(float) o->v[PT_SX].d, (float) o->v[PT_SY].d}, prev = cur;
	const ObjList* l = o->v[PT_ELS].l;
	int n = l ? l->n : 0;
	path_move(p, cur.x, cur.y);
	po->ends.n = 0;
	for (int i = 0; i < n; i++) {
		const QObj* e = l->d[i];
		if (!obj_alive(e) || !obj_isa(e, &t_pathcurve0)) continue;
		const Val* v = e->v;
		Pt q = end_of(e, cur);
		if (e->type == &t_pathmove) path_move(p, q.x, q.y);
		else if (e->type == &t_pathline) path_line(p, q.x, q.y);
		else if (e->type == &t_pathquad) {
			Pt c = at(e, PQ_CX, PQ_CY, PQ_RCX, PQ_RCY, cur);
			path_quad(p, c.x, c.y, q.x, q.y);
		} else if (e->type == &t_pathcubic) {
			Pt a = at(e, PC_1X, PC_1Y, PC_R1X, PC_R1Y, cur), b = at(e, PC_2X, PC_2Y, PC_R2X, PC_R2Y, cur);
			path_cubic(p, a.x, a.y, b.x, b.y, q.x, q.y);
		} else if (e->type == &t_patharc) path_svg_arc(p, (float) v[PA_RX].d, (float) v[PA_RY].d, (float) v[PA_ROT].d, v[PA_LARGE].b, v[PA_DIR].i == 0, q.x, q.y);
		else if (e->type == &t_pathangle) {
			path_arc(p, (float) v[PG_CX].d, (float) v[PG_CY].d, (float) v[PG_RX].d, (float) v[PG_RY].d, (float) v[PG_START].d, (float) v[PG_SWEEP].d, !v[PG_MOVE].b);
			q = last_point(p, cur);
		} else if (e->type == &t_pathsvg) {
			if (v[PS_PATH].s && !path_parse_svg(p, str_c(v[PS_PATH].s))) warn("PathSvg: invalid path data \"%.40s\"", str_c(v[PS_PATH].s));
			q = last_point(p, cur);
		} else if (e->type == &t_pathpoly) {
			q = cur;
			polyline(p, val_js(&v[PS_PATH]), &q);
		} else if (e->type == &t_pathmulti) {
			JSValueConst a = val_js(&v[PS_PATH]);
			q = cur;
			for (int k = 0, m = js_len(a); k < m; k++) {
				JSValue one = js_at(a, k);
				polyline(p, one, &q);
				JS_FreeValue(js, one);
			}
		} else if (e->type == &t_pathrect) {
			float adj = (float) v[PR_ADJ].d / 2, w = (float) v[PR_W].d, h = (float) v[PR_H].d, rad[4];
			RectF r = {q.x + adj, q.y + adj, w - 2 * adj, h - 2 * adj};
			static const int sl[4] = {PR_TL, PR_TR, PR_BR, PR_BL};
			for (int k = 0; k < 4; k++) rad[k] = CLAMP((float) (v[sl[k]].d < 0 ? v[PR_R].d : v[sl[k]].d), 0, MAX(0, MIN(r.w, r.h) / 2));
			if (r.w > 0 && r.h > 0) path_rrect(p, r, rad);
			path_move(p, q.x, q.y);
		} else if (e->type == &t_pathcurve) { // a smooth curve through consecutive PathCurve points
			const QObj* next = i + 1 < n && l->d[i + 1]->type == &t_pathcurve ? l->d[i + 1] : NULL;
			bool first = !i || l->d[i - 1]->type != &t_pathcurve;
			Pt before = first ? cur : prev, after = next ? end_of(next, q) : q;
			prev = cur;
			path_cubic(p, cur.x + (q.x - before.x) / 6, cur.y + (q.y - before.y) / 6, q.x - (after.x - cur.x) / 6, q.y - (after.y - cur.y) / 6, q.x, q.y);
		}
		cur = q;
		vec_push(&po->ends, p->ops.n);
	}
	JSValueConst sc = val_js(&o->v[PT_SCALE]);
	float sx = (float) js_prop_num(sc, "width", 1), sy = (float) js_prop_num(sc, "height", 1);
	if (sx != 1 || sy != 1)
		for (int i = 0; i + 1 < p->pts.n; i += 2) p->pts.d[i] *= sx, p->pts.d[i + 1] *= sy;
	path_touch(p);
	return p;
}
const Path* path_curves(QObj* o, const double* from, const int** ends, int* n) {
	PathObj* po = (PathObj*) o;
	double keep[2] = {o->v[PT_SX].d, o->v[PT_SY].d};
	bool own = from && po->given != 3;
	for (int i = 0; own && i < 2; i++)
		if (!(po->given & 1 << i)) o->v[PT_SX + i].d = from[i];
	po->dirty |= own;
	const Path* p = path_build(o);
	po->dirty |= own;
	o->v[PT_SX].d = keep[0], o->v[PT_SY].d = keep[1];
	*ends = po->ends.d, *n = po->ends.n;
	return p;
}
int path_element(const QObj* o, int i, const char** name, double* value) {
	const ObjList* l = o->v[PT_ELS].l;
	if (!l || i >= l->n) return PATHEL_END;
	const QObj* e = l->d[i];
	if (!obj_alive(e)) return PATHEL_OTHER;
	if (obj_isa(e, &t_pathcurve0)) return PATHEL_CURVE;
	if (e->type != &t_pathattr && e->type != &t_pathpercent) return PATHEL_OTHER;
	*name = str_c(e->v[PP_NAME].s), *value = e->v[PP_VALUE].d;
	return e->type == &t_pathattr ? PATHEL_ATTR : PATHEL_PERCENT;
}
static JSValue path_closed(QObj* o, int slot) {
	const Path* p = path_build(o);
	Pt e = last_point(p, (Pt) {0, 0});
	return JS_NewBool(js, p->ops.n && (p->ops.d[p->ops.n - 1] == PATH_CLOSE || (p->pts.n >= 2 && fabsf(e.x - p->pts.d[0]) < 1e-3f && fabsf(e.y - p->pts.d[1]) < 1e-3f)));
}

// ---- ShapePath, Shape ------------------------------------------------------------------------------------
enum { SP_STROKE = PT_NSLOTS, SP_WIDTH, SP_FILL, SP_RULE, SP_JOIN, SP_CAP, SP_MITER, SP_STYLE, SP_DASHOFF, SP_DASH, SP_GRAD, SP_HINTS, SP_COSMETIC, SP_NSLOTS };
enum { SH_RENDERER = ITEM_NSLOTS, SH_PREF, SH_ASYNC, SH_VENDOR, SH_STATUS, SH_CONTAINS, SH_BOUNDS, SH_FILL, SH_HA, SH_VA, SH_NSLOTS };
typedef struct { Item it; RectF bounds; } Shp;
static TypeDef t_shapepath, t_shape;
static void shape_dirty(QObj* sp) {
	for (QObj* p = sp->parent; p; p = p->parent)
		if (obj_isa(p, &t_shape)) {
			item_polish((Item*) p);
			item_update((Item*) p);
			return;
		}
}
static void path_changed(QObj* o, int slot) {
	((PathObj*) o)->dirty = true;
	shape_dirty(o);
	if (o->fl & OF_COMPLETE) emit_name(o, "changed", 0, NULL);
}
static void element_changed(QObj* o, int slot) {
	if (o->parent && obj_isa(o->parent, &t_path)) path_changed(o->parent, PT_ELS);
}
static void style_changed(QObj* o, int slot) { shape_dirty(o); }
static JSValue dash_get(QObj* o, int slot) {
	const Val* v = slot_get(o, slot);
	if (!JS_IsUndefined(val_js(v))) return val_to_js(v);
	JSValue a = js_array();
	js_push(a, JS_NewInt32(js, 4));
	js_push(a, JS_NewInt32(js, 2));
	return a;
}
static const PropDef sp_props[] = {
    {SP_STROKE, "strokeColor", T_COLOR, .def = 0xffffffff, .changed = style_changed}, {SP_WIDTH, "strokeWidth", T_REAL, .def = 1, .changed = style_changed}, {SP_FILL, "fillColor", T_COLOR, .def = 0xffffffff, .changed = style_changed},
    {SP_RULE, "fillRule", T_INT, .changed = style_changed}, {SP_JOIN, "joinStyle", T_INT, .def = 64, .changed = style_changed}, {SP_CAP, "capStyle", T_INT, .def = 16, .changed = style_changed}, {SP_MITER, "miterLimit", T_INT, .def = 2, .changed = style_changed},
    {SP_STYLE, "strokeStyle", T_INT, .def = 1, .changed = style_changed}, {SP_DASHOFF, "dashOffset", T_REAL, .changed = style_changed}, {SP_DASH, "dashPattern", T_VAR, .changed = style_changed, .js_get = dash_get},
    {SP_GRAD, "fillGradient", T_OBJ, .changed = style_changed}, {SP_HINTS, "pathHints", T_INT}, {SP_COSMETIC, "cosmeticStroke", T_BOOL, .changed = style_changed}};
static const EnumDef sp_enums[] = {{"OddEvenFill", 0}, {"WindingFill", 1}, {"MiterJoin", 0}, {"BevelJoin", 64}, {"RoundJoin", 128}, {"FlatCap", 0}, {"SquareCap", 16}, {"RoundCap", 32}, {"SolidLine", 1}, {"DashLine", 2},
    {"PathLinear", 1}, {"PathQuadratic", 2}, {"PathConvex", 4}, {"PathFillOnRight", 8}, {"PathSolid", 16}, {"PathNonIntersecting", 32}, {"PathNonOverlappingControlPoints", 64}};
static TypeDef t_shapepath = {.name = "ShapePath", .module = "QtQuick.Shapes", .super = &t_path, .size = sizeof(PathObj), .nslots = SP_NSLOTS, PROPS(sp_props), ENUMS(sp_enums)};

enum { SG_SPREAD = 2, SG_A, SG_B, SG_C, SG_D, SG_E, SG_F, SG_NSLOTS }; // after Gradient's two slots
#define GP(sl, n) {sl, n, T_REAL, .changed = element_grad}
static void element_grad(QObj* o, int slot) { // no way back from a gradient to its users: it is redrawn by whoever holds it
	for (QObj* p = o->parent; p; p = p->parent)
		if (obj_isa(p, &t_shapepath)) {
			shape_dirty(p);
			return;
		}
}
static const EnumDef spread_enums[] = {{"PadSpread", 0}, {"ReflectSpread", 1}, {"RepeatSpread", 2}};
static const PropDef sg_props[] = {{SG_SPREAD, "spread", T_INT, .changed = element_grad}};
static TypeDef t_shapegrad = {.name = "ShapeGradient", .module = "QtQuick.Shapes", .super = &t_gradient, .size = 0, .nslots = SG_SPREAD + 1, PROPS(sg_props), ENUMS(spread_enums), .fl = TF_UNCREATABLE};
static const PropDef lin_props[] = {GP(SG_A, "x1"), GP(SG_B, "y1"), GP(SG_C, "x2"), GP(SG_D, "y2")};
static const PropDef rad_props[] = {GP(SG_A, "centerX"), GP(SG_B, "centerY"), GP(SG_C, "centerRadius"), GP(SG_D, "focalX"), GP(SG_E, "focalY"), GP(SG_F, "focalRadius")};
static const PropDef con_props[] = {GP(SG_A, "centerX"), GP(SG_B, "centerY"), GP(SG_C, "angle")};
static TypeDef t_slin = {.name = "LinearGradient", .module = "QtQuick.Shapes", .super = &t_shapegrad, .nslots = SG_D + 1, PROPS(lin_props)};
static TypeDef t_srad = {.name = "RadialGradient", .module = "QtQuick.Shapes", .super = &t_shapegrad, .nslots = SG_F + 1, PROPS(rad_props)};
static TypeDef t_scon = {.name = "ConicalGradient", .module = "QtQuick.Shapes", .super = &t_shapegrad, .nslots = SG_C + 1, PROPS(con_props)};
static Grad* shape_grad(QObj* g, float alpha) {
	Grad* d = gradient_make(g, (RectF) {0, 0, 1, 1});
	if (!d) return NULL;
	const Val* v = g->v;
	if (g->type == &t_slin) d->x0 = (float) v[SG_A].d, d->y0 = (float) v[SG_B].d, d->x1 = (float) v[SG_C].d, d->y1 = (float) v[SG_D].d;
	else if (g->type == &t_srad) {
		d->kind = GRAD_RADIAL;
		d->x0 = (float) v[SG_A].d, d->y0 = (float) v[SG_B].d, d->r0 = (float) v[SG_C].d;
		d->x1 = (float) v[SG_D].d, d->y1 = (float) v[SG_E].d, d->r1 = (float) v[SG_F].d;
	} else if (g->type == &t_scon) {
		d->kind = GRAD_CONIC;
		d->x0 = (float) v[SG_A].d, d->y0 = (float) v[SG_B].d, d->r0 = (float) v[SG_C].d;
	}
	for (int i = 0; i < d->n; i++) d->s[i].color = fade(d->s[i].color, alpha);
	return d;
}

static void shape_polish(Item* it) {
	Shp* s = (Shp*) it;
	RectF b = {0, 0, 0, 0};
	bool any = false;
	for (int i = 0; i < it->o.nkids; i++) {
		QObj* k = it->o.kids[i];
		if (!obj_isa(k, &t_shapepath)) continue;
		RectF r = path_bounds(path_build(k));
		if (k->v[SP_STROKE].c >> 24) { // as Qt: the pen's reach at a square corner
			float d = (float) (k->v[SP_WIDTH].d * M_SQRT1_2);
			r = (RectF) {r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d};
		}
		if (!any) b = r;
		else {
			float x1 = MAX(b.x + b.w, r.x + r.w), y1 = MAX(b.y + b.h, r.y + r.h);
			b.x = MIN(b.x, r.x), b.y = MIN(b.y, r.y);
			b.w = x1 - b.x, b.h = y1 - b.y;
		}
		any = true;
		QObj* g = slot_obj(k, SP_GRAD);
		if (g) gradient_watch(g, it);
	}
	bool ch = memcmp(&b, &s->bounds, sizeof b) != 0;
	s->bounds = b;
	item_set_implicit(it, MAX(0, b.x + b.w), MAX(0, b.y + b.h));
	if (ch && obj_alive(&it->o)) slot_notify(&it->o, SH_BOUNDS);
}
static Mat shape_fit(const Shp* s) { // fillMode
	const Val* v = s->it.o.v;
	RectF b = s->bounds;
	float w = (float) item_w(&s->it), h = (float) item_h(&s->it);
	int mode = v[SH_FILL].i;
	if (!mode || b.w <= 0 || b.h <= 0) return mat_id();
	float sx = w / b.w, sy = h / b.h;
	if (mode == 1) sx = sy = MIN(sx, sy);
	if (mode == 2) sx = sy = MAX(sx, sy);
	float fx = v[SH_HA].i == 2 ? 1 : v[SH_HA].i == 4 ? .5f : 0, fy = v[SH_VA].i == 64 ? 1 : v[SH_VA].i == 128 ? .5f : 0;
	return (Mat) {sx, 0, 0, sy, (w - b.w * sx) * fx - b.x * sx, (h - b.h * sy) * fy - b.y * sy};
}
static void shape_paint(Item* it, Paint* p) {
	Mat fit = shape_fit((Shp*) it);
	dl_set_matrix(p->l, mat_mul(p->m, fit));
	for (int i = 0; i < it->o.nkids; i++) {
		QObj* k = it->o.kids[i];
		if (!obj_isa(k, &t_shapepath)) continue;
		const Val* v = k->v;
		Path* path = path_build(k);
		QObj* go = slot_obj(k, SP_GRAD);
		Grad* g = go ? shape_grad(go, p->alpha) : NULL;
		uint32_t fill = fade(v[SP_FILL].c, p->alpha), stroke = fade(v[SP_STROKE].c, p->alpha);
		if (g || fill >> 24) dl_path(p->l, path, g ? 0xffffffff : fill, g, &(StrokeOpts) {.evenodd = v[SP_RULE].i == 0});
		grad_unref(g);
		float w = (float) v[SP_WIDTH].d;
		if (stroke >> 24 && w > 0) {
			StrokeOpts o = {.width = w, .cap = v[SP_CAP].i == 0 ? CAP_FLAT : v[SP_CAP].i == 32 ? CAP_ROUND : CAP_SQUARE, .join = v[SP_JOIN].i == 0 ? JOIN_MITER : v[SP_JOIN].i == 128 ? JOIN_ROUND : JOIN_BEVEL, .miter = (float) v[SP_MITER].i};
			if (v[SP_COSMETIC].b && fit.a > 0) o.width /= fit.a;
			float dash[32] = {4 * w, 2 * w};
			if (v[SP_STYLE].i == 2) {
				JSValueConst a = val_js(&v[SP_DASH]);
				int n = JS_IsUndefined(a) ? 0 : MIN(js_len(a), LEN(dash));
				for (int j = 0; j < n; j++) {
					JSValue x = js_at(a, j);
					dash[j] = (float) js_num(x) * w;
					if (!(dash[j] >= 0)) dash[j] = 0;
					JS_FreeValue(js, x);
				}
				o.dash = dash;
				o.ndash = n ? n & ~1 : 2;
				o.dash_off = (float) v[SP_DASHOFF].d * w;
			}
			dl_path(p->l, path, stroke, NULL, &o);
		}
	}
	dl_set_matrix(p->l, p->m);
}
static bool shape_contains(Item* it, double x, double y) {
	Shp* s = (Shp*) it;
	bool in = x >= 0 && y >= 0 && x < item_w(it) && y < item_h(it);
	if (!it->o.v[SH_CONTAINS].i) return in;
	Mat inv;
	if (!mat_invert(shape_fit(s), &inv)) return false;
	float px = inv.a * (float) x + inv.tx, py = inv.d * (float) y + inv.ty;
	for (int i = 0; i < it->o.nkids; i++)
		if (obj_isa(it->o.kids[i], &t_shapepath)) { // one pixel is enough to know
			DList* l = dl_new();
			dl_set_matrix(l, (Mat) {1, 0, 0, 1, .5f - px, .5f - py});
			dl_path(l, path_build(it->o.kids[i]), 0xffffffff, NULL, &(StrokeOpts) {.evenodd = it->o.kids[i]->v[SP_RULE].i == 0});
			Tex* t = cpu_render_tex(l, 1, 1, 1);
			bool hit = t && *(uint32_t*) (void*) t->px >> 24 > 127;
			tex_unref(t);
			dl_free(l);
			if (hit) return true;
		}
	return false;
}
static const ItemVt shape_vt = {.paint = shape_paint, .polish = shape_polish, .contains = shape_contains};
static void shape_init(QObj* o) { ((Item*) o)->vt = &shape_vt; }
static void shape_complete(QObj* o) { // sizes must be right as soon as the object exists
	shape_polish((Item*) o);
}
static void shape_look(QObj* o, int slot) { item_update((Item*) o); }
static JSValue bounds_get(QObj* o, int slot) {
	slot_get(o, slot);
	RectF b = ((Shp*) o)->bounds;
	return js_make_rect(b.x, b.y, b.w, b.h);
}
static const PropDef shape_props[] = {{SH_RENDERER, "rendererType", T_INT, PF_RO, .def = 4}, {SH_PREF, "preferredRendererType", T_INT}, {SH_ASYNC, "asynchronous", T_BOOL}, {SH_VENDOR, "vendorExtensionsEnabled", T_BOOL}, {SH_STATUS, "status", T_INT, PF_RO, .def = 1},
    {SH_CONTAINS, "containsMode", T_INT}, {SH_BOUNDS, "boundingRect", T_VAR, PF_RO, .js_get = bounds_get}, {SH_FILL, "fillMode", T_INT, .changed = shape_look}, {SH_HA, "horizontalAlignment", T_INT, .def = 1, .changed = shape_look}, {SH_VA, "verticalAlignment", T_INT, .def = 32, .changed = shape_look}};
static const EnumDef shape_enums[] = {{"UnknownRenderer", 0}, {"GeometryRenderer", 1}, {"NvprRenderer", 2}, {"SoftwareRenderer", 3}, {"CurveRenderer", 4}, {"Null", 0}, {"Ready", 1}, {"Processing", 2}, {"BoundingRectContains", 0}, {"FillContains", 1},
    {"NoResize", 0}, {"PreserveAspectFit", 1}, {"PreserveAspectCrop", 2}, {"Stretch", 3}, {"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignTop", 32}, {"AlignBottom", 64}, {"AlignVCenter", 128}};
static TypeDef t_shape = {.name = "Shape", .module = "QtQuick.Shapes", .super = &t_item, .size = sizeof(Shp), .nslots = SH_NSLOTS, PROPS(shape_props), ENUMS(shape_enums), .init = shape_init, .complete = shape_complete};

void reg_shape(void) {
	TypeDef* t[] = {&t_pathmove, &t_pathline, &t_pathcurve, &t_pathquad, &t_pathcubic, &t_patharc, &t_pathangle, &t_pathsvg, &t_pathpoly, &t_pathmulti, &t_pathrect, &t_pathattr, &t_pathpercent, &t_path, &t_shapepath, &t_slin, &t_srad, &t_scon, &t_shape};
	t_shapegrad.size = t_slin.size = t_srad.size = t_scon.size = t_gradient.size;
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	reg_effects();
	reg_canvas();
}
