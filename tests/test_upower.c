// UPower and power-profiles-daemon: mock daemons on a private bus that stands in for the system bus.
#include "dbus.h"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include <math.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)
#define UP "org.freedesktop.UPower"
#define UPP "/org/freedesktop/UPower"
#define PP UP ".PowerProfiles"
#define PPP UPP "/PowerProfiles"
#define DEV UPP "/devices/"

typedef struct { sd_bus* b; int calls, battery, holds, perf; bool hostile, no_mouse; double percent; const char* profile; const char* degraded; char log[1024]; } Mock;
static Mock* mocks[4];

#define E(k, ...) sd_bus_message_append(m, "{sv}", k, __VA_ARGS__)
static void device(sd_bus_message* m, Mock* k, const char* path) {
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (ends_with(path, "/bad")) {
		E("Type", "u", 4000000000u), E("State", "s", "Full"), E("Percentage", "s", "half"), E("Energy", "d", (double) NAN), E("NativePath", "s", "bad");
		E("Model", "as", 1, "x"), E("PowerSupply", "i", 1), E("TimeToEmpty", "t", UINT64_MAX), E("Capacity", "d", (double) INFINITY), E("Nonsense", "(ii)", 1, 2);
	} else if (ends_with(path, "/mouse")) {
		E("Type", "u", 5u), E("PowerSupply", "b", 0), E("Percentage", "d", 30.0), E("NativePath", "s", "mouse"), E("Capacity", "d", 0.0), E("State", "u", 0u);
	} else {
		E("Type", "u", 2u), E("PowerSupply", "b", 1), E("Energy", "d", 40.5), E("EnergyFull", "d", 50.0), E("EnergyRate", "d", 7.5), E("TimeToEmpty", "x", (int64_t) 3600);
		E("TimeToFull", "x", (int64_t) 0), E("Percentage", "d", k->percent), E("IsPresent", "b", 1), E("State", "u", 2u), E("Capacity", "d", 91.0);
		E("IconName", "s", "battery-good"), E("NativePath", "s", ends_with(path, "DisplayDevice") ? "" : "BAT0"), E("Model", "s", "X1");
	}
	sd_bus_message_close_container(m);
}
static void profiles(sd_bus_message* m, Mock* k) {
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (k->hostile) E("ActiveProfile", "u", 1u), E("Profiles", "s", "all"), E("ActiveProfileHolds", "a{sv}", 1, "Profile", "s", "performance"), E("PerformanceDegraded", "s", "aliens");
	else {
		E("ActiveProfile", "s", k->profile);
		E("PerformanceDegraded", "s", k->degraded);
		if (k->perf) E("Profiles", "aa{sv}", 3, 1, "Profile", "s", "power-saver", 1, "Profile", "s", "future", 1, "Profile", "s", "performance");
		else E("Profiles", "aa{sv}", 1, 1, "Profile", "s", "balanced");
		if (k->holds) E("ActiveProfileHolds", "aa{sv}", 2, 3, "Profile", "s", "performance", "ApplicationId", "s", "org.game", "Reason", "s", "fast", 2, "Profile", "s", "power-saver", "Reason", "u", 4u);
		else E("ActiveProfileHolds", "aa{sv}", 0);
	}
	sd_bus_message_close_container(m);
}
static int serve(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	const char *mem = sd_bus_message_get_member(m), *path = sd_bus_message_get_path(m), *i, *n, *s;
	if (sd_bus_message_is_signal(m, NULL, NULL)) return 0;
	k->calls++;
	sd_bus_message* r = NULL;
	sd_bus_message_new_method_return(m, &r);
	if (!strcmp(mem, "EnumerateDevices")) {
		if (k->no_mouse) sd_bus_message_append(r, "ao", 1, DEV "bat");
		else sd_bus_message_append(r, "ao", 3, DEV "bat", DEV "mouse", DEV "bad");
	} else if (!strcmp(mem, "GetDisplayDevice")) sd_bus_message_append(r, "o", DEV "DisplayDevice");
	else if (!strcmp(mem, "GetAll")) {
		if (!strcmp(path, UPP)) sd_bus_message_append(r, "a{sv}", 1, "OnBattery", "b", k->battery);
		else if (!strcmp(path, PPP)) profiles(r, k);
		else device(r, k, path);
	} else if (!strcmp(mem, "Set") && sd_bus_message_read(m, "ssv", &i, &n, "s", &s) > 0) {
		size_t l = strlen(k->log);
		snprintf(k->log + l, sizeof k->log - l, "%s=%s ", n, s);
	}
	int q = sd_bus_send(k->b, r, NULL);
	sd_bus_message_unref(r);
	return q < 0 ? q : 1;
}
static void changed(Mock* k, const char* path, const char* iface) {
	sd_bus_message* m = NULL;
	sd_bus_message_new_signal(k->b, &m, path, "org.freedesktop.DBus.Properties", "PropertiesChanged");
	sd_bus_message_append(m, "s", iface);
	if (!strcmp(path, UPP)) sd_bus_message_append(m, "a{sv}", 1, "OnBattery", "b", k->battery);
	else if (!strcmp(path, PPP)) profiles(m, k);
	else device(m, k, path);
	sd_bus_message_append(m, "as", 0);
	sd_bus_send(k->b, m, NULL);
	sd_bus_message_unref(m);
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
static Mock* mock(const char* name) {
	Mock* k = xcalloc(1, sizeof *k);
	*k = (Mock) {.battery = 1, .percent = 81, .perf = 1, .profile = "power-saver", .degraded = "lap-detected"};
	if (sd_bus_open_user(&k->b) < 0) printf("no private bus\n"), exit(1);
	sd_bus_add_filter(k->b, NULL, serve, k);
	int i = 0;
	while (mocks[i]) i++;
	mocks[i] = k;
	if (name && sd_bus_request_name(k->b, name, 0) < 0) printf("FAIL cannot own %s\n", name), fails++;
	return k;
}
static void drop(Mock* k) {
	for (int i = 0; i < LEN(mocks); i++)
		if (mocks[i] == k) mocks[i] = NULL;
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
	if (strcmp(got, want)) fails++, printf("FAIL line %d: %s is '%.300s', expected '%s'\n", line, code, got, want);
}
#define IS(c, w) is(__LINE__, c, w)
#define WAIT(c, w) do { double t_ = now_ms(); while (strcmp(js_run(c), w) && now_ms() - t_ < 3000) pump(2); IS(c, w); } while (0)
static double num(const char* code) { return atof(js_run(code)); }

int main(int argc, char** argv) {
	// Never the user's buses: always inside a bus of our own.
	if (!getenv("QS_PRIVATE_BUS")) {
		unsetenv("DBUS_SESSION_BUS_ADDRESS");
		setenv("QS_PRIVATE_BUS", "1", 1);
		execlp("dbus-run-session", "dbus-run-session", "--", argv[0], (char*) NULL);
		return perror("dbus-run-session"), 1;
	}
	setenv("DBUS_SYSTEM_BUS_ADDRESS", getenv("DBUS_SESSION_BUS_ADDRESS"), 1);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_upower();

	// nothing is running yet: defaults
	root = host_load("tests/qml/UPower.qml");
	pump(100);
	IS("[count,UPower.onBattery,dd.ready,dd.percentage,PowerProfiles.profile,PowerProfiles.hasPerformanceProfile,PowerProfiles.degradationReason,holds.length].join()", "0,false,false,0,1,false,0,0");
	js_run("PowerProfiles.profile = PowerProfile.PowerSaver"); // refused
	IS("PowerProfiles.profile", "1");
	IS("[0,1,4,5,6,7].map(x => UPowerDeviceState.toString(x)).join()", "Unknown,Charging,Fully Charged,Pending Charge,Pending Discharge,Invalid Status");
	IS("[1,2,3,7,9,12,21,28,29].map(x => UPowerDeviceType.toString(x)).join()", "Line Power,Battery,Ups,Pda,Media Player,Gaming Input,Other Audio,Bluetooth Generic,Invalid Type");
	IS("[0,1,2,3].map(x => PowerProfile.toString(x)).join() + [0,1,2].map(x => PerformanceDegradationReason.toString(x)).join()", "PowerSaver,Balanced,Performance,InvalidInvalid,LapDetected,HighTemperature");
	IS("[UPowerDeviceType.Battery,UPowerDeviceState.PendingDischarge,PowerProfile.Performance,PerformanceDegradationReason.HighTemperature].join()", "2,6,2,2");

	// the daemon appears
	Mock* u = mock(UP);
	UNTIL(host_int(root, "count") == 3);
	WAIT("dd.ready && UPower.onBattery", "true");
	IS("shown", "0.81");
	js_run("b = dev('BAT0'); first = dd");
	IS("[b.type,b.powerSupply,b.energy,b.energyCapacity,b.changeRate,b.timeToEmpty,b.timeToFull,b.percentage,b.isPresent,b.state].join()", "2,true,40.5,50,7.5,3600,0,0.81,true,2");
	IS("[b.healthPercentage,b.healthSupported,b.iconName,b.isLaptopBattery,b.nativePath,b.model,b.ready].join()", "91,true,battery-good,true,BAT0,X1,true");
	IS("(m => [m.type,m.isLaptopBattery,m.healthSupported,m.percentage].join())(dev('mouse'))", "5,false,false,0.3");
	IS("(m => [m.type,m.state,m.percentage,m.energy,m.model,m.powerSupply,isFinite(m.timeToEmpty),m.healthSupported].join())(dev('bad'))", "0,0,0,0,,false,true,false");

	int before = u->calls;
	pump(400);
	CHECK(u->calls == before); // idle
	u->percent = 42;
	changed(u, DEV "DisplayDevice", UP ".Device");
	WAIT("shown", "0.42");
	IS("b.percentage", "0.81");
	u->battery = 0;
	changed(u, UPP, UP);
	WAIT("UPower.onBattery", "false");

	// only the daemon itself is believed
	Mock* liar = mock(NULL);
	liar->percent = 1, liar->battery = 1;
	changed(liar, DEV "DisplayDevice", UP ".Device");
	changed(liar, UPP, UP);
	sd_bus_emit_signal(liar->b, UPP, UP, "DeviceRemoved", "o", DEV "bat");
	pump(80);
	IS("[shown,UPower.onBattery,count].join()", "0.42,false,3");
	drop(liar);

	sd_bus_emit_signal(u->b, UPP, UP, "DeviceRemoved", "o", DEV "bad");
	sd_bus_emit_signal(u->b, UPP, UP, "DeviceRemoved", "o", DEV "never");
	UNTIL(host_int(root, "count") == 2);
	sd_bus_emit_signal(u->b, UPP, UP, "DeviceAdded", "o", DEV "bat2");
	sd_bus_emit_signal(u->b, UPP, UP, "DeviceAdded", "o", DEV "bat");
	UNTIL(host_int(root, "count") == 3);
	pump(50);
	CHECK(host_int(root, "count") == 3);

	// restart
	drop(u);
	UNTIL(host_int(root, "count") == 0);
	IS("[dd === first,dd.ready,shown].join()", "true,false,0.42");
	u = mock(UP);
	u->no_mouse = true, u->percent = 55;
	UNTIL(host_int(root, "count") == 1);
	WAIT("[dd === first,dd.ready,shown].join()", "true,true,0.55");

	// power profiles
	Mock* p = mock(PP);
	p->holds = 1;
	WAIT("[profile,PowerProfiles.hasPerformanceProfile,PowerProfiles.degradationReason,holds.length].join()", "0,true,1,2");
	IS("holds.map(h => [h.profile,h.applicationId,h.reason].join('/')).join()", "2/org.game/fast,0//");
	js_run("holdRuns = 0");
	p->profile = "balanced", p->degraded = "";
	changed(p, PPP, PP); // holds are the same
	WAIT("[profile,PowerProfiles.degradationReason,holdRuns].join()", "1,0,0");
	js_run("PowerProfiles.profile = PowerProfile.Performance; PowerProfiles.profile = 7; PowerProfiles.profile = -1");
	UNTIL(*p->log);
	pump(30);
	CHECK(!strcmp(p->log, "ActiveProfile=performance "));
	IS("profile", "2");
	p->perf = 0, p->holds = 0;
	changed(p, PPP, PP);
	WAIT("[profile,PowerProfiles.hasPerformanceProfile,holds.length,holdRuns].join()", "1,false,0,1");
	js_run("PowerProfiles.profile = PowerProfile.Performance");
	IS("profile", "1");
	p->hostile = true;
	changed(p, PPP, PP);
	pump(50);
	IS("[profile,PowerProfiles.hasPerformanceProfile,PowerProfiles.degradationReason,holds.length].join()", "1,false,0,0");
	drop(p);
	pump(50);
	js_run("PowerProfiles.profile = PowerProfile.PowerSaver");
	IS("profile", "1");
	p = mock(PP);
	WAIT("profile", "0");
	js_run("PowerProfiles.profile = PowerProfile.Balanced");
	UNTIL(!strcmp(p->log, "ActiveProfile=balanced "));

	// leaving with requests on their way
	drop(u);
	u = mock(UP);
	loop_iterate(5);
	obj_destroy(root);
	engine_shutdown();
	drop(u), drop(p);
	printf("upower: %d checks, %d failures\n", checks, fails);
	fflush(stdout);
	return fails != 0;
}
