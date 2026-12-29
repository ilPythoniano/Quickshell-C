// flick: Flickable, shared with the list views.
#pragma once
#include "scene.h"

enum { FL_CX = ITEM_NSLOTS, FL_CY, FL_CW, FL_CH, FL_CONTENT, FL_DIR, FL_BOUNDS, FL_BMOVE, FL_INTERACTIVE, FL_MAXV, FL_DECEL, FL_MOVING, FL_MOVINGH, FL_MOVINGV, FL_FLICKING, FL_FLICKINGH, FL_FLICKINGV, FL_DRAGGING, FL_DRAGGINGH, FL_DRAGGINGV,
	FL_HV, FL_VV, FL_ATXB, FL_ATXE, FL_ATYB, FL_ATYE, FL_TM, FL_BM, FL_LM, FL_RM, FL_OX, FL_OY, FL_VX, FL_VW, FL_VY, FL_VH, FL_PDELAY, FL_PIXEL, FL_SYNCD, FL_HOVER, FL_FDATA, FL_OVERX, FL_OVERY, FL_REBOUND, FL_NSLOTS };
typedef struct Axis {
	double vel;            // px/s, content direction
	double from, to, t0, dur; // running movement
	int ease;              // its easing type; 0: constant deceleration
	double press, start;   // pointer and content position when the press began
	bool drag;
} Axis;
typedef struct Flick {
	Item it;
	Item* body;            // contentItem
	Axis ax[2];
	AnimTick tick;
	double last_x, last_y, last_t, wheel_t;
	bool stole, moving;
	void (*moved)(struct Flick* f); // the content position changed (views)
	double (*snap)(struct Flick* f, int axis, double target); // where a movement may end
	void (*extent)(struct Flick* f, int axis, double* lo, double* hi); // allowed content positions
} Flick;
extern TypeDef t_flickable;
void flick_to(Flick* f, int axis, double pos, double ms); // animated; ms <= 0 jumps
void flick_stop(Flick* f);
void flick_bounds(Flick* f, int axis, double* lo, double* hi);
void flick_metrics(Flick* f); // recompute atYEnd, visibleArea, ...
extern const ItemVt flick_vt;
