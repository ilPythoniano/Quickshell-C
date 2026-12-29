// qs_upower: Quickshell.Services.UPower, batteries and power profiles on the system bus.
#include "dbus.h"
#include "loop.h"
#include "modules.h"
#include <ctype.h>
#include <math.h>

#define MODULE "Quickshell.Services.UPower"
#define UPOWER "org.freedesktop.UPower"
#define UPOWER_PATH "/org/freedesktop/UPower"
#define PROFILES UPOWER ".PowerProfiles"
#define PROFILES_PATH UPOWER_PATH "/PowerProfiles"
enum { MAX_DEVICES = 256, MAX_TEXT = 64 << 10, MAX_HOLDS = 256 };

static const EnumDef state_enums[] = {
	{"Unknown", 0}, {"Charging", 1}, {"Discharging", 2}, {"Empty", 3}, {"FullyCharged", 4}, {"PendingCharge", 5}, {"PendingDischarge", 6}
};
enum { TYPE_BATTERY = 2 };
static const EnumDef type_enums[] = {
	{"Unknown", 0}, {"LinePower", 1}, {"Battery", TYPE_BATTERY}, {"Ups", 3}, {"Monitor", 4}, {"Mouse", 5}, {"Keyboard", 6}, {"Pda", 7}, {"Phone", 8},
	{"MediaPlayer", 9}, {"Tablet", 10}, {"Computer", 11}, {"GamingInput", 12}, {"Pen", 13}, {"Touchpad", 14}, {"Modem", 15}, {"Network", 16},
	{"Headset", 17}, {"Speakers", 18}, {"Headphones", 19}, {"Video", 20}, {"OtherAudio", 21}, {"RemoteControl", 22}, {"Printer", 23},
	{"Scanner", 24}, {"Camera", 25}, {"Wearable", 26}, {"Toy", 27}, {"BluetoothGeneric", 28}
};
enum { SAVER, BALANCED, PERFORMANCE };
static const EnumDef profile_enums[] = {{"PowerSaver", SAVER}, {"Balanced", BALANCED}, {"Performance", PERFORMANCE}};
static const EnumDef profile_wire[] = {{"power-saver", SAVER}, {"balanced", BALANCED}, {"performance", PERFORMANCE}};
static const EnumDef reason_enums[] = {{"None", 0}, {"LapDetected", 1}, {"HighTemperature", 2}};
static const EnumDef reason_wire[] = {{"", 0}, {"lap-detected", 1}, {"high-operating-temperature", 2}};

// ---- Helpers --------------------------------------------------------------
static int enum_value(const EnumDef* e, int n, const char* s) {
	for (int i = 0; s && i < n; i++)
		if (!strcmp(e[i].name, s)) return e[i].v;
	return -1;
}
static bool read_bool(sd_bus_message* m, bool* out) {
	int b;
	if (sd_bus_message_read_basic(m, 'b', &b) <= 0) return false;
	*out = b;
	return true;
}
static bool read_num(sd_bus_message* m, double* out) {
	char t;
	if (sd_bus_message_peek_type(m, &t, NULL) <= 0 || !strchr("ynqiuxtd", t)) return false;
	JSValue v = bus_msg_js(m);
	*out = js_num(v);
	JS_FreeValue(js, v);
	return isfinite(*out);
}
static const char* read_str(sd_bus_message* m) {
	const char* s;
	return sd_bus_message_read_basic(m, 's', &s) > 0 ? s : NULL;
}
// set_val would go through the setters meant for QML.
static void update(QObj* o, int slot, Val v) {
	if (val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(o, slot, v);
	slot_notify(o, slot);
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) { return 0; }

// A daemon on the system bus: started once if it is not running, then followed through restarts.
typedef struct {
	const char* name;
	BusWatch* w;
	bool asked;
	void (*changed)(const char* owner); // "" = gone
} Daemon;
static void on_started(void* ud, sd_bus_message* m, const char* error) {
	if (error) warn("upower: could not start %s: %s", ((Daemon*) ud)->name, error);
}
static void on_daemon(void* ud, const char* owner) {
	Daemon* d = ud;
	if (!*owner && !d->asked)
		bus_call(bus_system(), "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "StartServiceByName", on_started, d, "su", d->name, 0u);
	d->asked = true;
	d->changed(owner);
}
static void daemon_follow(Daemon* d) {
	d->asked = false;
	if (bus_system()) d->w = bus_watch_name(bus_system(), d->name, on_daemon, d);
	else warn("upower: no system bus, %s will not work", d->name);
}
static void daemon_leave(Daemon* d) {
	bus_cancel(d);
	bus_unwatch(d->w);
	d->w = NULL;
}

// ---- UPowerDevice ---------------------------------------------------------
enum {
	D_TYPE, D_SUPPLY, D_ENERGY, D_CAPACITY, D_RATE, D_TO_EMPTY, D_TO_FULL, D_PERCENT, D_PRESENT, D_STATE, D_HEALTH, D_HEALTH_OK,
	D_ICON, D_LAPTOP, D_NATIVE, D_MODEL, D_READY, D_NSLOTS
};
typedef struct {
	QObj o;
	BusObj* bus;
	char* path;
} Device;
static QObj *upower, *devices;
static Device* display;
static Vec(Device*) known; // every device of the running daemon, listed in `devices` once ready

static void on_device_prop(void* ud, const char* name, sd_bus_message* m) {
	QObj* o = ud;
	static const struct { const char* name; int slot; } map[] = {
		{"Type", D_TYPE}, {"PowerSupply", D_SUPPLY}, {"Energy", D_ENERGY}, {"EnergyFull", D_CAPACITY}, {"EnergyRate", D_RATE}, {"TimeToEmpty", D_TO_EMPTY},
		{"TimeToFull", D_TO_FULL}, {"Percentage", D_PERCENT}, {"IsPresent", D_PRESENT}, {"State", D_STATE}, {"Capacity", D_HEALTH},
		{"IconName", D_ICON}, {"NativePath", D_NATIVE}, {"Model", D_MODEL}
	};
	int slot = -1;
	for (int i = 0; i < LEN(map); i++)
		if (!strcmp(map[i].name, name)) slot = map[i].slot;
	if (slot < 0) return;
	bool b;
	double d;
	const char* s;
	switch (slot_type(o, slot)) {
	case T_BOOL:
		if (read_bool(m, &b)) update(o, slot, v_bool(b));
		break;
	case T_INT:
		if (read_num(m, &d) && d >= 0 && d < (slot == D_TYPE ? LEN(type_enums) : LEN(state_enums))) update(o, slot, v_int((int) d));
		break;
	case T_REAL:
		if (read_num(m, &d)) update(o, slot, v_real(slot == D_PERCENT ? d / 100 : d));
		break;
	default:
		if ((s = read_str(m))) update(o, slot, v_str(str_newn(s, strnlen(s, MAX_TEXT))));
	}
	if (slot == D_TYPE || slot == D_SUPPLY) update(o, D_LAPTOP, v_bool(o->v[D_TYPE].i == TYPE_BATTERY && o->v[D_SUPPLY].b));
	if (slot == D_HEALTH) update(o, D_HEALTH_OK, v_bool(o->v[D_HEALTH].d != 0));
}
static void on_device_ready(void* ud, bool ok) {
	Device* d = ud;
	if (!ok) return;
	update(&d->o, D_READY, v_bool(true));
	if (d != display && d->bus) model_insert(devices, -1, &d->o);
}
static void device_bind(Device* d, const char* owner, const char* path) {
	busobj_free(d->bus);
	free(d->path);
	d->path = xstrdup(path);
	d->bus = busobj_new(bus_system(), owner, path, UPOWER ".Device", on_device_prop, on_device_ready, d);
}
static void device_unbind(Device* d) {
	busobj_free(d->bus);
	free(d->path);
	d->bus = NULL;
	d->path = NULL;
}
static void device_destroy(QObj* o) { device_unbind((Device*) o); }

static const PropDef device_props[] = {
	{D_TYPE, "type", T_INT, PF_RO},
	{D_SUPPLY, "powerSupply", T_BOOL, PF_RO},
	{D_ENERGY, "energy", T_REAL, PF_RO},
	{D_CAPACITY, "energyCapacity", T_REAL, PF_RO},
	{D_RATE, "changeRate", T_REAL, PF_RO},
	{D_TO_EMPTY, "timeToEmpty", T_REAL, PF_RO},
	{D_TO_FULL, "timeToFull", T_REAL, PF_RO},
	{D_PERCENT, "percentage", T_REAL, PF_RO},
	{D_PRESENT, "isPresent", T_BOOL, PF_RO},
	{D_STATE, "state", T_INT, PF_RO},
	{D_HEALTH, "healthPercentage", T_REAL, PF_RO},
	{D_HEALTH_OK, "healthSupported", T_BOOL, PF_RO},
	{D_ICON, "iconName", T_STR, PF_RO},
	{D_LAPTOP, "isLaptopBattery", T_BOOL, PF_RO},
	{D_NATIVE, "nativePath", T_STR, PF_RO},
	{D_MODEL, "model", T_STR, PF_RO},
	{D_READY, "ready", T_BOOL, PF_RO},
};
static TypeDef t_device = {
	.name = "UPowerDevice", .module = MODULE, .fl = TF_UNCREATABLE, .size = sizeof(Device), .nslots = D_NSLOTS, PROPS(device_props), .destroy = device_destroy
};

// ---- UPower ---------------------------------------------------------------
enum { U_DISPLAY, U_DEVICES, U_ON_BATTERY, U_NSLOTS };
static char* upower_owner;
static BusObj* upower_bus;
static sd_bus_slot* upower_sigs;
static char upower_tag;

static int device_find(const char* path) {
	for (int i = 0; i < known.n; i++)
		if (known.d[i]->path && !strcmp(known.d[i]->path, path)) return i;
	return -1;
}
static void device_remove(int i) {
	Device* d = known.d[i];
	vec_del(&known, i);
	device_unbind(d);
	if (d->o.v[D_READY].b) model_remove(devices, &d->o);
	obj_delete_later(&d->o);
}
static void device_add(const char* path) {
	int i = device_find(path);
	if (i >= 0) {
		if (known.d[i]->o.v[D_READY].b) return;
		device_remove(i); // could not be read before
	}
	if (known.n >= MAX_DEVICES) return;
	Device* d = (Device*) obj_new(&t_device, upower);
	vec_push(&known, d);
	device_bind(d, upower_owner, path);
}
static void on_upower_prop(void* ud, const char* name, sd_bus_message* m) {
	bool b;
	if (!strcmp(name, "OnBattery") && read_bool(m, &b)) update(upower, U_ON_BATTERY, v_bool(b));
}
static void on_display(void* ud, sd_bus_message* m, const char* error) {
	const char* path;
	if (error) warn("upower: finding the display device failed: %s", error);
	else if (sd_bus_message_read_basic(m, 'o', &path) > 0) device_bind(display, upower_owner, path);
}
static void on_devices(void* ud, sd_bus_message* m, const char* error) {
	const char* path;
	if (error) {
		warn("upower: listing the devices failed: %s", error);
		return;
	}
	if (sd_bus_message_enter_container(m, 'a', "o") <= 0) return;
	while (sd_bus_message_read_basic(m, 'o', &path) > 0) device_add(path);
}
static int on_upower_signal(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *path, *from = sd_bus_message_get_sender(m), *member = sd_bus_message_get_member(m);
	if (!from || !upower_owner || strcmp(from, upower_owner) || sd_bus_message_read_basic(m, 'o', &path) <= 0) return 0;
	int i = device_find(path);
	if (!strcmp(member, "DeviceAdded")) device_add(path);
	else if (!strcmp(member, "DeviceRemoved") && i >= 0) device_remove(i);
	return 0;
}
static void upower_reset(void) {
	bus_cancel(&upower_tag);
	busobj_free(upower_bus);
	upower_bus = NULL;
	upower_sigs = sd_bus_slot_unref(upower_sigs);
	free(upower_owner);
	upower_owner = NULL;
}
static void on_upower_owner(const char* owner) {
	upower_reset();
	while (known.n) device_remove(known.n - 1);
	device_unbind(display);
	update(&display->o, D_READY, v_bool(false)); // keeps its last values, a restarting daemon must not blank the battery
	if (!*owner) return;
	sd_bus* b = bus_system();
	upower_owner = xstrdup(owner);
	char* s = xasprintf("type='signal',sender='%s',path='" UPOWER_PATH "',interface='" UPOWER "'", owner);
	sd_bus_add_match_async(b, &upower_sigs, s, on_upower_signal, on_match, NULL); // before listing: nothing is missed
	free(s);
	upower_bus = busobj_new(b, owner, UPOWER_PATH, UPOWER, on_upower_prop, NULL, NULL);
	bus_call(b, owner, UPOWER_PATH, UPOWER, "GetDisplayDevice", on_display, &upower_tag, NULL);
	bus_call(b, owner, UPOWER_PATH, UPOWER, "EnumerateDevices", on_devices, &upower_tag, NULL);
}
static Daemon upower_daemon = {.name = UPOWER, .changed = on_upower_owner};

static void upower_init(QObj* o) {
	upower = o;
	devices = model_new(o);
	display = (Device*) obj_new(&t_device, o);
	slot_store(o, U_DEVICES, v_obj(devices));
	slot_store(o, U_DISPLAY, v_obj(&display->o));
	daemon_follow(&upower_daemon);
}
static void upower_destroy(QObj* o) {
	daemon_leave(&upower_daemon);
	upower_reset();
	vec_free(&known);
	upower = devices = NULL;
	display = NULL;
}
static const PropDef upower_props[] = {
	{U_DISPLAY, "displayDevice", T_OBJ, PF_RO}, {U_DEVICES, "devices", T_OBJ, PF_RO}, {U_ON_BATTERY, "onBattery", T_BOOL, PF_RO}
};
static TypeDef t_upower = {
	.name = "UPower", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = U_NSLOTS,
	PROPS(upower_props), .init = upower_init, .destroy = upower_destroy
};

// ---- PowerProfiles --------------------------------------------------------
enum { R_PROFILE, R_HAS_PERF, R_REASON, R_HOLDS, R_NSLOTS };
static QObj* profiles;
static BusObj* profiles_bus;
static char* holds_key; // serialised holds, tells real changes apart

static int profile_of(JSValueConst dict) {
	char* s = js_prop_str(dict, "Profile");
	int v = enum_value(profile_wire, LEN(profile_wire), s);
	free(s);
	return v;
}
static JSValue read_dicts(sd_bus_message* m) { // aa{sv}
	char t;
	const char* sig;
	return sd_bus_message_peek_type(m, &t, &sig) > 0 && t == 'a' && !strcmp(sig, "a{sv}") ? bus_msg_js(m) : JS_UNDEFINED;
}
static JSValue dict_text(JSValueConst dict, const char* k) {
	JSValue v = js_prop(dict, k);
	if (JS_IsString(v)) return v;
	JS_FreeValue(js, v);
	return js_str("");
}
static void on_holds(JSValueConst list) {
	JSValue out = js_array();
	for (int i = 0, n = MIN(js_len(list), MAX_HOLDS); i < n; i++) {
		JSValue e = js_at(list, i);
		int p = profile_of(e);
		if (p >= 0) {
			JSValue h = JS_NewObject(js);
			js_set(h, "profile", JS_NewInt32(js, p));
			js_set(h, "applicationId", dict_text(e, "ApplicationId"));
			js_set(h, "reason", dict_text(e, "Reason"));
			js_push(out, h);
		}
		JS_FreeValue(js, e);
	}
	JSValue text = JS_JSONStringify(js, out, JS_UNDEFINED, JS_UNDEFINED);
	char* key = js_cstr(text);
	JS_FreeValue(js, text);
	bool same = !strcmp(holds_key ? holds_key : "[]", key);
	free(holds_key);
	holds_key = key;
	if (same) return JS_FreeValue(js, out);
	slot_store(profiles, R_HOLDS, v_js(out));
	slot_notify(profiles, R_HOLDS);
}
static void on_profiles_prop(void* ud, const char* name, sd_bus_message* m) {
	int v;
	if (!strcmp(name, "ActiveProfile")) {
		if ((v = enum_value(profile_wire, LEN(profile_wire), read_str(m))) >= 0) update(profiles, R_PROFILE, v_int(v));
	} else if (!strcmp(name, "PerformanceDegraded")) {
		if ((v = enum_value(reason_wire, LEN(reason_wire), read_str(m))) >= 0) update(profiles, R_REASON, v_int(v));
	} else if (!strcmp(name, "Profiles") || !strcmp(name, "ActiveProfileHolds")) {
		JSValue list = read_dicts(m);
		if (!JS_IsArray(list)) return JS_FreeValue(js, list);
		if (*name == 'A') on_holds(list);
		else {
			bool has = false;
			for (int i = 0, n = js_len(list); i < n && !has; i++) {
				JSValue e = js_at(list, i);
				has = profile_of(e) == PERFORMANCE;
				JS_FreeValue(js, e);
			}
			update(profiles, R_HAS_PERF, v_bool(has));
		}
		JS_FreeValue(js, list);
	}
}
static void on_profiles_owner(const char* owner) {
	busobj_free(profiles_bus);
	profiles_bus = *owner ? busobj_new(bus_system(), owner, PROFILES_PATH, PROFILES, on_profiles_prop, NULL, NULL) : NULL;
}
static Daemon profiles_daemon = {.name = PROFILES, .changed = on_profiles_owner};

static bool set_profile(QObj* o, int slot, const Val* v) {
	if (!profiles_bus) warn("upower: cannot set the power profile, power-profiles-daemon is not running");
	else if (v->i < SAVER || v->i > PERFORMANCE) warn("upower: invalid power profile %d", v->i);
	else if (v->i == PERFORMANCE && !o->v[R_HAS_PERF].b) warn("upower: this device has no performance profile");
	else {
		busobj_set(profiles_bus, "ActiveProfile", "s", profile_wire[v->i].name);
		update(o, slot, v_int(v->i));
	}
	return true;
}
static void profiles_init(QObj* o) {
	profiles = o;
	slot_store(o, R_HOLDS, v_js(js_array()));
	daemon_follow(&profiles_daemon);
}
static void profiles_destroy(QObj* o) {
	daemon_leave(&profiles_daemon);
	busobj_free(profiles_bus);
	free(holds_key);
	profiles_bus = NULL;
	holds_key = NULL;
	profiles = NULL;
}
static const PropDef profiles_props[] = {
	{R_PROFILE, "profile", T_INT, .def = BALANCED, .set = set_profile},
	{R_HAS_PERF, "hasPerformanceProfile", T_BOOL, PF_RO},
	{R_REASON, "degradationReason", T_INT, PF_RO},
	{R_HOLDS, "holds", T_VAR, PF_RO},
};
static TypeDef t_profiles = {
	.name = "PowerProfiles", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = R_NSLOTS,
	PROPS(profiles_props), .init = profiles_init, .destroy = profiles_destroy
};

// ---- Enums ----------------------------------------------------------------
static JSValue enum_str(const EnumDef* e, int n, JSValueConst v, bool spaced, const char* unknown) {
	double d = js_num(v);
	for (int i = 0; i < n; i++) {
		if (e[i].v != d) continue;
		char out[64];
		int k = 0;
		for (const char* s = e[i].name; *s && k < (int) sizeof out - 2; s++) {
			if (spaced && s != e[i].name && isupper((unsigned char) *s)) out[k++] = ' ';
			out[k++] = *s;
		}
		return js_strn(out, (size_t) k);
	}
	return js_str(unknown);
}
#define ENUM_TYPE(id, qml, table, skip, spaced, unknown) \
	static JSValue id##_str(QObj* o, int argc, JSValueConst* argv) { return enum_str(table + skip, LEN(table) - skip, ARG(0), spaced, unknown); } \
	static const MethodDef id##_methods[] = {{"toString", id##_str, 1}}; \
	static TypeDef t_##id = {.name = qml, .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(table), METHODS(id##_methods)}
ENUM_TYPE(dev_state, "UPowerDeviceState", state_enums, 0, true, "Invalid Status");
ENUM_TYPE(dev_type, "UPowerDeviceType", type_enums, 0, true, "Invalid Type");
ENUM_TYPE(profile, "PowerProfile", profile_enums, 0, false, "Invalid");
ENUM_TYPE(reason, "PerformanceDegradationReason", reason_enums, 1, false, "Invalid"); // the original has no text for None

void reg_upower(void) {
	TypeDef* t[] = {&t_device, &t_upower, &t_profiles, &t_dev_state, &t_dev_type, &t_profile, &t_reason};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
