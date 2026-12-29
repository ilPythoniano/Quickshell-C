// Media players: mock peers on a private bus, driven through QML.
#include "dbus.h"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include <math.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)

enum { NORMAL, HOSTILE, EMPTY, HUGE_META, BROKEN };
typedef struct Mock {
	sd_bus* b;
	const char* name;
	int kind;
	const char *status, *title, *id, *loop;
	bool id_is_str, len_is_t, no_len, no_pos;
	int64_t pos, len;
	double rate, volume;
	int shuffle, control;
	int calls;      // everything received
	char log[4096]; // methods and Set
} Mock;
static Mock* mocks[8];

static int64_t sent_pos(Mock* k) { return k->pos; }
static void entry(sd_bus_message* m, const char* key, const char* sig, ...) {
	va_list ap;
	va_start(ap, sig);
	sd_bus_message_open_container(m, 'e', "sv");
	sd_bus_message_append(m, "s", key);
	sd_bus_message_open_container(m, 'v', sig);
	sd_bus_message_appendv(m, sig, ap);
	sd_bus_message_close_container(m);
	sd_bus_message_close_container(m);
	va_end(ap);
}
static char big[1 << 20];
static void meta(sd_bus_message* m, Mock* k) {
	sd_bus_message_open_container(m, 'v', "a{sv}");
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (k->kind == HOSTILE) {
		entry(m, "mpris:trackid", "a{si}", 1, "x", 1);
		entry(m, "xesam:title", "ai", 2, 1, 2);
		entry(m, "xesam:artist", "i", 7);
		entry(m, "xesam:album", "(ss)", "a", "b");
		entry(m, "xesam:albumArtist", "as", 2, "x", "y");
		entry(m, "mpris:artUrl", "ay", 3, 1, 2, 3);
		entry(m, "mpris:length", "d", (double) NAN);
		entry(m, "__proto__", "s", "evil");
	} else if (k->kind == HUGE_META) {
		entry(m, "xesam:title", "s", big);
		entry(m, "xesam:artist", "as", 3, big, big, big);
		entry(m, "mpris:length", "t", UINT64_MAX);
	} else if (k->kind == NORMAL) {
		entry(m, "mpris:trackid", k->id_is_str ? "s" : "o", k->id);
		entry(m, "xesam:title", "s", k->title);
		entry(m, "xesam:artist", "as", 2, "One", "Two");
		entry(m, "xesam:albumArtist", "as", 1, "Band");
		entry(m, "xesam:album", "s", "Album");
		entry(m, "mpris:artUrl", "s", "file:///a.png");
		if (!k->no_len) entry(m, "mpris:length", k->len_is_t ? "t" : "x", k->len);
	}
	sd_bus_message_close_container(m);
	sd_bus_message_close_container(m);
}
static void prop(sd_bus_message* m, Mock* k, const char* n) { // a variant
	bool bad = k->kind == HOSTILE;
	if (!strcmp(n, "Metadata")) meta(m, k);
	else if (!strcmp(n, "PlaybackStatus")) bad ? sd_bus_message_append(m, "v", "i", 5) : sd_bus_message_append(m, "v", "s", k->status);
	else if (!strcmp(n, "LoopStatus")) sd_bus_message_append(m, "v", "s", bad ? "Sideways" : k->loop);
	else if (!strcmp(n, "Position")) bad ? sd_bus_message_append(m, "v", "s", "soon") : sd_bus_message_append(m, "v", "x", sent_pos(k));
	else if (!strcmp(n, "Rate")) sd_bus_message_append(m, "v", "d", bad ? (double) INFINITY : k->rate);
	else if (!strcmp(n, "MinimumRate")) sd_bus_message_append(m, "v", "d", 0.5);
	else if (!strcmp(n, "MaximumRate")) sd_bus_message_append(m, "v", "d", 4.0);
	else if (!strcmp(n, "Volume")) bad ? sd_bus_message_append(m, "v", "as", 1, "loud") : sd_bus_message_append(m, "v", "d", k->volume);
	else if (!strcmp(n, "Shuffle")) bad ? sd_bus_message_append(m, "v", "s", "yes") : sd_bus_message_append(m, "v", "b", k->shuffle);
	else if (!strcmp(n, "CanControl")) bad ? sd_bus_message_append(m, "v", "u", 1) : sd_bus_message_append(m, "v", "b", k->control);
	else if (!strcmp(n, "Identity")) bad ? sd_bus_message_append(m, "v", "i", 3) : sd_bus_message_append(m, "v", "s", "Mock");
	else if (!strcmp(n, "DesktopEntry")) sd_bus_message_append(m, "v", "s", "mock");
	else if (!strcmp(n, "SupportedUriSchemes")) bad ? sd_bus_message_append(m, "v", "s", "file") : sd_bus_message_append(m, "v", "as", 2, "file", "http");
	else sd_bus_message_append(m, "v", "b", 1);
}
static const char* const app_names[] = {"Identity", "DesktopEntry", "CanQuit", "CanRaise", "Fullscreen", "CanSetFullscreen", "SupportedUriSchemes", NULL};
static const char* const player_names[] = {"CanControl", "CanPlay", "CanPause", "CanSeek", "CanGoNext", "CanGoPrevious", "Metadata", "PlaybackStatus", "LoopStatus", "Position",
	"Rate", "MinimumRate", "MaximumRate", "Volume", "Shuffle", NULL};

static void dict(sd_bus_message* m, Mock* k, const char* const* names) {
	sd_bus_message_open_container(m, 'a', "{sv}");
	for (int i = 0; names[i] && k->kind != EMPTY; i++) {
		if (k->no_pos && !strcmp(names[i], "Position")) continue;
		sd_bus_message_open_container(m, 'e', "sv");
		sd_bus_message_append(m, "s", names[i]);
		prop(m, k, names[i]);
		sd_bus_message_close_container(m);
	}
	sd_bus_message_close_container(m);
}
static void logf_(Mock* k, const char* fmt, ...) {
	size_t n = strlen(k->log);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(k->log + n, sizeof k->log - n, fmt, ap);
	va_end(ap);
}
static int serve(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	const char *mem = sd_bus_message_get_member(m), *i = NULL, *n = NULL, *s = NULL;
	sd_bus_message* r = NULL;
	int64_t x = 0;
	k->calls++;
	if (k->kind == BROKEN) return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_OBJECT, "not yet");
	if (!strcmp(mem, "GetAll")) {
		sd_bus_message_read(m, "s", &i);
		sd_bus_message_new_method_return(m, &r);
		dict(r, k, ends_with(i, ".Player") ? player_names : app_names);
	} else if (!strcmp(mem, "Get")) {
		sd_bus_message_read(m, "ss", &i, &n);
		if (k->kind == EMPTY || (k->no_pos && !strcmp(n, "Position"))) return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_PROPERTY, "no");
		sd_bus_message_new_method_return(m, &r);
		prop(r, k, n);
	} else {
		char t;
		const char* c;
		if (!strcmp(mem, "Set")) {
			sd_bus_message_read(m, "ss", &i, &n);
			sd_bus_message_peek_type(m, &t, &c);
			sd_bus_message_enter_container(m, 'v', c);
			logf_(k, "%s=", n);
		} else logf_(k, "%s", mem);
		while (sd_bus_message_peek_type(m, &t, &c) > 0) {
			double d;
			int b;
			if (t == 'x') sd_bus_message_read(m, "x", &x), logf_(k, "(%lld)", (long long) x);
			else if (t == 'd') sd_bus_message_read(m, "d", &d), logf_(k, "(%g)", d);
			else if (t == 'b') sd_bus_message_read(m, "b", &b), logf_(k, "(%d)", b);
			else sd_bus_message_read_basic(m, t, &s), logf_(k, "(%s)", s);
		}
		logf_(k, " ");
		sd_bus_message_new_method_return(m, &r);
	}
	int q = sd_bus_send(k->b, r, NULL);
	sd_bus_message_unref(r);
	return q < 0 ? q : 1;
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

static Mock* mock(const char* name, int kind) {
	Mock* k = xcalloc(1, sizeof *k);
	*k = (Mock) {.name = name, .kind = kind, .status = "Playing", .title = "First", .id = "/t/1", .loop = "None", .pos = 10000000, .len = 200000000, .rate = 1, .volume = 0.5, .control = 1};
	if (sd_bus_open_user(&k->b) < 0) printf("no private bus\n"), exit(1);
	sd_bus_add_object(k->b, NULL, "/org/mpris/MediaPlayer2", serve, k);
	int i = 0;
	while (mocks[i]) i++;
	mocks[i] = k;
	return k;
}
static void own(Mock* k, uint64_t fl) {
	char n[128];
	snprintf(n, sizeof n, "org.mpris.MediaPlayer2.%s", k->name);
	int r = sd_bus_request_name(k->b, n, fl);
	if (r < 0) printf("FAIL cannot own %s: %s\n", n, strerror(-r)), fails++;
}
static void drop(Mock* k) {
	for (int i = 0; i < LEN(mocks); i++)
		if (mocks[i] == k) mocks[i] = NULL;
	sd_bus_flush_close_unref(k->b);
	free(k);
}
static void changed(Mock* k, ...) { // names, NULL
	sd_bus_message* m = NULL;
	sd_bus_message_new_signal(k->b, &m, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "PropertiesChanged");
	sd_bus_message_append(m, "s", "org.mpris.MediaPlayer2.Player");
	const char* names[16] = {0};
	va_list ap;
	va_start(ap, k);
	for (int i = 0; (names[i] = va_arg(ap, const char*)); i++) {}
	va_end(ap);
	dict(m, k, names);
	sd_bus_message_append(m, "as", 0);
	sd_bus_send(k->b, m, NULL);
	sd_bus_message_unref(m);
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
	memset(big, 'z', sizeof big - 1);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_mpris();

	Mock* a = mock("alpha", NORMAL); // there before us
	own(a, 0);
	root = host_load("tests/qml/Mpris.qml");
	UNTIL(host_int(root, "count") == 1);
	IS("names()", "Stopped,Playing,Paused,Unknown Status,None,Track,Playlist,Unknown Status");
	IS("pick('alpha')", "true");
	IS("[p.dbusName,p.identity,p.desktopEntry,p.canQuit,p.canRaise,p.canSetFullscreen,p.fullscreen,p.supportedUriSchemes.join('+'),p.supportedMimeTypes.length].join()",
		"org.mpris.MediaPlayer2.alpha,Mock,mock,true,true,true,true,file+http,0");
	IS("[p.trackTitle,p.trackArtist,p.trackArtists,p.trackAlbum,p.trackAlbumArtist,p.trackArtUrl].join('|')", "First|One, Two|One, Two|Album|Band|file:///a.png");
	IS("[p.length,p.lengthSupported,p.positionSupported,p.volume,p.volumeSupported,p.loopSupported,p.loopState,p.shuffleSupported,p.shuffle].join()", "200,true,true,0.5,true,true,0,true,false");
	IS("[p.rate,p.minRate,p.maxRate,p.uniqueId,p.isPlaying,p.playbackState,p.metadata['xesam:title']].join()", "1,0.5,4,1,true,1,First");
	IS("[p.canControl,p.canPlay,p.canPause,p.canTogglePlaying,p.canSeek,p.canGoNext,p.canGoPrevious].join()", "true,true,true,true,true,true,true");

	// a playing player that says nothing costs nothing, yet its position moves
	pump(300);
	int before = a->calls;
	double p0 = num("p.position"), runs = num("shownRuns");
	pump(400);
	double p1 = num("p.position");
	CHECK(a->calls == before);
	CHECK(p1 - p0 > 0.35 && p1 - p0 < 0.8);
	CHECK(num("shownRuns") == runs);
	js_run("p.positionChanged()"); // the documented way to follow it
	CHECK(num("shownRuns") == runs + 1);
	CHECK(fabs(num("shown") - num("p.position")) < 0.05);

	// order around a track change
	js_run("trace = []");
	a->title = "Second", a->id = "/t/2", a->len = 90000000;
	changed(a, "Metadata", NULL);
	WAIT("trace[trace.length-1]", "post:Second/2/90");
	IS("trace[0]", "track:First/1/200");
	IS("trace.slice(1,-1).sort().join()", "title:Second/2/90,uid:Second/2/90");
	js_run("trace = []; mc = 0; p.metadataChanged.connect(() => { mc++ })");
	changed(a, "Metadata", NULL); // the same again
	pump(100);
	IS("trace.length + ',' + mc", "0,0");

	// two players on the same path and interface
	Mock* b = mock("beta", NORMAL);
	b->id_is_str = b->len_is_t = b->no_pos = true;
	b->status = "Paused", b->no_len = true;
	own(b, 0);
	UNTIL(host_int(root, "count") == 2);
	sd_bus_emit_signal(a->b, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", "Seeked", "x", (int64_t) 50000000);
	WAIT("Math.floor(p.position)", "50");
	js_run("pick('beta')");
	IS("[p.position,p.positionSupported,p.length,p.lengthSupported,p.isPlaying,p.trackTitle].join()", "0,false,0,false,false,First");
	b->log[0] = 0;
	js_run("p.position = 5"); // unsupported: refused
	pump(30);
	CHECK(!*b->log);
	b->no_pos = false;
	changed(b, "Position", NULL);
	WAIT("[p.position,p.positionSupported,p.length].join()", "10,true,10"); // paused, length follows
	js_run("p.position = 5.5");
	UNTIL(strstr(b->log, "SetPosition(/t/1)(5500000)"));
	IS("p.position", "5.5");
	drop(b);
	UNTIL(host_int(root, "count") == 1);
	IS("p", "null");

	// pausing keeps the place, stopping resets it
	js_run("pick('alpha')");
	a->pos = 60000000;
	a->status = "Paused";
	changed(a, "PlaybackStatus", NULL);
	WAIT("p.playbackState + ',' + p.position", "2,60");
	pump(150);
	IS("p.position", "60");
	a->status = "Stopped";
	changed(a, "PlaybackStatus", NULL);
	WAIT("p.playbackState + ',' + p.position", "0,0");
	a->status = "Bogus";
	changed(a, "PlaybackStatus", NULL);
	pump(50);
	IS("p.playbackState", "0");

	// requests
	a->log[0] = 0;
	js_run("p.togglePlaying(); p.play(); p.isPlaying = true; p.stop(); p.next(); p.previous(); p.seek(-1.5); p.seek(NaN); p.openUri('http://x/ü'); p.raise(); p.quit()");
	UNTIL(strstr(a->log, "Quit"));
	CHECK(!strcmp(a->log, "Play Play Play Next Previous Seek(-1500000) Seek(0) OpenUri(http://x/ü) Raise Quit "));
	a->log[0] = 0;
	js_run("p.volume = 0.25; p.volume = NaN; p.loopState = MprisLoopState.Playlist; p.loopState = 9; p.shuffle = true; p.rate = 2; p.rate = 9; p.fullscreen = false; p.position = 1/0");
	UNTIL(strstr(a->log, "Fullscreen"));
	pump(30);
	CHECK(!strcmp(a->log, "Volume=(0.25) LoopStatus=(Playlist) Shuffle=(1) Rate=(2) Fullscreen=(0) "));
	IS("[p.volume,p.loopState,p.shuffle,p.rate,p.fullscreen].join()", "0.25,2,true,2,false");
	a->log[0] = 0;
	js_run("p.openUri('\\uD800'); p.next()"); // not valid text: must not cost us the connection
	UNTIL(strstr(a->log, "Next"));
	a->control = 0;
	changed(a, "CanControl", NULL);
	WAIT("[p.canControl,p.canPlay,p.canPause,p.canTogglePlaying,p.canSeek,p.canGoNext,p.canGoPrevious].join()", "false,false,false,false,false,false,false");
	a->log[0] = 0;
	js_run("p.next(); p.play(); p.volume = 1; p.seek(1); p.shuffle = false");
	pump(50);
	CHECK(!*a->log);

	// a direct hand-over of the name is a new player
	Mock* a2 = mock("alpha", NORMAL);
	a2->title = "Other";
	js_run("old = p");
	sd_bus_release_name(a->b, "org.mpris.MediaPlayer2.alpha");
	own(a2, 0);
	WAIT("pick('alpha') && p.trackTitle", "Other");
	CHECK(host_int(root, "count") == 1);
	a->title = "Ghost", a->id = "/g";
	changed(a, "Metadata", NULL); // the former owner has no say any more
	pump(60);
	IS("p.trackTitle", "Other");
	drop(a);
	drop(a2);
	UNTIL(host_int(root, "count") == 0);

	// restart, hostile peers, and an object that comes after its name
	Mock *h = mock("hostile", HOSTILE), *e = mock("empty", EMPTY), *g = mock("huge", HUGE_META), *l = mock("late", BROKEN), *n = mock("alpha", NORMAL);
	own(h, 0), own(e, 0), own(g, 0), own(l, 0), own(n, 0);
	UNTIL(host_int(root, "count") == 4);
	pump(100);
	CHECK(host_int(root, "count") == 4);
	js_run("pick('hostile')");
	IS("[p.trackTitle,p.trackArtist,p.trackAlbum,p.trackAlbumArtist,p.trackArtUrl,p.length,p.lengthSupported].join()", ",,,,,0,false");
	IS("[p.canControl,p.volume,p.volumeSupported,p.rate,p.playbackState,p.loopSupported,p.shuffleSupported,p.positionSupported,p.identity,p.supportedUriSchemes.length].join()", "false,1,false,1,0,false,false,false,,0");
	js_run("pick('empty')");
	IS("[p.trackTitle,p.uniqueId,p.position,p.length,p.rate,p.canPlay].join()", ",0,0,0,1,false");
	js_run("pick('huge')");
	IS("[p.trackTitle.length,p.trackArtist.length,p.lengthSupported,isFinite(p.length)].join()", "65536,65536,true,true");
	g->pos = INT64_MAX;
	g->rate = 1e300;
	changed(g, "Rate", "Position", NULL);
	pump(50);
	IS("isFinite(p.position)", "true");
	l->kind = NORMAL;
	changed(l, "CanPlay", NULL);
	UNTIL(host_int(root, "count") == 5);
	drop(h), drop(e), drop(g), drop(l);
	UNTIL(host_int(root, "count") == 1);

	// leaving with a request on its way
	changed(n, "PlaybackStatus", NULL);
	pump(10);
	obj_destroy(root);
	engine_shutdown();
	drop(n);
	printf("mpris: %d checks, %d failures\n", checks, fails);
	fflush(stdout);
	return fails != 0;
}
