// qs_network: Quickshell.Networking, a view of NetworkManager on the system bus.
#include "dbus.h"
#include "loop.h"
#include "modules.h"
#include <math.h>
#include <time.h>

#define MODULE "Quickshell.Networking"

// ---- Enums ----------------------------------------------------------------
enum { CONN_UNKNOWN, CONN_NONE, CONN_PORTAL, CONN_LIMITED, CONN_FULL };
enum { ST_UNKNOWN, ST_CONNECTING, ST_CONNECTED, ST_DISCONNECTING, ST_DISCONNECTED };
enum { FAIL_UNKNOWN, FAIL_NO_SECRETS, FAIL_CLIENT_DISCONNECTED, FAIL_CLIENT_FAILED, FAIL_AUTH_TIMEOUT, FAIL_LOST };
enum { DEV_NONE, DEV_WIFI, DEV_WIRED };
enum { SEC_WPA3_192, SEC_SAE, SEC_WPA2_EAP, SEC_WPA2_PSK, SEC_WPA_EAP, SEC_WPA_PSK, SEC_WEP, SEC_DYN_WEP, SEC_LEAP, SEC_OWE, SEC_OPEN, SEC_UNKNOWN };
enum { MODE_ADHOC, MODE_STATION, MODE_AP, MODE_MESH, MODE_UNKNOWN };
static const EnumDef connectivity_enums[] = {{"Unknown", CONN_UNKNOWN}, {"None", CONN_NONE}, {"Portal", CONN_PORTAL}, {"Limited", CONN_LIMITED}, {"Full", CONN_FULL}};
static const EnumDef connectivity_texts[] = {
	{"Not connected to a network", CONN_NONE}, {"Connection intercepted by a captive portal", CONN_PORTAL},
	{"Partial internet connectivity", CONN_LIMITED}, {"Full internet connectivity", CONN_FULL}
};
static const EnumDef backend_enums[] = {{"None", 0}, {"NetworkManager", 1}};
static const EnumDef state_enums[] = {
	{"Unknown", ST_UNKNOWN}, {"Connecting", ST_CONNECTING}, {"Connected", ST_CONNECTED}, {"Disconnecting", ST_DISCONNECTING}, {"Disconnected", ST_DISCONNECTED}
};
static const EnumDef fail_enums[] = {
	{"Unknown", FAIL_UNKNOWN}, {"NoSecrets", FAIL_NO_SECRETS}, {"WifiClientDisconnected", FAIL_CLIENT_DISCONNECTED},
	{"WifiClientFailed", FAIL_CLIENT_FAILED}, {"WifiAuthTimeout", FAIL_AUTH_TIMEOUT}, {"WifiNetworkLost", FAIL_LOST}
};
static const EnumDef fail_texts[] = {
	{"Secrets were required but not provided", FAIL_NO_SECRETS}, {"Wi-Fi supplicant disconnected", FAIL_CLIENT_DISCONNECTED},
	{"Wi-Fi supplicant failed", FAIL_CLIENT_FAILED}, {"Wi-Fi connection took too long to authenticate", FAIL_AUTH_TIMEOUT},
	{"Wi-Fi network could not be found", FAIL_LOST}
};
static const EnumDef devtype_enums[] = {{"None", DEV_NONE}, {"Wifi", DEV_WIFI}, {"Wired", DEV_WIRED}};
static const EnumDef security_enums[] = {
	{"Wpa3SuiteB192", SEC_WPA3_192}, {"Sae", SEC_SAE}, {"Wpa2Eap", SEC_WPA2_EAP}, {"Wpa2Psk", SEC_WPA2_PSK}, {"WpaEap", SEC_WPA_EAP}, {"WpaPsk", SEC_WPA_PSK},
	{"StaticWep", SEC_WEP}, {"DynamicWep", SEC_DYN_WEP}, {"Leap", SEC_LEAP}, {"Owe", SEC_OWE}, {"Open", SEC_OPEN}, {"Unknown", SEC_UNKNOWN}
};
static const EnumDef security_texts[] = {
	{"WPA3 Suite B 192-bit", SEC_WPA3_192}, {"WPA3", SEC_SAE}, {"WPA2 Enterprise", SEC_WPA2_EAP}, {"WPA2", SEC_WPA2_PSK}, {"WPA Enterprise", SEC_WPA_EAP},
	{"WPA", SEC_WPA_PSK}, {"WEP", SEC_WEP}, {"Dynamic WEP", SEC_DYN_WEP}, {"LEAP", SEC_LEAP}, {"OWE", SEC_OWE}, {"Open", SEC_OPEN}
};
static const EnumDef mode_enums[] = {{"AdHoc", MODE_ADHOC}, {"Station", MODE_STATION}, {"AccessPoint", MODE_AP}, {"Mesh", MODE_MESH}, {"Unknown", MODE_UNKNOWN}};
static const EnumDef mode_texts[] = {{"Ad-Hoc", MODE_ADHOC}, {"Station", MODE_STATION}, {"Access Point", MODE_AP}, {"Mesh", MODE_MESH}};
static JSValue text_of(const EnumDef* e, int n, JSValueConst v) {
	double d = js_num(v);
	for (int i = 0; i < n; i++)
		if (e[i].v == d) return js_str(e[i].name);
	return js_str("Unknown");
}
#define ENUM_TYPE(var, qml, values, texts) \
	static JSValue var##_text(QObj* o, int argc, JSValueConst* argv) { return text_of(texts, LEN(texts), ARG(0)); } \
	static const MethodDef var##_methods[] = {{"toString", var##_text, 1}}; \
	static TypeDef var = {.name = qml, .module = MODULE, .size = sizeof(QObj), ENUMS(values), METHODS(var##_methods), .fl = TF_SINGLETON}
ENUM_TYPE(e_connectivity, "NetworkConnectivity", connectivity_enums, connectivity_texts);
ENUM_TYPE(e_backend, "NetworkBackendType", backend_enums, backend_enums);
ENUM_TYPE(e_state, "ConnectionState", state_enums, state_enums);
ENUM_TYPE(e_fail, "ConnectionFailReason", fail_enums, fail_texts);
ENUM_TYPE(e_devtype, "DeviceType", devtype_enums, devtype_enums);
ENUM_TYPE(e_security, "WifiSecurityType", security_enums, security_texts);
ENUM_TYPE(e_mode, "WifiDeviceMode", mode_enums, mode_texts);

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define DEVICE NM ".Device"
#define ACTIVE NM ".Connection.Active"
#define PROFILE NM ".Settings.Connection"
#define ACCESS_POINT NM ".AccessPoint"
#define G_WIFI "802-11-wireless"
#define G_SECURITY "802-11-wireless-security"
enum { SCAN_MS = 10001, MAX_PATHS = 4096, MAX_CALLS = 32, MAX_SSID = 32, MAX_TEXT = 4096 };
enum { DS_DISCONNECTED = 30, DS_PREPARE = 40, DS_ACTIVATED = 100, DS_DEACTIVATING = 110, DS_FAILED = 120 };
enum { REASON_DEVICE_DISCONNECTED = 3, FLAG_CARRIER = 0x10000 };

// ---- Records --------------------------------------------------------------
// What NetworkManager says, kept as it came. sync_all() derives the QML objects from these; nothing else
// touches the models.
typedef struct { char** d; int n; } Paths;
typedef struct { uint8_t d[MAX_SSID]; int n; } Ssid; // raw bytes; n == 0: hidden or invalid
typedef struct Ap {
	struct Ap* next;
	char* path;
	Ssid ssid;
	unsigned flags, wpa, rsn, mode;
	uint8_t strength;
	bool want, loading, ready, keep;
} Ap;
typedef struct Op { // a change to a profile, waiting for the previous one
	struct Op* next;
	JSValue map; // our own {group: {key: value}}; null removes a key
	char* dev; // activate here afterwards; may be NULL
	Ssid ssid;
} Op;
typedef struct {
	QObj o;
	struct Profile* p; // NULL once gone
} SettingsObj;
typedef struct Profile {
	struct Profile* next;
	char* path;
	sd_bus_message* reply; // of GetSettings: the source of read() and of every Update
	Ssid ssid;
	bool wifi, wired, infra;
	int security;
	uint64_t timestamp;
	bool want, loading, stale, keep, building;
	Op* ops;
	sd_bus_slot* updating; // the Update of the first op
	SettingsObj* obj;
} Profile;
typedef struct {
	char *path, *profile, *ap;
	unsigned state;
	BusObj* bus;
	bool ready;
} Act;
typedef struct Net {
	QObj o;
	struct Dev* d; // NULL once gone
	Ssid ssid;
	char *profile, *ap; // references, may be NULL
	bool keep;
} Net;
typedef struct Dev {
	struct Dev* next;
	char* path;
	BusObj *bus, *kind;
	bool ready, kind_ready, keep;
	unsigned type, state, link, mode, speed, caps;
	bool managed, autoconnect;
	char *iface, *address, *active;
	Paths available, ap_paths;
	Ap* aps;
	int64_t last_scan;
	Act act, old; // the previous one: its last signals come after the device dropped it
	unsigned fail; // reason of the last DS_FAILED
	struct { char *path, *early; Ssid ssid; bool waiting; } pend; // our own activation
	sd_bus_slot* adding;
	Net** nets; int nnets;
	QObj* obj;
	Tmr scan;
} Dev;

static QObj *net, *devices;
static BusWatch* watch;
static char* owner; // unique name of the running NetworkManager
static BusObj* manager;
static Paths dev_paths;
static Dev* devs;
static Profile* profiles;
static sd_bus_slot* matches[5];
static int calls; // property reads in flight

static bool sync_queued;
static void sync_all(void);
static void on_sync(void* ud) {
	sync_queued = false;
	sync_all();
}
static void sync_later(void) { // a burst of changes is worked through once
	if (!sync_queued) loop_defer(on_sync, &sync_queued);
	sync_queued = true;
}

// ---- Reading --------------------------------------------------------------
static bool same(const char* a, const char* b) { return a && b && !strcmp(a, b); }
static void assign(char** dst, const char* s) {
	char* n = s ? xstrdup(s) : NULL;
	free(*dst);
	*dst = n;
}
static bool ssid_eq(const Ssid* a, const Ssid* b) { return a->n == b->n && !memcmp(a->d, b->d, a->n); }
static bool read_bool(sd_bus_message* m, bool* out) {
	int b;
	if (sd_bus_message_read_basic(m, 'b', &b) <= 0) return false;
	*out = b;
	return true;
}
static bool read_u32(sd_bus_message* m, unsigned* out) {
	uint32_t u;
	if (sd_bus_message_read_basic(m, 'u', &u) <= 0) return false;
	*out = u;
	return true;
}
static const char* read_str(sd_bus_message* m) {
	const char* s;
	return sd_bus_message_read_basic(m, 's', &s) > 0 ? s : NULL;
}
static void read_path(sd_bus_message* m, char** out) { // "/" is NetworkManager's "none"
	const char* s;
	if (sd_bus_message_read_basic(m, 'o', &s) > 0) assign(out, strcmp(s, "/") ? s : NULL);
}
static void paths_clear(Paths* p) {
	for (int i = 0; i < p->n; i++) free(p->d[i]);
	free(p->d);
	*p = (Paths) {0};
}
static void read_paths(sd_bus_message* m, Paths* out) {
	const char* s;
	if (sd_bus_message_enter_container(m, 'a', "o") < 0) return;
	paths_clear(out);
	while (sd_bus_message_read_basic(m, 'o', &s) > 0) {
		if (out->n == MAX_PATHS || !strcmp(s, "/")) continue;
		if (!(out->n & (out->n - 1))) out->d = xrealloc(out->d, sizeof(char*) * (out->n ? out->n * 2 : 1));
		out->d[out->n++] = xstrdup(s);
	}
	sd_bus_message_exit_container(m);
}
static void read_ssid(sd_bus_message* m, Ssid* out) { // positioned at an "ay"
	const void* p;
	size_t n;
	out->n = 0;
	if (sd_bus_message_read_array(m, 'y', &p, &n) < 0 || !n || n > MAX_SSID) return;
	memcpy(out->d, p, n);
	out->n = n;
}
static int utf8_seq(const uint8_t* s, size_t n) { // length of the valid sequence at s, 0 if invalid
	if (!n) return 0;
	if (s[0] < 0x80) return 1;
	int len = s[0] >= 0xc2 && s[0] < 0xe0 ? 2 : (s[0] & 0xf0) == 0xe0 ? 3 : s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : 0;
	if (!len || n < (size_t) len) return 0;
	for (int i = 1; i < len; i++)
		if ((s[i] & 0xc0) != 0x80) return 0;
	if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] > 0x9f) || (s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] > 0x8f)) return 0;
	return len;
}
// The bus drops clients that send anything else, NUL included.
static bool sendable(const char* s, size_t n) {
	for (size_t i = 0; i < n;) {
		int l = s[i] ? utf8_seq((const uint8_t*) s + i, n - i) : 0;
		if (!l) return false;
		i += l;
	}
	return true;
}
static Str* ssid_text(const Ssid* s) {
	char out[MAX_SSID * 3];
	int n = 0;
	for (int i = 0; i < s->n;) {
		int l = s->d[i] ? utf8_seq(s->d + i, s->n - i) : 0;
		memcpy(out + n, l ? (const char*) s->d + i : "\xef\xbf\xbd", l ? l : 3);
		n += l ? l : 3;
		i += l ? l : 1;
	}
	return str_newn(out, n);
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
static void update_str(QObj* o, int slot, const char* s) { update(o, slot, v_str(str_newn(s ? s : "", s ? strnlen(s, MAX_TEXT) : 0))); }

static void on_done(void* ud, sd_bus_message* m, const char* error) {
	if (error) warn("network: %s failed: %s", (const char*) ud, error);
}
#define CALL(path, iface, method, ...) bus_call(bus_system(), owner, path, iface, method, on_done, (void*) method, __VA_ARGS__)

// ---- Queued reads: access points and profiles -----------------------------
static void pump(void);
static Ap* ap_find(Dev* d, const char* path) {
	for (Ap* a = path ? d->aps : NULL; a; a = a->next)
		if (!strcmp(a->path, path)) return a;
	return NULL;
}
static void ap_free(Ap* a) {
	if (a->loading) calls--;
	bus_cancel(a);
	free(a->path);
	free(a);
}
static void ap_props(Ap* a, sd_bus_message* m) {
	if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		const char *k, *sig;
		char t;
		if (sd_bus_message_read_basic(m, 's', &k) <= 0 || sd_bus_message_peek_type(m, &t, &sig) <= 0) return;
		unsigned* u = !strcmp(k, "Flags") ? &a->flags : !strcmp(k, "WpaFlags") ? &a->wpa : !strcmp(k, "RsnFlags") ? &a->rsn : !strcmp(k, "Mode") ? &a->mode : NULL;
		if (!strcmp(k, "Ssid")) a->ssid.n = 0;
		if (u && !strcmp(sig, "u")) sd_bus_message_read(m, "v", "u", u);
		else if (!strcmp(k, "Strength") && !strcmp(sig, "y")) sd_bus_message_read(m, "v", "y", &a->strength);
		else if (!strcmp(k, "Ssid") && !strcmp(sig, "ay")) {
			sd_bus_message_enter_container(m, 'v', "ay");
			read_ssid(m, &a->ssid);
			sd_bus_message_exit_container(m);
		} else sd_bus_message_skip(m, "v");
		if (sd_bus_message_exit_container(m) < 0) return;
	}
}
static void on_ap(void* ud, sd_bus_message* m, const char* error) {
	Ap* a = ud;
	a->loading = false;
	calls--;
	if (!error) {
		ap_props(a, m);
		a->ready = true;
	}
	pump();
	sync_later();
}

static Profile* profile_find(const char* path) {
	for (Profile* p = path ? profiles : NULL; p; p = p->next)
		if (!strcmp(p->path, path)) return p;
	return NULL;
}
static void op_free(Op* op) {
	JS_FreeValue(js, op->map);
	free(op->dev);
	free(op);
}
static void profile_free(Profile* p) {
	if (p->loading) calls--;
	bus_cancel(p);
	sd_bus_slot_unref(p->updating);
	for (Op* op; (op = p->ops);) {
		p->ops = op->next;
		op_free(op);
	}
	sd_bus_message_unref(p->reply);
	if (p->obj) {
		p->obj->p = NULL;
		obj_delete_later(&p->obj->o);
	}
	free(p->path);
	free(p);
}
// Leaves the message inside the variant holding group.key, which must have type `sig`.
static bool settings_at(sd_bus_message* m, const char* group, const char* key, const char* sig) {
	const char *k, *have;
	char t;
	sd_bus_message_rewind(m, true);
	if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") <= 0) return false;
	while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
		if (sd_bus_message_read_basic(m, 's', &k) <= 0) return false;
		if (!strcmp(k, group)) {
			if (!key) return true;
			if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return false;
			while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
				if (sd_bus_message_read_basic(m, 's', &k) <= 0) return false;
				if (!strcmp(k, key))
					return sd_bus_message_peek_type(m, &t, &have) > 0 && !strcmp(have, sig) && sd_bus_message_enter_container(m, 'v', sig) > 0;
				sd_bus_message_skip(m, "v");
				sd_bus_message_exit_container(m);
			}
			return false;
		}
		sd_bus_message_skip(m, "a{sv}");
		sd_bus_message_exit_container(m);
	}
	return false;
}
static const char* settings_str(sd_bus_message* m, const char* group, const char* key) {
	const char* s = settings_at(m, group, key, "s") ? read_str(m) : NULL;
	return s ? s : "";
}
static int profile_security(sd_bus_message* m);
static void op_run(Profile* p);
static void profile_parse(Profile* p) {
	sd_bus_message* m = p->reply;
	const char* type = settings_str(m, "connection", "type");
	p->wifi = !strcmp(type, G_WIFI);
	p->wired = !strcmp(type, "802-3-ethernet");
	const char* mode = settings_str(m, G_WIFI, "mode");
	p->infra = !*mode || !strcmp(mode, "infrastructure");
	p->ssid.n = 0;
	if (settings_at(m, G_WIFI, "ssid", "ay")) read_ssid(m, &p->ssid);
	p->timestamp = 0;
	if (settings_at(m, "connection", "timestamp", "t")) sd_bus_message_read_basic(m, 't', &p->timestamp);
	p->security = profile_security(m);
}
static void on_settings(void* ud, sd_bus_message* m, const char* error) {
	Profile* p = ud;
	p->loading = false;
	calls--;
	if (p->stale) p->want = true, p->stale = false;
	else if (!error) {
		sd_bus_message_unref(p->reply);
		p->reply = sd_bus_message_ref(m);
		profile_parse(p);
		op_run(p);
	} else if (p->ops) { // queued writes build on what is stored, which is unknown now; they may hold a secret, too
		warn("network: cannot read the settings, changes are dropped: %s", error);
		Op** at = p->updating || p->building ? &p->ops->next : &p->ops;
		for (Op* op; (op = *at);) *at = op->next, op_free(op);
	}
	pump();
	sync_later();
}
static void profile_reload(Profile* p) {
	if (p->loading) p->stale = true;
	else p->want = true;
	pump();
}
static void pump(void) {
	for (Dev* d = devs; d; d = d->next)
		for (Ap* a = d->aps; a && calls < MAX_CALLS; a = a->next) {
			if (!a->want) continue;
			a->want = false;
			a->loading = true;
			calls++;
			bus_call(bus_system(), owner, a->path, "org.freedesktop.DBus.Properties", "GetAll", on_ap, a, "s", ACCESS_POINT);
		}
	for (Profile* p = profiles; p && calls < MAX_CALLS; p = p->next) {
		if (!p->want) continue;
		p->want = false;
		p->loading = true;
		calls++;
		bus_call(bus_system(), owner, p->path, PROFILE, "GetSettings", on_settings, p, "");
	}
}

// ---- Security -------------------------------------------------------------
static int profile_security(sd_bus_message* m) {
	const char* s = settings_str(m, G_SECURITY, "auth-alg");
	bool leap = !strcmp(s, "leap"), wpa = false, rsn = false;
	if (settings_at(m, G_SECURITY, "proto", "as") && sd_bus_message_enter_container(m, 'a', "s") > 0)
		while ((s = read_str(m))) wpa |= !strcmp(s, "wpa"), rsn |= !strcmp(s, "rsn");
	s = settings_str(m, G_SECURITY, "key-mgmt");
	if (!strcmp(s, "none")) return SEC_WEP;
	if (!strcmp(s, "ieee8021x")) return leap ? SEC_LEAP : SEC_DYN_WEP;
	if (!strcmp(s, "wpa-psk")) return wpa && rsn ? SEC_WPA_PSK : SEC_WPA2_PSK;
	if (!strcmp(s, "wpa-eap")) return wpa && rsn ? SEC_WPA_EAP : SEC_WPA2_EAP;
	if (!strcmp(s, "sae")) return SEC_SAE;
	if (!strcmp(s, "wpa-eap-suite-b-192")) return SEC_WPA3_192;
	return !strcmp(s, "owe") ? SEC_OWE : SEC_OPEN;
}
// The best the device and the access point have in common.
enum { CAP_WEP = 3, CAP_WPA2_CIPHERS = 0xc, CAP_WPA = 0x10, CAP_RSN = 0x20 };
enum { AP_PSK = 0x100, AP_8021X = 0x200, AP_SAE = 0x400, AP_OWE = 0x1800, AP_SUITE_B = 0x2000 };
static bool ciphers(unsigned caps, unsigned f) { return caps & f & 0xf && caps & f >> 4 & 0xf; }
static int ap_security(unsigned caps, const Ap* a) {
	unsigned rsn = caps & CAP_RSN ? a->rsn : 0, wpa = caps & CAP_WPA ? a->wpa : 0;
	bool privacy = a->flags & 1;
	if (rsn & AP_SUITE_B) return SEC_WPA3_192;
	if (rsn & AP_SAE && caps & rsn & CAP_WPA2_CIPHERS) return SEC_SAE;
	if (rsn & AP_8021X && ciphers(caps, rsn)) return SEC_WPA2_EAP;
	if (rsn & AP_PSK && caps & rsn & CAP_WPA2_CIPHERS) return SEC_WPA2_PSK;
	if (wpa & AP_8021X && ciphers(caps, wpa)) return SEC_WPA_EAP;
	if (wpa & AP_PSK && caps & wpa & CAP_WPA2_CIPHERS) return SEC_WPA_PSK;
	if (privacy && ((!a->wpa && !a->rsn) || caps & (a->wpa | a->rsn) >> 4 & CAP_WEP)) return SEC_WEP;
	if (privacy && !a->rsn && a->wpa & AP_8021X && ciphers(caps, a->wpa)) return SEC_DYN_WEP;
	if (rsn & AP_OWE) return SEC_OWE;
	return privacy || a->wpa || a->rsn ? SEC_UNKNOWN : SEC_OPEN;
}

// ---- Activation -----------------------------------------------------------
static Dev* dev_find(const char* path) {
	for (Dev* d = path ? devs : NULL; d; d = d->next)
		if (!strcmp(d->path, path)) return d;
	return NULL;
}
static Net* net_find(Dev* d, const Ssid* s) {
	for (int i = 0; i < d->nnets; i++)
		if (d->type == 1 || ssid_eq(&d->nets[i]->ssid, s)) return d->nets[i];
	return NULL;
}
static void fail(Dev* d, const Ssid* ssid) {
	static const struct { unsigned nm; int reason; } map[] = {
		{7, FAIL_NO_SECRETS}, {8, FAIL_CLIENT_DISCONNECTED}, {10, FAIL_CLIENT_FAILED}, {11, FAIL_AUTH_TIMEOUT}, {53, FAIL_LOST}
	};
	int reason = -1;
	for (int i = 0; i < LEN(map); i++)
		if (map[i].nm == d->fail) reason = map[i].reason;
	d->fail = 0;
	Net* n = net_find(d, ssid);
	if (!n || reason < 0) return;
	JSValue v = JS_NewInt32(js, reason);
	emit_name(&n->o, "connectionFailed", 1, &v);
}
static bool act_ssid(Dev* d, const Act* a, Ssid* out) {
	Profile* p = profile_find(a->profile);
	Ap* ap = ap_find(d, a->ap);
	if (p && p->reply) *out = p->ssid;
	else if (ap && ap->ready) *out = ap->ssid;
	else return false;
	return true;
}
static int on_active_state(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	unsigned state, reason;
	const char* path = sd_bus_message_get_path(m);
	if (!read_u32(m, &state) || !read_u32(m, &reason) || reason != REASON_DEVICE_DISCONNECTED) return 0;
	for (Dev* d = devs; d; d = d->next) {
		Ssid s = {0};
		bool cur = same(d->act.path, path), old = same(d->old.path, path), ours = same(d->pend.path, path);
		if (!cur && !old && !ours && !same(d->active, path)) continue;
		if (ours) s = d->pend.ssid;
		if (ours || (cur && act_ssid(d, &d->act, &s)) || (old && act_ssid(d, &d->old, &s)) || d->type == 1) fail(d, &s);
		return 0;
	}
	for (Dev* d = devs; d; d = d->next)
		if (d->pend.waiting) assign(&d->pend.early, path);
	return 0;
}
static int on_device_state(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	unsigned state, was, reason;
	Dev* d = dev_find(sd_bus_message_get_path(m));
	if (d && read_u32(m, &state) && read_u32(m, &was) && read_u32(m, &reason) && state == DS_FAILED) d->fail = reason;
	return 0;
}
static void on_activated(void* ud, sd_bus_message* m, const char* error) {
	Dev* d = ud;
	const char* path = NULL;
	d->pend.waiting = false;
	if (error) warn("network: activation failed: %s", error);
	else if (sd_bus_message_has_signature(m, "oo")) sd_bus_message_read(m, "oo", NULL, &path);
	else if (sd_bus_message_has_signature(m, "o")) sd_bus_message_read(m, "o", &path);
	assign(&d->pend.path, path);
	if (path && same(path, d->pend.early)) {
		Ssid s = d->pend.ssid;
		fail(d, &s);
	}
	assign(&d->pend.early, NULL);
}
static int on_added(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Dev* d = ud;
	const sd_bus_error* e = sd_bus_message_get_error(m);
	d->adding = sd_bus_slot_unref(d->adding);
	on_activated(d, m, e ? e->name : NULL); // the message of this error may quote the secret
	return 0;
}
static void pend(Dev* d, const Ssid* s) {
	d->pend.ssid = *s;
	d->pend.waiting = true;
}
static void activate(Dev* d, const char* profile, const Ssid* s) {
	pend(d, s);
	bus_call(bus_system(), owner, NM_PATH, NM, "ActivateConnection", on_activated, d, "ooo", profile, d->path, "/");
}
// A message that carries secrets is wiped by sd-bus, which bus_call cannot ask for.
static sd_bus_message* secret_call(const char* path, const char* iface, const char* method) {
	sd_bus_message* m = NULL;
	sd_bus* b = bus_system();
	if (!b || sd_bus_message_new_method_call(b, &m, owner, path, iface, method) < 0) return NULL;
	sd_bus_message_sensitive(m);
	return m;
}
static bool secret_send(sd_bus_message* m, int built, sd_bus_slot** slot, sd_bus_message_handler_t fn, void* ud) {
	int r = built < 0 ? built : sd_bus_call_async(NULL, slot, m, fn, ud, 0);
	sd_bus_message_unref(m);
	bus_system(); // re-arms the loop
	if (r < 0) warn("network: cannot send: %s", strerror(-r));
	return r >= 0;
}
// QuickJS hands out ASCII strings in place: those bytes are the script's own string and must stay. For
// others it makes a UTF-8 copy, which is ours to wipe.
static void secret_free(const char* s, size_t n) {
	if (!s) return;
	for (size_t i = 0; i < n; i++)
		if (s[i] & 0x80) {
			explicit_bzero((char*) s, n);
			break;
		}
	JS_FreeCString(js, s);
}
static void add_with_psk(Net* n, JSValueConst key) {
	Dev* d = n->d;
	if (d->adding) return warn("network: a connection is already being added");
	sd_bus_message* m = secret_call(NM_PATH, NM, "AddAndActivateConnection");
	if (!m) return;
	size_t len;
	const char* psk = JS_ToCStringLen(js, &len, key);
	int r = !psk ? -ENOMEM : sd_bus_message_append(m, "a{sa{sv}}oo", 1, G_SECURITY, 1, "psk", "s", psk, d->path, n->ap ? n->ap : "/");
	secret_free(psk, len);
	pend(d, &n->ssid);
	if (!secret_send(m, r, &d->adding, on_added, d)) d->pend.waiting = false;
}

// ---- Changing profiles ----------------------------------------------------
typedef struct { JSPropertyEnum* d; uint32_t n; } Keys;
static Keys keys_of(JSValueConst o) {
	Keys k = {0};
	if (JS_IsObject(o) && JS_GetOwnPropertyNames(js, &k.d, &k.n, o, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) JS_FreeValue(js, JS_GetException(js)), k = (Keys) {0};
	return k;
}
static void keys_free(Keys k) {
	if (k.d) JS_FreePropertyEnum(js, k.d, k.n);
}
static bool is_map(JSValueConst v) { return JS_IsObject(v) && !JS_IsArray(v) && !JS_IsArrayBuffer(v) && !JS_IsFunction(js, v); }
// The D-Bus type of a value coming from QML. NULL: not acceptable there.
static const char* setting_sig(const char* group, const char* key, const char* have, JSValueConst v) {
	static const struct { const char *name, *sig; } map[] = {
		{"802-1x.ca-cert", "ay"}, {"802-1x.client-cert", "ay"}, {"802-1x.private-key", "ay"}, {"802-1x.password-raw", "ay"}, {"802-1x.phase2-ca-cert", "ay"},
		{"802-1x.phase2-client-cert", "ay"}, {"802-1x.phase2-private-key", "ay"}, {G_WIFI ".ssid", "ay"}, {"802-3-ethernet.cloned-mac-address", "ay"},
		{"802-3-ethernet.mac-address", "ay"}, {"ipv6.dns", "aay"}, {"ipv4.dns", "au"}, {"ipv4.addresses", "aau"}, {"ipv4.routes", "aau"},
		{"ipv4.address-data", "aa{sv}"}, {"ipv4.route-data", "aa{sv}"}, {"ipv4.routing-rules", "aa{sv}"}, {"ipv6.address-data", "aa{sv}"},
		{"ipv6.route-data", "aa{sv}"}, {"ipv6.routing-rules", "aa{sv}"}, {"ipv6.addresses", "a(ayuay)"}, {"ipv6.routes", "a(ayuayu)"},
		{"connection.permissions", "as"}, {"ipv4.dns-search", "as"}, {"ipv6.dns-search", "as"}, {G_WIFI ".seen-bssids", "as"},
		{"802-3-ethernet.mac-address-blacklist", "as"}, {"802-3-ethernet.mac-address-denylist", "as"}, {"802-3-ethernet.s390-subchannels", "as"},
		{"802-3-ethernet.s390-options", "a{ss}"}
	};
	const char* sig = NULL;
	size_t g = strlen(group);
	for (int i = 0; !sig && i < LEN(map); i++)
		if (!strncmp(map[i].name, group, g) && map[i].name[g] == '.' && !strcmp(map[i].name + g + 1, key)) sig = map[i].sig;
	for (int i = 0; !sig && have && i < LEN(map); i++) // a known shape under another name
		if (!strcmp(map[i].sig, have)) sig = map[i].sig;
	if (sig) return (!strcmp(sig, "ay") ? JS_IsString(v) || JS_IsArrayBuffer(v) : sig[1] == '{' ? is_map(v) : JS_IsArray(v)) ? sig : NULL;
	if (JS_IsBool(v)) return "b";
	if (JS_IsString(v)) return "s";
	if (JS_IsNumber(v)) {
		double d = js_num(v);
		if (have && *have && !have[1] && strchr("ynqiuxt", *have) && d == trunc(d)) return have;
		return d == trunc(d) && fabs(d) <= INT32_MAX ? "i" : "d";
	}
	return JS_IsArray(v) ? "av" : is_map(v) ? "a{sv}" : NULL;
}
static int append_value(sd_bus_message* m, const char* sig, JSValueConst v, int depth);
static int append_text(sd_bus_message* m, JSValueConst v) {
	size_t n;
	const char* s = JS_ToCStringLen(js, &n, v);
	if (!s) return JS_FreeValue(js, JS_GetException(js)), -EINVAL;
	int r = sendable(s, n) ? sd_bus_message_append_basic(m, 's', s) : -EINVAL;
	secret_free(s, n);
	return r;
}
static int append_bytes(sd_bus_message* m, JSValueConst v) {
	size_t n = 0;
	if (JS_IsArrayBuffer(v)) {
		uint8_t* p = JS_GetArrayBuffer(js, &n, v);
		return p || !n ? sd_bus_message_append_array(m, 'y', p, n) : -EINVAL;
	}
	const char* s = JS_ToCStringLen(js, &n, v);
	if (!s) return JS_FreeValue(js, JS_GetException(js)), -EINVAL;
	int r = sd_bus_message_append_array(m, 'y', s, n);
	secret_free(s, n);
	return r;
}
static int append_number(sd_bus_message* m, char t, JSValueConst v) {
	double d = js_num(v);
	if (t == 'd') return sd_bus_message_append_basic(m, t, &d);
	static const struct { char t; double lo, hi; } range[] = {
		{'y', 0, UINT8_MAX}, {'n', INT16_MIN, INT16_MAX}, {'q', 0, UINT16_MAX}, {'i', INT32_MIN, INT32_MAX}, {'u', 0, UINT32_MAX},
		{'x', -0x1p53, 0x1p53}, {'t', 0, 0x1p53}
	};
	for (int i = 0; i < LEN(range); i++)
		if (range[i].t == t && !(d >= range[i].lo && d <= range[i].hi)) return -ERANGE;
	union { uint8_t y; int16_t n; uint16_t q; int32_t i; uint32_t u; int64_t x; uint64_t t; } u;
	switch (t) {
	case 'y': u.y = d; break;
	case 'n': u.n = d; break;
	case 'q': u.q = d; break;
	case 'i': u.i = d; break;
	case 'u': u.u = d; break;
	case 'x': u.x = d; break;
	default: u.t = d;
	}
	return sd_bus_message_append_basic(m, t, &u);
}
static int append_map(sd_bus_message* m, const char* entry, JSValueConst v, int depth) { // entry: "sv" or "ss"
	Keys k = keys_of(v);
	int r = 0;
	for (uint32_t i = 0; i < k.n && r >= 0; i++) {
		JSValue name = JS_AtomToString(js, k.d[i].atom), x = JS_GetProperty(js, v, k.d[i].atom);
		if ((r = sd_bus_message_open_container(m, 'e', entry)) >= 0 && (r = append_text(m, name)) >= 0 && (r = append_value(m, entry + 1, x, depth)) >= 0)
			r = sd_bus_message_close_container(m);
		JS_FreeValue(js, name);
		JS_FreeValue(js, x);
	}
	keys_free(k);
	return r;
}
static int append_value(sd_bus_message* m, const char* sig, JSValueConst v, int depth) {
	int r;
	if (depth > 8) return -ELOOP;
	if (!strcmp(sig, "ay")) return append_bytes(m, v);
	if (*sig == 's') return append_text(m, v);
	if (*sig == 'b') return sd_bus_message_append(m, "b", (int) JS_ToBool(js, v));
	if (*sig == 'v') {
		const char* real = setting_sig("", "", NULL, v);
		if (!real) return -EINVAL;
		if (*real == 'i' && js_num(v) >= 0) real = "u"; // prefix, metric, table: NetworkManager takes no other type
		if ((r = sd_bus_message_open_container(m, 'v', real)) < 0 || (r = append_value(m, real, v, depth + 1)) < 0) return r;
		return sd_bus_message_close_container(m);
	}
	if (*sig != 'a') return append_number(m, *sig, v);
	if ((r = sd_bus_message_open_container(m, 'a', sig + 1)) < 0) return r;
	if (sig[1] == '{') r = append_map(m, sig[3] == 's' ? "ss" : "sv", v, depth + 1);
	else for (int i = 0, n = js_len(v); i < n && r >= 0; i++) {
		JSValue x = js_at(v, i);
		int fields = sig[1] == '(' ? !strcmp(sig, "a(ayuay)") ? 3 : 4 : 0;
		if (fields && JS_IsArray(x) && js_len(x) == fields) { // address, prefix, gateway[, metric]
			r = sd_bus_message_open_container(m, 'r', fields == 3 ? "ayuay" : "ayuayu");
			for (int f = 0; f < fields && r >= 0; f++) {
				JSValue y = js_at(x, f);
				r = append_value(m, f & 1 ? "u" : "ay", y, depth + 1);
				JS_FreeValue(js, y);
			}
			if (r >= 0) r = sd_bus_message_close_container(m);
		} else if (!fields && (sig[1] != 'a' || (sig[2] == '{' ? is_map(x) : sig[2] == 'y' || JS_IsArray(x)))) r = append_value(m, sig + 1, x, depth + 1);
		JS_FreeValue(js, x);
	}
	return r < 0 ? r : sd_bus_message_close_container(m);
}
typedef struct { sd_bus_message* m; const char* group; bool open, removed; } GroupOut; // opened by the first key: a group emptied by removals goes away
static int group_open(GroupOut* o) {
	int r = 0;
	if (!o->open && (r = sd_bus_message_open_container(o->m, 'e', "sa{sv}")) >= 0 && (r = sd_bus_message_append_basic(o->m, 's', o->group)) >= 0)
		r = sd_bus_message_open_container(o->m, 'a', "{sv}");
	o->open = true;
	return r;
}
static int group_close(GroupOut* o) {
	int r = o->open ? sd_bus_message_close_container(o->m) : 0;
	return r < 0 || !o->open ? r : sd_bus_message_close_container(o->m);
}
static int group_put(GroupOut* o, const char* key, const char* sig, JSValueConst v) {
	int r;
	if ((r = group_open(o)) < 0 || (r = sd_bus_message_open_container(o->m, 'e', "sv")) < 0 || (r = sd_bus_message_append_basic(o->m, 's', key)) < 0) return r;
	if ((r = sd_bus_message_open_container(o->m, 'v', sig)) < 0 || (r = append_value(o->m, sig, v, 0)) < 0) return r;
	return (r = sd_bus_message_close_container(o->m)) < 0 ? r : sd_bus_message_close_container(o->m);
}
// read() shows bytes as text; text that lost something on the way must not come back as the value.
static bool lossy(JSValueConst v) {
	size_t n;
	const char* s = JS_IsString(v) ? JS_ToCStringLen(js, &n, v) : NULL;
	bool r = s && strstr(s, "\xef\xbf\xbd");
	secret_free(s, s ? n : 0);
	return r;
}
static int group_merge(GroupOut* o, sd_bus_message* src, JSValueConst change) { // src is inside the group's a{sv}
	const char *k, *have;
	char t;
	int r;
	while ((r = sd_bus_message_enter_container(src, 'e', "sv")) > 0) {
		if ((r = sd_bus_message_read_basic(src, 's', &k)) < 0 || (r = sd_bus_message_peek_type(src, &t, &have)) < 0) return r;
		JSAtom a = JS_NewAtom(js, k);
		bool ours = JS_IsObject(change) && JS_GetOwnProperty(js, NULL, change, a) > 0;
		JSValue v = ours ? JS_GetProperty(js, change, a) : JS_UNDEFINED;
		const char* sig = !ours || JS_IsNull(v) ? NULL : setting_sig(o->group, k, have, v);
		if (ours && !JS_IsNull(v) && !sig) warn("network: write: wrong type for %s.%s", o->group, k);
		if (sig && !strcmp(sig, "ay") && !strcmp(have, "ay") && lossy(v)) sig = NULL;
		if (ours) JS_DeleteProperty(js, change, a, 0); // what remains is new
		if (sig) (r = group_put(o, k, sig, v)) >= 0 ? r = sd_bus_message_skip(src, "v") : 0;
		else if (ours && JS_IsNull(v)) r = sd_bus_message_skip(src, "v"), o->removed = true;
		else if ((r = group_open(o)) >= 0 && (r = sd_bus_message_open_container(o->m, 'e', "sv")) >= 0 && (r = sd_bus_message_append_basic(o->m, 's', k)) >= 0
		         && (r = sd_bus_message_copy(o->m, src, false)) >= 0) r = sd_bus_message_close_container(o->m);
		JS_FreeValue(js, v);
		JS_FreeAtom(js, a);
		if (r < 0 || (r = sd_bus_message_exit_container(src)) < 0) return r;
	}
	return r;
}
static int group_add(GroupOut* o, JSValueConst change) {
	Keys k = keys_of(change);
	int r = 0;
	for (uint32_t i = 0; i < k.n && r >= 0; i++) {
		JSValue v = JS_GetProperty(js, change, k.d[i].atom);
		const char* name = JS_AtomToCString(js, k.d[i].atom);
		const char* sig = name && !JS_IsNull(v) ? setting_sig(o->group, name, NULL, v) : NULL;
		if (sig) r = sendable(name, strlen(name)) ? group_put(o, name, sig, v) : -EINVAL;
		else if (name && !JS_IsNull(v)) warn("network: write: wrong type for %s.%s", o->group, name);
		JS_FreeCString(js, name);
		JS_FreeValue(js, v);
	}
	keys_free(k);
	return r;
}
// Appends the settings in `src` with the changes merged in; untouched values keep their wire type.
static int append_settings(sd_bus_message* m, sd_bus_message* src, JSValueConst map) {
	const char* g;
	int r;
	sd_bus_message_rewind(src, true);
	if ((r = sd_bus_message_enter_container(src, 'a', "{sa{sv}}")) < 0 || (r = sd_bus_message_open_container(m, 'a', "{sa{sv}}")) < 0) return r;
	while ((r = sd_bus_message_enter_container(src, 'e', "sa{sv}")) > 0) {
		if ((r = sd_bus_message_read_basic(src, 's', &g)) < 0 || (r = sd_bus_message_enter_container(src, 'a', "{sv}")) < 0) return r;
		JSAtom a = JS_NewAtom(js, g);
		bool ours = JS_GetOwnProperty(js, NULL, map, a) > 0;
		JSValue change = ours ? JS_GetProperty(js, map, a) : JS_UNDEFINED;
		GroupOut o = {.m = m, .group = g};
		if ((r = ours ? 0 : group_open(&o)) >= 0 && (r = group_merge(&o, src, change)) >= 0 && (r = group_add(&o, change)) >= 0 && (r = o.removed ? 0 : group_open(&o)) >= 0) r = group_close(&o);
		if (ours) JS_DeleteProperty(js, map, a, 0);
		JS_FreeValue(js, change);
		JS_FreeAtom(js, a);
		if (r < 0 || (r = sd_bus_message_exit_container(src)) < 0 || (r = sd_bus_message_exit_container(src)) < 0) return r;
	}
	Keys k = keys_of(map);
	for (uint32_t i = 0; i < k.n && r >= 0; i++) {
		JSValue change = JS_GetProperty(js, map, k.d[i].atom);
		const char* name = JS_AtomToCString(js, k.d[i].atom);
		GroupOut o = {.m = m, .group = name};
		if (!name || !sendable(name, strlen(name))) r = -EINVAL;
		else if ((r = group_add(&o, change)) >= 0) r = group_close(&o);
		JS_FreeCString(js, name);
		JS_FreeValue(js, change);
	}
	keys_free(k);
	return r < 0 ? r : sd_bus_message_close_container(m);
}
static int on_updated(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Profile* p = ud;
	Op* op = p->ops;
	const sd_bus_error* e = sd_bus_message_get_error(m);
	p->updating = sd_bus_slot_unref(p->updating);
	p->ops = op->next;
	if (e) warn("network: Update failed: %s", e->name); // its message may quote the secret
	else {
		Dev* d = dev_find(op->dev);
		if (d) activate(d, p->path, &op->ssid);
	}
	op_free(op);
	profile_reload(p); // the next op starts from what is stored now
	return 0;
}
static void op_run(Profile* p) {
	while (p->ops && p->reply && !p->building && !p->updating && !p->loading && !p->want) {
		Op* op = p->ops;
		sd_bus_message* m = secret_call(p->path, PROFILE, "Update");
		p->building = true; // reading script values may run script code
		int r = m ? append_settings(m, p->reply, op->map) : 0;
		p->building = false;
		if (m && secret_send(m, r, &p->updating, on_updated, p)) return;
		p->ops = op->next;
		op_free(op);
	}
}
static void op_add(Profile* p, JSValue map, Dev* activate_on, const Ssid* ssid) { // takes map
	Op* op = xcalloc(1, sizeof *op);
	op->map = map;
	if (activate_on) op->dev = xstrdup(activate_on->path), op->ssid = *ssid;
	Op** at = &p->ops;
	while (*at) at = &(*at)->next;
	*at = op;
	op_run(p);
}

// ---- NMSettings -----------------------------------------------------------
enum { P_ID, P_UUID, P_NSLOTS };
static const PropDef settings_props[] = {{P_ID, "id", T_STR, PF_RO}, {P_UUID, "uuid", T_STR, PF_RO}};
static JSValue bytes_to_text(JSValue v) { // takes v
	if (JS_IsArrayBuffer(v)) {
		size_t n = 0;
		uint8_t* p = JS_GetArrayBuffer(js, &n, v);
		JSValue s = js_strn(p ? (const char*) p : "", p ? n : 0);
		JS_FreeValue(js, v);
		return s;
	}
	Keys k = keys_of(v);
	for (uint32_t i = 0; i < k.n; i++) JS_SetProperty(js, v, k.d[i].atom, bytes_to_text(JS_GetProperty(js, v, k.d[i].atom)));
	keys_free(k);
	return v;
}
static JSValue settings_read(QObj* o, int argc, JSValueConst* argv) {
	Profile* p = ((SettingsObj*) o)->p;
	if (!p || !p->reply) return JS_NewObject(js);
	sd_bus_message_rewind(p->reply, true);
	JSValue v = bus_msg_js(p->reply);
	return bytes_to_text(v);
}
static JSValue settings_write(QObj* o, int argc, JSValueConst* argv) {
	Profile* p = ((SettingsObj*) o)->p;
	if (!is_map(ARG(0))) return js_throw("write: expected an object of settings groups");
	if (!p) return JS_UNDEFINED;
	JSValue map = JS_NewObject(js); // a copy: the write may have to wait, and the merge eats it
	Keys g = keys_of(argv[0]);
	for (uint32_t i = 0; i < g.n; i++) {
		JSValue from = JS_GetProperty(js, argv[0], g.d[i].atom);
		if (is_map(from)) {
			JSValue to = JS_NewObject(js);
			Keys k = keys_of(from);
			for (uint32_t j = 0; j < k.n; j++) {
				JSValue v = JS_GetProperty(js, from, k.d[j].atom);
				if (JS_IsException(v)) JS_FreeValue(js, JS_GetException(js));
				else JS_DefinePropertyValue(js, to, k.d[j].atom, JS_IsUndefined(v) ? JS_NULL : v, JS_PROP_C_W_E);
			}
			keys_free(k);
			JS_DefinePropertyValue(js, map, g.d[i].atom, to, JS_PROP_C_W_E);
		}
		JS_FreeValue(js, from);
	}
	keys_free(g);
	if ((p = ((SettingsObj*) o)->p)) op_add(p, map, NULL, NULL);
	else JS_FreeValue(js, map);
	return JS_UNDEFINED;
}
static JSValue settings_clear(QObj* o, int argc, JSValueConst* argv) {
	Profile* p = ((SettingsObj*) o)->p;
	if (p) CALL(p->path, PROFILE, "ClearSecrets", "");
	return JS_UNDEFINED;
}
static JSValue settings_forget(QObj* o, int argc, JSValueConst* argv) {
	Profile* p = ((SettingsObj*) o)->p;
	if (p) CALL(p->path, PROFILE, "Delete", "");
	return JS_UNDEFINED;
}
static const MethodDef settings_methods[] = {{"read", settings_read, 0}, {"write", settings_write, 1}, {"clearSecrets", settings_clear, 0}, {"forget", settings_forget, 0}};
static void settings_destroy(QObj* o) {
	Profile* p = ((SettingsObj*) o)->p;
	if (p) p->obj = NULL;
}
static TypeDef t_settings = {
	.name = "NMSettings", .module = MODULE, .size = sizeof(SettingsObj), .nslots = P_NSLOTS, PROPS(settings_props), METHODS(settings_methods),
	.fl = TF_UNCREATABLE, .destroy = settings_destroy
};

// ---- Network --------------------------------------------------------------
enum { N_NAME, N_DEVICE, N_SETTINGS, N_CONNECTED, N_KNOWN, N_STATE, N_CHANGING, N_NSLOTS, W_STRENGTH = N_NSLOTS, W_SECURITY, W_NSLOTS };
static const PropDef network_props[] = {
	{N_NAME, "name", T_STR, PF_RO}, {N_DEVICE, "device", T_OBJ, PF_RO}, {N_SETTINGS, "nmSettings", T_VAR, PF_RO}, {N_CONNECTED, "connected", T_BOOL, PF_RO},
	{N_KNOWN, "known", T_BOOL, PF_RO}, {N_STATE, "state", T_INT, PF_RO, ST_DISCONNECTED}, {N_CHANGING, "stateChanging", T_BOOL, PF_RO}
};
static const SigDef network_sigs[] = {{"connectionFailed", "reason"}};
static bool connected(QObj* o) {
	if (o->v[N_CONNECTED].b) warn("network: already connected");
	return o->v[N_CONNECTED].b;
}
static JSValue net_connect(QObj* o, int argc, JSValueConst* argv) {
	Net* n = (Net*) o;
	Dev* d = n->d;
	if (!d || connected(o)) return JS_UNDEFINED;
	if (n->profile) activate(d, n->profile, &n->ssid);
	else {
		pend(d, &n->ssid);
		bus_call(bus_system(), owner, NM_PATH, NM, "AddAndActivateConnection", on_activated, d, "a{sa{sv}}oo", 0, d->path, n->ap ? n->ap : "/");
	}
	return JS_UNDEFINED;
}
static JSValue net_connect_with(QObj* o, int argc, JSValueConst* argv) {
	Net* n = (Net*) o;
	QObj* s = js_obj(ARG(0));
	if (!n->d || connected(o) || !s || !obj_isa(s, &t_settings)) return JS_UNDEFINED;
	JSValueConst list = val_js(&o->v[N_SETTINGS]);
	for (int i = 0, len = js_len(list); i < len; i++) {
		JSValue v = js_at(list, i);
		Profile* p = js_obj(v) == s ? ((SettingsObj*) s)->p : NULL;
		JS_FreeValue(js, v);
		if (p) return activate(n->d, p->path, &n->ssid), JS_UNDEFINED;
	}
	return JS_UNDEFINED;
}
static JSValue net_disconnect(QObj* o, int argc, JSValueConst* argv) {
	Net* n = (Net*) o;
	if (!o->v[N_CONNECTED].b) warn("network: not connected");
	else if (n->d) CALL(n->d->path, DEVICE, "Disconnect", "");
	return JS_UNDEFINED;
}
static JSValue net_forget(QObj* o, int argc, JSValueConst* argv) {
	JSValueConst list = val_js(&o->v[N_SETTINGS]);
	for (int i = 0, n = js_len(list); i < n; i++) {
		JSValue v = js_at(list, i);
		QObj* s = js_obj(v);
		if (s) settings_forget(s, 0, NULL);
		JS_FreeValue(js, v);
	}
	return JS_UNDEFINED;
}
static const MethodDef network_methods[] = {
	{"connect", net_connect, 0}, {"connectWithSettings", net_connect_with, 1}, {"disconnect", net_disconnect, 0}, {"forget", net_forget, 0}
};
static void net_destroy(QObj* o) {
	Net* n = (Net*) o;
	Dev* d = n->d;
	for (int i = 0; d && i < d->nnets; i++)
		if (d->nets[i] == n) d->nets[i--] = d->nets[--d->nnets];
	free(n->profile);
	free(n->ap);
}
static TypeDef t_network = {
	.name = "Network", .module = MODULE, .size = sizeof(Net), .nslots = N_NSLOTS, PROPS(network_props), SIGS(network_sigs), METHODS(network_methods),
	.fl = TF_UNCREATABLE, .destroy = net_destroy
};
static const PropDef wifi_net_props[] = {{W_STRENGTH, "signalStrength", T_REAL, PF_RO}, {W_SECURITY, "security", T_INT, PF_RO, SEC_UNKNOWN}};
static JSValue net_connect_psk(QObj* o, int argc, JSValueConst* argv) {
	Net* n = (Net*) o;
	int sec = o->v[W_SECURITY].i;
	size_t len;
	if (!n->d || connected(o)) return JS_UNDEFINED;
	if (sec != SEC_WPA_PSK && sec != SEC_WPA2_PSK && sec != SEC_SAE) return warn("network: this network does not take a pre-shared key"), JS_UNDEFINED;
	const char* s = JS_IsString(ARG(0)) ? JS_ToCStringLen(js, &len, argv[0]) : NULL;
	bool ok = s && sendable(s, len);
	secret_free(s, s ? len : 0);
	if (!ok) return js_throw("connectWithPsk: the key is not valid text");
	Profile* p = profile_find(n->profile);
	if (!p) return add_with_psk(n, argv[0]), JS_UNDEFINED;
	JSValue map = JS_NewObject(js), group = JS_NewObject(js);
	js_set(group, "psk", JS_DupValue(js, argv[0]));
	js_set(map, G_SECURITY, group);
	op_add(p, map, n->d, &n->ssid);
	return JS_UNDEFINED;
}
static const MethodDef wifi_net_methods[] = {{"connectWithPsk", net_connect_psk, 1}};
static TypeDef t_wifi_network = {
	.name = "WifiNetwork", .module = MODULE, .super = &t_network, .size = sizeof(Net), .nslots = W_NSLOTS, PROPS(wifi_net_props), METHODS(wifi_net_methods),
	.fl = TF_UNCREATABLE
};

// ---- Devices --------------------------------------------------------------
enum {
	D_TYPE, D_NAME, D_NETWORKS, D_ADDRESS, D_CONNECTED, D_STATE, D_MANAGED, D_AUTO, D_NSLOTS,
	DW_SCAN = D_NSLOTS, DW_MODE, DW_NSLOTS,
	DE_NETWORK = D_NSLOTS, DE_SPEED, DE_LINK, DE_NSLOTS
};
typedef struct { QObj o; Dev* d; } DevObj; // d is NULL once gone
static bool dev_set(QObj* o, int slot, const Val* v) {
	Dev* d = ((DevObj*) o)->d;
	if (d) busobj_set(d->bus, slot == D_AUTO ? "Autoconnect" : "Managed", "b", (int) v->b);
	return true;
}
static const PropDef dev_props[] = {
	{D_TYPE, "type", T_INT, PF_RO}, {D_NAME, "name", T_STR, PF_RO}, {D_NETWORKS, "networks", T_OBJ, PF_RO}, {D_ADDRESS, "address", T_STR, PF_RO},
	{D_CONNECTED, "connected", T_BOOL, PF_RO}, {D_STATE, "state", T_INT, PF_RO}, {D_MANAGED, "nmManaged", T_BOOL, 0, .set = dev_set},
	{D_AUTO, "autoconnect", T_BOOL, 0, .set = dev_set}
};
static JSValue dev_disconnect(QObj* o, int argc, JSValueConst* argv) {
	Dev* d = ((DevObj*) o)->d;
	if (d) CALL(d->path, DEVICE, "Disconnect", "");
	return JS_UNDEFINED;
}
static const MethodDef dev_methods[] = {{"disconnect", dev_disconnect, 0}};
static void dev_init(QObj* o) { slot_store(o, D_NETWORKS, v_obj(model_new(o))); }
static void dev_destroy(QObj* o) {
	Dev* d = ((DevObj*) o)->d;
	if (d) d->obj = NULL;
}
static TypeDef t_device = {
	.name = "NetworkDevice", .module = MODULE, .size = sizeof(DevObj), .nslots = D_NSLOTS, PROPS(dev_props), METHODS(dev_methods), .fl = TF_UNCREATABLE,
	.init = dev_init, .destroy = dev_destroy
};
static void on_scan(void* ud) { busobj_call(((Dev*) ud)->kind, "RequestScan", NULL, NULL, "a{sv}", 0); }
static void scan_update(Dev* d) {
	if (!d->obj->v[DW_SCAN].b) return timer_stop(&d->scan);
	if (timer_active(&d->scan)) return;
	struct timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	double age = d->last_scan < 0 ? SCAN_MS : t.tv_sec * 1e3 + t.tv_nsec / 1e6 - d->last_scan;
	timer_start(&d->scan, age < 0 || age > SCAN_MS ? 0 : SCAN_MS - age, SCAN_MS, on_scan, d);
}
static bool scan_set(QObj* o, int slot, const Val* v) {
	Dev* d = ((DevObj*) o)->d;
	update(o, slot, *v);
	if (d) scan_update(d), sync_later();
	return true;
}
static const PropDef wifi_props[] = {{DW_SCAN, "scannerEnabled", T_BOOL, 0, .set = scan_set}, {DW_MODE, "mode", T_INT, PF_RO, MODE_UNKNOWN}};
static TypeDef t_wifi = {
	.name = "WifiDevice", .module = MODULE, .super = &t_device, .size = sizeof(DevObj), .nslots = DW_NSLOTS, PROPS(wifi_props), .fl = TF_UNCREATABLE
};
static const PropDef wired_props[] = {{DE_NETWORK, "network", T_OBJ, PF_RO}, {DE_SPEED, "linkSpeed", T_INT, PF_RO}, {DE_LINK, "hasLink", T_BOOL, PF_RO}};
static TypeDef t_wired = {
	.name = "WiredDevice", .module = MODULE, .super = &t_device, .size = sizeof(DevObj), .nslots = DE_NSLOTS, PROPS(wired_props), .fl = TF_UNCREATABLE
};

static void act_clear(Act* a) {
	busobj_free(a->bus);
	free(a->path);
	free(a->profile);
	free(a->ap);
	*a = (Act) {0};
}
static void dev_free(Dev* d) {
	timer_stop(&d->scan);
	bus_cancel(d);
	busobj_free(d->bus);
	busobj_free(d->kind);
	act_clear(&d->act);
	act_clear(&d->old);
	sd_bus_slot_unref(d->adding);
	paths_clear(&d->available);
	paths_clear(&d->ap_paths);
	for (Ap* a; (a = d->aps);) {
		d->aps = a->next;
		ap_free(a);
	}
	for (int i = 0; i < d->nnets; i++) d->nets[i]->d = NULL;
	free(d->nets);
	if (d->obj) {
		((DevObj*) d->obj)->d = NULL;
		model_remove(devices, d->obj);
		obj_delete_later(d->obj);
	}
	free(d->path);
	free(d->iface);
	free(d->address);
	free(d->active);
	free(d->pend.path);
	free(d->pend.early);
	free(d);
}
static void on_dev_prop(void* ud, const char* name, sd_bus_message* m) {
	Dev* d = ud;
	const char* s;
	if (!strcmp(name, "DeviceType")) {
		if (!d->kind && !d->obj) read_u32(m, &d->type); // both depend on it
	}
	else if (!strcmp(name, "State")) read_u32(m, &d->state);
	else if (!strcmp(name, "InterfaceFlags")) read_u32(m, &d->link);
	else if (!strcmp(name, "Managed")) read_bool(m, &d->managed);
	else if (!strcmp(name, "Autoconnect")) read_bool(m, &d->autoconnect);
	else if (!strcmp(name, "Interface")) (s = read_str(m)) ? assign(&d->iface, s) : (void) 0;
	else if (!strcmp(name, "HwAddress")) (s = read_str(m)) ? assign(&d->address, s) : (void) 0;
	else if (!strcmp(name, "ActiveConnection")) read_path(m, &d->active);
	else if (!strcmp(name, "AvailableConnections")) read_paths(m, &d->available);
	else return;
	sync_later();
}
static void on_dev_ready(void* ud, bool ok) {
	((Dev*) ud)->ready = ok;
	sync_later();
}
static void on_kind_prop(void* ud, const char* name, sd_bus_message* m) {
	Dev* d = ud;
	if (!strcmp(name, "Mode")) read_u32(m, &d->mode);
	else if (!strcmp(name, "WirelessCapabilities")) read_u32(m, &d->caps);
	else if (!strcmp(name, "Speed")) read_u32(m, &d->speed);
	else if (!strcmp(name, "LastScan")) sd_bus_message_read_basic(m, 'x', &d->last_scan);
	else if (!strcmp(name, "AccessPoints")) read_paths(m, &d->ap_paths);
	else return;
	sync_later();
}
static void on_kind_ready(void* ud, bool ok) {
	((Dev*) ud)->kind_ready = ok;
	sync_later();
}
static void on_act_prop(void* ud, const char* name, sd_bus_message* m) {
	Dev* d = ud;
	if (!strcmp(name, "State")) read_u32(m, &d->act.state);
	else if (!strcmp(name, "Connection")) read_path(m, &d->act.profile);
	else if (!strcmp(name, "SpecificObject")) read_path(m, &d->act.ap);
	else return;
	sync_later();
}
static void on_act_ready(void* ud, bool ok) {
	((Dev*) ud)->act.ready = ok;
	sync_later();
}

// ---- Deriving the objects -------------------------------------------------
typedef struct {
	const Ssid* ssid;
	Ap* ap;
	Profile* profile;
	bool active, known;
	JSValue settings;
} Group;
static bool active_ap(const Dev* d, const Ap* a) { return same(d->act.ap, a->path); }
static bool active_profile(const Dev* d, const Profile* p) { return same(d->act.profile, p->path); }
static Group* group_get(Group* g, int* n, const Ssid* s) {
	for (int i = 0; i < *n; i++)
		if (ssid_eq(g[i].ssid, s)) return &g[i];
	g[*n] = (Group) {.ssid = s, .settings = js_array()};
	return &g[(*n)++];
}
static void group_profile(Dev* d, Group* g, Profile* p) {
	g->known = true;
	js_push(g->settings, obj_js(&p->obj->o));
	if (active_profile(d, p)) g->active = true, g->profile = p;
	else if (!g->profile || (!active_profile(d, g->profile) && p->timestamp > g->profile->timestamp)) g->profile = p;
}
static bool same_list(JSValueConst a, JSValueConst b) {
	int n = js_len(a);
	if (JS_IsUndefined(b) || js_len(b) != n) return false;
	for (int i = 0; i < n; i++) {
		JSValue x = js_at(a, i), y = js_at(b, i);
		bool eq = js_obj(x) && js_obj(x) == js_obj(y);
		JS_FreeValue(js, x);
		JS_FreeValue(js, y);
		if (!eq) return false;
	}
	return true;
}
static void net_fill(Dev* d, Net* n, Group* g) {
	QObj* o = &n->o;
	int state = g->active && d->act.ready && d->act.state <= ST_DISCONNECTED ? (int) d->act.state : ST_DISCONNECTED;
	assign(&n->profile, g->profile ? g->profile->path : NULL);
	assign(&n->ap, g->ap ? g->ap->path : NULL);
	if (d->type == 2) {
		update(o, W_STRENGTH, v_real(g->ap ? fmin(g->ap->strength, 100) / 100 : 0));
		update(o, W_SECURITY, v_int(g->ap ? ap_security(d->caps, g->ap) : g->profile ? g->profile->security : SEC_UNKNOWN));
	}
	if (!same_list(g->settings, val_js(&o->v[N_SETTINGS]))) update(o, N_SETTINGS, v_js(JS_DupValue(js, g->settings)));
	update(o, N_KNOWN, v_bool(g->known));
	update(o, N_STATE, v_int(state));
	update(o, N_CONNECTED, v_bool(state == ST_CONNECTED));
	update(o, N_CHANGING, v_bool(state == ST_CONNECTING || state == ST_DISCONNECTING));
}
static void sync_networks(Dev* d) {
	static const Ssid none;
	int n = 0, naps = 0;
	for (Ap* a = d->aps; a; a = a->next) naps++;
	Group* g = xcalloc(naps + d->available.n + 2, sizeof *g);
	QObj* model = slot_obj(d->obj, D_NETWORKS);
	if (d->type == 1 && d->link & FLAG_CARRIER) group_get(g, &n, &none)->active = d->act.path != NULL;
	for (Ap* a = d->aps; a; a = a->next) {
		if (!a->ready || !a->ssid.n || a->mode != 2) continue;
		Group* at = group_get(g, &n, &a->ssid);
		if (active_ap(d, a)) at->active = true, at->ap = a;
		else if (!at->ap || (!active_ap(d, at->ap) && a->strength > at->ap->strength)) at->ap = a;
	}
	bool listed = false;
	for (int i = 0; i <= d->available.n; i++) {
		if (i == d->available.n && listed) break;
		Profile* p = profile_find(i < d->available.n ? d->available.d[i] : d->act.profile);
		if (!p || !p->obj) continue;
		listed |= active_profile(d, p);
		if (d->type == 1 ? p->wired && n : p->wifi && p->infra && p->ssid.n) group_profile(d, group_get(g, &n, d->type == 1 ? &none : &p->ssid), p);
	}
	bool all = d->type == 1 || d->obj->v[DW_SCAN].b;
	for (int i = 0; i < d->nnets; i++) d->nets[i]->keep = false;
	for (int i = 0; i < n; i++) {
		if (!all && !g[i].active && !g[i].known) continue;
		Net* t = net_find(d, g[i].ssid);
		if (t) {
			t->keep = true;
			net_fill(d, t, &g[i]);
			continue;
		}
		t = (Net*) obj_new(d->type == 1 ? &t_network : &t_wifi_network, d->obj);
		t->d = d;
		t->ssid = *g[i].ssid;
		t->keep = true;
		d->nets = xrealloc(d->nets, sizeof(Net*) * (d->nnets + 1));
		d->nets[d->nnets++] = t;
		update(&t->o, N_DEVICE, v_obj(d->obj));
		if (d->type == 1) update_str(&t->o, N_NAME, d->iface);
		else update(&t->o, N_NAME, v_str(ssid_text(&t->ssid)));
		net_fill(d, t, &g[i]);
		model_insert(model, -1, &t->o);
	}
	for (int i = 0; i < d->nnets; i++) {
		Net* t = d->nets[i];
		if (t->keep) continue;
		d->nets[i--] = d->nets[--d->nnets];
		t->d = NULL;
		model_remove(model, &t->o);
		obj_delete_later(&t->o);
	}
	if (d->type == 1) update(d->obj, DE_NETWORK, v_obj(d->nnets ? &d->nets[0]->o : NULL));
	for (int i = 0; i < n; i++) JS_FreeValue(js, g[i].settings);
	free(g);
}
static void sync_aps(Dev* d) {
	for (Ap* a = d->aps; a; a = a->next) a->keep = false;
	for (int i = 0; i < d->ap_paths.n; i++) {
		Ap* a = ap_find(d, d->ap_paths.d[i]);
		if (!a) {
			a = xcalloc(1, sizeof *a);
			a->path = xstrdup(d->ap_paths.d[i]);
			a->want = true;
			a->next = d->aps;
			d->aps = a;
		}
		a->keep = true;
	}
	for (Ap **at = &d->aps, *a; (a = *at);) {
		if (a->keep) at = &a->next;
		else *at = a->next, ap_free(a);
	}
}
static int device_state(unsigned s) {
	return s >= DS_DEACTIVATING ? ST_DISCONNECTING : s >= DS_ACTIVATED ? ST_CONNECTED : s >= DS_PREPARE ? ST_CONNECTING : s >= DS_DISCONNECTED ? ST_DISCONNECTED : ST_UNKNOWN;
}
static void sync_records(Dev* d) {
	if (!d->ready || (d->type != 1 && d->type != 2)) return;
	if (!d->kind) d->kind = busobj_new(bus_system(), owner, d->path, d->type == 1 ? DEVICE ".Wired" : DEVICE ".Wireless", on_kind_prop, on_kind_ready, d);
	if (d->act.path ? !same(d->act.path, d->active) : d->active != NULL) {
		if (d->act.path) {
			act_clear(&d->old);
			busobj_free(d->act.bus);
			d->act.bus = NULL;
			d->old = d->act;
		}
		d->act = (Act) {0};
		if (d->active) {
			assign(&d->act.path, d->active);
			d->act.bus = busobj_new(bus_system(), owner, d->active, ACTIVE, on_act_prop, on_act_ready, d);
		}
	}
	sync_aps(d);
}
static void profile_want(const char* path) {
	if (!path) return;
	Profile* p = profile_find(path);
	if (!p) {
		p = xcalloc(1, sizeof *p);
		p->path = xstrdup(path);
		p->want = true;
		p->next = profiles;
		profiles = p;
	}
	p->keep = true;
}
static void sync_profiles(void) {
	for (Profile* p = profiles; p; p = p->next) p->keep = false;
	for (Dev* d = devs; d; d = d->next) {
		if (!d->ready || (d->type != 1 && d->type != 2)) continue;
		for (int i = 0; i < d->available.n; i++) profile_want(d->available.d[i]);
		profile_want(d->act.profile);
	}
	for (Profile* p = profiles; p; p = p->next) {
		if (!p->reply) continue;
		if (!p->obj) {
			p->obj = (SettingsObj*) obj_new(&t_settings, net);
			p->obj->p = p;
		}
		update_str(&p->obj->o, P_ID, settings_str(p->reply, "connection", "id"));
		update_str(&p->obj->o, P_UUID, settings_str(p->reply, "connection", "uuid"));
	}
}
static void sync_device(Dev* d) {
	static const int modes[] = {MODE_UNKNOWN, MODE_ADHOC, MODE_STATION, MODE_AP, MODE_MESH};
	bool fresh = !d->obj;
	if (!d->kind_ready) return;
	if (fresh) {
		d->obj = obj_new(d->type == 1 ? &t_wired : &t_wifi, net);
		((DevObj*) d->obj)->d = d;
		update(d->obj, D_TYPE, v_int(d->type == 1 ? DEV_WIRED : DEV_WIFI));
	}
	QObj* o = d->obj;
	int state = device_state(d->state);
	update_str(o, D_NAME, d->iface);
	update_str(o, D_ADDRESS, d->address);
	update(o, D_MANAGED, v_bool(d->managed));
	update(o, D_AUTO, v_bool(d->autoconnect));
	if (d->type == 1) {
		update(o, DE_SPEED, v_int(d->speed > INT32_MAX ? INT32_MAX : (int) d->speed));
		update(o, DE_LINK, v_bool(d->link & FLAG_CARRIER));
	} else update(o, DW_MODE, v_int(d->mode < LEN(modes) ? modes[d->mode] : MODE_UNKNOWN));
	sync_networks(d);
	update(o, D_STATE, v_int(state));
	update(o, D_CONNECTED, v_bool(state == ST_CONNECTED));
	if (fresh) model_insert(devices, -1, o);
}
static void sync_all(void) {
	if (!manager) return;
	for (Dev* d = devs; d; d = d->next) d->keep = false;
	for (int i = 0; i < dev_paths.n; i++) {
		Dev* d = dev_find(dev_paths.d[i]);
		if (!d) {
			Dev** at = &devs;
			while (*at) at = &(*at)->next;
			*at = d = xcalloc(1, sizeof *d);
			d->path = xstrdup(dev_paths.d[i]);
			d->last_scan = -1;
			d->bus = busobj_new(bus_system(), owner, d->path, DEVICE, on_dev_prop, on_dev_ready, d);
		}
		d->keep = true;
	}
	for (Dev **at = &devs, *d; (d = *at);) {
		if (d->keep) at = &d->next;
		else *at = d->next, dev_free(d);
	}
	for (Dev* d = devs; d; d = d->next) sync_records(d);
	sync_profiles();
	for (Dev* d = devs; d; d = d->next) sync_device(d);
	for (Profile **at = &profiles, *p; (p = *at);) { // last: the networks have let go of them
		if (p->keep) at = &p->next;
		else *at = p->next, profile_free(p);
	}
	pump();
}

// ---- Networking -----------------------------------------------------------
enum { S_DEVICES, S_BACKEND, S_WIFI, S_WIFI_HW, S_CAN_CHECK, S_CHECK, S_CONNECTIVITY, S_NSLOTS };
static bool net_set(QObj* o, int slot, const Val* v) {
	if (manager) busobj_set(manager, slot == S_WIFI ? "WirelessEnabled" : "ConnectivityCheckEnabled", "b", (int) v->b);
	return true;
}
static const PropDef net_props[] = {
	{S_DEVICES, "devices", T_OBJ, PF_RO}, {S_BACKEND, "backend", T_INT, PF_RO}, {S_WIFI, "wifiEnabled", T_BOOL, 0, .set = net_set},
	{S_WIFI_HW, "wifiHardwareEnabled", T_BOOL, PF_RO}, {S_CAN_CHECK, "canCheckConnectivity", T_BOOL, PF_RO},
	{S_CHECK, "connectivityCheckEnabled", T_BOOL, 0, .set = net_set}, {S_CONNECTIVITY, "connectivity", T_INT, PF_RO}
};
static JSValue net_check(QObj* o, int argc, JSValueConst* argv) {
	if (manager && o->v[S_CAN_CHECK].b && o->v[S_CHECK].b) CALL(NM_PATH, NM, "CheckConnectivity", "");
	return JS_UNDEFINED;
}
static const MethodDef net_methods[] = {{"checkConnectivity", net_check, 0}};
static void on_manager_prop(void* ud, const char* name, sd_bus_message* m) {
	static const struct { const char* name; int slot; } flags[] = {
		{"WirelessEnabled", S_WIFI}, {"WirelessHardwareEnabled", S_WIFI_HW}, {"ConnectivityCheckAvailable", S_CAN_CHECK}, {"ConnectivityCheckEnabled", S_CHECK}
	};
	bool b;
	unsigned u;
	for (int i = 0; i < LEN(flags); i++)
		if (!strcmp(flags[i].name, name) && read_bool(m, &b)) return update(net, flags[i].slot, v_bool(b));
	if (!strcmp(name, "Connectivity") && read_u32(m, &u)) update(net, S_CONNECTIVITY, v_int(u <= CONN_FULL ? (int) u : CONN_UNKNOWN));
	if (!strcmp(name, "Devices")) {
		read_paths(m, &dev_paths);
		sync_later();
	}
}
static int on_ap_changed(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char* path = sd_bus_message_get_path(m);
	for (Dev* d = devs; d; d = d->next) {
		Ap* a = ap_find(d, path);
		if (!a || sd_bus_message_skip(m, "s") < 0) continue;
		ap_props(a, m);
		sync_later();
		break;
	}
	return 0;
}
static int on_profile_updated(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Profile* p = profile_find(sd_bus_message_get_path(m));
	if (p) profile_reload(p);
	return 0;
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const sd_bus_error* e = sd_bus_message_get_error(m);
	if (e) warn("network: cannot listen: %s", e->name);
	return 0;
}
static void leave(void) {
	loop_defer_cancel(on_sync, &sync_queued);
	sync_queued = false;
	busobj_free(manager);
	manager = NULL;
	for (int i = 0; i < LEN(matches); i++) matches[i] = sd_bus_slot_unref(matches[i]);
	for (Dev* d; (d = devs);) {
		devs = d->next;
		dev_free(d);
	}
	for (Profile* p; (p = profiles);) {
		profiles = p->next;
		profile_free(p);
	}
	paths_clear(&dev_paths);
	assign(&owner, NULL);
	calls = 0;
}
static void on_owner(void* ud, const char* name) {
	sd_bus* b = bus_system();
	leave();
	for (int s = S_WIFI; s <= S_CHECK; s++) update(net, s, v_bool(false));
	update(net, S_CONNECTIVITY, v_int(CONN_UNKNOWN));
	update(net, S_BACKEND, v_int(*name ? 1 : 0));
	if (!*name) return;
	assign(&owner, name);
	char* rule = xasprintf("type='signal',sender='%s',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',arg0='" ACCESS_POINT "'", owner);
	sd_bus_add_match_async(b, &matches[0], rule, on_ap_changed, on_match, NULL);
	free(rule);
	sd_bus_match_signal_async(b, &matches[1], owner, NULL, DEVICE, "StateChanged", on_device_state, on_match, NULL);
	sd_bus_match_signal_async(b, &matches[2], owner, NULL, ACTIVE, "StateChanged", on_active_state, on_match, NULL);
	sd_bus_match_signal_async(b, &matches[3], owner, NULL, PROFILE, "Updated", on_profile_updated, on_match, NULL);
	manager = busobj_new(bus_system(), owner, NM_PATH, NM, on_manager_prop, NULL, NULL);
}
static void net_init(QObj* o) {
	net = o;
	devices = model_new(o);
	slot_store(o, S_DEVICES, v_obj(devices));
	if (bus_system()) watch = bus_watch_name(bus_system(), NM, on_owner, NULL);
	else warn("network: no system bus, Networking will not work");
}
static void net_shutdown(QObj* o) { // the children are gone already and have unlinked themselves
	if (watch) bus_unwatch(watch);
	watch = NULL;
	leave();
	net = devices = NULL;
}
static TypeDef t_networking = {
	.name = "Networking", .module = MODULE, .size = sizeof(QObj), .nslots = S_NSLOTS, PROPS(net_props), METHODS(net_methods), .fl = TF_SINGLETON,
	.init = net_init, .destroy = net_shutdown
};

void reg_network(void) {
	TypeDef* enums[] = {&e_connectivity, &e_backend, &e_state, &e_fail, &e_devtype, &e_security, &e_mode};
	for (int i = 0; i < LEN(enums); i++) type_register(enums[i]);
	type_register(&t_networking);
	type_register(&t_wifi);
	type_register(&t_wired);
	type_register(&t_wifi_network);
	type_register(&t_settings);
}
