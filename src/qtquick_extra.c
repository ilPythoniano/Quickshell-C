// qtquick_extra: small QtQuick types: Accessible, LayoutMirroring, EnterKey, Flipable, GraphicsInfo, Application,
// MultiPointTouchArea and PinchArea. The last two never see touch points: the input layer has a single pointer.
#include <float.h>
#include "modules.h"
#include "scene.h"

void reg_quick_extra(void);
extern TypeDef t_scale;                       // item.c
extern void (*hook_item_transform)(Item* it); // item.c: a transform of the item changed

// ---- Accessible: stored only, there is no accessibility bridge -----------------------------------
enum { AC_ROLE, AC_NAME, AC_DESC, AC_ID, AC_IGNORED, AC_LBY, AC_LFOR, AC_CHECKABLE, AC_CHECKED, AC_EDITABLE, AC_EXPANDABLE, AC_EXPANDED, AC_FOCUSABLE, AC_FOCUSED, AC_MULTILINE, AC_READONLY,
	AC_SELECTED, AC_SELECTABLE, AC_PRESSED, AC_MIXED, AC_DEFBUTTON, AC_PASSWORD, AC_SELTEXT, AC_SEARCH, AC_NSLOTS };
typedef struct { QObj o; uint32_t given; } Access; // given: state flags QML assigned, which the role then leaves alone
static void ac_role(QObj* o, int slot) {
	bool edit = false, check = false, fixed = false;
	switch (o->v[AC_ROLE].i) {
	case 0x29: fixed = true; break;                               // StaticText
	case 0x2a: edit = true; break;                                // EditableText
	case 0x2c: case 0x2d: case 0x87: check = true; break;         // CheckBox, RadioButton, Switch
	case 0x3: case 0xc: case 0x25: case 0x2b: case 0x2e: case 0x34: case 0x81: break; // ScrollBar, MenuItem, PageTab, Button, ComboBox, SpinBox, Terminal
	default: return;
	}
	const struct { int slot; bool on; } st[] = {{AC_FOCUSABLE, true}, {AC_CHECKABLE, check}, {AC_EDITABLE, edit}, {AC_READONLY, fixed}};
	for (int i = 0; i < LEN(st) && obj_alive(o); i++)
		if (st[i].on && !(((Access*) o)->given & 1u << st[i].slot)) set_bool(o, st[i].slot, true);
}
static bool ac_flag(QObj* o, int slot, const Val* v) {
	((Access*) o)->given |= 1u << slot;
	if (o->v[slot].b == v->b) return true;
	slot_store(o, slot, *v);
	slot_notify(o, slot);
	return true;
}
static const PropDef ac_props[] = {{AC_ROLE, "role", T_INT, .changed = ac_role}, {AC_NAME, "name", T_STR}, {AC_DESC, "description", T_STR}, {AC_ID, "id", T_STR}, {AC_IGNORED, "ignored", T_BOOL}, {AC_LBY, "labelledBy", T_OBJ}, {AC_LFOR, "labelFor", T_OBJ},
    {AC_CHECKABLE, "checkable", T_BOOL, .set = ac_flag}, {AC_CHECKED, "checked", T_BOOL}, {AC_EDITABLE, "editable", T_BOOL, .set = ac_flag}, {AC_EXPANDABLE, "expandable", T_BOOL}, {AC_EXPANDED, "expanded", T_BOOL}, {AC_FOCUSABLE, "focusable", T_BOOL, .set = ac_flag},
    {AC_FOCUSED, "focused", T_BOOL}, {AC_MULTILINE, "multiLine", T_BOOL}, {AC_READONLY, "readOnly", T_BOOL, .set = ac_flag}, {AC_SELECTED, "selected", T_BOOL}, {AC_SELECTABLE, "selectable", T_BOOL}, {AC_PRESSED, "pressed", T_BOOL},
    {AC_MIXED, "checkStateMixed", T_BOOL}, {AC_DEFBUTTON, "defaultButton", T_BOOL}, {AC_PASSWORD, "passwordEdit", T_BOOL}, {AC_SELTEXT, "selectableText", T_BOOL}, {AC_SEARCH, "searchEdit", T_BOOL}};
static const SigDef ac_sigs[] = {{"pressAction", NULL}, {"toggleAction", NULL}, {"increaseAction", NULL}, {"decreaseAction", NULL}, {"showOnScreenAction", NULL}, {"scrollUpAction", NULL}, {"scrollDownAction", NULL},
    {"scrollLeftAction", NULL}, {"scrollRightAction", NULL}, {"previousPageAction", NULL}, {"nextPageAction", NULL}};
static const EnumDef ac_enums[] = {
    {"NoRole", 0x0}, {"TitleBar", 0x1}, {"MenuBar", 0x2}, {"ScrollBar", 0x3}, {"Grip", 0x4}, {"Sound", 0x5}, {"Cursor", 0x6}, {"Caret", 0x7}, {"AlertMessage", 0x8}, {"Window", 0x9}, {"Client", 0xa}, {"PopupMenu", 0xb},
    {"MenuItem", 0xc}, {"ToolTip", 0xd}, {"Application", 0xe}, {"Document", 0xf}, {"Pane", 0x10}, {"Chart", 0x11}, {"Dialog", 0x12}, {"Border", 0x13}, {"Grouping", 0x14}, {"Separator", 0x15}, {"ToolBar", 0x16},
    {"StatusBar", 0x17}, {"Table", 0x18}, {"ColumnHeader", 0x19}, {"RowHeader", 0x1a}, {"Column", 0x1b}, {"Row", 0x1c}, {"Cell", 0x1d}, {"Link", 0x1e}, {"HelpBalloon", 0x1f}, {"Assistant", 0x20}, {"List", 0x21},
    {"ListItem", 0x22}, {"Tree", 0x23}, {"TreeItem", 0x24}, {"PageTab", 0x25}, {"PropertyPage", 0x26}, {"Indicator", 0x27}, {"Graphic", 0x28}, {"StaticText", 0x29}, {"EditableText", 0x2a}, {"Button", 0x2b}, {"PushButton", 0x2b},
    {"CheckBox", 0x2c}, {"RadioButton", 0x2d}, {"ComboBox", 0x2e}, {"ProgressBar", 0x30}, {"Dial", 0x31}, {"HotkeyField", 0x32}, {"Slider", 0x33}, {"SpinBox", 0x34}, {"Canvas", 0x35}, {"Animation", 0x36}, {"Equation", 0x37},
    {"ButtonDropDown", 0x38}, {"ButtonMenu", 0x39}, {"ButtonDropGrid", 0x3a}, {"Whitespace", 0x3b}, {"PageTabList", 0x3c}, {"Clock", 0x3d}, {"Splitter", 0x3e}, {"LayeredPane", 0x80}, {"Terminal", 0x81}, {"Desktop", 0x82},
    {"Paragraph", 0x83}, {"WebDocument", 0x84}, {"Section", 0x85}, {"Notification", 0x86}, {"Switch", 0x87}, {"ColorChooser", 0x404}, {"Footer", 0x40e}, {"Form", 0x410}, {"Heading", 0x414}, {"Note", 0x41b},
    {"ComplementaryContent", 0x42c}, {"BlockQuote", 0x431}, {"UserRole", 0xffff},
    {"Polite", 0}, {"Assertive", 1}};
static JSValue ac_nothing(QObj* o, int argc, JSValueConst* argv) { return JS_UNDEFINED; }
static JSValue ac_ignore(QObj* o, int argc, JSValueConst* argv) {
	set_bool(o, AC_IGNORED, JS_ToBool(js, ARG(0)) > 0);
	return JS_UNDEFINED;
}
static JSValue ac_strip(QObj* o, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	char* w = s;
	bool tag = false;
	for (const char* p = s; *p; p++) {
		if (*p == '<') tag = true;
		else if (*p == '>' && tag) tag = false;
		else if (!tag) *w++ = *p;
	}
	*w = 0;
	JSValue r = js_str(s);
	free(s);
	return r;
}
static const MethodDef ac_methods[] = {{"announce", ac_nothing, 2}, {"valueChanged", ac_nothing, 0}, {"cursorPositionChanged", ac_nothing, 0}, {"setIgnored", ac_ignore, 1}, {"stripHtml", ac_strip, 1}};
static TypeDef t_acc_att = {.name = "AccessibleAttached", .size = sizeof(Access), .nslots = AC_NSLOTS, PROPS(ac_props), SIGS(ac_sigs), METHODS(ac_methods), .fl = TF_ATTACHED_ONLY};
static TypeDef t_acc = {.name = "Accessible", .module = "QtQuick", .size = sizeof(QObj), ENUMS(ac_enums), .fl = TF_UNCREATABLE, .attached = &t_acc_att};

// ---- LayoutMirroring (stored only: nothing is mirrored), EnterKey ---------------------------------
static const PropDef lm_props[] = {{0, "enabled", T_BOOL}, {1, "childrenInherit", T_BOOL}};
static TypeDef t_mirror_att = {.name = "LayoutMirroringAttached", .size = sizeof(QObj), .nslots = 2, PROPS(lm_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_mirror = {.name = "LayoutMirroring", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_mirror_att};
static const PropDef ek_props[] = {{0, "type", T_INT}};
static TypeDef t_enter_att = {.name = "EnterKeyAttached", .size = sizeof(QObj), .nslots = 1, PROPS(ek_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_enter = {.name = "EnterKey", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_enter_att};

// ---- GraphicsInfo: the values of an item that is not in a window yet -----------------------------
static const PropDef gi_props[] = {{0, "api", T_INT, PF_RO}, {1, "shaderType", T_INT, PF_RO}, {2, "shaderCompilationType", T_INT, PF_RO}, {3, "shaderSourceType", T_INT, PF_RO}, {4, "majorVersion", T_INT, PF_RO, .def = 2},
    {5, "minorVersion", T_INT, PF_RO}, {6, "profile", T_INT, PF_RO}, {7, "renderableType", T_INT, PF_RO}};
static const EnumDef gi_enums[] = {{"Unknown", 0}, {"Software", 1}, {"OpenVG", 2}, {"OpenGL", 3}, {"Direct3D11", 4}, {"Vulkan", 5}, {"Metal", 6}, {"Null", 7}, {"Direct3D12", 8}, {"OpenGLRhi", 3}, {"Direct3D11Rhi", 4}, {"VulkanRhi", 5},
    {"MetalRhi", 6}, {"NullRhi", 7}, {"UnknownShadingLanguage", 0}, {"GLSL", 1}, {"HLSL", 2}, {"RhiShader", 3}, {"RuntimeCompilation", 1}, {"OfflineCompilation", 2}, {"ShaderSourceString", 1}, {"ShaderSourceFile", 2}, {"ShaderByteCode", 4},
    {"OpenGLNoProfile", 0}, {"OpenGLCoreProfile", 1}, {"OpenGLCompatibilityProfile", 2}, {"SurfaceFormatUnspecified", 0}, {"SurfaceFormatOpenGL", 1}, {"SurfaceFormatOpenGLES", 2}};
static TypeDef t_ginfo_att = {.name = "GraphicsInfoAttached", .size = sizeof(QObj), .nslots = 8, PROPS(gi_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_ginfo = {.name = "GraphicsInfo", .module = "QtQuick", .size = sizeof(QObj), ENUMS(gi_enums), .fl = TF_UNCREATABLE, .attached = &t_ginfo_att};

// ---- Application: the same data as Qt.application -------------------------------------------------
enum { AP_NAME, AP_VERSION, AP_ORG, AP_DOMAIN, AP_DISPLAY, AP_ARGS, AP_ACTIVE, AP_STATE, AP_DIR, AP_MULTI, AP_FONT, AP_SCREENS, AP_HINTS, AP_NSLOTS };
static JSValue qt_member(const char* name) {
	JSValue g = JS_GetGlobalObject(js), q = js_prop(g, "Qt"), r = js_prop(q, name);
	JS_FreeValue(js, q);
	JS_FreeValue(js, g);
	return r;
}
static const char* const ap_names[] = {"name", "version", "organization", "domain", "displayName", "arguments", "active", "state", "layoutDirection", NULL, "font", "screens"};
static JSValue ap_get(QObj* o, int slot) {
	if (slot == AP_HINTS) return qt_member("styleHints");
	JSValue a = qt_member("application"), r = js_prop(a, ap_names[slot]);
	if (slot == AP_DISPLAY && JS_IsUndefined(r)) r = js_prop(a, "name");
	if (slot == AP_SCREENS && JS_IsUndefined(r)) r = js_array();
	JS_FreeValue(js, a);
	return r;
}
static bool ap_set(QObj* o, int slot, const Val* v) {
	JSValue a = qt_member("application");
	js_set(a, ap_names[slot], val_to_js(v));
	JS_FreeValue(js, a);
	slot_notify(o, slot);
	return true;
}
#define AP_STR(s, n) {s, n, T_STR, .js_get = ap_get, .set = ap_set}
static const PropDef ap_props[] = {AP_STR(AP_NAME, "name"), AP_STR(AP_VERSION, "version"), AP_STR(AP_ORG, "organization"), AP_STR(AP_DOMAIN, "domain"), AP_STR(AP_DISPLAY, "displayName"), {AP_ARGS, "arguments", T_VAR, PF_RO, .js_get = ap_get},
    {AP_ACTIVE, "active", T_BOOL, PF_RO, .js_get = ap_get}, {AP_STATE, "state", T_INT, PF_RO, .js_get = ap_get}, {AP_DIR, "layoutDirection", T_INT, PF_RO, .js_get = ap_get}, {AP_MULTI, "supportsMultipleWindows", T_BOOL, PF_RO, .def = 1},
    {AP_FONT, "font", T_VAR, PF_RO, .js_get = ap_get}, {AP_SCREENS, "screens", T_VAR, PF_RO, .js_get = ap_get}, {AP_HINTS, "styleHints", T_VAR, PF_RO, .js_get = ap_get}};
static const SigDef ap_sigs[] = {{"aboutToQuit", NULL}};
static TypeDef t_app = {.name = "Application", .module = "QtQuick", .size = sizeof(QObj), .nslots = AP_NSLOTS, PROPS(ap_props), SIGS(ap_sigs), .fl = TF_SINGLETON | TF_UNCREATABLE};

// ---- Flipable ------------------------------------------------------------------------------------
enum { FP_FRONT = ITEM_NSLOTS, FP_BACK, FP_SIDE, FP_NSLOTS };
typedef struct { Item it; QObj* flip; } Flipable; // flip: the Scale that keeps the back readable
static TypeDef t_flipable;
static void side_show(QObj* o, bool on) {
	if (!o) return;
	obj_set(o, "opacity", JS_NewInt32(js, on));
	if (obj_alive(o)) obj_set(o, "enabled", JS_NewBool(js, on));
}
static void flip_back(Flipable* f, Mat m) {
	Item* b = as_item(slot_obj(&f->it.o, FP_BACK));
	if (!b) return;
	if (!obj_alive(f->flip)) {
		if (f->flip) obj_unref(f->flip);
		f->flip = obj_ref(obj_new(&t_scale, &b->o));
		list_insert(&b->o, IT_TRANSFORM, 0, f->flip);
	}
	double v[] = {item_w(b) / 2, item_h(b) / 2, 0, m.a < 0 ? -1 : 1, m.d < 0 ? -1 : 1}; // origin.x, .y, .z, xScale, yScale
	for (int i = 0; i < LEN(v) && obj_alive(f->flip); i++) set_real(f->flip, i, v[i]);
}
static void flip_update(Item* it) {
	if (!obj_isa(&it->o, &t_flipable)) return;
	Mat m = item_local_mat(it);
	bool back = m.a * m.d - m.b * m.c < 0;
	if (back) flip_back((Flipable*) it, m);
	if (it->o.v[FP_SIDE].i == back) return;
	slot_store(&it->o, FP_SIDE, v_int(back));
	side_show(slot_obj(&it->o, FP_FRONT), !back);
	if (obj_alive(&it->o)) side_show(slot_obj(&it->o, FP_BACK), back);
	if (obj_alive(&it->o)) slot_notify(&it->o, FP_SIDE);
}
static void flip_child(QObj* o, int slot) {
	Item* c = as_item(slot_obj(o, slot));
	if (!c) return;
	item_set_parent(c, (Item*) o, -1);
	if (slot == FP_BACK) side_show(&c->o, o->v[FP_SIDE].i == 1);
}
static void flip_geom(Item* it, RectF old) { flip_update(it); }
static const ItemVt flip_vt = {.geom = flip_geom};
static void flip_init(QObj* o) { ((Item*) o)->vt = &flip_vt; }
static void flip_complete(QObj* o) { flip_update((Item*) o); }
static void flip_destroy(QObj* o) {
	if (((Flipable*) o)->flip) obj_unref(((Flipable*) o)->flip);
}
static const PropDef fp_props[] = {{FP_FRONT, "front", T_OBJ, .changed = flip_child}, {FP_BACK, "back", T_OBJ, .changed = flip_child}, {FP_SIDE, "side", T_INT, PF_RO}};
static const EnumDef fp_enums[] = {{"Front", 0}, {"Back", 1}};
static TypeDef t_flipable = {.name = "Flipable", .module = "QtQuick", .super = &t_item, .size = sizeof(Flipable), .nslots = FP_NSLOTS, PROPS(fp_props), ENUMS(fp_enums), .init = flip_init, .complete = flip_complete, .destroy = flip_destroy};

// ---- MultiPointTouchArea, PinchArea --------------------------------------------------------------
enum { MP_POINTS = ITEM_NSLOTS, MP_MIN, MP_MAX, MP_MOUSE, MP_NSLOTS };
static const PropDef mp_props[] = {{MP_POINTS, "touchPoints", T_LIST}, {MP_MIN, "minimumTouchPoints", T_INT}, {MP_MAX, "maximumTouchPoints", T_INT, .def = INT32_MAX}, {MP_MOUSE, "mouseEnabled", T_BOOL, .def = 1}};
static const SigDef mp_sigs[] = {{"pressed", "touchPoints"}, {"updated", "touchPoints"}, {"released", "touchPoints"}, {"canceled", "touchPoints"}, {"gestureStarted", "gesture"}, {"touchUpdated", "touchPoints"}};
static TypeDef t_multi = {.name = "MultiPointTouchArea", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = MP_NSLOTS, PROPS(mp_props), SIGS(mp_sigs)};
#define TPR(i, n) {i, n, T_REAL, PF_RO}
static const PropDef tp_props[] = {{0, "pointId", T_INT, PF_RO}, {1, "pressed", T_BOOL, PF_RO}, TPR(2, "x"), TPR(3, "y"), TPR(4, "pressure"), TPR(5, "rotation"), TPR(6, "startX"), TPR(7, "startY"), TPR(8, "previousX"), TPR(9, "previousY"), TPR(10, "sceneX"), TPR(11, "sceneY")};
static TypeDef t_touchpoint = {.name = "TouchPoint", .module = "QtQuick", .size = sizeof(QObj), .nslots = 12, PROPS(tp_props)};

enum { PA_TARGET = ITEM_NSLOTS, PA_MINS, PA_MAXS, PA_MINR, PA_MAXR, PA_AXIS, PA_MINX, PA_MAXX, PA_MINY, PA_MAXY, PA_ACTIVE, PA_NSLOTS };
static const PropDef pa_props[] = {{PA_TARGET, "pinch.target", T_OBJ}, {PA_MINS, "pinch.minimumScale", T_REAL, .def = 1}, {PA_MAXS, "pinch.maximumScale", T_REAL, .def = 1}, {PA_MINR, "pinch.minimumRotation", T_REAL}, {PA_MAXR, "pinch.maximumRotation", T_REAL},
    {PA_AXIS, "pinch.dragAxis", T_INT}, {PA_MINX, "pinch.minimumX", T_REAL, .def = -FLT_MAX}, {PA_MAXX, "pinch.maximumX", T_REAL, .def = FLT_MAX}, {PA_MINY, "pinch.minimumY", T_REAL, .def = -FLT_MAX}, {PA_MAXY, "pinch.maximumY", T_REAL, .def = FLT_MAX},
    {PA_ACTIVE, "pinch.active", T_BOOL, PF_RO}};
static const SigDef pa_sigs[] = {{"pinchStarted", "pinch"}, {"pinchUpdated", "pinch"}, {"pinchFinished", "pinch"}, {"smartZoom", "pinch"}};
static TypeDef t_pincharea = {.name = "PinchArea", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = PA_NSLOTS, PROPS(pa_props), SIGS(pa_sigs)};
static const EnumDef pinch_enums[] = {{"NoDrag", 0}, {"XAxis", 1}, {"YAxis", 2}, {"XAndYAxis", 3}, {"XandYAxis", 3}};

// ---- SafeArea: Wayland has no notches; only what the program adds itself ---------------------
enum { SF_T, SF_L, SF_R, SF_B, SF_AT, SF_AL, SF_AR, SF_AB, SF_NSLOTS };
static void safe_add(QObj* o, int slot) { set_real(o, slot - SF_AT, o->v[slot].d); }
#define SAFE(a, i) {SF_##i, "margins." a, T_REAL, PF_RO}, {SF_A##i, "additionalMargins." a, T_REAL, .changed = safe_add}
static const PropDef safe_props[] = {SAFE("top", T), SAFE("left", L), SAFE("right", R), SAFE("bottom", B)};
static TypeDef t_safe_att = {.name = "SafeAreaAttached", .size = sizeof(QObj), .nslots = SF_NSLOTS, PROPS(safe_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_safe = {.name = "SafeArea", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_safe_att};

void reg_quick_extra(void) {
	TypeDef* t[] = {&t_safe, &t_acc, &t_mirror, &t_enter, &t_ginfo, &t_app, &t_flipable, &t_multi, &t_touchpoint, &t_pincharea};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	enum_register("QtQuick", "Pinch", pinch_enums, LEN(pinch_enums));
	hook_item_transform = flip_update;
}
