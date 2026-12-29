// scene: visual items. Item types embed Item first and give it an ItemVt in their init hook.
#pragma once
#include "engine_int.h"
#include "render.h"

typedef struct Item Item;
typedef struct Win Win; // window.c / input.c
struct PtrEvent;
struct KeyEvent;
typedef struct Paint {
	DList* l;
	Mat m;       // item → window; already set on the list when paint() runs
	float alpha; // accumulated opacity: multiply into every colour (see fade())
	float scale; // device scale of the target
	RectF clip;  // visible area in window coordinates
} Paint;
typedef struct ItemVt {
	void (*paint)(Item* it, Paint* p);                 // below the children
	void (*paint_over)(Item* it, Paint* p);            // above the children
	void (*geom)(Item* it, RectF old);                 // x, y, width or height changed
	void (*polish)(Item* it);                          // see item_polish
	void (*child)(Item* it, Item* child, bool added); // removed: item_gone_at is the place it had
	void (*child_geom)(Item* it, Item* child);         // child's size, implicit size or visibility changed
	void (*visible)(Item* it);                         // effective visibility changed
	void (*window)(Item* it);                          // moved to another window
	bool (*contains)(Item* it, double x, double y);
	// Input. Return true to accept. Coordinates are the item's own.
	bool (*press)(Item* it, struct PtrEvent* e);       // accepting grabs the pointer until release
	void (*move)(Item* it, struct PtrEvent* e);        // while grabbed
	void (*release)(Item* it, struct PtrEvent* e);
	void (*cancel)(Item* it);                          // grab stolen or item hidden/disabled
	void (*hover)(Item* it, struct PtrEvent* e, int phase); // 1 enter, 0 move, -1 leave
	bool (*wheel)(Item* it, struct PtrEvent* e);
	bool (*key)(Item* it, struct KeyEvent* e);         // only with active focus
	void (*focus)(Item* it, bool active);
	bool wants_text;                                   // editor: printable keys win over shortcuts
	void (*text_input)(Item* it, const char* preedit, const char* commit, int del_before, int del_after);
	int (*cursor)(Item* it);                           // Qt cursor shape, or -1
	// A parent (Flickable) may watch its descendants' pointer events: return true from `filter` to steal the grab.
	bool (*filter)(Item* it, Item* target, struct PtrEvent* e);
} ItemVt;

typedef struct PtrEvent {
	int kind;                 // 0 press, 1 move, 2 release, 3 wheel
	double x, y;              // in the receiving item
	double wx, wy;            // in the window
	int button, buttons, mods; // Qt values
	double ax, ay, px, py;    // wheel: angle (1/8 degree) and pixel deltas
	bool inverted, touch, accepted;
	int clicks;               // 2 for the press of a double click
	double time;
} PtrEvent;
typedef struct KeyEvent { int key; uint32_t scan; const char* text; int mods; bool down, repeat, accepted; } KeyEvent;

enum { // Item slots
	IT_X, IT_Y, IT_Z, IT_W, IT_H, IT_IW, IT_IH,
	IT_VISIBLE, IT_ENABLED, IT_OPACITY, IT_SCALE, IT_ROTATION, IT_ORIGIN, IT_CLIP, IT_SMOOTH, IT_AA,
	IT_FOCUS, IT_ACTIVEFOCUS, IT_TABFOCUS, IT_FOCUSPOLICY,
	IT_PARENT, IT_DATA, IT_CHILDREN, IT_RESOURCES, IT_VISCHILDREN, IT_TRANSFORM, IT_STATE, IT_STATES, IT_TRANSITIONS,
	IT_CRX, IT_CRY, IT_CRW, IT_CRH, IT_CRR, IT_CRB, IT_BASELINE, IT_MASK,
	IT_LINE_L, IT_LINE_R, IT_LINE_T, IT_LINE_B, IT_LINE_HC, IT_LINE_VC, IT_LINE_BL,
	AN_L, AN_R, AN_T, AN_B, AN_HC, AN_VC, AN_BL, AN_FILL, AN_CENTER,
	AN_MARGINS, AN_LM, AN_RM, AN_TM, AN_BM, AN_HCO, AN_VCO, AN_BLO, AN_ALIGN,
	LY_ENABLED, LY_EFFECT, LY_SMOOTH, LY_MIPMAP, LY_SAMPLES, LY_TEXSIZE, LY_SRCRECT, LY_SAMPLER, LY_LIVE, LY_WRAP, LY_FORMAT,
	IT_PALETTE,
	ITEM_NSLOTS
};
struct Item {
	QObj o;
	const ItemVt* vt;
	Item* par;               // visual parent
	Item** ch; int nch, capch; // visual children, creation order
	Win* win;                // set on a window's root item only
	Vec(Item*) anchored;     // items with anchors to this one
	Vec(Item*) ato_list;     // what this one is anchored to
	QObj* layer_fx;          // instance of layer.effect
	void* state_data;        // anim.c
	bool wset, hset;         // width/height explicit, otherwise they follow the implicit size
	bool ghost;              // layouts do not see it (Repeater)
	bool vis_self, en_self;  // own flags; the slots hold the effective values
	bool zsort, polish, focus_scope, border_valid, wants_hover, hovered, crect_used, in_anchors;
	uint8_t lm, rm, tm, bm;  // margin set individually
	uint16_t buttons;        // input: accepted buttons
	Vec(QObj*) hnd;          // pointer handlers (input.c)
	Item* subfocus;          // on focus scopes and tree roots: the item that has `focus` in this scope
	uint16_t hidden_by;      // effects showing this item in its place (ShaderEffectSource.hideSource)
	float padx, pady;        // positioner padding already added to x, y
};
extern TypeDef t_item, t_rectangle, t_transform, t_gradient, t_focusscope;
static inline double item_w(const Item* i) { return i->o.v[IT_W].d; }
static inline double item_h(const Item* i) { return i->o.v[IT_H].d; }
static inline Item* as_item(QObj* o) { return obj_isa(o, &t_item) ? (Item*) o : NULL; }
Item* item_new(TypeDef* t, Item* parent); // created from C; completed

void item_set_parent(Item* it, Item* parent, int at); // visual parent; at < 0: on top
void item_restack(Item* it, Item* ref, bool after);   // among siblings
void item_set_size(Item* it, double w, double h);     // like QML assignments, but keep bindings
void item_set_pos(Item* it, double x, double y);
void item_set_implicit(Item* it, double w, double h);
void item_update(Item* it);   // appearance changed: schedule a frame of its window
void item_polish(Item* it);   // run vt->polish before the next frame (once)
void scene_polish(void);      // runs all queued polish, repeatedly until settled
int item_settle_mark(void);   // for item_settle: before something is created
void item_settle(Item* top, int from); // runs what was queued since then for `top` and what is in it: its implicit size is right afterwards
Item* item_root(Item* it);
Win* item_win(Item* it);      // NULL when not in a window
QObj* win_obj(Win* w);        // the QML window
void win_schedule(Win* w);
Mat item_local_mat(Item* it); // item → parent
Mat item_mat(Item* it);       // item → window root
void item_map(Item* from, Item* to, double* x, double* y); // NULL: window coordinates
bool item_contains(Item* it, double x, double y);
void item_paint(Item* it, Paint* p);          // with its own transform; honours visibility
void item_paint_contents(Item* it, Paint* p); // without position, visibility, opacity; for effects
bool item_visible(const Item* it);
void item_child_changed(Item* it);  // tell the parent's vt->child_geom
int item_paint_order(Item* it, Item*** out); // children sorted by z; valid until the next call for the same item (malloc'd)
static inline uint32_t fade(uint32_t c, float a) { return a >= 1 ? c : (c & 0xffffff) | (uint32_t) ((float) (c >> 24) * a + .5f) << 24; }
RectF snap_rect(const Paint* p, RectF r); // align edges to device pixels when the matrix is axis-aligned
Grad* gradient_make(QObj* gradient, RectF r); // Gradient / LinearGradient / ... → render gradient, or NULL
void gradient_watch(QObj* g, Item* it);

bool context_menu(Item* it, double x, double y); // controls.c: opens the item's ContextMenu, if it has one
extern void (*hook_item_window)(Item* it); // window.c: the item now belongs to another window (or none)

// layer effects (effects.c). Wraps the item's painting; false: paint normally.
extern bool (*hook_layer_paint)(Item* it, Paint* p);
void item_attach_layer(Item* it, Item* fx); // makes a layer's effect repaint the item it belongs to

// ---- Input and focus (input.c) -------------------------------------------------
void input_attached(Item* it);            // got a new visual parent
void input_item_gone(Item* it);           // being destroyed, hidden, disabled or moved away
void item_force_focus(Item* it, int reason);
void input_detach(Item* it);              // is about to leave its parent
void item_focus_changed(Item* it);        // `focus` was assigned
Item* item_grabber(Win* w);
// Called by window.c
struct WinInput;
struct WinInput* win_input_new(Win* w, Item* root);
void win_input_free(struct WinInput* wi);
void win_pointer(struct WinInput* wi, int kind /* PtrEvent.kind, 4 = left the window */, double x, double y, int button, double ax, double ay, double px, double py, bool inverted, double time, bool touch);
void win_key(struct WinInput* wi, KeyEvent* e);
void win_focus(struct WinInput* wi, bool in);
void win_text_input(struct WinInput* wi, const char* preedit, const char* commit, int before, int after);
void win_hover_refresh(struct WinInput* wi); // geometry under the pointer may have changed
Item* win_focus_item(struct WinInput* wi); // also while the window has no keyboard
extern void (*win_focus_moved)(Item* root); // set by window.c: the above changed
bool win_is_active(struct WinInput* wi); // has the keyboard
struct WinInput* win_input_of(Win* w);       // window.c
void win_set_cursor(Win* w, int shape);      // window.c
void win_text_cursor(Win* w, bool enabled, RectF cursor); // window.c: input method state
extern int item_gone_at;                     // item.c, see ItemVt.child
double win_scale(Win* w);                    // window.c

// ---- Animation clock (anim.c) ----------------------------------------------------
typedef struct AnimTick { void (*fn)(void* ud, double now); void* ud; bool on; } AnimTick; // embed
void anim_tick_start(AnimTick* t); // fn runs before every frame while any window is visible, else at 60 Hz
void anim_tick_stop(AnimTick* t);
void anim_run(double now);         // window.c, from the frame callback
bool anim_active(void);
double easing_apply(int type, double t, double amplitude, double overshoot, double period, const float* bezier, int nbezier);
// Runs a Transition on one item of a view, x and y going from (x0,y0) to (x1,y1). NULL, without calling `done`,
// when nothing is left to run (disabled, empty, or no duration: the item is then in place). Otherwise the handle
// is valid until `done` returns, which happens once, even if the item was destroyed (`it` is then dead), or
// until trans_stop().
struct ItemTrans* trans_run(QObj* transition, Item* it, int index, double x0, double y0, double x1, double y1, void (*done)(void* ud, Item* it), void* ud);
void trans_stop(struct ItemTrans*);
void palette_refresh(QObj* o, int slot); // palette.c: Item.palette
bool palette_assign(QObj* o, int slot, const Val* v);
void palette_enabled(Item* it);
