// Quickshell.Networking against a mock NetworkManager on a private bus.
#include "dbus.h"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)
#define NM "org.freedesktop.NetworkManager"
#define NMP "/org/freedesktop/NetworkManager"
#define AP NMP "/AccessPoint/"
#define CON NMP "/Settings/"
#define ACT NMP "/ActiveConnection/1"
#define WLAN NMP "/Devices/1"
#define ETH NMP "/Devices/2"
#define SECRET "hunter2-sEcReT"

typedef struct { const char* id; const char* ssid; const char* mgmt; uint64_t when; bool wired, gone; } Prof;
typedef struct {
	sd_bus* b;
	int calls, scans, updates, many, strength, carrier;
	unsigned dev_state, act_state;
	const char *act_con, *act_ap; // NULL: nothing active
	bool no_settings, odd, hold_aps, hold_update, refuse, wifi, silent;
	Prof prof[5];
	char id[64];
	sd_bus_message* held[256];
	int nheld;
	char log[16384];
} Mock;
static Mock* mocks[4];
static const struct { const char* ssid; int n; unsigned flags, wpa, rsn, mode; int strength; } aps[] = {
	{"Home", 4, 1, 0, 0x188, 2, 40}, {"Home", 4, 1, 0, 0x188, 2, 70}, {"Cafe", 4, 0, 0, 0, 2, 30}, {"\xff\xfe" "A", 3, 0, 0, 0, 2, 10},
	{"a\0b", 3, 0, 0, 0, 2, 11}, {"a\0c", 3, 0, 0, 0, 2, 12}, {"", 0, 0, 0, 0, 2, 13}, {"0123456789012345678901234567890123", 33, 0, 0, 0, 2, 14},
	{"WrongType", -1, 0, 0, 0, 2, 15}, {"01234567890123456789012345678901", 32, 0, 0, 0, 2, 16}, {"Peer", 4, 0, 0, 0, 1, 17}, {"Sae", 3, 1, 0, 0x488, 2, 255},
	{"Corp", 4, 1, 0, 0x288, 2, 20}, {"Old", 3, 1, 0x144, 0, 2, 21}, {"Wep", 3, 1, 0, 0, 2, 22}, {"Owe", 3, 0, 0, 0x888, 2, 23}
};

// Everything about a message's values, types included.
static void dump(sd_bus_message* m, FILE* f) {
	char t;
	const char* sig;
	while (sd_bus_message_peek_type(m, &t, &sig) > 0) {
		if (strchr("aver", t)) {
			if (t == 'v') fprintf(f, "<%s ", sig);
			else fputc(t == 'e' ? ' ' : '[', f);
			if (sd_bus_message_enter_container(m, t, sig) < 0) return;
			dump(m, f);
			sd_bus_message_exit_container(m);
			if (t != 'e') fputc(t == 'v' ? '>' : ']', f);
			continue;
		}
		union { uint8_t y; int b; int32_t i; uint32_t u; int64_t x; uint64_t t; double d; const char* s; } v = {0};
		sd_bus_message_read_basic(m, t, &v);
		if (strchr("sog", t)) fprintf(f, "%s ", v.s);
		else if (t == 'd') fprintf(f, "%g ", v.d);
		else if (t == 'y') fprintf(f, "%02x", v.y);
		else if (strchr("xt", t)) fprintf(f, "%lld ", (long long) v.x);
		else fprintf(f, "%d ", v.i);
	}
}
#define E(k, ...) sd_bus_message_append(m, "{sv}", k, __VA_ARGS__)
static void bytes(sd_bus_message* m, const char* k, const void* p, size_t n) {
	sd_bus_message_open_container(m, 'e', "sv");
	sd_bus_message_append_basic(m, 's', k);
	sd_bus_message_open_container(m, 'v', "ay");
	sd_bus_message_append_array(m, 'y', p, n);
	sd_bus_message_close_container(m);
	sd_bus_message_close_container(m);
}
static void paths(sd_bus_message* m, const char* k, const char* prefix, int n, uint64_t skip) {
	sd_bus_message_open_container(m, 'e', "sv");
	sd_bus_message_append_basic(m, 's', k);
	sd_bus_message_open_container(m, 'v', "ao");
	sd_bus_message_open_container(m, 'a', "o");
	for (int i = 0; i < n; i++) {
		char p[128];
		snprintf(p, sizeof p, "%s%d", prefix, i);
		if (i > 63 || !(skip >> i & 1)) sd_bus_message_append(m, "o", p);
	}
	for (int i = 0; i < 3; i++) sd_bus_message_close_container(m);
}
static uint64_t hidden(Mock* k, bool wired) {
	uint64_t r = 0;
	for (int i = 0; i < LEN(k->prof); i++)
		if (!k->prof[i].id || k->prof[i].gone || k->prof[i].wired != wired) r |= 1ull << i;
	return r;
}
static void props(sd_bus_message* m, Mock* k, const char* path, const char* iface) {
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (!strcmp(iface, NM)) {
		E("WirelessEnabled", "b", k->wifi), E("WirelessHardwareEnabled", "b", 1), E("ConnectivityCheckAvailable", "b", 1), E("ConnectivityCheckEnabled", "b", 0);
		E("Connectivity", "u", 4u), paths(m, "Devices", NMP "/Devices/", 5, 1);
	} else if (!strcmp(iface, NM ".Device")) {
		bool wlan = !strcmp(path, WLAN);
		if (ends_with(path, "/4")) E("DeviceType", "s", "wifi"), E("State", "s", "up"), E("Interface", "u", 7u), E("AvailableConnections", "as", 1, "x"), E("ActiveConnection", "s", "x");
		else {
			E("DeviceType", "u", wlan ? (k->odd ? 1u : 2u) : ends_with(path, "/2") ? 1u : 14u), E("State", "u", wlan ? k->dev_state : 30u), E("Interface", "s", wlan ? "wlan0" : "eth0");
			E("HwAddress", "s", "02:00:00:00:00:01"), E("Managed", "b", 1), E("Autoconnect", "b", 1), E("InterfaceFlags", "u", k->carrier ? 0x10003u : 3u);
			E("ActiveConnection", "o", wlan && k->act_con ? ACT : "/"), paths(m, "AvailableConnections", CON, LEN(k->prof), hidden(k, !wlan));
		}
	} else if (!strcmp(iface, NM ".Device.Wireless")) {
		E("Mode", "u", 2u), E("WirelessCapabilities", "u", 0x3fu), E("LastScan", "x", (int64_t) -1), paths(m, "AccessPoints", AP, k->many ? k->many : LEN(aps), 0);
	} else if (!strcmp(iface, NM ".Device.Wired")) E("Speed", "u", 1000u);
	else if (!strcmp(iface, NM ".Connection.Active")) E("State", "u", k->act_state), E("Connection", "o", k->act_con ? k->act_con : "/"), E("SpecificObject", "o", k->act_ap ? k->act_ap : "/");
	else if (!strcmp(iface, NM ".AccessPoint")) {
		int i = atoi(strrchr(path, '/') + 1);
		if (i >= LEN(aps)) bytes(m, "Ssid", &i, 4), E("Mode", "u", 2u), E("Strength", "y", 5);
		else {
			if (aps[i].n < 0) E("Ssid", "s", aps[i].ssid);
			else bytes(m, "Ssid", aps[i].ssid, aps[i].n);
			E("Flags", "u", aps[i].flags), E("WpaFlags", "u", aps[i].wpa), E("RsnFlags", "u", aps[i].rsn), E("Mode", "u", aps[i].mode);
			E("Strength", "y", i == 1 && k->strength ? k->strength : aps[i].strength), E("Frequency", "(uu)", 1, 2);
		}
	}
	sd_bus_message_close_container(m);
}
static void settings(sd_bus_message* m, Mock* k, int i) {
	Prof* p = &k->prof[i];
	#define GROUP(n) sd_bus_message_open_container(m, 'e', "sa{sv}"), sd_bus_message_append(m, "s", n), sd_bus_message_open_container(m, 'a', "{sv}")
	#define END sd_bus_message_close_container(m), sd_bus_message_close_container(m)
	sd_bus_message_open_container(m, 'a', "{sa{sv}}");
	GROUP("connection");
	E("id", "s", i || !*k->id ? p->id : k->id), E("uuid", "s", p->wired ? "uuid-w" : "uuid"), E("type", "s", p->wired ? "802-3-ethernet" : "802-11-wireless"), E("timestamp", "t", p->when);
	END;
	if (!p->wired) {
		GROUP("802-11-wireless");
		bytes(m, "ssid", p->ssid, strlen(p->ssid)), E("mode", "s", "infrastructure"), E("mtu", "u", 1400u);
		END;
	}
	if (p->mgmt) {
		GROUP("802-11-wireless-security");
		E("key-mgmt", "s", p->mgmt);
		END;
	}
	GROUP("ipv4");
	E("address-data", "aa{sv}", 1, 2, "address", "s", "10.0.0.2", "prefix", "u", 24u), E("dns", "au", 1, 16843009u), E("route-metric", "x", (int64_t) -1);
	END;
	GROUP("proxy");
	END;
	sd_bus_message_close_container(m);
}
static void reply(Mock* k, sd_bus_message* m) {
	const char *mem = sd_bus_message_get_member(m), *path = sd_bus_message_get_path(m), *iface;
	sd_bus_message* r = NULL;
	if (k->no_settings && !strcmp(mem, "GetSettings")) {
		sd_bus_error e = SD_BUS_ERROR_MAKE_CONST(NM ".Lost", "gone");
		sd_bus_reply_method_error(m, &e);
		return;
	}
	if (k->refuse && (!strcmp(mem, "Update") || !strcmp(mem, "AddAndActivateConnection"))) {
		sd_bus_error e = SD_BUS_ERROR_MAKE_CONST(NM ".Refused", "bad value: " SECRET);
		sd_bus_reply_method_error(m, &e);
		return;
	}
	sd_bus_message_new_method_return(m, &r);
	if (!strcmp(mem, "GetAll") && sd_bus_message_read(m, "s", &iface) > 0) props(r, k, path, iface);
	else if (!strcmp(mem, "GetSettings")) settings(r, k, atoi(strrchr(path, '/') + 1));
	else if (!strcmp(mem, "ActivateConnection")) sd_bus_message_append(r, "o", ACT);
	else if (!strcmp(mem, "AddAndActivateConnection")) sd_bus_message_append(r, "oo", CON "9", ACT);
	sd_bus_send(k->b, r, NULL);
	sd_bus_message_unref(r);
}
static void sig(Mock* k, const char* path, const char* iface, const char* name, const char* types, unsigned a, unsigned b, unsigned c) {
	sd_bus_message* m = NULL;
	sd_bus_message_new_signal(k->b, &m, path, iface, name);
	if (*types) sd_bus_message_append(m, types, a, b, c);
	sd_bus_send(k->b, m, NULL);
	sd_bus_message_unref(m);
}
static void changed(Mock* k, const char* path, const char* iface) {
	sd_bus_message* m = NULL;
	sd_bus_message_new_signal(k->b, &m, path, "org.freedesktop.DBus.Properties", "PropertiesChanged");
	sd_bus_message_append(m, "s", iface);
	props(m, k, path, iface);
	sd_bus_message_append(m, "as", 0);
	sd_bus_send(k->b, m, NULL);
	sd_bus_message_unref(m);
}
static int serve(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	const char *mem = sd_bus_message_get_member(m), *path = sd_bus_message_get_path(m);
	if (!sd_bus_message_is_method_call(m, NULL, NULL)) return 0;
	k->calls++;
	if (k->silent) return 1;
	bool hold = (k->hold_aps && !strncmp(path, AP, strlen(AP))) || (k->hold_update && !strcmp(mem, "Update"));
	if (!strcmp(mem, "RequestScan")) k->scans++;
	if (strcmp(mem, "GetAll") && strcmp(mem, "GetSettings") && strcmp(mem, "RequestScan")) {
		size_t l = strlen(k->log);
		FILE* f = fmemopen(k->log + l, sizeof k->log - l, "w");
		fprintf(f, "%s %s ", mem, strrchr(path, '/') + 1);
		dump(m, f);
		fputc('\n', f);
		fclose(f);
		sd_bus_message_rewind(m, true);
	}
	if (!strcmp(mem, "Update") && !k->refuse) {
		k->updates++;
		char* id = strrchr(k->log, 'U'); // the log line just written
		if (id && (id = strstr(id, " id <s "))) sscanf(id, " id <s %63[^ >]", k->id);
	}
	if (hold && k->nheld < LEN(k->held)) k->held[k->nheld++] = sd_bus_message_ref(m);
	else reply(k, m);
	if (!strcmp(mem, "Update") && !hold) sig(k, path, NM ".Settings.Connection", "Updated", "", 0, 0, 0);
	return 1;
}
static void release(Mock* k) {
	int n = k->nheld;
	k->nheld = 0;
	for (int i = 0; i < n; i++) {
		reply(k, k->held[i]);
		sd_bus_message_unref(k->held[i]);
	}
}
static void pump(double ms) {
	double t0 = now_ms();
	do {
		for (int i = 0; i < LEN(mocks); i++)
			while (mocks[i] && sd_bus_process(mocks[i]->b, NULL) > 0) {}
		loop_iterate(2);
	} while (now_ms() - t0 < ms);
}
#define UNTIL(c) do { double t_ = now_ms(); while (!(c) && now_ms() - t_ < 3000) pump(2); CHECK(c); } while (0)
static Mock* mock(const char* name, uint64_t flags) {
	Mock* k = xcalloc(1, sizeof *k);
	*k = (Mock) {.dev_state = 30, .wifi = true, .carrier = 1, .prof = {{"Home", "Home", "wpa-psk", 50}, {"Home old", "Home", "wpa-psk", 7}, {"Away", "Away", "sae", 9}, {"Cable", "", NULL, 1, .wired = true}}};
	if (sd_bus_open_user(&k->b) < 0) printf("no private bus\n"), exit(1);
	sd_bus_add_filter(k->b, NULL, serve, k);
	int i = 0;
	while (mocks[i]) i++;
	mocks[i] = k;
	if (name && sd_bus_request_name(k->b, name, flags) < 0) printf("FAIL cannot own %s\n", name), fails++;
	return k;
}
static void drop(Mock* k) {
	for (int i = 0; i < LEN(mocks); i++)
		if (mocks[i] == k) mocks[i] = NULL;
	for (int i = 0; i < k->nheld; i++) sd_bus_message_unref(k->held[i]);
	sd_bus_flush_close_unref(k->b);
	free(k);
}
static QObj* root;
static const char* js_run(const char* code) { // eval inside the QML root
	static char out[8][8192];
	static int at;
	JSValue f = obj_get(root, "run"), a = js_str(code), r = js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &a);
	char* s = js_cstr(r);
	at = (at + 1) % 8;
	snprintf(out[at], sizeof out[at], "%s", s);
	free(s);
	JS_FreeValue(js, r);
	JS_FreeValue(js, a);
	JS_FreeValue(js, f);
	return out[at];
}
static void is(int line, const char* code, const char* want) {
	const char* got = js_run(code);
	checks++;
	if (strcmp(got, want)) fails++, printf("FAIL line %d: %s is '%.400s', expected '%s'\n", line, code, got, want);
}
#define IS(c, w) is(__LINE__, c, w)
#define WAIT(c, w) do { double t_ = now_ms(); while (strcmp(js_run(c), w) && now_ms() - t_ < 3000) pump(2); IS(c, w); } while (0)
static void logged(int line, Mock* k, const char* want) { // `want` arrives in the mock's log, which is then emptied
	double t = now_ms();
	while (!strstr(k->log, want) && now_ms() - t < 3000) pump(2);
	checks++;
	if (!strstr(k->log, want)) fails++, printf("FAIL line %d: log is '%.1500s', expected '%s'\n", line, k->log, want);
	*k->log = 0;
}
#define LOGGED(k, w) logged(__LINE__, k, w)
static void active(Mock* k, const char* con, const char* ap, unsigned dev, unsigned state) {
	k->act_con = con, k->act_ap = ap, k->dev_state = dev, k->act_state = state;
	changed(k, WLAN, NM ".Device");
	if (con) changed(k, ACT, NM ".Connection.Active");
}
static void break_down(Mock* k, unsigned reason) { // as NetworkManager does it: the device first, all in one burst
	sig(k, WLAN, NM ".Device", "StateChanged", "uuu", 120, 60, reason);
	sig(k, WLAN, NM ".Device", "StateChanged", "uuu", 30, 120, 0);
	active(k, NULL, NULL, 30, 4);
	sig(k, ACT, NM ".Connection.Active", "StateChanged", "uu", 4, 3, 0);
}

int main(int argc, char** argv) {
	// Never the user's buses: always inside a bus of our own.
	if (!getenv("QS_PRIVATE_BUS")) {
		const char *a = getenv("DBUS_SESSION_BUS_ADDRESS"), *b = getenv("DBUS_SYSTEM_BUS_ADDRESS");
		setenv("QS_OUTER_SESSION", a ? a : "", 1);
		setenv("QS_OUTER_SYSTEM", b ? b : "", 1);
		unsetenv("DBUS_SESSION_BUS_ADDRESS");
		unsetenv("DBUS_SYSTEM_BUS_ADDRESS");
		setenv("QS_PRIVATE_BUS", "1", 1);
		execlp("dbus-run-session", "dbus-run-session", "--", argv[0], (char*) NULL);
		return perror("dbus-run-session"), 1;
	}
	const char *bus = getenv("DBUS_SESSION_BUS_ADDRESS"), *o1 = getenv("QS_OUTER_SESSION"), *o2 = getenv("QS_OUTER_SYSTEM");
	if (!bus || !*bus || !o1 || !o2 || !strcmp(bus, o1) || !strcmp(bus, o2) || strstr(bus, "/run/dbus/") || strstr(bus, "/run/user/")) return printf("FAIL no private bus\n"), 1;
	setenv("DBUS_SYSTEM_BUS_ADDRESS", bus, 1);
	char* said = NULL;
	size_t nsaid = 0;
	log_out = open_memstream(&said, &nsaid);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_network();

	// nothing is running yet
	root = host_load("tests/qml/Network.qml");
	pump(100);
	IS("[count,Networking.backend,Networking.wifiEnabled,Networking.connectivity].join()", "0,0,false,0");
	js_run("Networking.wifiEnabled = true; Networking.checkConnectivity()");
	IS("Networking.wifiEnabled", "false");
	IS("[0,1,2,3,4,9].map(x => NetworkConnectivity.toString(x)).join()", "Unknown,Not connected to a network,Connection intercepted by a captive portal,Partial internet connectivity,Full internet connectivity,Unknown");
	IS("[0,1,2,3,4,5,6,7,8,9,10,11].map(x => WifiSecurityType.toString(x)).join()", "WPA3 Suite B 192-bit,WPA3,WPA2 Enterprise,WPA2,WPA Enterprise,WPA,WEP,Dynamic WEP,LEAP,OWE,Open,Unknown");
	IS("[NetworkBackendType.toString(1),ConnectionState.toString(3),DeviceType.toString(2),WifiDeviceMode.toString(0),ConnectionFailReason.toString(5)].join()", "NetworkManager,Disconnecting,Wired,Ad-Hoc,Wi-Fi network could not be found");
	IS("[WifiSecurityType.Open,ConnectionState.Disconnected,DeviceType.Wifi,WifiDeviceMode.Unknown,NetworkConnectivity.Full].join()", "10,4,1,4,4");

	// NetworkManager appears
	Mock* k = mock(NM, SD_BUS_NAME_ALLOW_REPLACEMENT);
	UNTIL(host_int(root, "count") == 2);
	IS("[Networking.backend,Networking.wifiEnabled,Networking.wifiHardwareEnabled,Networking.canCheckConnectivity,Networking.connectivityCheckEnabled,Networking.connectivity].join()", "1,true,true,true,false,4");
	js_run("w = dev('wlan0'); e = dev('eth0')");
	IS("[w.type,w.address,w.state,w.connected,w.mode,w.nmManaged,w.autoconnect,w.scannerEnabled].join()", "1,02:00:00:00:00:01,4,false,1,true,true,false");
	WAIT("[e.type,e.linkSpeed,e.hasLink,e.network.name,e.network.known,e.network.nmSettings.length,e.networks.values.length].join()", "2,1000,true,eth0,true,1,1");
	k->carrier = 0;
	changed(k, ETH, NM ".Device");
	WAIT("[e.hasLink,e.network,e.networks.values.length].join()", "false,,0");
	js_run("Networking.wifiEnabled = false; w.autoconnect = false; w.nmManaged = false; Networking.checkConnectivity()");
	LOGGED(k, "Set NetworkManager " NM " WirelessEnabled <b 0 >\nSet 1 " NM ".Device Autoconnect <b 0 >\nSet 1 " NM ".Device Managed <b 0 >\n");
	IS("Networking.wifiEnabled && w.autoconnect", "true");

	// networks: known ones only, all of them while scanning
	WAIT("names()", "Away,Home");
	IS("(h = net('Home')).nmSettings.map(s => s.id).join() + [h.signalStrength,h.security,h.known,h.state,h.connected,h.stateChanging,h.device === w].join()", "Home,Home old0.7,3,true,4,false,false,true");
	IS("[net('Away').security,net('Away').signalStrength].join()", "1,0");
	CHECK(k->scans == 0);
	js_run("w.scannerEnabled = true");
	WAIT("nets('wlan0').length", "12");
	UNTIL(k->scans == 1);
	double scan0 = now_ms();
	IS("names()", "01234567890123456789012345678901,Away,Cafe,Corp,Home,Old,Owe,Sae,Wep,a\xef\xbf\xbd" "b,a\xef\xbf\xbd" "c,\xef\xbf\xbd\xef\xbf\xbd" "A");
	IS("['Cafe','Corp','Old','Owe','Sae','Wep'].map(n => WifiSecurityType.toString(net(n).security)).join()", "Open,WPA2 Enterprise,WPA,OWE,WPA3,WEP");
	IS("[net('Sae').signalStrength,net('Cafe').known,net('Cafe').nmSettings.length].join()", "1,false,0");
	k->strength = 90;
	changed(k, AP "1", NM ".AccessPoint");
	WAIT("h.signalStrength", "0.9");

	// connecting
	js_run("net('Cafe').connect()");
	LOGGED(k, "AddAndActivateConnection NetworkManager []" WLAN " " AP "2 \n");
	js_run("h.connect()");
	LOGGED(k, "ActivateConnection NetworkManager " CON "0 " WLAN " / \n");
	active(k, CON "0", AP "0", 50, 1);
	WAIT("[h.state,h.stateChanging,w.state,h.signalStrength].join()", "1,true,1,0.4");
	js_run("h.disconnect()"); // upstream refuses until connected
	active(k, CON "0", AP "0", 100, 2);
	WAIT("[h.state,h.connected,w.connected,net('Cafe').connected].join()", "2,true,true,false");
	js_run("h.connect(); h.connectWithPsk('12345678')"); // refused: connected
	js_run("h.disconnect()");
	LOGGED(k, "Disconnect 1 \n");
	active(k, NULL, NULL, 30, 4);
	WAIT("[h.state,w.state].join()", "4,4");
	js_run("w.disconnect()");
	LOGGED(k, "Disconnect 1 \n");
	js_run("h.connectWithSettings(h.nmSettings[1])");
	LOGGED(k, "ActivateConnection NetworkManager " CON "1 " WLAN " / \n");
	js_run("h.connectWithSettings(net('Away').nmSettings[0]); h.connectWithSettings(null)");
	pump(50);
	CHECK(!*k->log);

	// failures
	js_run("hear(h); hear(net('Sae'))");
	static const unsigned why[] = {7, 8, 10, 11, 53, 1};
	for (int i = 0; i < LEN(why); i++) {
		active(k, CON "0", AP "1", 60, 1);
		WAIT("h.state", "1");
		break_down(k, why[i]);
		WAIT("h.state", "4");
	}
	IS("failed.join('|')", "Home:Secrets were required but not provided|Home:Wi-Fi supplicant disconnected|Home:Wi-Fi supplicant failed|Home:Wi-Fi connection took too long to authenticate|Home:Wi-Fi network could not be found");
	js_run("failed = []");

	// secrets
	js_run("key = '" SECRET "'; net('Sae').connectWithPsk(key)");
	LOGGED(k, "AddAndActivateConnection NetworkManager [ 802-11-wireless-security [ psk <s " SECRET " >]]" WLAN " " AP "11 \n");
	pump(20);
	break_down(k, 7); // before the device ever showed the connection
	WAIT("failed.join('|')", "Sae:Secrets were required but not provided");
	js_run("net('Sae').connectWithPsk(wide = 'p\\u00e4ss\\u20ac-word')");
	LOGGED(k, "p\xc3\xa4ss\xe2\x82\xac-word");
	IS("key + wide", SECRET "p\xc3\xa4ss\xe2\x82\xac-word");
	js_run("h.connectWithPsk(key)");
	LOGGED(k, " 802-11-wireless-security [ key-mgmt <s wpa-psk > psk <s " SECRET " >]");
	pump(100);
	CHECK(k->updates == 1);
	js_run("h.connectWithPsk(key)");
	LOGGED(k, "ActivateConnection NetworkManager " CON "0 " WLAN " / \n");
	pump(50);
	*k->log = 0;
	k->refuse = true;
	js_run("h.connectWithPsk(key); net('Sae').connectWithPsk(key)");
	LOGGED(k, "Update");
	pump(100);
	CHECK(!strstr(k->log, "ActivateConnection NetworkManager " CON));
	k->refuse = false;
	*k->log = 0;
	IS("net('Sae').connectWithPsk('a\\0b')", "THROW connectWithPsk: the key is not valid text");
	IS("net('Sae').connectWithPsk('\\ud800')", "THROW connectWithPsk: the key is not valid text");
	IS("net('Sae').connectWithPsk(5)", "THROW connectWithPsk: the key is not valid text");
	js_run("net('Cafe').connectWithPsk(key)"); // open: refused
	pump(50);
	CHECK(!*k->log);
	fflush(log_out);
	CHECK(strstr(said, NM ".Refused") != NULL);
	CHECK(!strstr(said, SECRET));

	// settings
	js_run("s = h.nmSettings[0]; r = s.read()");
	IS("[s.id,s.uuid,r['802-11-wireless'].ssid,r['802-11-wireless'].mtu,r.ipv4['address-data'][0].address,r.ipv4.dns[0],Object.keys(r).length].join()", "Home,uuid,Home,1400,10.0.0.2,16843009,5");
	js_run("s.write(r)"); // unchanged: the same types go back
	LOGGED(k, "[ connection [ id <s Home > uuid <s uuid > type <s 802-11-wireless > timestamp <t 50 >] 802-11-wireless [ ssid <ay [486f6d65]> mode <s infrastructure > mtu <u 1400 >]"
		" 802-11-wireless-security [ key-mgmt <s wpa-psk >] ipv4 [ address-data <aa{sv} [[ address <s 10.0.0.2 > prefix <u 24 >]]> dns <au [16843009 ]> route-metric <x -1 >] proxy []]");
	k->hold_update = true;
	js_run("s.write({connection: {id: 'One', autoconnect: false, uuid: 5}, '802-11-wireless-security': {'key-mgmt': null}, ipv4: {dns: 'x', 'dns-search': ['a.b']},"
		"ipv6: {method: 'auto', dns: ['x'], addresses: [['ab', 64, 'c'], [1]], 'ip6-privacy': 2}, junk: 4, empty: {}})");
	js_run("s.write({connection: {zone: 'two'}})");
	UNTIL(k->nheld == 1);
	pump(50);
	CHECK(k->nheld == 1); // the second waits
	LOGGED(k, "[ connection [ id <s One > uuid <i 5 > type <s 802-11-wireless > timestamp <t 50 > autoconnect <b 0 >] 802-11-wireless [ ssid <ay [486f6d65]> mode <s infrastructure > mtu <u 1400 >]"
		" ipv4 [ address-data <aa{sv} [[ address <s 10.0.0.2 > prefix <u 24 >]]> dns <au [16843009 ]> route-metric <x -1 > dns-search <as [a.b ]>] proxy []"
		" ipv6 [ method <s auto > dns <aay [[78]]> addresses <a(ayuay) [[[6162]64 [63]]]> ip6-privacy <i 2 >]]");
	k->hold_update = false;
	release(k);
	LOGGED(k, "[ connection [ id <s One > uuid <s uuid > type <s 802-11-wireless > timestamp <t 50 > zone <s two >]"); // on top of the first
	WAIT("s.id", "One");
	pump(150);
	int sent = k->updates; // what waits behind a write is dropped when the settings cannot be read again
	k->no_settings = true, *k->log = 0;
	js_run("s.write({connection: {zone: 'a'}}); s.write({connection: {zone: 'b'}})");
	UNTIL(k->updates == sent + 1);
	pump(100);
	k->no_settings = false;
	js_run("s.write({connection: {zone: 'c'}})");
	UNTIL(k->updates >= sent + 2);
	pump(50);
	CHECK(k->updates == sent + 2 && strstr(k->log, "zone <s c >") && !strstr(k->log, "zone <s b >"));
	*k->log = 0;
	IS("s.write(4)", "THROW write: expected an object of settings groups");
	js_run("s.write({connection: {id: '\\ud800'}}); s.write({connection: {id: 'a\\0b'}})"); // would get us thrown off the bus
	js_run("s.clearSecrets()");
	LOGGED(k, "ClearSecrets 0 \n");
	js_run("s.forget()");
	LOGGED(k, "Delete 0 \n");
	js_run("h.forget()");
	LOGGED(k, "Delete 0 \nDelete 1 \n");
	k->prof[0].gone = k->prof[1].gone = true;
	changed(k, WLAN, NM ".Device");
	WAIT("[h.known,h.nmSettings.length,h.security].join()", "false,0,3");
	js_run("s.write({connection: {id: 'x'}}); s.forget(); s.read()");
	pump(50);
	CHECK(!*k->log);

	// someone else on the bus says the same things
	Mock* spy = mock(NULL, 0);
	spy->strength = 1;
	active(k, CON "2", NULL, 60, 1);
	WAIT("net('Away').state", "1");
	js_run("failed = []; hear(net('Away'))");
	changed(spy, AP "1", NM ".AccessPoint");
	spy->act_con = CON "2", spy->act_state = 2, spy->dev_state = 100;
	changed(spy, WLAN, NM ".Device");
	changed(spy, ACT, NM ".Connection.Active");
	sig(spy, WLAN, NM ".Device", "StateChanged", "uuu", 120, 60, 7);
	sig(spy, ACT, NM ".Connection.Active", "StateChanged", "uu", 4, 3, 0);
	pump(200);
	IS("[h.signalStrength,net('Away').state,w.state,failed.length].join()", "0.9,1,1,0");
	drop(spy);
	active(k, NULL, NULL, 30, 4);

	// the scanner's rhythm, then silence
	while (now_ms() - scan0 < 9800) pump(20);
	CHECK(k->scans == 1);
	while (now_ms() - scan0 < 10600) pump(20);
	CHECK(k->scans == 2);
	js_run("w.scannerEnabled = false");
	WAIT("names()", "Away");
	pump(50);
	int before = k->calls;
	pump(11000);
	CHECK(k->calls == before);

	// a crowd of access points is read a few at a time
	js_run("w.scannerEnabled = true");
	k->hold_aps = true, k->many = 200;
	changed(k, WLAN, NM ".Device.Wireless");
	UNTIL(k->nheld == 32);
	pump(50);
	CHECK(k->nheld == 32);
	k->hold_aps = false;
	release(k);
	WAIT("nets('wlan0').length", "196");
	k->many = 0;
	changed(k, WLAN, NM ".Device.Wireless");
	WAIT("nets('wlan0').length", "12");

	// taken over by another instance without a gap, with a call in flight
	js_run("old = w; k = net('Away'); was = Networking.devices");
	k->silent = true;
	js_run("net('Away').connectWithPsk(key)");
	Mock* k2 = mock(NM, SD_BUS_NAME_REPLACE_EXISTING);
	WAIT("count + ',' + (dev('wlan0') !== old)", "2,true");
	WAIT("names()", "Away,Home");
	k->silent = false, k->wifi = false;
	changed(k, NMP, NM); // the previous owner has no say any more
	pump(100);
	IS("Networking.wifiEnabled", "true");
	drop(k);
	js_run("old && old.disconnect && old.disconnect()");
	pump(50);
	CHECK(!*k2->log);

	// gone, then back
	k2->silent = true;
	js_run("dev('wlan0').scannerEnabled = true; net('Home').connect()");
	drop(k2);
	WAIT("[count,Networking.backend,Networking.wifiEnabled,Networking.connectivity,Networking.devices === was].join()", "0,0,false,0,true");
	k = mock(NM, 0);
	WAIT("[count,Networking.backend,Networking.wifiEnabled].join()", "2,1,true");
	WAIT("names()", "Away,Home");
	js_run("net('Home').connect()");
	LOGGED(k, "ActivateConnection NetworkManager " CON "0 " WLAN " / \n");

	k->odd = true; // the kind of a device never changes
	changed(k, WLAN, NM ".Device"), pump(50);
	IS("String(dev('wlan0').type === DeviceType.Wifi)", "true");
	k->odd = false;
	IS("dev('wlan0').destroy()", "THROW Invalid attempt to destroy() an indestructible object");

	fflush(log_out);
	CHECK(!strstr(said, SECRET));
	if (getenv("SAID")) fputs(said, stdout);
	drop(k);
	obj_destroy(root);
	engine_shutdown();
	fclose(log_out);
	log_out = NULL;
	free(said);
	printf("network: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
