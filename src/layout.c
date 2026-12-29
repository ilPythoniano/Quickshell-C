// layout: positioners (Row, Column, Grid, Flow) and QtQuick.Layouts.
#include "scene.h"
#include <math.h>

// ---- Positioners ------------------------------------------------------------------
enum { PO_SPACING = ITEM_NSLOTS, PO_PAD, PO_TP, PO_BP, PO_LP, PO_RP, PO_ADD, PO_MOVE, PO_POPULATE, PO_DIR, PO_EDIR, PO_NSLOTS };
enum { GD_ROWS = PO_NSLOTS, GD_COLS, GD_RSP, GD_CSP, GD_FLOW, GD_HALIGN, GD_VALIGN, GD_EHALIGN, GD_NSLOTS };
typedef struct { Item it; bool busy; uint8_t pad_set; } Positioner;
static TypeDef t_row, t_column, t_grid, t_flow;
static double pad(Item* it, int s) { return ((Positioner*) it)->pad_set & (1 << (s - PO_TP)) ? it->o.v[s].d : it->o.v[PO_PAD].d; }
static void place(Item* c, double x, double y) {
	if (x == x) set_real(&c->o, IT_X, x);
	if (y == y && obj_alive(&c->o)) set_real(&c->o, IT_Y, y);
}
// The cross axis is left alone except for the padding, which is added to the item's own position.
static double padded(Item* c, double pad, int d) {
	const Val* v = c->o.v;
	if (d ? v[AN_T].o || v[AN_VC].o || v[AN_B].o : v[AN_L].o || v[AN_HC].o || v[AN_R].o) return NAN;
	float* had = d ? &c->pady : &c->padx;
	if (*had == (float) pad) return NAN;
	double r = v[IT_X + d].d - *had + pad;
	*had = (float) pad;
	return r;
}
// Positioner.index, isFirstItem and isLastItem: attached to the children of a positioner
static const PropDef pi_props[] = {{0, "index", T_INT, PF_RO, .def = -1}, {1, "isFirstItem", T_BOOL, PF_RO}, {2, "isLastItem", T_BOOL, PF_RO}};
static void pi_complete(QObj* o);
static TypeDef t_posinfo_att = {.name = "PositionerAttached", .size = sizeof(QObj), .nslots = 3, PROPS(pi_props), .complete = pi_complete, .fl = TF_ATTACHED_ONLY};
static TypeDef t_posinfo = {.name = "Positioner", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_posinfo_att};
static bool positioned(const Item* c) { return c->vis_self && item_w(c) != 0 && item_h(c) != 0; }
static void pos_number(Item* it) {
	int n = 0, k = 0;
	for (int i = 0; i < it->nch; i++) n += positioned(it->ch[i]);
	for (int i = 0; obj_alive(&it->o) && i < it->nch; i++) {
		Item* c = it->ch[i];
		int at = positioned(c) ? k++ : -1;
		QObj* a = attached_get(&c->o, &t_posinfo, false);
		if (a) set_int(a, 0, at);
		if (a && obj_alive(a)) set_bool(a, 1, at == 0);
		if (a && obj_alive(a)) set_bool(a, 2, at >= 0 && at == n - 1);
	}
}
static void pos_polish(Item* it) {
	Positioner* p = (Positioner*) it;
	if (p->busy || !(it->o.fl & OF_COMPLETE)) return;
	p->busy = true;
	Vec(Item*) c = {0};
	for (int i = 0; i < it->nch; i++)
		if (positioned(it->ch[i])) vec_push(&c, it->ch[i]);
	const Val* v = it->o.v;
	double l = pad(it, PO_LP), r = pad(it, PO_RP), t = pad(it, PO_TP), b = pad(it, PO_BP), sp = v[PO_SPACING].d, W = l + r, H = t + b;
	bool rtl = v[PO_DIR].i == 1;
	TypeDef* k = it->o.type;
	if (k == &t_column) {
		double y = t;
		for (int i = 0; i < c.n; i++) {
			place(c.d[i], padded(c.d[i], l, 0), y);
			W = MAX(W, item_w(c.d[i]) + l + r);
			y += item_h(c.d[i]) + sp;
		}
		H = (c.n ? y - sp : y) + b;
	} else if (k == &t_row) {
		double x = l;
		for (int i = 0; i < c.n; i++) {
			if (!rtl) place(c.d[i], x, padded(c.d[i], t, 1));
			H = MAX(H, item_h(c.d[i]) + t + b);
			x += item_w(c.d[i]) + sp;
		}
		W = (c.n ? x - sp : x) + r;
		if (rtl) {
			double e = (it->wset ? item_w(it) : W) - r;
			for (int i = 0; i < c.n; i++) {
				e -= item_w(c.d[i]);
				place(c.d[i], e, padded(c.d[i], t, 1));
				e -= sp;
			}
		}
	} else if (k == &t_flow) {
		bool ttb = v[GD_FLOW].i == 1;
		double x = l, y = t, line = 0, fw = it->wset ? item_w(it) : INFINITY, fh = it->hset ? item_h(it) : INFINITY;
		for (int i = 0; i < c.n; i++) {
			double w = item_w(c.d[i]), h = item_h(c.d[i]);
			if (!ttb && x > l && x + w > fw - r) x = l, y += line + sp, line = 0;
			if (ttb && y > t && y + h > fh - b) y = t, x += line + sp, line = 0;
			place(c.d[i], rtl && it->wset ? fw - x - w - r + l : x, y);
			W = MAX(W, x + w + r);
			H = MAX(H, y + h + b);
			if (ttb) y += h + sp, line = MAX(line, w);
			else x += w + sp, line = MAX(line, h);
		}
	} else { // Grid
		int cols = v[GD_COLS].i, rows = v[GD_ROWS].i;
		if (cols <= 0 && rows <= 0) cols = 4, rows = (c.n + 3) / 4;
		else if (cols <= 0) cols = (c.n + rows - 1) / rows;
		else if (rows <= 0) rows = (c.n + cols - 1) / cols;
		cols = MAX(cols, 1), rows = MAX(rows, 1);
		double rs = v[GD_RSP].d >= 0 ? v[GD_RSP].d : sp, cs = v[GD_CSP].d >= 0 ? v[GD_CSP].d : sp;
		double *cw = xcalloc((size_t) cols, sizeof(double)), *rh = xcalloc((size_t) rows, sizeof(double));
		bool ttb = v[GD_FLOW].i == 1;
		for (int i = 0; i < c.n; i++) {
			int cx = ttb ? i / rows : i % cols, cy = ttb ? i % rows : i / cols;
			if (cx >= cols || cy >= rows) continue;
			cw[cx] = MAX(cw[cx], item_w(c.d[i]));
			rh[cy] = MAX(rh[cy], item_h(c.d[i]));
		}
		for (int i = 0; i < cols; i++) W += cw[i] + (i ? cs : 0);
		for (int i = 0; i < rows; i++) H += rh[i] + (i ? rs : 0);
		int ha = v[GD_HALIGN].i, va = v[GD_VALIGN].i;
		for (int i = 0; i < c.n; i++) {
			int cx = ttb ? i / rows : i % cols, cy = ttb ? i % rows : i / cols;
			if (cx >= cols || cy >= rows) continue;
			double x = l, y = t;
			for (int q = 0; q < cx; q++) x += cw[q] + cs;
			for (int q = 0; q < cy; q++) y += rh[q] + rs;
			double dx = cw[cx] - item_w(c.d[i]), dy = rh[cy] - item_h(c.d[i]);
			x += ha == 4 ? dx / 2 : ha == 2 ? dx : 0;
			y += va == 0x80 ? dy / 2 : va == 0x40 ? dy : 0;
			if (rtl) x = (it->wset ? item_w(it) : W) - x - item_w(c.d[i]);
			place(c.d[i], x, y);
		}
		free(cw);
		free(rh);
	}
	vec_free(&c);
	p->busy = false;
	if (obj_alive(&it->o)) item_set_implicit(it, W, H);
	if (obj_alive(&it->o)) pos_number(it);
	if (obj_alive(&it->o)) emit_name(&it->o, "positioningComplete", 0, NULL);
}
static void pos_dirty(Item* it, Item* c) {
	if (!((Positioner*) it)->busy) item_polish(it);
}
static void pos_child(Item* it, Item* c, bool added) { item_polish(it); }
static void pos_geom(Item* it, RectF old) {
	if (it->o.type == &t_flow || it->o.v[PO_DIR].i) pos_dirty(it, NULL);
}
static void pos_prop(QObj* o, int slot) {
	if (slot >= PO_TP && slot <= PO_RP) ((Positioner*) o)->pad_set |= (uint8_t) (1 << (slot - PO_TP));
	if (slot == PO_DIR) set_int(o, PO_EDIR, o->v[PO_DIR].i);
	if (obj_alive(o)) item_polish((Item*) o);
}
static const ItemVt pos_vt = {.polish = pos_polish, .child = pos_child, .child_geom = pos_dirty, .geom = pos_geom};
static void pi_complete(QObj* o) {
	Item* it = as_item(o->parent);
	if (it && it->par && it->par->vt == &pos_vt && it->par->o.fl & OF_COMPLETE) pos_number(it->par);
}
static void pos_init(QObj* o) { ((Item*) o)->vt = &pos_vt; }
static void pos_complete(QObj* o) { pos_polish((Item*) o); }
static JSValue m_forcelayout(QObj* o, int argc, JSValueConst* argv) { return ((Item*) o)->vt->polish((Item*) o), JS_UNDEFINED; }
#define PP(i, n, t, ...) {i, n, t, .changed = pos_prop, ##__VA_ARGS__}
#define POS_PROPS \
	PP(PO_SPACING, "spacing", T_REAL), PP(PO_PAD, "padding", T_REAL), PP(PO_TP, "topPadding", T_REAL), PP(PO_BP, "bottomPadding", T_REAL), PP(PO_LP, "leftPadding", T_REAL), PP(PO_RP, "rightPadding", T_REAL), \
	    {PO_ADD, "add", T_OBJ}, {PO_MOVE, "move", T_OBJ}, {PO_POPULATE, "populate", T_OBJ}, PP(PO_DIR, "layoutDirection", T_INT), {PO_EDIR, "effectiveLayoutDirection", T_INT, PF_RO}
static const SigDef pos_sigs[] = {{"positioningComplete", NULL}};
static const PropDef pos_props[] = {POS_PROPS};
static const PropDef grid_props[] = {POS_PROPS, PP(GD_ROWS, "rows", T_INT, .def = -1), PP(GD_COLS, "columns", T_INT, .def = -1), PP(GD_RSP, "rowSpacing", T_REAL, .def = -1), PP(GD_CSP, "columnSpacing", T_REAL, .def = -1), PP(GD_FLOW, "flow", T_INT),
    PP(GD_HALIGN, "horizontalItemAlignment", T_INT, .def = 1), PP(GD_VALIGN, "verticalItemAlignment", T_INT, .def = 0x20), {GD_EHALIGN, "effectiveHorizontalItemAlignment", T_INT, PF_RO, .def = 1}};
static const PropDef flow_props[] = {POS_PROPS, {GD_ROWS, "__rows", T_INT}, {GD_COLS, "__cols", T_INT}, {GD_RSP, "__rsp", T_REAL}, {GD_CSP, "__csp", T_REAL}, PP(GD_FLOW, "flow", T_INT)};
static const EnumDef grid_enums[] = {{"LeftToRight", 0}, {"TopToBottom", 1}, {"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignTop", 0x20}, {"AlignBottom", 0x40}, {"AlignVCenter", 0x80}};
static const MethodDef pos_methods[] = {{"forceLayout", m_forcelayout, 0}};
#define POSITIONER(v, n, slots, props) static TypeDef v = {.name = n, .module = "QtQuick", .super = &t_item, .size = sizeof(Positioner), .nslots = slots, PROPS(props), ENUMS(grid_enums), METHODS(pos_methods), SIGS(pos_sigs), .init = pos_init, .complete = pos_complete}
POSITIONER(t_row, "Row", PO_NSLOTS, pos_props);
POSITIONER(t_column, "Column", PO_NSLOTS, pos_props);
POSITIONER(t_grid, "Grid", GD_NSLOTS, grid_props);
POSITIONER(t_flow, "Flow", GD_FLOW + 1, flow_props);

// ---- Layout attached object ----------------------------------------------------------
enum { LA_FILLW, LA_FILLH, LA_PW, LA_PH, LA_MINW, LA_MINH, LA_MAXW, LA_MAXH, LA_ALIGN, LA_MARGINS, LA_LM, LA_RM, LA_TM, LA_BM, LA_ROW, LA_COL, LA_RSPAN, LA_CSPAN, LA_HSTRETCH, LA_VSTRETCH, LA_POLICY, LA_INDEX, LA_NSLOTS };
typedef struct { QObj o; bool fw_set, fh_set, minw_set, minh_set; uint8_t margin_set; double fbw, fbh; } LayoutAtt;
static void la_changed(QObj* o, int slot) {
	LayoutAtt* a = (LayoutAtt*) o;
	switch (slot) {
	case LA_FILLW: a->fw_set = true; break;
	case LA_FILLH: a->fh_set = true; break;
	case LA_MINW: a->minw_set = true; break;
	case LA_MINH: a->minh_set = true; break;
	}
	if (slot >= LA_LM && slot <= LA_BM) a->margin_set |= (uint8_t) (1 << (slot - LA_LM));
	Item* it = o->parent ? as_item(o->parent) : NULL;
	if (it) item_child_changed(it);
}
static bool la_fill(QObj* o, int slot, const Val* v) { // `false` differs from unset for nested layouts
	*(slot == LA_FILLW ? &((LayoutAtt*) o)->fw_set : &((LayoutAtt*) o)->fh_set) = true;
	if (o->v[slot].b != v->b) {
		o->v[slot].b = v->b;
		slot_notify(o, slot);
	} else la_changed(o, slot);
	return true;
}
static void la_init(QObj* o) { ((LayoutAtt*) o)->fbw = ((LayoutAtt*) o)->fbh = -1; }
#define LA(i, n, ...) {i, n, T_REAL, .changed = la_changed, ##__VA_ARGS__}
#define LAI(i, n, d) {i, n, T_INT, .def = d, .changed = la_changed}
static const PropDef la_props[] = {{LA_FILLW, "fillWidth", T_BOOL, .set = la_fill, .changed = la_changed}, {LA_FILLH, "fillHeight", T_BOOL, .set = la_fill, .changed = la_changed}, LA(LA_PW, "preferredWidth", .def = -1), LA(LA_PH, "preferredHeight", .def = -1),
    LA(LA_MINW, "minimumWidth"), LA(LA_MINH, "minimumHeight"), LA(LA_MAXW, "maximumWidth", .def = INFINITY), LA(LA_MAXH, "maximumHeight", .def = INFINITY), LAI(LA_ALIGN, "alignment", 0), LA(LA_MARGINS, "margins"),
    LA(LA_LM, "leftMargin"), LA(LA_RM, "rightMargin"), LA(LA_TM, "topMargin"), LA(LA_BM, "bottomMargin"), LAI(LA_ROW, "row", -1), LAI(LA_COL, "column", -1), LAI(LA_RSPAN, "rowSpan", 1), LAI(LA_CSPAN, "columnSpan", 1),
    LAI(LA_HSTRETCH, "horizontalStretchFactor", -1), LAI(LA_VSTRETCH, "verticalStretchFactor", -1), LAI(LA_POLICY, "useDefaultSizePolicy", 0), {LA_INDEX, "index", T_INT, PF_RO, .def = -1}};
static TypeDef t_layout_att = {.name = "LayoutAttached", .size = sizeof(LayoutAtt), .nslots = LA_NSLOTS, PROPS(la_props), .init = la_init, .fl = TF_ATTACHED_ONLY};
static const EnumDef policy_enums[] = {{"SizePolicyImplicit", 1}, {"SizePolicyExplicit", 2}};
static TypeDef t_layout = {.name = "Layout", .module = "QtQuick.Layouts", .size = sizeof(QObj), ENUMS(policy_enums), .fl = TF_UNCREATABLE, .attached = &t_layout_att};

// ---- Row/Column/GridLayout -------------------------------------------------------------
enum { LO_SPACING = ITEM_NSLOTS, LO_RSP, LO_CSP, LO_ROWS, LO_COLS, LO_FLOW, LO_DIR, LO_UNIFORM_W, LO_UNIFORM_H, LO_NSLOTS };
typedef struct { double min, pref, max; int stretch; bool used; } Track;
typedef struct Cell { Item* it; int r, c, rs, cs; double m[4] /* l r t b */, min[2], pref[2], max[2]; int stretch[2], align; bool fill[2]; } Cell;
typedef struct { Item it; bool busy; double min[2], max[2]; } Layout;
static TypeDef t_rowl, t_coll, t_gridl, t_stackl;
static bool is_layout(Item* i) { return i->o.type == &t_rowl || i->o.type == &t_coll || i->o.type == &t_gridl || i->o.type == &t_stackl; }
static void layout_hints(Item* it);

static void cell_hints(Cell* k) {
	Item* it = k->it;
	LayoutAtt* a = (LayoutAtt*) attached_get(&it->o, &t_layout, false);
	const Val* v = a ? a->o.v : NULL;
	bool lay = is_layout(it);
	if (lay) layout_hints(it);
	for (int d = 0; d < 2; d++) {
		bool set = a && (d ? a->fh_set : a->fw_set);
		k->fill[d] = set ? v[LA_FILLW + d].b : lay;
		double pref = v ? v[LA_PW + d].d : -1, imp = it->o.v[IT_IW + d].d;
		if (pref < 0) {
			if (imp > 0 || lay) pref = imp;
			else { // plain items keep the size they had before the layout touched them
				if (!a) a = (LayoutAtt*) attached_get(&it->o, &t_layout, true), v = a->o.v;
				double* fb = d ? &a->fbh : &a->fbw;
				if (*fb < 0) *fb = it->o.v[IT_W + d].d;
				pref = *fb;
			}
		}
		double mn = a && (d ? a->minh_set : a->minw_set) ? v[LA_MINW + d].d : lay ? ((Layout*) it)->min[d] : 0;
		double mx = v ? v[LA_MAXW + d].d : INFINITY;
		if (lay && mx == INFINITY) mx = ((Layout*) it)->max[d];
		mx = MAX(mx, mn);
		pref = CLAMP(pref, mn, mx);
		if (!k->fill[d]) mn = mx = pref;
		k->min[d] = mn, k->pref[d] = pref, k->max[d] = mx;
		k->stretch[d] = v ? v[LA_HSTRETCH + d].i : -1;
	}
	for (int i = 0; i < 4; i++) k->m[i] = v ? (a->margin_set & (1 << i) ? v[LA_LM + i].d : v[LA_MARGINS].d) : 0;
	k->align = v ? v[LA_ALIGN].i : 0;
}
static int collect(Item* it, Cell** out, int* nr, int* nc) {
	TypeDef* t = it->o.type;
	Cell* c = xcalloc((size_t) MAX(it->nch, 1), sizeof *c);
	int n = 0;
	*nr = *nc = 0;
	int cols = it->o.v[LO_COLS].i, rows = it->o.v[LO_ROWS].i, cr = 0, cc = 0;
	bool ttb = it->o.v[LO_FLOW].i == 1;
	if (t != &t_gridl) cols = t == &t_rowl ? INT32_MAX : 1, rows = -1, ttb = false;
	if (cols <= 0) cols = INT32_MAX;
	if (rows <= 0) rows = INT32_MAX;
	uint8_t* occ = NULL; // occupancy, for spans and explicit cells
	int or = 0, oc = 0;
	if (t == &t_gridl) {
		or = MIN(256, it->nch + 16), oc = MIN(256, (cols < 256 ? cols : it->nch) + 16);
		occ = xcalloc((size_t) or, (size_t) oc);
	}
	for (int i = 0; i < it->nch; i++) {
		Item* k = it->ch[i];
		if (!k->vis_self || k->ghost) continue;
		Cell* e = &c[n];
		*e = (Cell) {.it = k, .rs = 1, .cs = 1};
		cell_hints(e);
		if (e->fill[0] && e->max[0] <= 0) continue; // cannot be shown at all
		if (e->fill[1] && e->max[1] <= 0) continue;
		if (!occ) {
			e->r = t == &t_rowl ? 0 : n;
			e->c = t == &t_rowl ? n : 0;
		} else {
			QObj* a = attached_get(&k->o, &t_layout, false);
			int ar = a ? a->v[LA_ROW].i : -1, ac = a ? a->v[LA_COL].i : -1;
			e->rs = a ? CLAMP(a->v[LA_RSPAN].i, 1, 128) : 1;
			e->cs = a ? CLAMP(a->v[LA_CSPAN].i, 1, 128) : 1;
			if (ar >= 0) cr = MIN(ar, or - 1);
			if (ac >= 0) cc = MIN(ac, oc - 1);
			if (ar >= 0 && ac < 0 && !ttb) cc = 0;
			if (ar < 0 || ac < 0)
				for (int guard = 0; guard < or * oc; guard++) {
					bool ok = ttb ? cr + e->rs <= rows || !cr : cc + e->cs <= cols || !cc;
					for (int y = cr; ok && y < MIN(cr + e->rs, or); y++)
						for (int x = cc; ok && x < MIN(cc + e->cs, oc); x++) ok = !occ[y * oc + x];
					if (ok) break;
					if (ttb) {
						if (++cr >= MIN(rows, or)) cr = 0, cc = MIN(cc + 1, oc - 1);
					} else if (++cc >= MIN(cols, oc)) cc = 0, cr = MIN(cr + 1, or - 1);
				}
			e->r = cr;
			e->c = cc;
			for (int y = cr; y < MIN(cr + e->rs, or); y++)
				for (int x = cc; x < MIN(cc + e->cs, oc); x++) occ[y * oc + x] = 1;
		}
		*nr = MAX(*nr, e->r + e->rs);
		*nc = MAX(*nc, e->c + e->cs);
		n++;
	}
	free(occ);
	*out = c;
	return n;
}
static void tracks(const Cell* c, int n, int d, double sp, Track* t, int nt, bool uniform) {
	for (int i = 0; i < nt; i++) t[i] = (Track) {.stretch = -1};
	for (int pass = 0; pass < 2; pass++) // single cells first, spans distribute what is missing
		for (int i = 0; i < n; i++) {
			int at = d ? c[i].r : c[i].c, span = d ? c[i].rs : c[i].cs;
			double m = d ? c[i].m[2] + c[i].m[3] : c[i].m[0] + c[i].m[1];
			double mn = c[i].min[d] + m, pf = c[i].pref[d] + m, mx = c[i].max[d] + m;
			if ((span > 1) != pass) continue;
			if (!pass) {
				Track* k = &t[at];
				k->max = k->used ? MAX(k->max, mx) : mx;
				k->min = MAX(k->min, mn);
				k->pref = MAX(k->pref, pf);
				k->stretch = MAX(k->stretch, c[i].stretch[d]);
				k->used = true;
				continue;
			}
			double smin = sp * (span - 1), spf = smin, smx = smin;
			for (int j = at; j < at + span; j++) {
				if (!t[j].used) t[j].used = true, t[j].max = INFINITY;
				smin += t[j].min, spf += t[j].pref, smx += t[j].max;
			}
			for (int j = at; j < at + span; j++) {
				if (mn > smin) t[j].min += (mn - smin) / span;
				if (pf > spf) t[j].pref += (pf - spf) / span;
				if (mx > smx) t[j].max += (mx - smx) / span;
				t[j].max = MAX(t[j].max, t[j].min);
				t[j].pref = CLAMP(t[j].pref, t[j].min, t[j].max);
			}
		}
	if (uniform) {
		double mn = 0, pf = 0;
		for (int i = 0; i < nt; i++) mn = MAX(mn, t[i].min), pf = MAX(pf, t[i].pref);
		for (int i = 0; i < nt; i++) t[i].min = mn, t[i].pref = pf, t[i].max = MAX(t[i].max, pf);
	}
}
// The distribution rules of QGridLayoutRowData::calculateGeometries.
static void distribute(const Track* t, int n, double sp, double target, double* pos, double* size) {
	double smin = 0, spref = 0, smax = 0;
	int used = 0, sstretch = 0;
	for (int i = 0; i < n; i++) {
		smin += t[i].min, spref += t[i].pref, smax += t[i].max;
		used += t[i].used;
		if (t[i].stretch > 0) sstretch += t[i].stretch;
	}
	target -= sp * MAX(used - 1, 0);
	double* f = xcalloc((size_t) MAX(n, 1), sizeof *f);
	if (target < spref) {
		double avail = target - smin, want = spref - smin, sf = 0;
		for (int i = 0; i < n; i++) {
			double d = t[i].pref - t[i].min;
			size[i] = t[i].min;
			f[i] = d > 0 && avail > 0 ? d * pow(avail / want, d / want) : 0;
			sf += f[i];
		}
		for (int i = 0; i < n && sf > 0; i++) size[i] += avail * f[i] / sf;
	} else {
		// Growth is shared in proportion to the current size, or by stretch factors where any are set.
		bool over = target > smax;
		double avail = target - (over ? smax : spref), sf = 0, ssize = over ? smax : spref;
		bool* done = xcalloc((size_t) MAX(n, 1), sizeof *done);
		for (int i = 0; i < n; i++) {
			size[i] = over ? t[i].max : t[i].pref;
			if (!t[i].used || (!over && t[i].max - size[i] <= 0)) done[i] = true;
			else if (sstretch == 0) f[i] = t[i].stretch < 0 ? MAX(size[i], 1) : 0;
			else if (t[i].stretch == sstretch) f[i] = 1;
			else if (t[i].stretch > 0) {
				double st = t[i].stretch, x = (st * ssize - sstretch * size[i]) / (sstretch - st);
				double us = x > 0 ? size[i] + x : size[i], uss = x > 0 ? ssize + x : sstretch * size[i] / st;
				double beta = uss * 1.5 - ssize;
				f[i] = beta > 0 ? (us * 1.5 - size[i]) / beta : 1;
			}
			sf += f[i];
		}
		for (bool again = avail > 0 && !over; again;) {
			again = false;
			for (int i = 0; i < n; i++) {
				if (done[i] || sf <= 0 || size[i] + avail * f[i] / sf < t[i].max) continue;
				avail -= t[i].max - size[i];
				size[i] = t[i].max;
				sf -= f[i];
				done[i] = again = true;
				if (avail <= 0) again = false;
				break;
			}
		}
		for (int i = 0; i < n; i++)
			if (!done[i] && sf > 1e-9 && avail > 0) size[i] += avail * f[i] / sf;
		free(done);
	}
	double x = 0;
	for (int i = 0; i < n; i++) { // cell borders sit on whole pixels
		double end = x + size[i];
		pos[i] = round(x);
		size[i] = round(end) - pos[i];
		if (t[i].used) x = end + sp;
	}
	free(f);
}
static double lo_sp(Item* it, int d) { return it->o.type == &t_gridl ? it->o.v[d ? LO_RSP : LO_CSP].d : it->o.v[LO_SPACING].d; }
static double total(const Track* t, int n, double sp, int which) {
	double s = 0;
	int u = 0;
	for (int i = 0; i < n; i++) s += which == 0 ? t[i].min : which == 1 ? t[i].pref : t[i].max, u += t[i].used;
	return s + sp * MAX(u - 1, 0);
}
static void stack_hints(Item* it) {
	Layout* l = (Layout*) it;
	double p[2] = {0, 0}, mn[2] = {0, 0};
	for (int i = 0; i < it->nch; i++) {
		Cell c = {.it = it->ch[i]};
		if (c.it->ghost) continue;
		cell_hints(&c);
		for (int d = 0; d < 2; d++) {
			p[d] = MAX(p[d], c.pref[d] + c.m[d * 2] + c.m[d * 2 + 1]);
			if (c.fill[d]) mn[d] = MAX(mn[d], c.min[d]);
		}
	}
	l->min[0] = mn[0], l->min[1] = mn[1], l->max[0] = l->max[1] = INFINITY;
	item_set_implicit(it, p[0], p[1]);
}
static void layout_hints(Item* it) {
	Layout* l = (Layout*) it;
	if (it->o.type == &t_stackl) {
		stack_hints(it);
		return;
	}
	Cell* c;
	int nr, nc, n = collect(it, &c, &nr, &nc);
	double pref[2];
	for (int d = 0; d < 2; d++) {
		int nt = d ? nr : nc;
		Track* t = xcalloc((size_t) MAX(nt, 1), sizeof *t);
		tracks(c, n, d, lo_sp(it, d), t, nt, it->o.v[LO_UNIFORM_W + d].b);
		l->min[d] = total(t, nt, lo_sp(it, d), 0);
		pref[d] = total(t, nt, lo_sp(it, d), 1);
		l->max[d] = n ? total(t, nt, lo_sp(it, d), 2) : INFINITY;
		free(t);
	}
	free(c);
	bool busy = l->busy;
	l->busy = true;
	item_set_implicit(it, pref[0], pref[1]);
	l->busy = busy;
}
static void layout_polish(Item* it) {
	Layout* l = (Layout*) it;
	if (l->busy || !(it->o.fl & OF_COMPLETE)) return;
	layout_hints(it);
	if (!obj_alive(&it->o)) return;
	l->busy = true;
	Cell* c;
	int nr, nc, n = collect(it, &c, &nr, &nc);
	double *pos[2], *size[2];
	for (int d = 0; d < 2; d++) {
		int nt = d ? nr : nc;
		Track* t = xcalloc((size_t) MAX(nt, 1), sizeof *t);
		pos[d] = xcalloc((size_t) MAX(nt, 1), sizeof(double));
		size[d] = xcalloc((size_t) MAX(nt, 1), sizeof(double));
		tracks(c, n, d, lo_sp(it, d), t, nt, it->o.v[LO_UNIFORM_W + d].b);
		distribute(t, nt, lo_sp(it, d), d ? item_h(it) : item_w(it), pos[d], size[d]);
		free(t);
	}
	for (int i = 0; i < n; i++) {
		double g[2][2];
		if (!obj_alive(&c[i].it->o)) continue;
		for (int d = 0; d < 2; d++) {
			int at = d ? c[i].r : c[i].c, last = at + (d ? c[i].rs : c[i].cs) - 1;
			double m0 = c[i].m[d * 2], m1 = c[i].m[d * 2 + 1];
			double x = pos[d][at] + m0, w = pos[d][last] + size[d][last] - pos[d][at] - m0 - m1;
			int al = c[i].align;
			double s = c[i].fill[d] ? CLAMP(w, c[i].min[d], c[i].max[d]) : c[i].pref[d];
			double dx = w - s;
			if (d == 0) x += al & 4 ? dx / 2 : al & 2 ? dx : 0;
			else x += al & 0x20 ? 0 : al & 0x40 ? dx : dx / 2;
			if (d == 0 && it->o.v[LO_DIR].i == 1) x = item_w(it) - x - s;
			double x0 = round(x), x1 = c[i].fill[d] ? round(x + s) : x0 + ceil(s);
			if (!c[i].fill[d] && s == floor(s)) x1 = x0 + s;
			g[d][0] = x0, g[d][1] = MAX(0, x1 - x0);
		}
		item_set_size(c[i].it, g[0][1], g[1][1]);
		if (obj_alive(&c[i].it->o)) item_set_pos(c[i].it, g[0][0], g[1][0]);
	}
	for (int d = 0; d < 2; d++) free(pos[d]), free(size[d]);
	free(c);
	l->busy = false;
}
static void lo_dirty(Item* it, Item* c) {
	if (((Layout*) it)->busy) return;
	item_polish(it);
	if (it->par && is_layout(it->par)) lo_dirty(it->par, it);
}
static void lo_child(Item* it, Item* c, bool added) { lo_dirty(it, c); }
static void lo_geom(Item* it, RectF old) {
	if (!((Layout*) it)->busy) item_polish(it);
}
static void lo_prop(QObj* o, int slot) { lo_dirty((Item*) o, NULL); }
static const ItemVt lo_vt = {.polish = layout_polish, .child = lo_child, .child_geom = lo_dirty, .geom = lo_geom};
static void lo_init(QObj* o) { ((Item*) o)->vt = &lo_vt; }
static void lo_complete(QObj* o) {
	layout_hints((Item*) o);
	item_polish((Item*) o);
}
#define LP(i, n, t, ...) {i, n, t, .changed = lo_prop, ##__VA_ARGS__}
static const PropDef box_props[] = {LP(LO_SPACING, "spacing", T_REAL, .def = 5), {LO_RSP, "__rsp", T_REAL}, {LO_CSP, "__csp", T_REAL}, {LO_ROWS, "__rows", T_INT}, {LO_COLS, "__cols", T_INT}, {LO_FLOW, "__flow", T_INT}, LP(LO_DIR, "layoutDirection", T_INT), LP(LO_UNIFORM_W, "uniformCellSizes", T_BOOL), {LO_UNIFORM_H, "__uh", T_BOOL}};
static const PropDef gl_props[] = {{LO_SPACING, "__sp", T_REAL}, LP(LO_RSP, "rowSpacing", T_REAL, .def = 5), LP(LO_CSP, "columnSpacing", T_REAL, .def = 5), LP(LO_ROWS, "rows", T_INT, .def = -1), LP(LO_COLS, "columns", T_INT, .def = -1), LP(LO_FLOW, "flow", T_INT), LP(LO_DIR, "layoutDirection", T_INT),
    LP(LO_UNIFORM_W, "uniformCellWidths", T_BOOL), LP(LO_UNIFORM_H, "uniformCellHeights", T_BOOL)};
static const EnumDef gl_enums[] = {{"LeftToRight", 0}, {"TopToBottom", 1}};
#define LAYOUT(v, n, props) static TypeDef v = {.name = n, .module = "QtQuick.Layouts", .super = &t_item, .size = sizeof(Layout), .nslots = LO_NSLOTS, PROPS(props), ENUMS(gl_enums), .init = lo_init, .complete = lo_complete}
LAYOUT(t_rowl, "RowLayout", box_props);
LAYOUT(t_coll, "ColumnLayout", box_props);
LAYOUT(t_gridl, "GridLayout", gl_props);

// ---- StackLayout -------------------------------------------------------------------------
enum { SL_INDEX = ITEM_NSLOTS, SL_COUNT, SL_NSLOTS };
static TypeDef t_stackl;
enum { SA_CURRENT, SA_INDEX, SA_LAYOUT, SA_NSLOTS }; // StackLayout.index and friends on a child
static int stack_at(const Item* it) {
	int n = 0;
	for (int i = 0; i < it->par->nch; i++) {
		if (it->par->ch[i] == it) return it->ghost ? -1 : n;
		n += !it->par->ch[i]->ghost;
	}
	return -1;
}
static void stack_tell(QObj* a) {
	const Item* it = as_item(a->parent);
	QObj* l = it && it->par && !strcmp(it->par->o.type->name, "StackLayout") ? &it->par->o : NULL;
	int i = l ? stack_at(it) : -1;
	obj_ref(a);
	set_int(a, SA_INDEX, i);
	if (obj_alive(a)) set_bool(a, SA_CURRENT, l && i >= 0 && i == l->v[SL_INDEX].i);
	if (obj_alive(a)) set_obj(a, SA_LAYOUT, l);
	obj_unref(a);
}
static const PropDef sa_props[] = {{SA_CURRENT, "isCurrentItem", T_BOOL, PF_RO}, {SA_INDEX, "index", T_INT, PF_RO, .def = -1}, {SA_LAYOUT, "layout", T_OBJ, PF_RO}};
static TypeDef t_stack_att = {.name = "StackLayoutAttached", .size = sizeof(QObj), .nslots = SA_NSLOTS, PROPS(sa_props), .init = stack_tell, .fl = TF_ATTACHED_ONLY};
static void stack_polish(Item* it) {
	Layout* l = (Layout*) it;
	if (l->busy) return;
	stack_hints(it);
	l->busy = true;
	int cur = it->o.v[SL_INDEX].i, n = 0, at = 0;
	for (int i = 0; i < it->nch; i++) n += !it->ch[i]->ghost;
	set_int(&it->o, SL_COUNT, n);
	if (cur < 0 && n && !slot_has_binding(&it->o, SL_INDEX)) set_int(&it->o, SL_INDEX, cur = 0);
	for (int i = 0; i < it->nch; i++) {
		Item* c = it->ch[i];
		if (c->ghost) continue;
		bool shown = at++ == cur;
		Cell k = {.it = c};
		cell_hints(&k);
		set_bool(&c->o, IT_VISIBLE, shown);
		if (!obj_alive(&c->o) || !shown) continue;
		item_set_pos(c, k.m[0], k.m[2]);
		item_set_size(c, MIN(item_w(it) - k.m[0] - k.m[1], k.fill[0] ? k.max[0] : INFINITY), MIN(item_h(it) - k.m[2] - k.m[3], k.fill[1] ? k.max[1] : INFINITY));
	}
	l->busy = false;
	obj_ref(&it->o);
	for (int i = 0; obj_alive(&it->o) && i < it->nch; i++) {
		QObj* a = it->ch[i]->o.att ? attached_get(&it->ch[i]->o, &t_stackl, false) : NULL;
		if (a) stack_tell(a);
	}
	obj_unref(&it->o);
}
static void sl_child(Item* it, Item* c, bool added) { // the current child stays current when one before it goes
	int n = 0, before = 0;
	for (int i = 0; i < it->nch; i++) {
		if (it->ch[i]->ghost) continue;
		if (i < item_gone_at) before++;
		n++;
	}
	int cur = it->o.v[SL_INDEX].i;
	obj_ref(&it->o);
	set_int(&it->o, SL_COUNT, n);
	if (!added && !c->ghost && before < cur && obj_alive(&it->o)) set_int(&it->o, SL_INDEX, cur - 1);
	if (obj_alive(&it->o)) lo_dirty(it, c);
	obj_unref(&it->o);
}
static const ItemVt sl_vt = {.polish = stack_polish, .child = sl_child, .child_geom = lo_dirty, .geom = lo_geom};
static void sl_init(QObj* o) { ((Item*) o)->vt = &sl_vt; }
static void sl_complete(QObj* o) { stack_polish((Item*) o); }
static const PropDef sl_props[] = {LP(SL_INDEX, "currentIndex", T_INT, .def = -1), {SL_COUNT, "count", T_INT, PF_RO}};
static TypeDef t_stackl = {.name = "StackLayout", .module = "QtQuick.Layouts", .super = &t_item, .size = sizeof(Layout), .nslots = SL_NSLOTS, PROPS(sl_props), .init = sl_init, .complete = sl_complete, .attached = &t_stack_att};

void reg_layouts(void) {
	TypeDef* t[] = {&t_row, &t_column, &t_grid, &t_flow, &t_layout, &t_rowl, &t_coll, &t_gridl, &t_stackl};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	type_register(&t_posinfo);
}
