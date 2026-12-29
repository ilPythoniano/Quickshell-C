// Quickshell.Bluetooth: BlueZ's object tree (adapters, devices, batteries) as QML objects.
// Device names and values are chosen by whoever is in radio range.
#include "dbus.h"
#include "modules.h"
#include <math.h>

#define BLUEZ "org.bluez"
#define ADAPTER_IFACE "org.bluez.Adapter1"
#define DEVICE_IFACE "org.bluez.Device1"
#define BATTERY_IFACE "org.bluez.Battery1"
#define OM_IFACE "org.freedesktop.DBus.ObjectManager"
#define PROPS_IFACE "org.freedesktop.DBus.Properties"
enum { MAX_OBJECTS = 4096, MAX_TEXT = 4096, MAX_WIRE = 12 };

static const EnumDef adapter_state[] = {{"Disabled", 0}, {"Enabled", 1}, {"Enabling", 2}, {"Disabling", 3}, {"Blocked", 4}};
enum { ST_BLOCKED = 4 };
static const EnumDef device_state[] = {{"Disconnected", 0}, {"Connected", 1}, {"Disconnecting", 2}, {"Connecting", 3}};
enum { ST_DISCONNECTED, ST_CONNECTED, ST_DISCONNECTING, ST_CONNECTING };

enum { A_NAME, A_ENABLED, A_STATE, A_DISCOVERABLE, A_DISCOVERABLE_TIMEOUT, A_DISCOVERING, A_PAIRABLE, A_PAIRABLE_TIMEOUT, A_DEVICES, A_ID, A_PATH, A_NSLOTS };
enum { D_ADDRESS, D_NAME, D_DEVICE_NAME, D_ICON, D_STATE, D_CONNECTED, D_PAIRED, D_BONDED, D_PAIRING, D_TRUSTED, D_BLOCKED, D_WAKE, D_HAS_BATTERY, D_BATTERY, D_ADAPTER, D_PATH, D_NSLOTS };

// Which D-Bus property feeds which slot. type: b s u as on the bus, S PowerState, % byte 0-100, o the device's adapter.
typedef struct { const char *iface, *key; int slot; char type; } Wire;
static const Wire adapter_wires[] = {
	{ADAPTER_IFACE, "Alias", A_NAME, 's'}, {ADAPTER_IFACE, "Powered", A_ENABLED, 'b'}, {ADAPTER_IFACE, "PowerState", A_STATE, 'S'},
	{ADAPTER_IFACE, "Discoverable", A_DISCOVERABLE, 'b'}, {ADAPTER_IFACE, "DiscoverableTimeout", A_DISCOVERABLE_TIMEOUT, 'u'},
	{ADAPTER_IFACE, "Discovering", A_DISCOVERING, 'b'}, {ADAPTER_IFACE, "Pairable", A_PAIRABLE, 'b'}, {ADAPTER_IFACE, "PairableTimeout", A_PAIRABLE_TIMEOUT, 'u'}
};
static const Wire device_wires[] = {
	{DEVICE_IFACE, "Address", D_ADDRESS, 's'}, {DEVICE_IFACE, "Name", D_DEVICE_NAME, 's'}, {DEVICE_IFACE, "Alias", D_NAME, 's'},
	{DEVICE_IFACE, "Icon", D_ICON, 's'}, {DEVICE_IFACE, "Connected", D_CONNECTED, 'b'}, {DEVICE_IFACE, "Paired", D_PAIRED, 'b'},
	{DEVICE_IFACE, "Bonded", D_BONDED, 'b'}, {DEVICE_IFACE, "Trusted", D_TRUSTED, 'b'}, {DEVICE_IFACE, "Blocked", D_BLOCKED, 'b'},
	{DEVICE_IFACE, "WakeAllowed", D_WAKE, 'b'}, {DEVICE_IFACE, "Adapter", D_ADAPTER, 'o'}, {BATTERY_IFACE, "Percentage", D_BATTERY, '%'}
};
_Static_assert(LEN(adapter_wires) <= MAX_WIRE && LEN(device_wires) <= MAX_WIRE, "MAX_WIRE");

typedef struct Ent Ent;
typedef struct { // the bus side of one slot; also identifies its pending Get and Set calls
	Ent* e;
	const Wire* w;
	Val real;    // last value reported by BlueZ
	int writes;  // Set calls without an answer
	bool warned;
} Prop;
typedef struct { Ent* e; int calls; } Op; // identifies pending method calls
struct Ent { // an adapter or a device
	QObj o;
	char* path;
	char* adapter; // devices: path of the adapter
	bool device, listed, gone;
	int nprops;
	Prop props[MAX_WIRE];
	Op link, pair, misc;
};

static TypeDef t_adapter, t_device;
static QObj *bt, *bt_adapters, *bt_devices;
static Vec(Ent*) ents;
static BusWatch* watch;
static sd_bus_slot* matches[4];
static char* owner; // unique name of BlueZ, NULL when it is not running
static int manager;  // its address identifies the pending GetManagedObjects

enum { BT_DEFAULT, BT_ADAPTERS, BT_DEVICES, BT_NSLOTS };

// Text for either side: valid UTF-8 (the bus drops clients that send anything else), limited in size.
static Str* clean_text(const char* s) {
	size_t n = strnlen(s, MAX_TEXT + 1);
	if (n > MAX_TEXT)
		for (n = MAX_TEXT; n > MAX_TEXT - 4 && ((unsigned char) s[n] & 0xc0) == 0x80;) n--;
	Buf b = {0};
	for (const char *p = s, *end = s + n; p < end;) {
		char c[8];
		uint32_t cp = utf8_next(&p, end);
		if (cp >= 0xd800 && cp < 0xe000) cp = 0xfffd;
		buf_add(&b, c, (size_t) utf8_put(c, cp));
	}
	Str* r = str_newn(b.d ? b.d : "", b.n);
	buf_free(&b);
	return r;
}

static const char* kind(const Ent* e) { return e->device ? "device" : "adapter"; }

// Changes coming from BlueZ. set_val() would run the write hooks and send them back.
static void put(Ent* e, int slot, Val v) { // takes v
	QObj* o = &e->o;
	if (val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(o, slot, v);
	if (e->device && slot == D_CONNECTED) put(e, D_STATE, v_int(v.b ? ST_CONNECTED : ST_DISCONNECTED));
	slot_notify(o, slot);
}

static Ent* ent_find(const char* path) {
	for (int i = 0; path && i < ents.n; i++)
		if (!strcmp(ents.d[i]->path, path)) return ents.d[i];
	return NULL;
}
static Prop* prop_find(Ent* e, const char* iface, const char* key) {
	for (int i = 0; i < e->nprops; i++)
		if (!strcmp(e->props[i].w->key, key) && !strcmp(e->props[i].w->iface, iface)) return &e->props[i];
	return NULL;
}
static Prop* prop_of(Ent* e, int slot) {
	for (int i = 0; i < e->nprops; i++)
		if (e->props[i].w->slot == slot) return &e->props[i];
	return NULL;
}

// Brings device.adapter and adapter.devices in line with the device's adapter path.
static void device_link(Ent* d) {
	if (!d->listed) return;
	Ent* a = ent_find(d->adapter);
	if (a && (a->device || !a->listed)) a = NULL;
	QObj *to = a ? &a->o : NULL, *from = slot_obj(&d->o, D_ADAPTER);
	if (to == from) return;
	if (from) model_remove(slot_obj(from, A_DEVICES), &d->o);
	if (to) model_insert(slot_obj(to, A_DEVICES), -1, &d->o);
	put(d, D_ADAPTER, v_obj(to));
}

// ---- Values from the bus --------------------------------------------------
// `m` is inside the variant. Leaves the property alone when the value makes no sense.
static void prop_read(Prop* p, sd_bus_message* m, bool store_only) {
	static const char* const power[] = {"off", "on", "off-enabling", "on-disabling", "off-blocked"};
	Ent* e = p->e;
	char want = p->w->type == 'S' ? 's' : p->w->type == '%' ? 'y' : p->w->type, got = 0;
	union { int b; uint32_t u; uint8_t y; const char* s; } x = {0};
	Val v = {0};
	bool ok = sd_bus_message_peek_type(m, &got, NULL) > 0 && got == want && sd_bus_message_read_basic(m, want, &x) > 0;
	if (ok) switch (p->w->type) {
	case 'b': v = v_bool(x.b); break;
	case 'u': v = v_real(x.u); break;
	case '%': v = v_real(MIN(x.y, 100) * 0.01); break;
	case 's': v = v_str(clean_text(x.s)); break;
	case 'S':
		ok = false;
		for (int i = 0; i < LEN(power); i++)
			if (!strcmp(x.s, power[i])) v = v_int(i), ok = true;
		break;
	case 'o':
		free(e->adapter);
		e->adapter = xstrdup(x.s);
		device_link(e);
		return;
	}
	if (!ok) {
		if (!p->warned) warn("bluetooth: ignoring an invalid %s of %s %s", p->w->key, kind(e), e->path);
		p->warned = true;
		return;
	}
	val_free(&p->real);
	p->real = val_dup(v);
	if (store_only) val_free(&v);
	else put(e, p->w->slot, v);
}
static bool variant_read(Prop* p, sd_bus_message* m, bool store_only) {
	char t;
	const char* sig;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0 || t != 'v') return false;
	if (!p) return sd_bus_message_skip(m, "v") >= 0;
	if (sd_bus_message_enter_container(m, 'v', sig) <= 0) return false;
	prop_read(p, m, store_only);
	return sd_bus_message_rewind(m, false) >= 0 && sd_bus_message_skip(m, NULL) >= 0 && sd_bus_message_exit_container(m) >= 0;
}
static bool dict_read(Ent* e, const char* iface, sd_bus_message* m) { // a{sv}
	const char* key;
	int r;
	if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return false;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		if (sd_bus_message_read_basic(m, 's', &key) <= 0) return false;
		if (!variant_read(prop_find(e, iface, key), m, false) || sd_bus_message_exit_container(m) < 0) return false;
	}
	return r == 0 && sd_bus_message_exit_container(m) >= 0;
}

static void on_got(void* ud, sd_bus_message* m, const char* error) {
	Prop* p = ud;
	Ent* e = p->e;
	if (error) dbg("bluetooth: reading %s of %s failed: %s", p->w->key, e->path, error);
	else variant_read(p, m, p->writes > 0);
	if (e->device && p->w->slot == D_CONNECTED && !e->link.calls) put(e, D_STATE, v_int(e->o.v[D_CONNECTED].b ? ST_CONNECTED : ST_DISCONNECTED));
}
static void prop_get(Prop* p) {
	bus_call(bus_system(), BLUEZ, p->e->path, PROPS_IFACE, "Get", on_got, p, "ss", p->w->iface, p->w->key);
}

// ---- Objects --------------------------------------------------------------
static void ent_cancel(Ent* e) {
	for (int i = 0; i < e->nprops; i++) bus_cancel(&e->props[i]);
	bus_cancel(&e->link);
	bus_cancel(&e->pair);
	bus_cancel(&e->misc);
}
static void ent_destroy(QObj* o) {
	Ent* e = (Ent*) o;
	ent_cancel(e);
	for (int i = 0; i < e->nprops; i++) val_free(&e->props[i].real);
	e->nprops = 0;
	free(e->path);
	free(e->adapter);
	e->path = e->adapter = NULL;
}
static Ent* ent_new(const char* path, bool device) {
	if (ents.n >= MAX_OBJECTS) {
		static bool said;
		if (!said) warn("bluetooth: more than %d objects, ignoring the rest", MAX_OBJECTS);
		said = true;
		return NULL;
	}
	Ent* e = (Ent*) obj_new(device ? &t_device : &t_adapter, bt);
	const Wire* w = device ? device_wires : adapter_wires;
	e->device = device;
	e->path = xstrdup(path);
	e->link.e = e->pair.e = e->misc.e = e;
	e->nprops = device ? LEN(device_wires) : LEN(adapter_wires);
	for (int i = 0; i < e->nprops; i++) e->props[i] = (Prop) {.e = e, .w = &w[i], .real = val_dup(w[i].type == 'o' ? v_bool(false) : e->o.v[w[i].slot])};
	slot_store(&e->o, device ? D_PATH : A_PATH, v_str(str_new(path)));
	if (!device) {
		slot_store(&e->o, A_ID, v_str(str_new(strrchr(path, '/') + 1)));
		slot_store(&e->o, A_DEVICES, v_obj(model_new(&e->o)));
	}
	return e;
}
static void relink_all(void) {
	set_obj(bt, BT_DEFAULT, model_at(bt_adapters, 0));
	for (int i = 0; i < ents.n; i++)
		if (ents.d[i]->device) device_link(ents.d[i]);
}
static void ent_list(Ent* e) {
	e->listed = true;
	vec_push(&ents, e);
	if (e->device) device_link(e);
	model_insert(e->device ? bt_devices : bt_adapters, -1, &e->o);
	if (!e->device) relink_all();
}
static void ent_remove(Ent* e) {
	for (int i = 0; i < ents.n; i++)
		if (ents.d[i] == e) { vec_del(&ents, i); break; }
	e->gone = true;
	ent_cancel(e);
	if (e->device) {
		QObj* a = slot_obj(&e->o, D_ADAPTER);
		if (a) model_remove(slot_obj(a, A_DEVICES), &e->o);
		model_remove(bt_devices, &e->o);
	} else {
		model_remove(bt_adapters, &e->o);
		relink_all();
	}
	obj_delete_later(&e->o);
}
static void drop_all(void) {
	for (int device = 1; device >= 0; device--)
		for (int i = ents.n - 1; i >= 0; i = MIN(i, ents.n) - 1)
			if (ents.d[i]->device == device) ent_remove(ents.d[i]);
}

static bool ifaces_read(const char* path, sd_bus_message* m) { // a{sa{sv}}
	const char* iface;
	bool adapter = false, device = false;
	int r;
	if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") <= 0) return false;
	// The interfaces come in any order: look for the one that decides the kind first.
	while ((r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
		if (sd_bus_message_read_basic(m, 's', &iface) <= 0) return false;
		if (!strcmp(iface, ADAPTER_IFACE)) adapter = true;
		if (!strcmp(iface, DEVICE_IFACE)) device = true;
		if (sd_bus_message_skip(m, "a{sv}") < 0 || sd_bus_message_exit_container(m) < 0) return false;
	}
	if (r < 0 || sd_bus_message_rewind(m, false) < 0) return false;
	Ent* e = ent_find(path);
	if (!e && (adapter || device)) e = ent_new(path, !adapter);
	bool ok = true;
	while (ok && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
		ok = sd_bus_message_read_basic(m, 's', &iface) > 0 && (e ? dict_read(e, iface, m) : sd_bus_message_skip(m, "a{sv}") >= 0);
		if (ok && e && e->device && !strcmp(iface, BATTERY_IFACE)) put(e, D_HAS_BATTERY, v_bool(true));
		ok = ok && sd_bus_message_exit_container(m) >= 0;
	}
	if (e && !e->listed) ent_list(e);
	return ok && r == 0 && sd_bus_message_exit_container(m) >= 0;
}

static void on_objects(void* ud, sd_bus_message* m, const char* error) {
	const char* path;
	if (error) {
		warn("bluetooth: reading the objects of BlueZ failed: %s", error);
		return;
	}
	bool ok = sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") > 0;
	while (ok && sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0)
		ok = sd_bus_message_read_basic(m, 'o', &path) > 0 && ifaces_read(path, m) && sd_bus_message_exit_container(m) >= 0;
	if (!ok) warn("bluetooth: BlueZ sent a malformed list of objects");
}

static void on_removed(const char* path, sd_bus_message* m) {
	const char* iface;
	Ent* e = ent_find(path);
	bool self = false, battery = false;
	if (!e || sd_bus_message_enter_container(m, 'a', "s") <= 0) return;
	while (sd_bus_message_read_basic(m, 's', &iface) > 0) {
		if (!strcmp(iface, e->device ? DEVICE_IFACE : ADAPTER_IFACE)) self = true;
		if (e->device && !strcmp(iface, BATTERY_IFACE)) battery = true;
	}
	if (self) ent_remove(e);
	else if (battery) {
		put(e, D_BATTERY, v_real(0));
		put(e, D_HAS_BATTERY, v_bool(false));
	}
}
static int on_signal(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *from = sd_bus_message_get_sender(m), *s;
	if (!from || !owner || strcmp(from, owner)) return 0;
	if (sd_bus_message_is_signal(m, PROPS_IFACE, "PropertiesChanged")) {
		Ent* e = ent_find(sd_bus_message_get_path(m));
		if (!e || sd_bus_message_read_basic(m, 's', &s) <= 0) return 0;
		if (!strcmp(s, BATTERY_IFACE) && !(e->device && e->o.v[D_HAS_BATTERY].b)) return 0;
		const char *iface = s, *key;
		if (!dict_read(e, iface, m) || sd_bus_message_enter_container(m, 'a', "s") <= 0) return 0;
		while (sd_bus_message_read_basic(m, 's', &key) > 0) {
			Prop* p = prop_find(e, iface, key);
			if (p) prop_get(p);
		}
	} else if (sd_bus_message_is_signal(m, OM_IFACE, "InterfacesAdded")) {
		if (sd_bus_message_read_basic(m, 'o', &s) > 0) ifaces_read(s, m);
	} else if (sd_bus_message_is_signal(m, OM_IFACE, "InterfacesRemoved")) {
		if (sd_bus_message_read_basic(m, 'o', &s) > 0) on_removed(s, m);
	}
	return 0;
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const sd_bus_error* e = sd_bus_message_get_error(m);
	if (e) warn("bluetooth: could not subscribe to BlueZ: %s", e->message ? e->message : e->name);
	return 0;
}

static void on_owner(void* ud, const char* name) {
	if (!strcmp(name, owner ? owner : "")) return;
	bus_cancel(&manager);
	free(owner);
	owner = *name ? xstrdup(name) : NULL;
	drop_all();
	// Only asked of a running BlueZ: the call would start the service otherwise.
	if (owner) bus_call(bus_system(), BLUEZ, "/", OM_IFACE, "GetManagedObjects", on_objects, &manager, NULL);
	else dbg("bluetooth: BlueZ is not running");
}

// ---- Requests -------------------------------------------------------------
static bool usable(Ent* e) {
	if (e->gone) err("bluetooth: %s %s no longer exists", kind(e), e->path);
	return !e->gone;
}
static void request(Op* op, const char* method, BusReplyFn fn) {
	Ent* e = op->e;
	op->calls++;
	bus_call(bus_system(), BLUEZ, e->path, e->device ? DEVICE_IFACE : ADAPTER_IFACE, method, fn, op, NULL);
}
static Ent* finished(Op* op, const char* what, const char* error) {
	op->calls--;
	if (error) warn("bluetooth: %s %s %s failed: %.300s", what, kind(op->e), op->e->path, error);
	return op->e;
}

static void on_written(void* ud, sd_bus_message* m, const char* error) {
	Prop* p = ud;
	p->writes--;
	if (error) warn("bluetooth: writing %s of %s %s failed: %.300s", p->w->key, kind(p->e), p->e->path, error);
	if (p->writes) return; // a newer value is on its way
	// Ask when BlueZ took the value without announcing it, and after an error: what is known may be out of date.
	if (error || !val_eq(&p->e->o.v[p->w->slot], &p->real)) prop_get(p);
	if (error) put(p->e, p->w->slot, val_dup(p->real));
}
static void link_done(Op* op, const char* what, const char* error) {
	Ent* e = finished(op, what, error);
	if (op->calls || e->o.v[D_STATE].i <= ST_CONNECTED) return;
	if (error) put(e, D_STATE, v_int(e->o.v[D_CONNECTED].b ? ST_CONNECTED : ST_DISCONNECTED));
	else prop_get(prop_of(e, D_CONNECTED)); // Connected has not changed: do not wait for it forever
}
static void on_connected(void* ud, sd_bus_message* m, const char* error) { link_done(ud, "connecting to", error); }
static void on_disconnected(void* ud, sd_bus_message* m, const char* error) { link_done(ud, "disconnecting from", error); }
static void on_paired(void* ud, sd_bus_message* m, const char* error) { put(finished(ud, "pairing with", error), D_PAIRING, v_bool(false)); }
static void on_pair_cancelled(void* ud, sd_bus_message* m, const char* error) { put(finished(ud, "cancelling the pairing with", error), D_PAIRING, v_bool(false)); }
static void on_discovery_started(void* ud, sd_bus_message* m, const char* error) { finished(ud, "starting discovery on", error); }
static void on_discovery_stopped(void* ud, sd_bus_message* m, const char* error) { finished(ud, "stopping discovery on", error); }
static void on_forgotten(void* ud, sd_bus_message* m, const char* error) { finished(ud, "forgetting", error); }

static void device_connect(Ent* e, bool on) {
	int state = e->o.v[D_STATE].i, busy = on ? ST_CONNECTING : ST_DISCONNECTING;
	if (!usable(e)) return;
	if (e->o.v[D_CONNECTED].b == on || state == busy) {
		err("bluetooth: device %s is already %s", e->path, state == busy ? (on ? "connecting" : "disconnecting") : on ? "connected" : "disconnected");
		return;
	}
	request(&e->link, on ? "Connect" : "Disconnect", on ? on_connected : on_disconnected);
	put(e, D_STATE, v_int(busy));
}

// Assignments from QML. The new value shows at once and is taken back if BlueZ refuses it.
static bool ent_set(QObj* o, int slot, const Val* v) {
	Ent* e = (Ent*) o;
	if (!v) return false;
	Val n = val_dup(*v);
	if (n.t == T_STR) {
		val_free(&n);
		n = v_str(clean_text(str_c(v->s)));
	} else if (n.t == T_REAL) {
		if (!(n.d >= 0 && n.d <= UINT32_MAX)) {
			warn("bluetooth: %g is not a valid timeout", n.d);
			return true;
		}
		n.d = trunc(n.d);
	}
	if (val_eq(&o->v[slot], &n) || !usable(e)) {
		val_free(&n);
		return true;
	}
	if (e->device && slot == D_CONNECTED) {
		device_connect(e, n.b);
		return true;
	}
	if (!e->device && slot == A_DISCOVERING) {
		request(&e->misc, n.b ? "StartDiscovery" : "StopDiscovery", n.b ? on_discovery_started : on_discovery_stopped);
		return true;
	}
	if (!e->device && slot == A_ENABLED && n.b && o->v[A_STATE].i == ST_BLOCKED) {
		err("bluetooth: cannot enable adapter %s, it is blocked by rfkill", e->path);
		return true;
	}
	Prop* p = prop_of(e, slot);
	sd_bus* b = bus_system();
	const char *i = p->w->iface, *k = p->w->key;
	p->writes++;
	// Sent before anyone hears of the change, so that a handler assigning again is sent second.
	if (n.t == T_STR) bus_call(b, BLUEZ, e->path, PROPS_IFACE, "Set", on_written, p, "ssv", i, k, "s", str_c(n.s));
	else if (n.t == T_REAL) bus_call(b, BLUEZ, e->path, PROPS_IFACE, "Set", on_written, p, "ssv", i, k, "u", (uint32_t) n.d);
	else bus_call(b, BLUEZ, e->path, PROPS_IFACE, "Set", on_written, p, "ssv", i, k, "b", (int) n.b);
	put(e, slot, n);
	return true;
}

static JSValue m_connect(QObj* o, int argc, JSValueConst* argv) { device_connect((Ent*) o, true); return JS_UNDEFINED; }
static JSValue m_disconnect(QObj* o, int argc, JSValueConst* argv) { device_connect((Ent*) o, false); return JS_UNDEFINED; }
static JSValue m_pair(QObj* o, int argc, JSValueConst* argv) {
	Ent* e = (Ent*) o;
	if (!usable(e)) return JS_UNDEFINED;
	if (o->v[D_PAIRED].b || o->v[D_PAIRING].b) {
		err("bluetooth: device %s is already %s", e->path, o->v[D_PAIRED].b ? "paired" : "pairing");
		return JS_UNDEFINED;
	}
	request(&e->pair, "Pair", on_paired);
	put(e, D_PAIRING, v_bool(true));
	return JS_UNDEFINED;
}
static JSValue m_cancel_pair(QObj* o, int argc, JSValueConst* argv) {
	Ent* e = (Ent*) o;
	if (!usable(e)) return JS_UNDEFINED;
	if (!o->v[D_PAIRING].b) err("bluetooth: device %s is not pairing", e->path);
	else request(&e->pair, "CancelPairing", on_pair_cancelled);
	return JS_UNDEFINED;
}
static JSValue m_forget(QObj* o, int argc, JSValueConst* argv) {
	Ent* e = (Ent*) o;
	if (!usable(e)) return JS_UNDEFINED;
	Ent* a = (Ent*) slot_obj(o, D_ADAPTER);
	if (!a) {
		err("bluetooth: device %s has no adapter to be forgotten by", e->path);
		return JS_UNDEFINED;
	}
	e->misc.calls++;
	bus_call(bus_system(), BLUEZ, a->path, ADAPTER_IFACE, "RemoveDevice", on_forgotten, &e->misc, "o", e->path);
	return JS_UNDEFINED;
}

// ---- Types ----------------------------------------------------------------
static const PropDef adapter_props[] = {
	{A_NAME, "name", T_STR, PF_RO}, {A_ENABLED, "enabled", T_BOOL, .set = ent_set}, {A_STATE, "state", T_INT, PF_RO},
	{A_DISCOVERABLE, "discoverable", T_BOOL, .set = ent_set}, {A_DISCOVERABLE_TIMEOUT, "discoverableTimeout", T_REAL, .set = ent_set},
	{A_DISCOVERING, "discovering", T_BOOL, .set = ent_set}, {A_PAIRABLE, "pairable", T_BOOL, .set = ent_set},
	{A_PAIRABLE_TIMEOUT, "pairableTimeout", T_REAL, .set = ent_set}, {A_DEVICES, "devices", T_OBJ, PF_RO},
	{A_ID, "adapterId", T_STR, PF_RO}, {A_PATH, "dbusPath", T_STR, PF_RO}
};
static TypeDef t_adapter = {
	.name = "BluetoothAdapter", .module = "Quickshell.Bluetooth", .fl = TF_UNCREATABLE, .size = sizeof(Ent), .nslots = A_NSLOTS,
	PROPS(adapter_props), .destroy = ent_destroy
};
static const PropDef device_props[] = {
	{D_ADDRESS, "address", T_STR, PF_RO}, {D_NAME, "name", T_STR, .set = ent_set}, {D_DEVICE_NAME, "deviceName", T_STR, PF_RO},
	{D_ICON, "icon", T_STR, PF_RO}, {D_STATE, "state", T_INT, PF_RO}, {D_CONNECTED, "connected", T_BOOL, .set = ent_set},
	{D_PAIRED, "paired", T_BOOL, PF_RO}, {D_BONDED, "bonded", T_BOOL, PF_RO}, {D_PAIRING, "pairing", T_BOOL, PF_RO},
	{D_TRUSTED, "trusted", T_BOOL, .set = ent_set}, {D_BLOCKED, "blocked", T_BOOL, .set = ent_set},
	{D_WAKE, "wakeAllowed", T_BOOL, .set = ent_set}, {D_HAS_BATTERY, "batteryAvailable", T_BOOL, PF_RO},
	{D_BATTERY, "battery", T_REAL, PF_RO}, {D_ADAPTER, "adapter", T_OBJ, PF_RO}, {D_PATH, "dbusPath", T_STR, PF_RO}
};
static const MethodDef device_methods[] = {
	{"connect", m_connect, 0}, {"disconnect", m_disconnect, 0}, {"pair", m_pair, 0}, {"cancelPair", m_cancel_pair, 0}, {"forget", m_forget, 0}
};
static TypeDef t_device = {
	.name = "BluetoothDevice", .module = "Quickshell.Bluetooth", .fl = TF_UNCREATABLE, .size = sizeof(Ent), .nslots = D_NSLOTS,
	PROPS(device_props), METHODS(device_methods), .destroy = ent_destroy
};

static void bluetooth_init(QObj* o) {
	bt = o;
	slot_store(o, BT_ADAPTERS, v_obj(bt_adapters = model_new(o)));
	slot_store(o, BT_DEVICES, v_obj(bt_devices = model_new(o)));
	sd_bus* b = bus_system();
	if (!b) {
		warn("bluetooth: no system bus, Bluetooth will not work");
		return;
	}
#define CHANGED(iface) "type='signal',sender='" BLUEZ "',interface='" PROPS_IFACE "',member='PropertiesChanged',arg0='" iface "'"
	static const char* const rules[] = {"type='signal',sender='" BLUEZ "',path='/',interface='" OM_IFACE "'", CHANGED(ADAPTER_IFACE), CHANGED(DEVICE_IFACE), CHANGED(BATTERY_IFACE)};
	for (int i = 0; i < LEN(rules); i++) sd_bus_add_match_async(b, &matches[i], rules[i], on_signal, on_match, NULL);
	watch = bus_watch_name(b, BLUEZ, on_owner, NULL);
}
static void bluetooth_destroy(QObj* o) {
	bus_unwatch(watch);
	watch = NULL;
	bus_cancel(&manager);
	for (int i = 0; i < LEN(matches); i++) matches[i] = sd_bus_slot_unref(matches[i]);
	vec_free(&ents);
	free(owner);
	owner = NULL;
	bt = bt_adapters = bt_devices = NULL;
}
static const PropDef bluetooth_props[] = {{BT_DEFAULT, "defaultAdapter", T_OBJ, PF_RO}, {BT_ADAPTERS, "adapters", T_OBJ, PF_RO}, {BT_DEVICES, "devices", T_OBJ, PF_RO}};
static TypeDef t_bluetooth = {
	.name = "Bluetooth", .module = "Quickshell.Bluetooth", .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = BT_NSLOTS,
	PROPS(bluetooth_props), .init = bluetooth_init, .destroy = bluetooth_destroy
};

void reg_bluetooth(void) {
	type_register(&t_adapter);
	type_register(&t_device);
	type_register(&t_bluetooth);
	enum_register("Quickshell.Bluetooth", "BluetoothAdapterState", adapter_state, LEN(adapter_state));
	enum_register("Quickshell.Bluetooth", "BluetoothDeviceState", device_state, LEN(device_state));
}
