// Quickshell.Bluetooth against a mock org.bluez on a bus of our own.
#include "host.h"
#include "dbus.h"

__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

#define A "org.bluez.Adapter1"
#define D "org.bluez.Device1"
#define B "org.bluez.Battery1"
#define H0 "/org/bluez/hci0"
#define D1 H0 "/dev_1"
typedef struct { const char *path, *iface, *key; char t; const char* v; } P; // consecutive entries form objects
static P table[64];
static int ntable, sets, calls_, fails;
static sd_bus* k;
static char journal[4096];
static const char* refuse; // member or property to answer with an error
static bool hold;          // leave method calls unanswered
static sd_bus_message* held;
static QObj* root;
static char big[200001];

static void variant(sd_bus_message* m, char t, const char* v) {
	char sig[2] = {t, 0};
	sd_bus_message_open_container(m, 'v', sig);
	if (t == 'b') sd_bus_message_append(m, "b", atoi(v));
	else if (t == 'u') sd_bus_message_append(m, "u", (uint32_t) strtoul(v, NULL, 10));
	else if (t == 'y') sd_bus_message_append(m, "y", atoi(v));
	else sd_bus_message_append(m, sig, v);
	sd_bus_message_close_container(m);
}
static P* get(const char* path, const char* key) {
	for (int i = 0; i < ntable; i++)
		if (!strcmp(table[i].path, path) && !strcmp(table[i].key, key)) return &table[i];
	return NULL;
}
static int ifaces(sd_bus_message* m, int i) { // a{sa{sv}} of the object at i; returns the next object
	const char* path = table[i].path;
	sd_bus_message_open_container(m, 'a', "{sa{sv}}");
	while (i < ntable && !strcmp(table[i].path, path)) {
		const char* f = table[i].iface;
		sd_bus_message_open_container(m, 'e', "sa{sv}");
		sd_bus_message_append(m, "s", f);
		sd_bus_message_open_container(m, 'a', "{sv}");
		for (; i < ntable && !strcmp(table[i].path, path) && !strcmp(table[i].iface, f); i++) {
			if (!*table[i].key) continue;
			sd_bus_message_open_container(m, 'e', "sv");
			sd_bus_message_append(m, "s", table[i].key);
			variant(m, table[i].t, table[i].v);
			sd_bus_message_close_container(m);
		}
		sd_bus_message_close_container(m);
		sd_bus_message_close_container(m);
	}
	sd_bus_message_close_container(m);
	return i;
}
static const char* only_to; // unicast, which no match rule at the daemon can filter
static void changed_on(sd_bus* b, const char* path, const char* iface, const char* key, char t, const char* v) { // t 0: invalidated
	sd_bus_message* m;
	sd_bus_message_new_signal(b, &m, path, "org.freedesktop.DBus.Properties", "PropertiesChanged");
	sd_bus_message_append(m, "s", iface);
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (t) {
		sd_bus_message_open_container(m, 'e', "sv");
		sd_bus_message_append(m, "s", key);
		variant(m, t, v);
		sd_bus_message_close_container(m);
	}
	sd_bus_message_close_container(m);
	if (t) sd_bus_message_append(m, "as", 0);
	else sd_bus_message_append(m, "as", 1, key);
	sd_bus_send_to(b, m, only_to, NULL);
	sd_bus_message_unref(m);
}
static void change(const char* path, const char* key, char t, const char* v) {
	P* p = get(path, key);
	p->v = v;
	changed_on(k, path, p->iface, key, t, v);
}
static void added(const char* path) {
	sd_bus_message* m;
	int i = 0;
	while (strcmp(table[i].path, path)) i++;
	sd_bus_message_new_signal(k, &m, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded");
	sd_bus_message_append(m, "o", path);
	ifaces(m, i);
	sd_bus_send(k, m, NULL);
	sd_bus_message_unref(m);
}
static void removed(const char* path, const char* iface) {
	sd_bus_emit_signal(k, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", "oas", path, 1, iface);
}
static int serve(sd_bus_message* m, void* ud, sd_bus_error* e) {
	const char *mem = sd_bus_message_get_member(m), *path = sd_bus_message_get_path(m), *f, *key;
	uint8_t type;
	if (sd_bus_message_get_type(m, &type) < 0 || type != SD_BUS_MESSAGE_METHOD_CALL) return 0;
	calls_++;
	if (!strcmp(mem, "GetManagedObjects")) {
		sd_bus_message* r;
		sd_bus_message_new_method_return(m, &r);
		sd_bus_message_open_container(r, 'a', "{oa{sa{sv}}}");
		for (int i = 0; i < ntable;) {
			sd_bus_message_open_container(r, 'e', "oa{sa{sv}}");
			sd_bus_message_append(r, "o", table[i].path);
			i = ifaces(r, i);
			sd_bus_message_close_container(r);
		}
		sd_bus_message_close_container(r);
		sd_bus_send(k, r, NULL);
		sd_bus_message_unref(r);
	} else if (!strcmp(mem, "Get")) {
		sd_bus_message_read(m, "ss", &f, &key);
		P* p = get(path, key);
		if (!p) return sd_bus_reply_method_errorf(m, "org.bluez.Error.No", "no such property"), 1;
		sd_bus_message* r;
		sd_bus_message_new_method_return(m, &r);
		variant(r, p->t, p->v);
		sd_bus_send(k, r, NULL);
		sd_bus_message_unref(r);
	} else if (!strcmp(mem, "Set")) {
		static char store[16][64];
		static int next;
		char t, *s = store[next++ % 16];
		const char *sig, *str;
		uint32_t u;
		sets++;
		sd_bus_message_read(m, "ss", &f, &key);
		sd_bus_message_peek_type(m, &t, &sig);
		sd_bus_message_enter_container(m, 'v', sig);
		if (*sig == 's') sd_bus_message_read(m, "s", &str), snprintf(s, 64, "%s", str);
		else sd_bus_message_read_basic(m, *sig, &u), snprintf(s, 64, "%u", u);
		snprintf(journal + strlen(journal), sizeof journal - strlen(journal), "%s=%s%s ", key, sig, s);
		if (hold) sd_bus_message_unref(held), held = sd_bus_message_ref(m);
		else if (refuse && !strcmp(refuse, key)) sd_bus_reply_method_errorf(m, "org.bluez.Error.Failed", "refused");
		else {
			if (*s) change(path, key, *sig, s); // an empty alias means "no change", without a word
			sd_bus_reply_method_return(m, "");
		}
	} else {
		const char* arg = "";
		sd_bus_message_read(m, "o", &arg);
		snprintf(journal + strlen(journal), sizeof journal - strlen(journal), "%s(%s) ", mem, arg);
		if (hold) sd_bus_message_unref(held), held = sd_bus_message_ref(m);
		else if (refuse && !strcmp(refuse, mem)) sd_bus_reply_method_errorf(m, "org.bluez.Error.Failed", "refused");
		else {
			if (!strcmp(mem, "Connect")) change(path, "Connected", 'b', "1");
			if (!strcmp(mem, "Disconnect")) change(path, "Connected", 'b', "0");
			if (!strcmp(mem, "Pair")) change(path, "Paired", 'b', "1");
			if (strstr(mem, "Discovery")) change(path, "Discovering", 'b', mem[2] == 'a' ? "1" : "0");
			if (!strcmp(mem, "RemoveDevice")) removed(arg, D);
			sd_bus_reply_method_return(m, "");
		}
	}
	return 1;
}
static void pump(double ms) {
	for (double t0 = now_ms(); now_ms() - t0 < ms;) {
		while (k && sd_bus_process(k, NULL) > 0) {}
		loop_iterate(1);
	}
}
static void start(void) {
	if (sd_bus_open_user(&k) < 0) printf("no private bus\n"), exit(1);
	sd_bus_add_filter(k, NULL, serve, NULL);
	if (sd_bus_request_name(k, "org.bluez", 0) < 0) printf("no name\n"), exit(1);
}
static void crash(void) {
	held = sd_bus_message_unref(held);
	sd_bus_close(k);
	k = sd_bus_unref(k);
}
static const char* run(const char* code) {
	static char buf[8192];
	JSValue f = obj_get(root, "run"), c = js_str(code), r = js_callv(f, JS_UNDEFINED, 1, &c);
	char* s = js_cstr(r);
	snprintf(buf, sizeof buf, "%s", s);
	free(s);
	JS_FreeValue(js, r), JS_FreeValue(js, c), JS_FreeValue(js, f);
	return buf;
}
static int checks;
static void is(int line, const char* code, const char* want) { // waits for it
	const char* got = "";
	checks++;
	for (double t0 = now_ms(); now_ms() - t0 < 1500; pump(5))
		if (!strcmp(got = run(code), want)) return;
	printf("FAIL line %d: %s\n  got  %.300s\n  want %.300s\n", line, code, got, want);
	fails++;
}
#define IS(c, w) is(__LINE__, c, w)
#define CHECK(c) do { checks++; if (!(c)) printf("FAIL line %d: %s\n", __LINE__, #c), fails++; } while (0)
static void journal_is(int line, const char* want) {
	pump(40);
	checks++;
	if (strcmp(journal, want)) printf("FAIL line %d: journal \"%s\", want \"%s\"\n", line, journal, want), fails++;
	*journal = 0;
}
#define JOURNAL(w) journal_is(__LINE__, w)

static const P full[] = {
	{D1, B, "Percentage", 'y', "85"}, // battery before the device, device before its adapter
	{D1, D, "Address", 's', "00:11"}, {D1, D, "Name", 's', "Remote"}, {D1, D, "Alias", 's', "Buds"}, {D1, D, "Icon", 's', "audio-headset"},
	{D1, D, "Adapter", 'o', H0}, {D1, D, "Connected", 'b', "0"}, {D1, D, "Paired", 'b', "0"}, {D1, D, "Bonded", 'b', "1"},
	{D1, D, "Trusted", 'b', "0"}, {D1, D, "Blocked", 'b', "0"}, {D1, D, "WakeAllowed", 'b', "0"},
	{H0, "org.bluez.Media1", "", 0, ""},
	{H0, A, "Alias", 's', "host"}, {H0, A, "Powered", 'b', "1"}, {H0, A, "PowerState", 's', "on"}, {H0, A, "Discoverable", 'b', "0"},
	{H0, A, "DiscoverableTimeout", 'u', "4294967295"}, {H0, A, "Discovering", 'b', "0"}, {H0, A, "Pairable", 'b', "1"}, {H0, A, "PairableTimeout", 'u', "0"}
};
static const P second[] = {
	{"/org/bluez/hci1", A, "Alias", 's', "other"},
	{"/org/bluez/hci1/dev_2", D, "Adapter", 'o', "/org/bluez/hci1"}, {"/org/bluez/hci1/dev_2", D, "Alias", 's', "Mouse"}, {"/org/bluez/hci1/dev_2", D, "Connected", 'b', "0"}
};
static void load(const P* p, int n) { memcpy(table, p, sizeof(P) * (size_t) n), ntable = n; }

int main(int argc, char** argv) {
	// Never the user's buses: always inside a bus of our own, whose address must differ from what we were given.
	if (argc < 3 || strcmp(argv[1], "--private")) {
		const char* old = getenv("DBUS_SESSION_BUS_ADDRESS");
		char* keep = xstrdup(old && *old ? old : "none");
		unsetenv("DBUS_SESSION_BUS_ADDRESS"), unsetenv("DBUS_SYSTEM_BUS_ADDRESS");
		execlp("dbus-run-session", "dbus-run-session", "--", argv[0], "--private", keep, (char*) NULL);
		return perror("dbus-run-session"), 1;
	}
	const char* addr = getenv("DBUS_SESSION_BUS_ADDRESS");
	if (!addr || !*addr || !strcmp(addr, argv[2])) return printf("no private bus\n"), 1;
	setenv("DBUS_SYSTEM_BUS_ADDRESS", addr, 1);
	memset(big, 'z', sizeof big - 1);
	(void) host_print_results, (void) host_run, (void) host_int;
	loop_init();
	engine_init();
	reg_qtcore();
	reg_bluetooth();
	root = host_load("tests/qml/Bluetooth.qml");
	pump(60); // BlueZ is not there
	IS("[adapters,devices,a,d,shown].join()", "0,0,,,none");
	IS("names", "Disabled,Enabled,Enabling,Disabling,Blocked,Unknown;Disconnected,Connected,Disconnecting,Connecting,Unknown;4,3");

	load(full, LEN(full)); // appears
	start();
	IS("[adapters,devices,mine,a.name,a.enabled,a.state,a.discoverable,a.discoverableTimeout,a.discovering,a.pairable,a.pairableTimeout,a.adapterId,a.dbusPath].join()",
		"1,1,1,host,true,1,false,4294967295,false,true,0,hci0," H0);
	IS("[d.address,d.name,d.deviceName,d.icon,d.state,d.connected,d.paired,d.bonded,d.pairing,d.trusted,d.blocked,d.wakeAllowed,d.batteryAvailable,d.battery,d.adapter===a,d.dbusPath].join()",
		"00:11,Buds,Remote,audio-headset,0,false,false,true,false,false,false,false,true,0.85,true," D1);

	// changes from BlueZ arrive and are never written back
	change(D1, "Alias", 's', "Pods"), change(D1, "Trusted", 'b', "1"), change(H0, "Discoverable", 'b', "1"), change(H0, "PairableTimeout", 'u', "7"), change(H0, "Powered", 'b', "0");
	IS("[d.name,d.trusted,a.discoverable,a.pairableTimeout,a.enabled,shown].join()", "Pods,true,true,7,false,Pods/false");
	CHECK(sets == 0);
	get(D1, "Alias")->v = "Fresh";
	changed_on(k, D1, D, "Alias", 0, NULL); // invalidated: asked for
	IS("d.name", "Fresh");
	sd_bus* forger;
	sd_bus_open_user(&forger);
	sd_bus_get_unique_name(bus_system(), &only_to);
	changed_on(forger, D1, D, "Alias", 's', "Forged");
	only_to = NULL;
	sd_bus_flush(forger);
	pump(60);
	CHECK(!strcmp(run("d.name"), "Fresh"));
	sd_bus_flush_close_unref(forger);

	// writes
	run("a.enabled = true; a.discoverable = false; a.discoverableTimeout = 30; a.pairable = false; a.pairableTimeout = 4000000000; d.name = 'Mine'; d.trusted = false; d.blocked = true; d.wakeAllowed = true; d.blocked = true");
	JOURNAL("Powered=b1 Discoverable=b0 DiscoverableTimeout=u30 Pairable=b0 PairableTimeout=u4000000000 Alias=sMine Trusted=b0 Blocked=b1 WakeAllowed=b1 ");
	IS("[a.enabled,a.discoverable,a.discoverableTimeout,a.pairable,a.pairableTimeout,d.name,d.trusted,d.blocked,d.wakeAllowed].join()", "true,false,30,false,4000000000,Mine,false,true,true");
	run("a.pairableTimeout = -1; a.pairableTimeout = NaN");
	JOURNAL("");
	run("d.name = 'x\\ud800y'"); // a lone surrogate would get us thrown off the bus
	JOURNAL("Alias=sx\xef\xbf\xbdy ");
	run("d.name = ''"); // accepted, but not what the device is called from now on
	JOURNAL("Alias=s ");
	IS("d.name", "x\xef\xbf\xbdy");
	static const char* const bad[][4] = {{"Powered", "a.enabled", "false", "true"}, {"Discoverable", "a.discoverable", "true", "false"}, {"DiscoverableTimeout", "a.discoverableTimeout", "99", "30"},
		{"Pairable", "a.pairable", "true", "false"}, {"PairableTimeout", "a.pairableTimeout", "5", "4000000000"}, {"Alias", "d.name", "'No'", "x\xef\xbf\xbdy"},
		{"Trusted", "d.trusted", "true", "false"}, {"Blocked", "d.blocked", "false", "true"}, {"WakeAllowed", "d.wakeAllowed", "false", "true"}};
	for (int i = 0; i < LEN(bad); i++) {
		char code[200];
		refuse = bad[i][0];
		snprintf(code, sizeof code, "%s = %s; String(%s) == String(%s)", bad[i][1], bad[i][2], bad[i][1], bad[i][2]);
		CHECK(!strcmp(run(code), "true")); // shown at once
		IS(bad[i][1], bad[i][3]);          // and taken back
	}
	refuse = NULL, *journal = 0;
	change(H0, "PowerState", 's', "off-blocked"), change(H0, "Powered", 'b', "0");
	IS("[a.state,a.enabled].join()", "4,false");
	run("a.enabled = true");
	JOURNAL("");
	IS("a.enabled", "false");

	// discovery, connecting, pairing
	run("a.discovering = false; a.discovering = true");
	CHECK(!strcmp(run("a.discovering"), "false"));
	IS("a.discovering", "true");
	run("a.discovering = false");
	IS("a.discovering", "false");
	JOURNAL("StartDiscovery() StopDiscovery() ");
	run("d.stateChanged.connect(() => trace.push('s' + d.state + d.connected)); d.connectedChanged.connect(() => trace.push('c' + d.state)); d.connect(); d.connect()");
	IS("trace.join()", "s3false,s1true,c1");
	run("d.connected = false");
	IS("[d.state,d.connected].join()", "0,false");
	JOURNAL("Connect() Disconnect() ");
	refuse = "Connect";
	run("d.connected = true");
	CHECK(!strcmp(run("d.state"), "3"));
	IS("d.state", "0");
	refuse = "Pair";
	run("d.pair()");
	CHECK(!strcmp(run("d.pairing"), "true"));
	IS("d.pairing", "false");
	refuse = NULL, hold = true, *journal = 0;
	run("d.cancelPair(); d.pair(); d.pair()");
	JOURNAL("Pair() ");
	hold = false;
	run("d.cancelPair()");
	IS("d.pairing", "false");
	JOURNAL("CancelPairing() ");
	sd_bus_reply_method_errorf(held, "org.bluez.Error.AuthenticationCanceled", "cancelled");
	held = sd_bus_message_unref(held);
	run("d.pair()");
	IS("[d.paired,d.pairing].join()", "true,false");

	// battery
	removed(D1, B);
	IS("[d.batteryAvailable,d.battery,devices].join()", "false,0,1");
	changed_on(k, D1, B, "Percentage", 'y', "50");
	pump(40);
	IS("d.battery", "0");
	added(D1);
	IS("[d.batteryAvailable,d.battery].join()", "true,0.85");
	changed_on(k, D1, B, "Percentage", 'y', "255");
	IS("d.battery", "1");

	// nonsense
	const char* was = "[d.name,d.connected,d.battery,a.pairableTimeout,a.state,d.adapter===a].join()";
	char* before = xstrdup(run(was));
	changed_on(k, D1, D, "Alias", 'u', "5"), changed_on(k, D1, D, "Connected", 's', "yes"), changed_on(k, D1, B, "Percentage", 's', "9");
	changed_on(k, D1, D, "Adapter", 's', "x"), changed_on(k, H0, A, "PairableTimeout", 'b', "1"), changed_on(k, H0, A, "PowerState", 's', "melting");
	pump(60);
	IS(was, before);
	free(before);
	changed_on(k, D1, D, "Alias", 's', big);
	IS("d.name.length", "4096");
	memcpy(big + 4095, "\xc3\xa9", 2); // the limit falls inside a character
	changed_on(k, D1, D, "Alias", 's', big);
	IS("d.name.length + ',' + d.name.endsWith('z')", "4095,true");
	table[ntable++] = (P) {"/org/bluez/hci0/dev_9", D, "", 0, ""}; // a device that says nothing
	added("/org/bluez/hci0/dev_9");
	IS("(() => { const e = bt.devices.values[1]; return e && [e.name,e.adapter,e.state,e.battery,mine].join() })()", ",,0,0,1");
	run("bt.devices.values[1].forget()");
	changed_on(k, "/org/bluez/hci0/dev_9", D, "Adapter", 'o', H0);
	IS("mine", "2");

	// idle: nothing is asked and nothing wakes us
	pump(60);
	int c0 = calls_;
	double t0 = now_ms();
	loop_iterate(300); // returns early if anything happens
	CHECK(now_ms() - t0 > 280);
	pump(100);
	CHECK(calls_ == c0);

	*journal = 0;
	run("bt.devices.values[1].forget()");
	IS("[devices,mine].join()", "1,1");
	JOURNAL("RemoveDevice(/org/bluez/hci0/dev_9) ");
	refuse = "RemoveDevice";
	run("d.forget()");
	pump(40);
	IS("devices", "1");
	refuse = NULL, ntable--;

	// adapters come and go under their devices
	removed(H0, A);
	IS("[adapters,devices,a,d.adapter].join()", "0,1,,");
	added(H0);
	IS("[adapters,mine,d.adapter===a].join()", "1,1,true");

	// a device vanishes with calls pending, also while handlers hold on to it
	hold = true;
	run("d.connect(); d.trusted = !d.trusted; bt.devices.objectRemovedPost.connect(o => { trace = ['gone']; o.connect(); o.trusted = !o.trusted; o.forget() })");
	pump(30);
	*journal = 0;
	removed(D1, D);
	IS("[devices,mine,shown,trace].join()", "0,0,none,gone");
	JOURNAL("");
	hold = false;
	added(D1);
	IS("[devices,mine].join()", "1,1");

	// BlueZ dies with calls pending and returns with other hardware
	hold = true;
	run("d.pair(); d.blocked = !d.blocked; a.pairable = !a.pairable");
	pump(30);
	crash();
	IS("[adapters,devices,a,shown].join()", "0,0,,none");
	hold = false;
	load(second, LEN(second));
	start();
	IS("[adapters,devices,mine,a.name,a.adapterId,shown].join()", "1,1,1,other,hci1,Mouse/false");
	run("d.connect()");
	IS("shown", "Mouse/true");

	crash();
	pump(30);
	obj_destroy(root);
	root = NULL;
	engine_shutdown();
	printf("bluetooth: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
