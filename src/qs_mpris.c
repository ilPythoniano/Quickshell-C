// qs_mpris: Quickshell.Services.Mpris, media players on the session bus.
#include "dbus.h"
#include "loop.h"
#include "modules.h"
#include <math.h>

#define MODULE "Quickshell.Services.Mpris"
#define ROOT "org.mpris.MediaPlayer2"
#define PLAYER ROOT ".Player"
#define OBJ_PATH "/org/mpris/MediaPlayer2"
#define PROPS_IFACE "org.freedesktop.DBus.Properties"
#define DBUS "org.freedesktop.DBus"
enum {
	MAX_PLAYERS = 256,
	MAX_TEXT = 64 << 10 // bytes kept of a text meant for display
};
static const double MAX_US = 9e15; // exactly representable, far from overflowing int64

enum { STOPPED, PLAYING, PAUSED };
enum { LOOP_NONE, LOOP_TRACK, LOOP_PLAYLIST };
static const EnumDef state_enums[] = {{"Stopped", STOPPED}, {"Playing", PLAYING}, {"Paused", PAUSED}};
static const EnumDef loop_enums[] = {{"None", LOOP_NONE}, {"Track", LOOP_TRACK}, {"Playlist", LOOP_PLAYLIST}};

enum {
	P_CAN_CONTROL, P_CAN_PLAY, P_CAN_PAUSE, P_CAN_TOGGLE, P_CAN_SEEK, P_CAN_NEXT, P_CAN_PREV, P_CAN_QUIT, P_CAN_RAISE, P_CAN_FULLSCREEN,
	P_IDENTITY, P_DESKTOP, P_NAME, P_POS, P_POS_OK, P_LEN, P_LEN_OK, P_VOL, P_VOL_OK, P_META, P_UID,
	P_TITLE, P_ARTIST, P_ARTISTS, P_ALBUM, P_ALBUM_ARTIST, P_ART, P_STATE, P_IS_PLAYING, P_LOOP, P_LOOP_OK,
	P_RATE, P_MIN_RATE, P_MAX_RATE, P_SHUFFLE, P_SHUFFLE_OK, P_FULLSCREEN, P_SCHEMES, P_MIMES,
	P_TICK, // read by whatever reads the position, see on_pos_changed
	P_NSLOTS
};
_Static_assert(P_NSLOTS <= 64, "slot masks are 64 bits wide");

typedef struct {
	QObj o;
	struct Entry* e;
	char* owner;              // unique name: a vanished player is never activated by a late call
	BusObj *app, *pl;
	sd_bus_slot* seeked;
	Tmr settle;
	char get_pos, get_meta;   // their addresses identify pending replies
	bool raw_play, raw_pause, raw_seek, raw_next, raw_prev; // before canControl is applied
	bool own_change;          // positionChanged comes from here, not from QML
	bool failed, moved;       // the first GetAll failed; the track changed before the playback state
	double pos_us, stamp;     // position at time `stamp` (now_ms)
	char *trackid, *url, *title;
	char* meta_key;           // serialised metadata, tells real changes apart
} Player;

typedef struct Entry { char* name; BusWatch* w; Player* p; bool listed; } Entry;
static Vec(Entry*) entries;
static QObj* players;
static sd_bus_slot* names_match;
static char list_tag;

// ---- Reading messages -----------------------------------------------------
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
	double d = js_num(v);
	JS_FreeValue(js, v);
	if (!isfinite(d)) return false;
	*out = d;
	return true;
}
static const char* read_str(sd_bus_message* m) {
	const char* s;
	return sd_bus_message_read_basic(m, 's', &s) > 0 ? s : NULL;
}
static Str* short_text(const char* s) {
	size_t n = strnlen(s, MAX_TEXT + 1);
	if (n > MAX_TEXT)
		for (n = MAX_TEXT; n && ((unsigned char) s[n] & 0xc0) == 0x80;) n--;
	return str_newn(s, n);
}

// Text of a metadata value as a string conversion in Qt gives it: lists count only with a single element.
static char* text_of(JSValueConst v) {
	if (JS_IsString(v) || JS_IsNumber(v) || JS_IsBool(v)) return js_cstr(v);
	if (!JS_IsArray(v) || js_len(v) != 1) return xstrdup("");
	JSValue e = js_at(v, 0);
	char* s = JS_IsString(e) ? js_cstr(e) : xstrdup("");
	JS_FreeValue(js, e);
	return s;
}
static char* meta_text(JSValueConst meta, const char* key, bool* found) {
	JSValue v = js_prop(meta, key);
	if (found) *found = !JS_IsUndefined(v);
	char* s = text_of(v);
	JS_FreeValue(js, v);
	return s;
}
static Val meta_short(JSValueConst meta, const char* key) {
	char* s = meta_text(meta, key, NULL);
	Val v = v_str(short_text(s));
	free(s);
	return v;
}
static Val meta_artists(JSValueConst meta) {
	JSValue v = js_prop(meta, "xesam:artist");
	Buf b = {0};
	if (JS_IsString(v)) {
		char* s = js_cstr(v);
		buf_puts(&b, s);
		free(s);
	} else if (JS_IsArray(v)) {
		for (int i = 0, n = js_len(v), k = 0; i < n && b.n <= MAX_TEXT; i++) {
			JSValue e = js_at(v, i);
			if (JS_IsString(e)) {
				char* s = js_cstr(e);
				if (k++) buf_puts(&b, ", ");
				buf_puts(&b, s);
				free(s);
			}
			JS_FreeValue(js, e);
		}
	}
	JS_FreeValue(js, v);
	buf_putc(&b, 0);
	Val out = v_str(short_text(b.d));
	buf_free(&b);
	return out;
}
static double meta_length(JSValueConst meta) { // microseconds, -1 when unknown
	JSValue v = js_prop(meta, "mpris:length");
	double d = -1;
	if (JS_IsNumber(v)) d = js_num(v);
	else if (JS_IsString(v)) {
		char* s = js_cstr(v);
		d = strtod(s, NULL);
		free(s);
	}
	JS_FreeValue(js, v);
	return isfinite(d) && d >= 0 ? MIN(d, MAX_US) : -1;
}

// ---- Grouped updates: every slot is stored before the first change is signalled -------------------
static uint64_t put(Player* p, int slot, Val v) {
	if (val_eq(&p->o.v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return 0;
	}
	slot_store(&p->o, slot, v);
	return 1ull << slot;
}
static bool tell(Player* p, uint64_t changed) { // false when a handler destroyed the player
	obj_ref(&p->o);
	for (int i = 0; i < P_NSLOTS && obj_alive(&p->o); i++)
		if (changed >> i & 1) slot_notify(&p->o, i);
	bool ok = obj_alive(&p->o);
	obj_unref(&p->o);
	return ok;
}
// set_val would go through the setters meant for QML.
static void update(Player* p, int slot, Val v) { tell(p, put(p, slot, v)); }
#define FLAG(p, slot) ((p)->o.v[slot].b)

static uint64_t put_abilities(Player* p) {
	bool c = FLAG(p, P_CAN_CONTROL);
	uint64_t m = put(p, P_CAN_PLAY, v_bool(c && p->raw_play)) | put(p, P_CAN_PAUSE, v_bool(c && p->raw_pause)) |
		put(p, P_CAN_SEEK, v_bool(c && p->raw_seek)) | put(p, P_CAN_NEXT, v_bool(c && p->raw_next)) | put(p, P_CAN_PREV, v_bool(c && p->raw_prev));
	return m | put(p, P_CAN_TOGGLE, v_bool(FLAG(p, FLAG(p, P_IS_PLAYING) ? P_CAN_PAUSE : P_CAN_PLAY)));
}

// ---- Position -------------------------------------------------------------
static double pos_ms(Player* p) {
	int st = p->o.v[P_STATE].i;
	if (!FLAG(p, P_POS_OK) || st == STOPPED) return 0;
	double run = st == PLAYING ? trunc((now_ms() - p->stamp) * p->o.v[P_RATE].d) : 0;
	return CLAMP(trunc(p->pos_us / 1000) + run, -MAX_US / 1000, MAX_US / 1000);
}
// Before the state or the rate changes: what has been played so far must not be recomputed with the new ones.
static void pos_rebase(Player* p) {
	p->pos_us = pos_ms(p) * 1000;
	p->stamp = now_ms();
}
static void pos_set(Player* p, double us) {
	p->pos_us = CLAMP(us, -MAX_US, MAX_US);
	p->stamp = now_ms();
	uint64_t first = put(p, P_POS_OK, v_bool(true));
	obj_ref(&p->o);
	bool nested = p->own_change;
	p->own_change = true;
	tell(p, 1ull << P_POS);
	p->own_change = nested;
	if (obj_alive(&p->o)) tell(p, first);
	obj_unref(&p->o);
}
static void pos_refresh(QObj* o, int slot) {
	slot_get(o, P_TICK);
	slot_store(o, slot, v_real(pos_ms((Player*) o) / 1000));
}
static void len_refresh(QObj* o, int slot) {
	if (!o->v[P_LEN_OK].b) pos_refresh(o, slot); // unknown length: follows the position
}
// QML calls positionChanged() while it shows the position: that must update bindings, not only handlers.
static void on_pos_changed(void* ud, QObj* o, int argc, JSValueConst* argv) {
	if (!((Player*) o)->own_change) slot_notify(o, P_TICK);
	if (!o->v[P_LEN_OK].b) slot_notify(o, P_LEN);
}

static void on_prop(void* ud, const char* name, sd_bus_message* m);
static void on_one(Player* p, const char* name, sd_bus_message* m, const char* error) {
	const char* sig;
	char t;
	if (error) dbg("mpris: reading %s of %s failed: %s", name, p->e->name, error);
	else if (sd_bus_message_peek_type(m, &t, &sig) > 0 && t == 'v' && sd_bus_message_enter_container(m, 'v', sig) > 0) on_prop(p, name, m);
}
static void on_got_pos(void* ud, sd_bus_message* m, const char* error) { on_one(container_of(ud, Player, get_pos), "Position", m, error); }
static void on_got_meta(void* ud, sd_bus_message* m, const char* error) { on_one(container_of(ud, Player, get_meta), "Metadata", m, error); }
static void request(Player* p, const char* name, BusReplyFn fn, char* tag) {
	bus_cancel(tag); // only the newest answer matters
	bus_call(bus_session(), p->owner, OBJ_PATH, PROPS_IFACE, "Get", fn, tag, "ss", PLAYER, name);
}
static void request_pos(Player* p) { request(p, "Position", on_got_pos, &p->get_pos); }
static void on_settle(void* ud) { request_pos(ud); }

// ---- Properties -----------------------------------------------------------
static bool replace(char** dst, char* s) { // takes s
	if (!strcmp(*dst ? *dst : "", s)) return free(s), false;
	free(*dst);
	*dst = s;
	return true;
}
static void on_metadata(Player* p, sd_bus_message* m) {
	char t;
	const char* sig;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0 || t != 'a' || strcmp(sig, "{sv}")) return;
	JSValue meta = bus_msg_js(m);
	if (!JS_IsObject(meta)) return JS_FreeValue(js, meta);

	bool has_url, has_title;
	char* id = meta_text(meta, "mpris:trackid", NULL);
	char* url = meta_text(meta, "xesam:url", &has_url);
	char* title = meta_text(meta, "xesam:title", &has_title);
	bool moved = replace(&p->trackid, id);
	if (has_url) moved |= replace(&p->url, url);
	else free(url);
	if (has_title) moved |= replace(&p->title, title);
	else free(title);

	JSValue text = JS_JSONStringify(js, meta, JS_UNDEFINED, JS_UNDEFINED);
	char* key = js_cstr(text);
	JS_FreeValue(js, text);
	bool differs = !p->meta_key || strcmp(p->meta_key, key);
	free(p->meta_key);
	p->meta_key = key;

	obj_ref(&p->o);
	if (moved) {
		p->moved = true;
		request_pos(p);
		emit_name(&p->o, "trackChanged", 0, NULL); // the properties still describe the old track
	}
	if (obj_alive(&p->o)) {
		uint64_t c = 0;
		if (moved) c |= put(p, P_UID, v_int((int) ((unsigned) p->o.v[P_UID].i + 1)));
		if (differs) {
			double len = meta_length(meta);
			c |= put(p, P_TITLE, meta_short(meta, "xesam:title"));
			c |= put(p, P_ALBUM, meta_short(meta, "xesam:album"));
			c |= put(p, P_ALBUM_ARTIST, meta_short(meta, "xesam:albumArtist"));
			Val a = meta_artists(meta);
			c |= put(p, P_ARTISTS, val_dup(a)) | put(p, P_ARTIST, a);
			char* art = meta_text(meta, "mpris:artUrl", NULL);
			c |= put(p, P_ART, v_str(str_new(art)));
			free(art);
			uint64_t known = put(p, P_LEN_OK, v_bool(len >= 0));
			c |= known | put(p, P_LEN, v_real(len >= 0 ? floor(len / 1000) / 1000 : pos_ms(p) / 1000));
			if (known) c |= 1ull << P_LEN;
			slot_store(&p->o, P_META, v_js(JS_DupValue(js, meta)));
			c |= 1ull << P_META;
		}
		if (tell(p, c) && moved) emit_name(&p->o, "postTrackChanged", 0, NULL);
	}
	obj_unref(&p->o);
	JS_FreeValue(js, meta);
}

static int enum_value(const EnumDef* e, int n, const char* s) {
	for (int i = 0; s && i < n; i++)
		if (!strcmp(e[i].name, s)) return e[i].v;
	return -1;
}
static void on_status(Player* p, const char* s) {
	int st = enum_value(state_enums, LEN(state_enums), s);
	if (st < 0) {
		dbg("mpris: %s has an invalid playback status", p->e->name);
		return;
	}
	pos_rebase(p);
	uint64_t c = put(p, P_STATE, v_int(st));
	c |= put(p, P_IS_PLAYING, v_bool(st == PLAYING));
	c |= put_abilities(p);
	// Many players report a stale position together with the new state, so it is read again a bit later.
	request_pos(p);
	timer_start(&p->settle, 100, 0, on_settle, p);
	if (p->moved) {
		p->moved = false;
		request(p, "Metadata", on_got_meta, &p->get_meta); // some change the state before all the metadata is there
	}
	tell(p, c);
}

static void start_props(Player* p);
static void on_retry(void* ud) { start_props(ud); }

static void on_prop(void* ud, const char* name, sd_bus_message* m) {
	Player* p = ud;
	bool b;
	double d;
	static const struct { const char* name; size_t off; } raw[] = {
		{"CanPlay", offsetof(Player, raw_play)}, {"CanPause", offsetof(Player, raw_pause)}, {"CanSeek", offsetof(Player, raw_seek)},
		{"CanGoNext", offsetof(Player, raw_next)}, {"CanGoPrevious", offsetof(Player, raw_prev)}
	};
	if (p->failed) { // the object showed up after its name
		p->failed = false;
		loop_defer(on_retry, p);
	}
	for (int i = 0; i < LEN(raw); i++)
		if (!strcmp(name, raw[i].name)) {
			if (read_bool(m, (bool*) ((char*) p + raw[i].off))) tell(p, put_abilities(p));
			return;
		}
	if (!strcmp(name, "CanControl")) {
		if (!read_bool(m, &b)) return;
		uint64_t c = put(p, P_CAN_CONTROL, v_bool(b));
		tell(p, c | put_abilities(p));
	} else if (!strcmp(name, "Position")) {
		if (read_num(m, &d)) pos_set(p, d);
	} else if (!strcmp(name, "Metadata")) on_metadata(p, m);
	else if (!strcmp(name, "PlaybackStatus")) on_status(p, read_str(m));
	else if (!strcmp(name, "Volume")) {
		if (read_num(m, &d)) {
			uint64_t c = put(p, P_VOL, v_real(d));
			tell(p, c | put(p, P_VOL_OK, v_bool(true)));
		}
	} else if (!strcmp(name, "LoopStatus")) {
		int v = enum_value(loop_enums, LEN(loop_enums), read_str(m));
		if (v < 0) return;
		uint64_t c = put(p, P_LOOP, v_int(v));
		tell(p, c | put(p, P_LOOP_OK, v_bool(true)));
	} else if (!strcmp(name, "Shuffle")) {
		if (!read_bool(m, &b)) return;
		uint64_t c = put(p, P_SHUFFLE, v_bool(b));
		tell(p, c | put(p, P_SHUFFLE_OK, v_bool(true)));
	} else if (!strcmp(name, "Rate")) {
		if (!read_num(m, &d)) return;
		pos_rebase(p);
		update(p, P_RATE, v_real(d));
	} else if (!strcmp(name, "MinimumRate")) {
		if (read_num(m, &d)) update(p, P_MIN_RATE, v_real(d));
	} else if (!strcmp(name, "MaximumRate")) {
		if (read_num(m, &d)) update(p, P_MAX_RATE, v_real(d));
	}
}

static void on_app_prop(void* ud, const char* name, sd_bus_message* m) {
	Player* p = ud;
	static const struct { const char* name; int slot; char kind; } map[] = {
		{"Identity", P_IDENTITY, 's'}, {"DesktopEntry", P_DESKTOP, 's'}, {"CanQuit", P_CAN_QUIT, 'b'}, {"CanRaise", P_CAN_RAISE, 'b'},
		{"Fullscreen", P_FULLSCREEN, 'b'}, {"CanSetFullscreen", P_CAN_FULLSCREEN, 'b'}, {"SupportedUriSchemes", P_SCHEMES, 'l'}, {"SupportedMimeTypes", P_MIMES, 'l'}
	};
	for (int i = 0; i < LEN(map); i++) {
		if (strcmp(name, map[i].name)) continue;
		bool b;
		char t;
		const char* s;
		if (map[i].kind == 'b') {
			if (read_bool(m, &b)) update(p, map[i].slot, v_bool(b));
		} else if (map[i].kind == 's') {
			if ((s = read_str(m))) set_val(&p->o, map[i].slot, v_str(short_text(s)));
		} else if (sd_bus_message_peek_type(m, &t, &s) > 0 && t == 'a' && !strcmp(s, "s")) set_js(&p->o, map[i].slot, bus_msg_js(m));
		return;
	}
}

static int on_seeked(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Player* p = ud;
	const char* from = sd_bus_message_get_sender(m);
	double d;
	if (from && !strcmp(from, p->owner) && read_num(m, &d)) pos_set(p, d);
	return 0;
}
static int on_match(sd_bus_message* m, void* ud, sd_bus_error* ret) { return 0; }

static void on_ready(void* ud, bool ok) {
	Player* p = ud;
	if (!ok) p->failed = true;
	else if (!p->e->listed) {
		p->e->listed = true;
		model_insert(players, -1, &p->o);
	}
}
static void start_props(Player* p) {
	busobj_free(p->app);
	busobj_free(p->pl);
	p->app = busobj_new(bus_session(), p->owner, OBJ_PATH, ROOT, on_app_prop, NULL, p);
	p->pl = busobj_new(bus_session(), p->owner, OBJ_PATH, PLAYER, on_prop, on_ready, p);
}

// ---- Requests from QML ----------------------------------------------------
static bool allowed(Player* p, bool ok, const char* what, const char* why) {
	if (!ok) warn("mpris: cannot %s %s because %s", what, p->e ? p->e->name : "a closed player", why);
	return ok && p->pl;
}
static void player_call(Player* p, const char* method) { busobj_call(p->pl, method, NULL, NULL, NULL); }

static void change_state(Player* p, int st) {
	if (st == p->o.v[P_STATE].i) return;
	if (st == STOPPED) {
		if (allowed(p, FLAG(p, P_CAN_CONTROL), "stop", "canControl is false")) player_call(p, "Stop");
	} else if (st == PLAYING) {
		if (allowed(p, FLAG(p, P_CAN_PLAY), "play", "canPlay is false")) player_call(p, "Play");
	} else if (st == PAUSED) {
		if (allowed(p, FLAG(p, P_CAN_PAUSE), "pause", "canPause is false")) player_call(p, "Pause");
	} else warn("mpris: cannot set playbackState to the unknown value %d", st);
}
static double to_us(double seconds) { return isfinite(seconds) ? CLAMP(trunc(seconds * 1000) * 1000, -MAX_US, MAX_US) : 0; }

static bool set_state(QObj* o, int slot, const Val* v) { return change_state((Player*) o, v->i), true; }
static bool set_playing(QObj* o, int slot, const Val* v) {
	if (v->b != o->v[slot].b) change_state((Player*) o, v->b ? PLAYING : PAUSED);
	return true;
}
static bool set_pos(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (!isfinite(v->d)) return warn("mpris: position must be a finite number"), true;
	if (!allowed(p, FLAG(p, P_POS_OK), "set the position of", "position is not supported")) return true;
	if (!allowed(p, FLAG(p, P_CAN_SEEK), "set the position of", "canSeek is false")) return true;
	double us = to_us(v->d);
	if (p->trackid && sd_bus_object_path_is_valid(p->trackid) > 0) busobj_call(p->pl, "SetPosition", NULL, NULL, "ox", p->trackid, (int64_t) us);
	else busobj_call(p->pl, "Seek", NULL, NULL, "x", (int64_t) (us - pos_ms(p) * 1000));
	pos_set(p, us);
	return true;
}
static bool set_volume(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (!isfinite(v->d)) return warn("mpris: volume must be a finite number"), true;
	if (!allowed(p, FLAG(p, P_CAN_CONTROL), "set the volume of", "canControl is false")) return true;
	if (!allowed(p, FLAG(p, P_VOL_OK), "set the volume of", "volume is not supported")) return true;
	busobj_set(p->pl, "Volume", "d", v->d);
	update(p, slot, v_real(v->d));
	return true;
}
static bool set_loop(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (!allowed(p, FLAG(p, P_CAN_CONTROL), "set the loop state of", "canControl is false")) return true;
	if (!allowed(p, FLAG(p, P_LOOP_OK), "set the loop state of", "loop state is not supported")) return true;
	if (v->i < LOOP_NONE || v->i > LOOP_PLAYLIST) return warn("mpris: cannot set loopState to the unknown value %d", v->i), true;
	if (v->i == o->v[slot].i) return true;
	busobj_set(p->pl, "LoopStatus", "s", loop_enums[v->i].name);
	update(p, slot, v_int(v->i));
	return true;
}
static bool set_rate(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (v->d == o->v[slot].d) return true;
	if (!allowed(p, v->d >= o->v[P_MIN_RATE].d && v->d <= o->v[P_MAX_RATE].d, "set the rate of", "it is outside of minRate and maxRate")) return true;
	busobj_set(p->pl, "Rate", "d", v->d);
	pos_rebase(p);
	update(p, slot, v_real(v->d));
	return true;
}
static bool set_shuffle(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (!allowed(p, FLAG(p, P_SHUFFLE_OK), "set shuffle of", "shuffle is not supported")) return true;
	if (!allowed(p, FLAG(p, P_CAN_CONTROL), "set shuffle of", "canControl is false")) return true;
	busobj_set(p->pl, "Shuffle", "b", (int) v->b);
	update(p, slot, v_bool(v->b));
	return true;
}
static bool set_fullscreen(QObj* o, int slot, const Val* v) {
	Player* p = (Player*) o;
	if (!allowed(p, FLAG(p, P_CAN_FULLSCREEN), "set fullscreen of", "canSetFullscreen is false")) return true;
	busobj_set(p->app, "Fullscreen", "b", (int) v->b);
	update(p, slot, v_bool(v->b));
	return true;
}

static JSValue m_raise(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	if (allowed(p, FLAG(p, P_CAN_RAISE), "raise", "canRaise is false")) busobj_call(p->app, "Raise", NULL, NULL, NULL);
	return JS_UNDEFINED;
}
static JSValue m_quit(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	if (allowed(p, FLAG(p, P_CAN_QUIT), "quit", "canQuit is false")) busobj_call(p->app, "Quit", NULL, NULL, NULL);
	return JS_UNDEFINED;
}
static JSValue m_open_uri(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	char* s = js_cstr(ARG(0));
	if (p->pl) busobj_call(p->pl, "OpenUri", NULL, NULL, "s", s);
	free(s);
	return JS_UNDEFINED;
}
static JSValue m_next(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	if (allowed(p, FLAG(p, P_CAN_NEXT), "call next() on", "canGoNext is false")) player_call(p, "Next");
	return JS_UNDEFINED;
}
static JSValue m_previous(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	if (allowed(p, FLAG(p, P_CAN_PREV), "call previous() on", "canGoPrevious is false")) player_call(p, "Previous");
	return JS_UNDEFINED;
}
static JSValue m_seek(QObj* o, int argc, JSValueConst* argv) {
	Player* p = (Player*) o;
	if (allowed(p, FLAG(p, P_CAN_SEEK), "seek", "canSeek is false")) busobj_call(p->pl, "Seek", NULL, NULL, "x", (int64_t) to_us(js_num(ARG(0))));
	return JS_UNDEFINED;
}
static JSValue m_play(QObj* o, int argc, JSValueConst* argv) { return change_state((Player*) o, PLAYING), JS_UNDEFINED; }
static JSValue m_pause(QObj* o, int argc, JSValueConst* argv) { return change_state((Player*) o, PAUSED), JS_UNDEFINED; }
static JSValue m_stop(QObj* o, int argc, JSValueConst* argv) { return change_state((Player*) o, STOPPED), JS_UNDEFINED; }
static JSValue m_toggle(QObj* o, int argc, JSValueConst* argv) { return change_state((Player*) o, o->v[P_IS_PLAYING].b ? PAUSED : PLAYING), JS_UNDEFINED; }

// ---- MprisPlayer ----------------------------------------------------------
static void player_init(QObj* o) {
	slot_store(o, P_META, v_js(JS_NewObject(js)));
	slot_store(o, P_SCHEMES, v_js(js_array()));
	slot_store(o, P_MIMES, v_js(js_array()));
	obj_connect(o, P_POS, on_pos_changed, NULL);
}
static void player_stop(Player* p) {
	timer_stop(&p->settle);
	loop_defer_cancel(on_retry, p);
	bus_cancel(&p->get_pos);
	bus_cancel(&p->get_meta);
	busobj_free(p->app);
	busobj_free(p->pl);
	p->app = p->pl = NULL;
	p->seeked = sd_bus_slot_unref(p->seeked);
	if (p->e) p->e->p = NULL;
	p->e = NULL;
}
static void player_destroy(QObj* o) {
	Player* p = (Player*) o;
	player_stop(p);
	free(p->owner);
	free(p->trackid);
	free(p->url);
	free(p->title);
	free(p->meta_key);
}
static const PropDef player_props[] = {
	{P_CAN_CONTROL, "canControl", T_BOOL, PF_RO},
	{P_CAN_PLAY, "canPlay", T_BOOL, PF_RO},
	{P_CAN_PAUSE, "canPause", T_BOOL, PF_RO},
	{P_CAN_TOGGLE, "canTogglePlaying", T_BOOL, PF_RO},
	{P_CAN_SEEK, "canSeek", T_BOOL, PF_RO},
	{P_CAN_NEXT, "canGoNext", T_BOOL, PF_RO},
	{P_CAN_PREV, "canGoPrevious", T_BOOL, PF_RO},
	{P_CAN_QUIT, "canQuit", T_BOOL, PF_RO},
	{P_CAN_RAISE, "canRaise", T_BOOL, PF_RO},
	{P_CAN_FULLSCREEN, "canSetFullscreen", T_BOOL, PF_RO},
	{P_IDENTITY, "identity", T_STR, PF_RO},
	{P_DESKTOP, "desktopEntry", T_STR, PF_RO},
	{P_NAME, "dbusName", T_STR, PF_RO},
	{P_POS, "position", T_REAL, .refresh = pos_refresh, .set = set_pos},
	{P_POS_OK, "positionSupported", T_BOOL, PF_RO},
	{P_LEN, "length", T_REAL, PF_RO, .refresh = len_refresh},
	{P_LEN_OK, "lengthSupported", T_BOOL, PF_RO},
	{P_VOL, "volume", T_REAL, .def = 1, .set = set_volume},
	{P_VOL_OK, "volumeSupported", T_BOOL, PF_RO},
	{P_META, "metadata", T_VAR, PF_RO},
	{P_UID, "uniqueId", T_INT, PF_RO},
	{P_TITLE, "trackTitle", T_STR, PF_RO},
	{P_ARTIST, "trackArtist", T_STR, PF_RO},
	{P_ARTISTS, "trackArtists", T_STR, PF_RO},
	{P_ALBUM, "trackAlbum", T_STR, PF_RO},
	{P_ALBUM_ARTIST, "trackAlbumArtist", T_STR, PF_RO},
	{P_ART, "trackArtUrl", T_STR, PF_RO},
	{P_STATE, "playbackState", T_INT, .set = set_state},
	{P_IS_PLAYING, "isPlaying", T_BOOL, .set = set_playing},
	{P_LOOP, "loopState", T_INT, .set = set_loop},
	{P_LOOP_OK, "loopSupported", T_BOOL, PF_RO},
	{P_RATE, "rate", T_REAL, .def = 1, .set = set_rate},
	{P_MIN_RATE, "minRate", T_REAL, PF_RO, .def = 1},
	{P_MAX_RATE, "maxRate", T_REAL, PF_RO, .def = 1},
	{P_SHUFFLE, "shuffle", T_BOOL, .set = set_shuffle},
	{P_SHUFFLE_OK, "shuffleSupported", T_BOOL, PF_RO},
	{P_FULLSCREEN, "fullscreen", T_BOOL, .set = set_fullscreen},
	{P_SCHEMES, "supportedUriSchemes", T_VAR, PF_RO},
	{P_MIMES, "supportedMimeTypes", T_VAR, PF_RO},
	{P_TICK, "_positionTick", T_INT, PF_RO},
};
static const SigDef player_sigs[] = {{"trackChanged"}, {"postTrackChanged"}};
static const MethodDef player_methods[] = {
	{"raise", m_raise, 0}, {"quit", m_quit, 0}, {"openUri", m_open_uri, 1}, {"next", m_next, 0}, {"previous", m_previous, 0},
	{"seek", m_seek, 1}, {"play", m_play, 0}, {"pause", m_pause, 0}, {"stop", m_stop, 0}, {"togglePlaying", m_toggle, 0}
};
static TypeDef t_player = {
	.name = "MprisPlayer", .module = MODULE, .fl = TF_UNCREATABLE, .size = sizeof(Player), .nslots = P_NSLOTS,
	PROPS(player_props), SIGS(player_sigs), METHODS(player_methods), .init = player_init, .destroy = player_destroy
};

// ---- Bus names ------------------------------------------------------------
static QObj* mpris;

static void entry_drop_player(Entry* e) {
	Player* p = e->p;
	if (!p) return;
	player_stop(p);
	bool listed = e->listed;
	e->listed = false;
	if (listed) model_remove(players, &p->o);
	obj_delete_later(&p->o);
}
static void entry_free(Entry* e) {
	for (int i = 0; i < entries.n; i++)
		if (entries.d[i] == e) { vec_del(&entries, i); break; }
	bus_unwatch(e->w);
	free(e->name);
	free(e);
}
static void on_owner(void* ud, const char* owner) {
	Entry* e = ud;
	entry_drop_player(e); // a new owner is a new player
	if (!*owner) return entry_free(e);
	Player* p = e->p = (Player*) obj_new(&t_player, mpris);
	p->e = e;
	p->owner = xstrdup(owner);
	set_str(&p->o, P_NAME, e->name);
	char* s = xasprintf("type='signal',sender='%s',path='" OBJ_PATH "',interface='" PLAYER "',member='Seeked'", owner);
	sd_bus_add_match_async(bus_session(), &p->seeked, s, on_seeked, on_match, p);
	free(s);
	start_props(p);
}
static void name_add(const char* name) {
	if (!starts_with(name, ROOT) || entries.n >= MAX_PLAYERS) return;
	for (int i = 0; i < entries.n; i++)
		if (!strcmp(entries.d[i]->name, name)) return;
	Entry* e = xcalloc(1, sizeof *e);
	e->name = xstrdup(name);
	vec_push(&entries, e);
	e->w = bus_watch_name(bus_session(), name, on_owner, e);
}
static int on_name(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *name, *old, *new, *from = sd_bus_message_get_sender(m);
	if (from && !strcmp(from, DBUS) && sd_bus_message_read(m, "sss", &name, &old, &new) > 0 && *new) name_add(name);
	return 0;
}
static void on_names(void* ud, sd_bus_message* m, const char* error) {
	const char* s;
	if (error) return warn("mpris: listing the bus names failed: %s", error);
	if (sd_bus_message_enter_container(m, 'a', "s") <= 0) return;
	while (sd_bus_message_read_basic(m, 's', &s) > 0) name_add(s);
}

// ---- Enums ----------------------------------------------------------------
static JSValue enum_str(const EnumDef* e, int n, JSValueConst v) {
	double d = js_num(v);
	for (int i = 0; i < n; i++)
		if (e[i].v == d) return js_str(e[i].name);
	return js_str("Unknown Status");
}
static JSValue m_state_str(QObj* o, int argc, JSValueConst* argv) { return enum_str(state_enums, LEN(state_enums), ARG(0)); }
static JSValue m_loop_str(QObj* o, int argc, JSValueConst* argv) { return enum_str(loop_enums, LEN(loop_enums), ARG(0)); }
static const MethodDef state_methods[] = {{"toString", m_state_str, 1}}, loop_methods[] = {{"toString", m_loop_str, 1}};
static TypeDef t_state = {
	.name = "MprisPlaybackState", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(state_enums), METHODS(state_methods)
};
static TypeDef t_loop = {
	.name = "MprisLoopState", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), ENUMS(loop_enums), METHODS(loop_methods)
};

// ---- Mpris ----------------------------------------------------------------
enum { M_PLAYERS, M_NSLOTS };
static void mpris_init(QObj* o) {
	mpris = o;
	players = model_new(o);
	slot_store(o, M_PLAYERS, v_obj(players));
	sd_bus* b = bus_session();
	if (!b) return warn("mpris: no session bus, media players will not be found");
	// The match goes first, so no name can appear between it and the list.
	sd_bus_add_match_async(b, &names_match, "type='signal',sender='" DBUS "',path='/org/freedesktop/DBus',interface='" DBUS "',member='NameOwnerChanged',arg0namespace='" ROOT "'", on_name, on_match, NULL);
	bus_call(b, DBUS, "/org/freedesktop/DBus", DBUS, "ListNames", on_names, &list_tag, NULL);
}
static void mpris_destroy(QObj* o) {
	bus_cancel(&list_tag);
	names_match = sd_bus_slot_unref(names_match);
	while (entries.n) {
		if (entries.d[0]->p) player_stop(entries.d[0]->p);
		entry_free(entries.d[0]);
	}
	vec_free(&entries);
	mpris = players = NULL;
}
static const PropDef mpris_props[] = {{M_PLAYERS, "players", T_OBJ, PF_RO}};
static TypeDef t_mpris = {
	.name = "Mpris", .module = MODULE, .fl = TF_SINGLETON, .size = sizeof(QObj), .nslots = M_NSLOTS,
	PROPS(mpris_props), .init = mpris_init, .destroy = mpris_destroy
};

void reg_mpris(void) {
	type_register(&t_player);
	type_register(&t_mpris);
	type_register(&t_state);
	type_register(&t_loop);
}
