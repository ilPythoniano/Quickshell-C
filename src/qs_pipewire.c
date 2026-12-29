// Quickshell.Services.Pipewire: nodes, links, volumes, default devices and peak metering.
//
// The Pipewire singleton owns the connection. libpipewire is loaded at run time; its loop is an epoll fd
// that our loop polls. All callbacks run inside pw_poll().
#include "engine.h"
#include "loop.h"
#include "modules.h"
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <unistd.h>
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>
#include <spa/param/route.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#include <spa/pod/parser.h>
#include <spa/utils/json-core.h>

enum { P_NODES, P_LINKS, P_GROUPS, P_SINK, P_SOURCE, P_CSINK, P_CSOURCE, P_READY, P_NSLOTS };
enum { N_ID, N_NAME, N_DESC, N_NICK, N_SINK, N_STREAM, N_TYPE, N_PROPS, N_AUDIO, N_READY, N_NSLOTS };
enum { A_MUTED, A_VOLUME, A_CHANNELS, A_VOLUMES, A_NSLOTS };
enum { L_ID, L_TARGET, L_SOURCE, L_STATE, L_NSLOTS };
enum { G_TARGET, G_SOURCE, G_STATE, G_NSLOTS };
enum { LT_NODE, LT_GROUPS, LT_NSLOTS };
enum { OT_OBJECTS, OT_NSLOTS };
enum { PM_NODE, PM_ENABLED, PM_PEAKS, PM_PEAK, PM_CHANNELS, PM_NSLOTS };

enum { NT_AUDIO = 1, NT_VIDEO = 2, NT_STREAM = 4, NT_SOURCE = 8, NT_SINK = 16 };

static TypeDef t_pipewire, t_node, t_audio, t_link, t_group;

// ---- libpipewire ----------------------------------------------------------
#define PW_SYMS(X) \
	X(init) X(deinit) X(loop_new) X(loop_destroy) X(context_new) X(context_destroy) X(context_connect) \
	X(core_disconnect) X(proxy_destroy) X(properties_new) X(stream_new) X(stream_destroy) \
	X(stream_add_listener) X(stream_connect) X(stream_dequeue_buffer) X(stream_queue_buffer) \
	X(link_state_as_string)
static struct {
#define X(n) __typeof__(&pw_##n) n;
	PW_SYMS(X)
#undef X
} P;

static bool lib_load(void) {
	static int state; // 0 untried, 1 loaded, -1 unavailable
	if (state) return state > 0;
	state = -1;
	void* h = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
	if (!h) {
		warn("PipeWire is not available: %s", dlerror());
		return false;
	}
#define X(n) \
	if (!(P.n = (__typeof__(P.n)) dlsym(h, "pw_" #n))) { \
		warn("PipeWire is not usable: missing symbol pw_" #n); \
		dlclose(h); \
		return false; \
	}
	PW_SYMS(X)
#undef X
	state = 1;
	return true;
}

// ---- State ----------------------------------------------------------------
enum { MAXCH = 128 };
typedef struct { int n; float v[MAXCH]; } Vols;
typedef struct { int n; int v[MAXCH]; } Chans;
typedef struct { Vols vol; Chans ch; bool mute; float step; } VolProps;

// A remote object, bound to a proxy while something references it. id 0: gone from the server.
typedef struct Px Px;
typedef struct { const char* iface; uint32_t ver; void (*bound)(Px* x); void (*unbound)(Px* x); } PxOps;
struct Px {
	const PxOps* ops;
	uint32_t id, perms;
	int refs;
	struct pw_proxy* p;
	struct spa_hook hook;
};

typedef struct { int dev, idx; bool present, staged; VolProps props; } Route;
typedef struct Device {
	Px px;
	Vec(Route) routes;
	bool staging, waiting, responded;
} Device;
typedef struct Node Node;
typedef struct { QObj o; Node* node; Vols vol, server, dev, wait; Chans ch; float step; } Audio;
struct Node {
	QObj o;
	Px px;
	uint64_t serial;
	Device* dev;
	int route, seq;
	bool monitor, pro, removed;
	Audio* audio;
};
typedef struct { QObj o; Px px; uint32_t out, in; bool removed; } Link;
typedef struct { QObj o; uint32_t out, in; int refs; Vec(Link*) links; Link* tracked; bool removed; } Group;
typedef struct { QObj o; Vec(QObj*) held;  unsigned gen; } Tracker;
typedef struct Monitor {
	QObj o;
	Node* node; // referenced
	struct pw_stream* stream;
	struct spa_hook hook;
	int nch;
	// Results of stream callbacks, published after the loop iteration: handlers may destroy the stream.
	bool dirty, complained;
	Chans ch, shown_ch;
	Vols peaks, shown;
	float peak;
} Monitor;

static struct {
	QObj* o; // the Pipewire singleton
	struct pw_loop* loop;
	struct pw_context* ctx;
	struct pw_core* core;
	struct pw_registry* reg;
	struct spa_hook core_hook, reg_hook;
	FdSrc* src;
	FileWatch* watch;
	Tmr retry;
	double delay;
	int seq, stage; // of the initial synchronisation: 0 objects, 1 metadata, 2 done
	bool inited, failing;
	Vec(Node*) nodes;
	Vec(Link*) links;
	Vec(Group*) groups;
	Vec(Device*) devs;
	Px* meta; // the metadata object named "default"
	char* def_name[4]; // the node may not exist
} pw;
static Vec(Tracker*) trackers;
static Vec(QObj*) ltrackers;
static Vec(Monitor*) monitors;

// Walks a vector that signal handlers may shrink or extend.
#define EACH(i, vec) for (int i = (vec).n; i-- > 0;) if (i < (vec).n)

static void put(QObj* o, int slot, Val v) { // like set_val, past the QML-facing `set`
	if (!obj_alive(o) || val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v);
		return;
	}
	slot_store(o, slot, v);
	slot_notify(o, slot);
}
static void changed(QObj* o, int slot) {
	if (obj_alive(o)) slot_notify(o, slot);
}
static void put_str(QObj* o, int slot, const char* s) { slot_store(o, slot, v_str(str_new(s))); }
static QObj* model(int slot) { return pw.o && obj_alive(pw.o) ? slot_obj(pw.o, slot) : NULL; }
static void unmodel(int slot, QObj* item) {
	QObj* m = model(slot);
	if (m) model_remove(m, item);
}
static bool parse_int(const char* s, int* out) {
	char* end;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (end == s || *end || errno || v < INT32_MIN || v > INT32_MAX) return false;
	*out = (int) v;
	return true;
}
static Node* node_by_id(uint32_t id) {
	for (int i = 0; i < pw.nodes.n; i++)
		if (pw.nodes.d[i]->px.id == id) return pw.nodes.d[i];
	return NULL;
}
static Node* node_by_name(const char* name) {
	for (int i = 0; *name && i < pw.nodes.n; i++)
		if (!strcmp(str_c(pw.nodes.d[i]->o.v[N_NAME].s), name)) return pw.nodes.d[i];
	return NULL;
}
static bool vols_eq(const Vols* a, const Vols* b) {
	if (a->n != b->n) return false;
	for (int i = 0; i < a->n; i++)
		if (a->v[i] != b->v[i]) return false;
	return true;
}
static bool chans_eq(const Chans* a, const Chans* b) { return a->n == b->n && !memcmp(a->v, b->v, (size_t) a->n * sizeof(int)); }
static JSValue vols_js(const Vols* a) {
	JSValue j = js_array();
	for (int i = 0; i < a->n; i++) js_push(j, JS_NewFloat64(js, (double) a->v[i]));
	return j;
}
static JSValue chans_js(const Chans* a) {
	JSValue j = js_array();
	for (int i = 0; i < a->n; i++) js_push(j, JS_NewInt32(js, a->v[i]));
	return j;
}

// ---- Binding --------------------------------------------------------------
static void px_bind(Px* x) {
	if (x->p || !x->id || !pw.reg) return;
	x->p = pw_registry_bind(pw.reg, x->id, x->ops->iface, x->ops->ver, 0);
	if (!x->p) return;
	spa_zero(x->hook);
	x->ops->bound(x);
}
static void px_unbind(Px* x) {
	if (!x->p) return;
	struct pw_proxy* p = x->p;
	spa_hook_remove(&x->hook);
	x->p = NULL; // first: a signal handler may bind it again
	P.proxy_destroy(p);
	x->ops->unbound(x);
}
static void px_ref(Px* x) {
	if (x->refs++ == 0) px_bind(x);
}
static void px_unref(Px* x) {
	if (x->refs > 0 && --x->refs == 0) px_unbind(x);
}
static void px_gone(Px* x) {
	x->id = 0; // first: a signal handler must not bind it again
	px_unbind(x);
}

// ---- Volume properties ----------------------------------------------------
static int pod_words(const struct spa_pod_prop* p, uint32_t type, void* out) { // array of 32-bit values
	if (!p || !spa_pod_is_array(&p->value) || SPA_POD_ARRAY_VALUE_TYPE(&p->value) != type ||
	    SPA_POD_ARRAY_VALUE_SIZE(&p->value) != 4)
		return 0;
	int n = MIN((int) SPA_POD_ARRAY_N_VALUES(&p->value), MAXCH);
	if (n > 0) memcpy(out, SPA_POD_ARRAY_VALUES(&p->value), (size_t) n * 4);
	return MAX(n, 0);
}
static void props_parse(const struct spa_pod* pod, VolProps* r) {
	*r = (VolProps) {.step = -1};
	if (!pod || !spa_pod_is_object(pod)) return;
	r->vol.n = pod_words(spa_pod_find_prop(pod, NULL, SPA_PROP_channelVolumes), SPA_TYPE_Float, r->vol.v);
	for (int i = 0; i < r->vol.n; i++) r->vol.v[i] = cbrtf(r->vol.v[i]);
	r->ch.n = pod_words(spa_pod_find_prop(pod, NULL, SPA_PROP_channelMap), SPA_TYPE_Id, r->ch.v);
	if (!r->ch.n && r->vol.n && r->vol.n <= 8) {
		enum { MO = SPA_AUDIO_CHANNEL_MONO, FL = SPA_AUDIO_CHANNEL_FL, FR = SPA_AUDIO_CHANNEL_FR, FC = SPA_AUDIO_CHANNEL_FC,
			LF = SPA_AUDIO_CHANNEL_LFE, SL = SPA_AUDIO_CHANNEL_SL, SR = SPA_AUDIO_CHANNEL_SR, RL = SPA_AUDIO_CHANNEL_RL,
			RR = SPA_AUDIO_CHANNEL_RR };
		static const int maps[8][8] = {{MO}, {FL, FR}, {FL, FR, LF}, {FL, FR, RL, RR}, {FL, FR, FC, SL, SR},
		    {FL, FR, FC, LF, SL, SR}, {FL, FR, FC, RL, RR, SL, SR}, {FL, FR, FC, LF, RL, RR, SL, SR}};
		r->ch.n = r->vol.n;
		memcpy(r->ch.v, maps[r->vol.n - 1], sizeof(maps[0]));
	}
	const struct spa_pod_prop* p = spa_pod_find_prop(pod, NULL, SPA_PROP_mute);
	if (p) spa_pod_get_bool(&p->value, &r->mute);
	p = spa_pod_find_prop(pod, NULL, SPA_PROP_volumeStep);
	if (p) spa_pod_get_float(&p->value, &r->step);
}
// Builds a Props object holding either volumes or the mute flag.
static struct spa_pod* props_build(struct spa_pod_builder* b, const Vols* v, bool mute) {
	if (!v) return spa_pod_builder_add_object(b, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props, SPA_PROP_mute, SPA_POD_Bool(mute));
	float cubed[MAXCH];
	for (int i = 0; i < v->n; i++) cubed[i] = v->v[i] * v->v[i] * v->v[i];
	return spa_pod_builder_add_object(b, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props, SPA_PROP_channelVolumes,
	    SPA_POD_Array(sizeof(float), SPA_TYPE_Float, (uint32_t) v->n, cubed));
}

// ---- Devices --------------------------------------------------------------
// The volume of a hardware node belongs to the active route of its device.
static void audio_update(Audio* a, const VolProps* p);
static void audio_device_ready(Audio* a);

static Route* route_find(Device* d, int dev) {
	for (int i = 0; i < d->routes.n; i++)
		if (d->routes.d[i].dev == dev) return &d->routes.d[i];
	return NULL;
}
static bool node_uses_device(const Node* n) {
	if (!n->dev || n->pro || n->route == -1) return false;
	Route* r = route_find(n->dev, n->route);
	return r && r->present;
}
static void dev_info(void* ud, const struct pw_device_info* info) {
	Device* d = ud;
	if (!(info->change_mask & PW_DEVICE_CHANGE_MASK_PARAMS)) return;
	for (uint32_t i = 0; i < info->n_params; i++) {
		if (info->params[i].id != SPA_PARAM_Route) continue;
		if ((info->params[i].flags & SPA_PARAM_INFO_READWRITE) == SPA_PARAM_INFO_READWRITE) {
			for (int k = 0; k < d->routes.n; k++) d->routes.d[k].staged = false;
			d->staging = d->responded = false;
			pw_device_enum_params((struct pw_device*) d->px.p, 0, SPA_PARAM_Route, 0, UINT32_MAX, NULL);
		} else warn("Unable to enumerate route param for PipeWire device %u: no read+write permission.", d->px.id);
		break;
	}
}
static void dev_param(void* ud, int seq, uint32_t id, uint32_t index, uint32_t next, const struct spa_pod* param) {
	Device* d = ud;
	if (id != SPA_PARAM_Route || !param) return;
	if (!d->responded) {
		d->responded = true;
		if (d->waiting) {
			d->waiting = false;
			EACH(i, pw.nodes) if (pw.nodes.d[i]->dev == d && pw.nodes.d[i]->audio) audio_device_ready(pw.nodes.d[i]->audio);
		}
	}
	int dev = 0, idx = 0;
	struct spa_pod* props = NULL;
	if (spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamRoute, NULL, SPA_PARAM_ROUTE_device, SPA_POD_Int(&dev),
	        SPA_PARAM_ROUTE_index, SPA_POD_Int(&idx), SPA_PARAM_ROUTE_props, SPA_POD_OPT_PodObject(&props)) < 0)
		return;
	Route* r = route_find(d, dev);
	if (!r) {
		vec_push(&d->routes, ((Route) {.dev = dev}));
		r = &d->routes.d[d->routes.n - 1];
	}
	r->idx = idx;
	r->present = r->staged = d->staging = true;
	props_parse(props, &r->props);
	VolProps p = r->props;
	EACH(i, pw.nodes) {
		Node* n = pw.nodes.d[i];
		if (n->dev == d && n->audio && n->route == dev && node_uses_device(n)) audio_update(n->audio, &p);
	}
}
static const struct pw_device_events dev_events = {.version = PW_VERSION_DEVICE_EVENTS, .info = dev_info, .param = dev_param};
static void dev_bound(Px* x) {
	pw_device_add_listener((struct pw_device*) x->p, &x->hook, &dev_events, container_of(x, Device, px));
}
static void dev_unbound(Px* x) {
	Device* d = container_of(x, Device, px);
	for (int i = 0; i < d->routes.n; i++) d->routes.d[i].present = d->routes.d[i].staged = false; // volumes stay known
	d->staging = d->waiting = false;
}
static const PxOps dev_ops = {PW_TYPE_INTERFACE_Device, PW_VERSION_DEVICE, dev_bound, dev_unbound};
static void dev_prune(Device* d) { // routes missing from the last enumeration are no longer active
	if (!d->staging) return;
	for (int i = 0; i < d->routes.n; i++) d->routes.d[i].present &= d->routes.d[i].staged;
}
static bool dev_set(Device* d, int dev, const Vols* v, bool mute) {
	Route* r = route_find(d, dev);
	if (!d->px.p || !r || !r->present) {
		err("Tried to change properties of route device %d of PipeWire device %u, which is not %s.", dev, d->px.id,
		    d->px.p ? "an active route" : "bound");
		return false;
	}
	uint8_t b1[1024], b2[2048];
	struct spa_pod_builder pb = SPA_POD_BUILDER_INIT(b1, sizeof(b1)), rb = SPA_POD_BUILDER_INIT(b2, sizeof(b2));
	struct spa_pod* props = props_build(&pb, v, mute);
	struct spa_pod* route = spa_pod_builder_add_object(&rb, SPA_TYPE_OBJECT_ParamRoute, SPA_PARAM_Route,
	    SPA_PARAM_ROUTE_device, SPA_POD_Int(dev), SPA_PARAM_ROUTE_index, SPA_POD_Int(r->idx),
	    SPA_PARAM_ROUTE_props, SPA_POD_PodObject(props), SPA_PARAM_ROUTE_save, SPA_POD_Bool(true));
	pw_device_set_param((struct pw_device*) d->px.p, SPA_PARAM_Route, 0, route);
	return true;
}
static void dev_remove(Device* d) {
	for (int i = 0; i < pw.devs.n; i++)
		if (pw.devs.d[i] == d) {
			vec_del(&pw.devs, i);
			break;
		}
	for (int i = 0; i < pw.nodes.n; i++)
		if (pw.nodes.d[i]->dev == d) pw.nodes.d[i]->dev = NULL;
	px_gone(&d->px);
	vec_free(&d->routes);
	free(d);
}

// ---- Node audio -----------------------------------------------------------
static float audio_average(const Audio* a) {
	float t = 0;
	for (int i = 0; i < a->vol.n; i++) t += a->vol.v[i];
	return a->vol.n ? t / (float) a->vol.n : 0;
}
static void audio_notify_volumes(Audio* a) {
	slot_store(&a->o, A_VOLUME, v_real((double) audio_average(a)));
	slot_notify(&a->o, A_VOLUME);
	changed(&a->o, A_VOLUMES);
}
static void audio_update(Audio* a, const VolProps* p) {
	if (p->vol.n != p->ch.n) {
		warn("Cannot update volumes of PipeWire node %u: %d volumes for %d channels.", a->node->px.id, p->vol.n, p->ch.n);
		return;
	}
	bool ch = !chans_eq(&a->ch, &p->ch), vol = !vols_eq(&a->vol, &p->vol);
	a->step = p->step;
	a->ch = p->ch;
	a->vol = a->server = p->vol;
	bool mute = a->o.v[A_MUTED].b != p->mute;
	if (mute) slot_store(&a->o, A_MUTED, v_bool(p->mute));
	if (ch) changed(&a->o, A_CHANNELS);
	if (vol) audio_notify_volumes(a);
	if (mute) changed(&a->o, A_MUTED);
}
static void audio_clear(Audio* a) {
	a->vol.n = a->server.n = a->dev.n = a->wait.n = a->ch.n = 0;
	changed(&a->o, A_CHANNELS);
	audio_notify_volumes(a);
}
static void node_set_props(Node* n, const Vols* v, bool mute) {
	uint8_t buf[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
	pw_node_set_param((struct pw_node*) n->px.p, SPA_PARAM_Props, 0, props_build(&b, v, mute));
}
static bool audio_set_muted(QObj* o, int slot, const Val* v) {
	Audio* a = (Audio*) o;
	Node* n = a->node;
	if (!n || !n->px.p) {
		err("Tried to change mute state of PipeWire node %s, which is not bound.", n ? str_c(n->o.v[N_NAME].s) : "?");
		return false;
	}
	if (v->b == o->v[A_MUTED].b) return true;
	if (node_uses_device(n)) {
		if (!dev_set(n->dev, n->route, NULL, v->b)) return false;
	} else node_set_props(n, NULL, v->b);
	put(o, A_MUTED, v_bool(v->b));
	return true;
}
static bool audio_apply(Audio* a, Vols v) {
	Node* n = a->node;
	if (!n || !n->px.p) {
		err("Tried to change volumes of PipeWire node %s, which is not bound.", n ? str_c(n->o.v[N_NAME].s) : "?");
		return false;
	}
	for (int i = 0; i < v.n; i++)
		if (!(v.v[i] >= 0)) v.v[i] = 0; // also catches NaN
	if (vols_eq(&v, &a->vol)) return true;
	if (v.n != a->vol.n) {
		err("Tried to set %d volumes on PipeWire node %s, which has %d channels.", v.n, str_c(n->o.v[N_NAME].s), a->vol.n);
		return false;
	}
	if (!node_uses_device(n)) node_set_props(n, &v, false);
	else if (n->dev->waiting) a->wait = v; // one change at a time: devices answer slowly
	else {
		// Changes below the hardware step would be rounded away and reported back as no change.
		bool significant = !a->server.n || a->step == -1;
		for (int i = 0; i < a->server.n && !significant; i++) significant = v.v[i] == 0 || fabsf(v.v[i] - a->server.v[i]) >= a->step;
		if (significant) {
			if (!dev_set(n->dev, n->route, &v, false)) return false;
			a->dev = v;
			n->dev->waiting = true;
		}
	}
	a->vol = v;
	audio_notify_volumes(a);
	return true;
}
static void audio_device_ready(Audio* a) {
	if (!a->wait.n) return;
	if (!vols_eq(&a->wait, &a->dev) && dev_set(a->node->dev, a->node->route, &a->wait, false)) a->dev = a->vol = a->wait;
	a->wait.n = 0;
}
static bool audio_set_volume(QObj* o, int slot, const Val* v) {
	Audio* a = (Audio*) o;
	float want = (float) v->d, avg = audio_average(a), mul = avg == 0 ? 0 : want / avg;
	Vols r = a->vol;
	for (int i = 0; i < r.n; i++) r.v[i] = mul == 0 ? want : r.v[i] * mul;
	return audio_apply(a, r);
}
static bool audio_set_volumes(QObj* o, int slot, const Val* v) {
	JSValueConst j = val_js(v);
	if (!JS_IsArray(j)) {
		warn("PwNodeAudio.volumes must be a list of numbers.");
		return false;
	}
	int n = js_len(j);
	Vols r = {.n = MIN(n, MAXCH)};
	for (int i = 0; i < r.n; i++) {
		JSValue e = js_at(j, i);
		r.v[i] = (float) js_num(e);
		JS_FreeValue(js, e);
	}
	return audio_apply((Audio*) o, r);
}
static JSValue audio_js_volumes(QObj* o, int slot) { return vols_js(&((Audio*) o)->vol); }
static JSValue audio_js_channels(QObj* o, int slot) { return chans_js(&((Audio*) o)->ch); }
static void audio_init(QObj* o) { ((Audio*) o)->step = -1; }
static const PropDef audio_props[] = {
    {A_MUTED, "muted", T_BOOL, .set = audio_set_muted},
    {A_VOLUME, "volume", T_REAL, .set = audio_set_volume},
    {A_CHANNELS, "channels", T_VAR, PF_RO, .js_get = audio_js_channels},
    {A_VOLUMES, "volumes", T_VAR, .set = audio_set_volumes, .js_get = audio_js_volumes},
};
static TypeDef t_audio = {.name = "PwNodeAudio", .module = "Quickshell.Services.Pipewire", .size = sizeof(Audio), .nslots = A_NSLOTS,
    PROPS(audio_props), .fl = TF_UNCREATABLE, .init = audio_init};

// ---- Nodes ----------------------------------------------------------------
static int item_cmp(const void* a, const void* b) {
	return strcmp((*(const struct spa_dict_item* const*) a)->key, (*(const struct spa_dict_item* const*) b)->key);
}
static JSValue dict_js(const struct spa_dict* d) { // keys sorted, like QVariantMap
	JSValue j = JS_NewObject(js);
	uint32_t n = d ? d->n_items : 0;
	const struct spa_dict_item** it = xcalloc(n + 1, sizeof(*it));
	for (uint32_t i = 0; i < n; i++) it[i] = &d->items[i];
	qsort(it, n, sizeof(*it), item_cmp);
	for (uint32_t i = 0; i < n; i++) js_set(j, it[i]->key, js_str(it[i]->value ? it[i]->value : ""));
	free(it);
	return j;
}
static void node_info(void* ud, const struct pw_node_info* info) {
	Node* n = ud;
	if (info->change_mask & PW_NODE_CHANGE_MASK_PROPS && info->props) {
		const char* s = spa_dict_lookup(info->props, "device.profile.pro");
		n->pro = s && spa_atob(s);
		if (n->dev && (s = spa_dict_lookup(info->props, "card.profile.device"))) {
			int id = 0;
			if (!parse_int(s, &id)) err("PipeWire node %u has a card.profile.device that is not an integer: %s", n->px.id, s);
			n->route = id;
			Route* r = route_find(n->dev, id);
			if (n->audio && r) {
				VolProps p = r->props;
				audio_update(n->audio, &p);
			}
		}
		slot_store(&n->o, N_PROPS, v_js(dict_js(info->props)));
		changed(&n->o, N_PROPS);
	}
	if (!n->px.p) return; // a handler dropped the last reference
	if (n->audio && info->change_mask & PW_NODE_CHANGE_MASK_PARAMS)
		for (uint32_t i = 0; i < info->n_params; i++) {
			if (info->params[i].id != SPA_PARAM_Props) continue;
			if ((info->params[i].flags & SPA_PARAM_INFO_READWRITE) == SPA_PARAM_INFO_READWRITE)
				pw_node_enum_params((struct pw_node*) n->px.p, 0, SPA_PARAM_Props, 0, UINT32_MAX, NULL);
			else warn("Unable to enumerate props param for PipeWire node %u: no read+write permission.", n->px.id);
		}
	if (!n->o.v[N_READY].b && !n->seq) n->seq = pw_core_sync(pw.core, n->px.id, 0);
}
static void node_param(void* ud, int seq, uint32_t id, uint32_t index, uint32_t next, const struct spa_pod* param) {
	Node* n = ud;
	if (!n->audio || id != SPA_PARAM_Props || index != 0 || node_uses_device(n)) return;
	VolProps p;
	props_parse(param, &p);
	audio_update(n->audio, &p);
}
static const struct pw_node_events node_events = {.version = PW_VERSION_NODE_EVENTS, .info = node_info, .param = node_param};
static void node_bound(Px* x) {
	Node* n = container_of(x, Node, px);
	if (n->dev) px_ref(&n->dev->px);
	pw_node_add_listener((struct pw_node*) x->p, &x->hook, &node_events, n);
}
static void node_unbound(Px* x) {
	Node* n = container_of(x, Node, px);
	Device* d = n->dev;
	n->seq = 0;
	n->route = -1;
	if (d) px_unref(&d->px);
	put(&n->o, N_READY, v_bool(false));
	if (!obj_alive(&n->o)) return;
	slot_store(&n->o, N_PROPS, v_js(JS_NewObject(js)));
	slot_notify(&n->o, N_PROPS);
	if (n->audio) audio_clear(n->audio);
}
static const PxOps node_ops = {PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, node_bound, node_unbound};

static void node_init(QObj* o) {
	Node* n = (Node*) o;
	n->px.ops = &node_ops;
	n->route = -1;
	slot_store(o, N_PROPS, v_js(JS_NewObject(js)));
}
static void node_remove(Node* n);
static void node_destroy(QObj* o) {
	Node* n = (Node*) o;
	n->audio = NULL; // children are destroyed first
	node_remove(n);
}
static const PropDef node_props[] = {
    {N_ID, "id", T_INT, PF_RO}, {N_NAME, "name", T_STR, PF_RO}, {N_DESC, "description", T_STR, PF_RO},
    {N_NICK, "nickname", T_STR, PF_RO}, {N_SINK, "isSink", T_BOOL, PF_RO}, {N_STREAM, "isStream", T_BOOL, PF_RO},
    {N_TYPE, "type", T_INT, PF_RO}, {N_PROPS, "properties", T_VAR, PF_RO}, {N_AUDIO, "audio", T_OBJ, PF_RO},
    {N_READY, "ready", T_BOOL, PF_RO},
};
static TypeDef t_node = {.name = "PwNode", .module = "Quickshell.Services.Pipewire", .size = sizeof(Node), .nslots = N_NSLOTS,
    PROPS(node_props), .fl = TF_UNCREATABLE, .init = node_init, .destroy = node_destroy};

// ---- Links ----------------------------------------------------------------
static void link_set_state(Link* l, int st) {
	if (!obj_alive(&l->o) || l->o.v[L_STATE].i == st) return;
	put(&l->o, L_STATE, v_int(st));
	EACH(i, pw.groups) if (pw.groups.d[i]->tracked == l) put(&pw.groups.d[i]->o, G_STATE, v_int(st));
}
static void link_info(void* ud, const struct pw_link_info* info) {
	Link* l = ud;
	l->out = info->output_node_id;
	l->in = info->input_node_id;
	if (info->change_mask & PW_LINK_CHANGE_MASK_STATE) link_set_state(l, info->state);
}
static const struct pw_link_events link_events = {.version = PW_VERSION_LINK_EVENTS, .info = link_info};
static void link_bound(Px* x) {
	pw_link_add_listener((struct pw_link*) x->p, &x->hook, &link_events, container_of(x, Link, px));
}
static void link_unbound(Px* x) { link_set_state(container_of(x, Link, px), PW_LINK_STATE_UNLINKED); }
static const PxOps link_ops = {PW_TYPE_INTERFACE_Link, PW_VERSION_LINK, link_bound, link_unbound};
static void link_init(QObj* o) { ((Link*) o)->px.ops = &link_ops; }

// The nodes of a link are looked up when read: they may be announced after it.
static void end_refresh(QObj* o, int slot) {
	bool link = o->type == &t_link;
	uint32_t in = link ? ((Link*) o)->in : ((Group*) o)->in, out = link ? ((Link*) o)->out : ((Group*) o)->out;
	slot_store(o, slot, v_obj((QObj*) node_by_id(slot == (link ? (int) L_TARGET : (int) G_TARGET) ? in : out)));
}
static void group_ref(Group* g) {
	if (g->refs++ || g->removed || !g->links.n) return;
	g->tracked = g->links.d[0];
	px_ref(&g->tracked->px);
	put(&g->o, G_STATE, v_int(g->tracked->o.v[L_STATE].i));
}
static void group_unref(Group* g) {
	if (!g->refs || --g->refs) return;
	Link* l = g->tracked;
	g->tracked = NULL;
	if (l) px_unref(&l->px);
	put(&g->o, G_STATE, v_int(PW_LINK_STATE_UNLINKED));
}
static void link_remove(Link* l);
static void group_remove(Group* g);
static void link_destroy(QObj* o) { link_remove((Link*) o); }
static void group_destroy(QObj* o) {
	group_remove((Group*) o);
	vec_free(&((Group*) o)->links);
}
static const PropDef link_props[] = {
    {L_ID, "id", T_INT, PF_RO}, {L_TARGET, "target", T_OBJ, PF_RO, .refresh = end_refresh},
    {L_SOURCE, "source", T_OBJ, PF_RO, .refresh = end_refresh}, {L_STATE, "state", T_INT, PF_RO, PW_LINK_STATE_UNLINKED},
};
static const PropDef group_props[] = {
    {G_TARGET, "target", T_OBJ, PF_RO, .refresh = end_refresh}, {G_SOURCE, "source", T_OBJ, PF_RO, .refresh = end_refresh},
    {G_STATE, "state", T_INT, PF_RO, PW_LINK_STATE_UNLINKED},
};
static TypeDef t_link = {.name = "PwLink", .module = "Quickshell.Services.Pipewire", .size = sizeof(Link), .nslots = L_NSLOTS,
    PROPS(link_props), .fl = TF_UNCREATABLE, .init = link_init, .destroy = link_destroy};
static TypeDef t_group = {.name = "PwLinkGroup", .module = "Quickshell.Services.Pipewire", .size = sizeof(Group), .nslots = G_NSLOTS,
    PROPS(group_props), .fl = TF_UNCREATABLE, .destroy = group_destroy};

// ---- PwNodeLinkTracker ----------------------------------------------------
static bool ltracker_wants(QObj* t, const Group* g) {
	Node* n = (Node*) slot_obj(t, LT_NODE);
	if (!n || n->removed || (n->o.v[N_SINK].b ? g->in : g->out) != n->px.id) return false;
	Node* target = node_by_id(g->in);
	return !(target && target->monitor);
}
static void ltracker_update(QObj* t) {
	Val v = {.t = T_LIST, .l = xcalloc(1, sizeof(ObjList))};
	for (int i = 0; i < pw.groups.n; i++)
		if (ltracker_wants(t, pw.groups.d[i])) vec_push(v.l, obj_ref(&pw.groups.d[i]->o));
	slot_store(t, LT_GROUPS, v);
	slot_notify(t, LT_GROUPS);
}
static bool set_node(QObj* o, int slot, const Val* v) { // stores without notifying; false: unchanged or invalid
	QObj* n = v && obj_alive(v->o) ? v->o : NULL;
	if (n && n->type != &t_node) {
		warn("%s.node must be a PwNode.", o->type->name);
		return false;
	}
	if (n == slot_obj(o, slot)) return false;
	slot_store(o, slot, v_obj(n));
	return true;
}
static bool ltracker_set_node(QObj* o, int slot, const Val* v) {
	if (!set_node(o, slot, v)) return true;
	ltracker_update(o);
	changed(o, slot);
	return true;
}
static void ltracker_init(QObj* o) {
	singleton(&t_pipewire);
	vec_push(&ltrackers, o);
}
static void ltracker_destroy(QObj* o) {
	for (int i = 0; i < ltrackers.n; i++)
		if (ltrackers.d[i] == o) {
			vec_del(&ltrackers, i);
			break;
		}
}
static const PropDef ltracker_props[] = {{LT_NODE, "node", T_OBJ, .set = ltracker_set_node}, {LT_GROUPS, "linkGroups", T_LIST, PF_RO}};
static TypeDef t_ltracker = {.name = "PwNodeLinkTracker", .module = "Quickshell.Services.Pipewire", .size = sizeof(QObj),
    .nslots = LT_NSLOTS, PROPS(ltracker_props), .init = ltracker_init, .destroy = ltracker_destroy};

// ---- PwObjectTracker ------------------------------------------------------
static void hold(QObj* o, bool on) {
	if (!obj_alive(o)) return;
	if (o->type == &t_node) (on ? px_ref : px_unref)(&((Node*) o)->px);
	else if (o->type == &t_link) (on ? px_ref : px_unref)(&((Link*) o)->px);
	else if (o->type == &t_group) (on ? group_ref : group_unref)((Group*) o);
}
static void tracker_swap(Tracker* t, const ObjList* l) {
	unsigned gen = ++t->gen;
	typeof(t->held) add = {0};
	for (int i = 0; l && i < l->n; i++) vec_push(&add, obj_ref(l->d[i]));
	for (int i = 0; i < add.n; i++) hold(add.d[i], true); // new references first, so that objects in both lists stay bound
	typeof(t->held) old = add;
	if (t->gen == gen) old = t->held, t->held = add; // otherwise a handler has set another list meanwhile
	for (int i = 0; i < old.n; i++) {
		hold(old.d[i], false);
		obj_unref(old.d[i]);
	}
	vec_free(&old);
}
static void tracker_changed(QObj* o, int slot) { tracker_swap((Tracker*) o, o->v[slot].l); }
static void tracker_init(QObj* o) {
	singleton(&t_pipewire);
	vec_push(&trackers, (Tracker*) o);
}
static void tracker_destroy(QObj* o) {
	for (int i = 0; i < trackers.n; i++)
		if (&trackers.d[i]->o == o) {
			vec_del(&trackers, i);
			break;
		}
	tracker_swap((Tracker*) o, NULL);
}
static const PropDef tracker_props[] = {{OT_OBJECTS, "objects", T_LIST, .changed = tracker_changed}};
static TypeDef t_tracker = {.name = "PwObjectTracker", .module = "Quickshell.Services.Pipewire", .size = sizeof(Tracker),
    .nslots = OT_NSLOTS, PROPS(tracker_props), .init = tracker_init, .destroy = tracker_destroy};

static void untrack(QObj* o) { // `o` is about to be destroyed
	EACH(i, trackers) {
		QObj* t = obj_ref(&trackers.d[i]->o);
		for (int guard = 64; guard-- && obj_alive(t);) { // listed more than once
			ObjList* l = t->v[OT_OBJECTS].l;
			int k = l ? l->n : 0;
			while (k-- > 0 && l->d[k] != o) {}
			if (k < 0) break;
			list_remove(t, OT_OBJECTS, o);
		}
		obj_unref(t);
	}
}


// ---- PwNodePeakMonitor ----------------------------------------------------
static void mon_publish(Monitor* m) {
	if (!m->dirty) return;
	m->dirty = false;
	QObj* o = obj_ref(&m->o);
	bool ch = !chans_eq(&m->ch, &m->shown_ch), peaks = !vols_eq(&m->peaks, &m->shown);
	m->shown_ch = m->ch;
	m->shown = m->peaks;
	float peak = m->peak;
	if (ch) changed(o, PM_CHANNELS);
	if (peaks) changed(o, PM_PEAKS);
	put(o, PM_PEAK, v_real((double) peak));
	obj_unref(o);
}
static void mon_zero(Monitor* m, int n) {
	m->peaks = (Vols) {.n = n};
	m->peak = 0;
	m->dirty = true;
}
static void mon_reset(Monitor* m) {
	m->nch = m->ch.n = 0;
	m->complained = false;
	mon_zero(m, 0);
}
static void mon_on_destroy(void* ud) {
	Monitor* m = ud;
	m->stream = NULL;
	spa_hook_remove(&m->hook);
	mon_reset(m);
}
static void mon_on_state(void* ud, enum pw_stream_state old, enum pw_stream_state st, const char* error) {
	Monitor* m = ud;
	if (st == PW_STREAM_STATE_ERROR) warn("Peak monitor stream error: %s", error ? error : "unknown");
	if (st == PW_STREAM_STATE_PAUSED && old != PW_STREAM_STATE_PAUSED) mon_zero(m, m->nch);
}
static void mon_on_param(void* ud, uint32_t id, const struct spa_pod* param) {
	Monitor* m = ud;
	uint32_t type, sub;
	struct spa_audio_info_raw raw = {0};
	if (!param || id != SPA_PARAM_Format || spa_format_parse(param, &type, &sub) < 0 || type != SPA_MEDIA_TYPE_audio ||
	    sub != SPA_MEDIA_SUBTYPE_raw || spa_format_audio_raw_parse(param, &raw) < 0)
		return;
	mon_reset(m);
	if (raw.format != SPA_AUDIO_FORMAT_F32 || raw.channels > SPA_AUDIO_MAX_CHANNELS) {
		warn("Unsupported peak monitor format for PipeWire node %u: format %u, %u channels.", m->node ? m->node->px.id : 0,
		    raw.format, raw.channels);
		return;
	}
	m->nch = m->ch.n = (int) raw.channels;
	for (int i = 0; i < m->nch; i++)
		m->ch.v[i] = raw.flags & SPA_AUDIO_FLAG_UNPOSITIONED ? SPA_AUDIO_CHANNEL_UNKNOWN : (int) raw.position[i];
	mon_zero(m, m->nch);
}
// Captured samples are already scaled by the node's own volume; peaks are shown independent of it.
static bool mon_volumes(Monitor* m, Vols* v) {
	Audio* a = m->node ? m->node->audio : NULL;
	v->n = 0;
	if (!a || node_uses_device(m->node)) return true;
	for (int i = 0; i < m->nch; i++)
		for (int k = 0; k < a->ch.n; k++)
			if (a->ch.v[k] == m->ch.v[i]) {
				v->v[v->n++] = a->vol.v[k];
				break;
			}
	if (v->n == m->nch) return true;
	if (a->ch.n && !m->complained) {
		m->complained = true;
		err("PipeWire node %s is missing channels present in its capture stream.", str_c(m->node->o.v[N_NAME].s));
	}
	return false;
}
static void mon_measure(Monitor* m, const struct spa_buffer* b) {
	if (!b || b->n_datas < 1 || !b->datas[0].data || !b->datas[0].chunk) return;
	const struct spa_data* d = &b->datas[0];
	uint32_t off = MIN(d->chunk->offset, d->maxsize), size = MIN(d->chunk->size, d->maxsize - off);
	int n = (int) (size / sizeof(float));
	Vols vol;
	if (off % sizeof(float) || n < m->nch || !mon_volumes(m, &vol)) return;
	const float* s = (const float*) (const void*) ((const char*) d->data + off);
	m->peak = 0;
	m->peaks.n = m->nch;
	for (int c = 0; c < m->nch; c++) {
		float peak = 0;
		for (int i = c; i < n; i += m->nch) peak = MAX(peak, fabsf(s[i]));
		peak = cbrtf(peak);
		if (vol.n && vol.v[c] != 0) peak /= vol.v[c];
		m->peaks.v[c] = peak;
		m->peak = MAX(m->peak, peak);
	}
	m->dirty = true;
}
static void mon_on_process(void* ud) {
	Monitor* m = ud;
	if (!m->nch || !m->stream) return;
	struct pw_buffer* b = P.stream_dequeue_buffer(m->stream);
	if (!b) return;
	mon_measure(m, b->buffer);
	P.stream_queue_buffer(m->stream, b);
}
static const struct pw_stream_events mon_events = {.version = PW_VERSION_STREAM_EVENTS, .destroy = mon_on_destroy,
    .state_changed = mon_on_state, .param_changed = mon_on_param, .process = mon_on_process};

static void mon_stop(Monitor* m) {
	if (!m->stream) return;
	struct pw_stream* s = m->stream;
	m->stream = NULL;
	spa_hook_remove(&m->hook);
	P.stream_destroy(s);
}
static void mon_start(Monitor* m) {
	if (!pw.reg) return;
	Node* n = m->node;
	char target[24];
	snprintf(target, sizeof target, "%llu", (unsigned long long) (n->serial ? n->serial : n->px.id));
	struct pw_properties* props = P.properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Monitor", PW_KEY_MEDIA_NAME,
	    "Peak detect", PW_KEY_APP_NAME, "Quickshell Peak Detect", PW_KEY_STREAM_MONITOR, "true", PW_KEY_STREAM_CAPTURE_SINK,
	    n->o.v[N_TYPE].i & NT_SINK ? "true" : "false", PW_KEY_TARGET_OBJECT, target, NULL);
	m->stream = props ? P.stream_new(pw.core, "quickshell-peak-monitor", props) : NULL;
	if (!m->stream) {
		warn("Failed to create peak monitor stream.");
		return;
	}
	spa_zero(m->hook);
	P.stream_add_listener(m->stream, &m->hook, &mon_events, m);
	uint8_t buf[512];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
	struct spa_audio_info_raw raw = {.format = SPA_AUDIO_FORMAT_F32};
	const struct spa_pod* params[] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &raw)};
	int r = P.stream_connect(m->stream, PW_DIRECTION_INPUT, PW_ID_ANY, PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, params, 1);
	if (r < 0) {
		warn("Failed to connect peak monitor stream: %s", strerror(-r));
		mon_stop(m);
	}
}
static void mon_rebuild(Monitor* m) {
	mon_stop(m);
	mon_reset(m);
	if (m->o.v[PM_ENABLED].b && m->node && m->node->o.v[N_TYPE].i & NT_AUDIO) mon_start(m);
	mon_publish(m);
}
static bool mon_set_node(QObj* o, int slot, const Val* v) {
	Monitor* m = (Monitor*) o;
	if (!set_node(o, slot, v)) return true;
	Node *old = m->node, *n = (Node*) slot_obj(o, slot);
	m->node = n && !n->removed ? n : NULL;
	obj_ref(o);
	if (m->node) px_ref(&m->node->px);
	if (old) px_unref(&old->px);
	if (obj_alive(o)) mon_rebuild(m);
	changed(o, slot);
	obj_unref(o);
	return true;
}
static void mon_node_gone(Monitor* m) {
	QObj* o = obj_ref(&m->o);
	m->node = NULL;
	slot_store(o, PM_NODE, v_obj(NULL));
	mon_rebuild(m);
	changed(o, PM_NODE);
	obj_unref(o);
}
static void mon_enabled(QObj* o, int slot) { mon_rebuild((Monitor*) o); }
static JSValue mon_js_peaks(QObj* o, int slot) { return vols_js(&((Monitor*) o)->shown); }
static JSValue mon_js_channels(QObj* o, int slot) { return chans_js(&((Monitor*) o)->shown_ch); }
static void mon_init(QObj* o) {
	singleton(&t_pipewire);
	vec_push(&monitors, (Monitor*) o);
}
static void mon_destroy(QObj* o) {
	Monitor* m = (Monitor*) o;
	for (int i = 0; i < monitors.n; i++)
		if (monitors.d[i] == m) {
			vec_del(&monitors, i);
			break;
		}
	mon_stop(m);
	Node* n = m->node;
	m->node = NULL;
	if (n) px_unref(&n->px);
}
static const PropDef mon_props[] = {
    {PM_NODE, "node", T_OBJ, .set = mon_set_node}, {PM_ENABLED, "enabled", T_BOOL, .def = 1, .changed = mon_enabled},
    {PM_PEAKS, "peaks", T_VAR, PF_RO, .js_get = mon_js_peaks}, {PM_PEAK, "peak", T_REAL, PF_RO},
    {PM_CHANNELS, "channels", T_VAR, PF_RO, .js_get = mon_js_channels},
};
static TypeDef t_monitor = {.name = "PwNodePeakMonitor", .module = "Quickshell.Services.Pipewire", .size = sizeof(Monitor),
    .nslots = PM_NSLOTS, PROPS(mon_props), .init = mon_init, .destroy = mon_destroy};

// ---- Removal --------------------------------------------------------------
// `removed` is set and the object leaves pw.* before anything is signalled: handlers must not find it.
#define TAKE(vec, x) \
	for (int _k = 0; _k < (vec).n; _k++) \
		if ((vec).d[_k] == (x)) { \
			vec_del(&(vec), _k); \
			break; \
		}

static void node_remove(Node* n) {
	if (n->removed) return;
	n->removed = true;
	QObj* o = obj_ref(&n->o);
	TAKE(pw.nodes, n);
	px_gone(&n->px);
	for (int s = P_SINK; s <= P_CSOURCE; s++) // the names stay: the node may come back
		if (obj_alive(pw.o) && pw.o->v[s].o == o) put(pw.o, s, v_obj(NULL));
	untrack(o);
	EACH(i, monitors) if (monitors.d[i]->node == n) mon_node_gone(monitors.d[i]);
	EACH(i, ltrackers) {
		QObj* t = ltrackers.d[i];
		if (t->v[LT_NODE].o != o) continue;
		obj_ref(t);
		slot_store(t, LT_NODE, v_obj(NULL));
		ltracker_update(t);
		changed(t, LT_NODE);
		obj_unref(t);
	}
	unmodel(P_NODES, o);
	obj_destroy(o);
	obj_unref(o);
}
static void group_remove(Group* g) {
	if (g->removed) return;
	g->removed = true;
	QObj* o = obj_ref(&g->o);
	TAKE(pw.groups, g);
	Link* l = g->tracked;
	g->tracked = NULL;
	if (l) px_unref(&l->px);
	put(o, G_STATE, v_int(PW_LINK_STATE_UNLINKED));
	untrack(o);
	EACH(i, ltrackers) {
		ObjList* list = ltrackers.d[i]->v[LT_GROUPS].l;
		for (int k = 0; list && k < list->n; k++)
			if (list->d[k] == o) {
				ltracker_update(ltrackers.d[i]);
				break;
			}
	}
	unmodel(P_GROUPS, o);
	obj_destroy(o);
	obj_unref(o);
}
static void link_remove(Link* l) {
	if (l->removed) return;
	l->removed = true;
	QObj* o = obj_ref(&l->o);
	TAKE(pw.links, l);
	Group* g = NULL;
	for (int i = 0; i < pw.groups.n && !g; i++)
		for (int k = 0; k < pw.groups.d[i]->links.n; k++)
			if (pw.groups.d[i]->links.d[k] == l) {
				g = pw.groups.d[i];
				vec_del(&g->links, k);
				break;
			}
	if (g) obj_ref(&g->o);
	Link* next = NULL;
	if (g && g->tracked == l) {
		g->tracked = next = g->links.n ? g->links.d[0] : NULL;
		if (next) px_ref(&next->px); // before the old one goes, so that the group stays bound throughout
	}
	px_gone(&l->px);
	if (next && g->tracked == next) put(&g->o, G_STATE, v_int(next->o.v[L_STATE].i));
	if (g && !g->links.n) group_remove(g);
	if (g) obj_unref(&g->o);
	untrack(o);
	unmodel(P_LINKS, o);
	obj_destroy(o);
	obj_unref(o);
}

// ---- Default devices ------------------------------------------------------
static const char* const def_keys[4] = {"default.audio.sink", "default.audio.source", "default.configured.audio.sink",
    "default.configured.audio.source"};

static void def_set(int i, const char* name) {
	free(pw.def_name[i]);
	pw.def_name[i] = xstrdup(name);
	if (pw.o) put(pw.o, P_SINK + i, v_obj((QObj*) node_by_name(name)));
}
static bool json_str(struct spa_json* it, char* out, int size) {
	const char* v;
	int len = spa_json_next(it, &v);
	return len > 0 && spa_json_parse_stringn(v, len, out, size) > 0;
}
static bool def_parse(const char* json, char* name, int size) { // {"name": "..."}
	struct spa_json top, obj;
	char key[64];
	const char* v;
	spa_json_init(&top, json, strlen(json));
	int len = spa_json_next(&top, &v);
	if (len <= 0 || !spa_json_is_object(v, len)) return false;
	spa_json_enter(&top, &obj);
	while (json_str(&obj, key, sizeof key)) {
		if (!strcmp(key, "name")) return json_str(&obj, name, size);
		if (spa_json_next(&obj, &v) <= 0) break;
	}
	return false;
}
static int meta_property(void* ud, uint32_t subject, const char* key, const char* type, const char* value) {
	int i = 0;
	while (i < 4 && (!key || strcmp(key, def_keys[i]))) i++;
	if (i == 4) return 0;
	char name[1024] = "";
	if (type && value && !strcmp(type, "Spa:String:JSON") && !def_parse(value, name, sizeof name)) {
		warn("Failed to parse the PipeWire metadata %s: %s", key, value);
		name[0] = 0;
	}
	def_set(i, name);
	return 0;
}
static const struct pw_metadata_events meta_events = {.version = PW_VERSION_METADATA_EVENTS, .property = meta_property};
static void meta_bound(Px* x) { pw_metadata_add_listener((struct pw_metadata*) x->p, &x->hook, &meta_events, x); }
static void meta_unbound(Px* x) {}
static const PxOps meta_ops = {PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, meta_bound, meta_unbound};
static void meta_drop(void) {
	Px* x = pw.meta;
	pw.meta = NULL;
	if (x) px_gone(x);
	free(x);
}

// The property itself changes once the server confirms.
static bool pref_set(QObj* o, int slot, const Val* v) {
	int i = slot - P_SINK, want = NT_AUDIO | (slot == P_CSINK ? NT_SINK : NT_SOURCE);
	const char* what = slot == P_CSINK ? "sink" : "source";
	Node* n = v && obj_alive(v->o) ? (Node*) v->o : NULL;
	if (n && (n->o.type != &t_node || (n->o.v[N_TYPE].i & want) != want)) {
		err("Cannot change default %s to a node that is not a %s.", what, what);
		return true;
	}
	const char* name = n ? str_c(n->o.v[N_NAME].s) : "";
	if (!strcmp(name, pw.def_name[i] ? pw.def_name[i] : "")) return true;
	if (!pw.meta || !pw.meta->p) {
		err("Cannot set default %s as the PipeWire metadata is not ready.", what);
		return true;
	}
	if ((pw.meta->perms & (PW_PERM_W | PW_PERM_X)) != (PW_PERM_W | PW_PERM_X)) {
		err("Cannot set default %s as write+execute permissions are missing for the PipeWire metadata.", what);
		return true;
	}
	char* json = NULL;
	if (*name) {
		JSValue obj = JS_NewObject(js);
		js_set(obj, "name", js_str(name));
		JSValue s = JS_JSONStringify(js, obj, JS_UNDEFINED, JS_UNDEFINED);
		json = js_cstr(s);
		JS_FreeValue(js, s);
		JS_FreeValue(js, obj);
	}
	pw_metadata_set_property((struct pw_metadata*) pw.meta->p, PW_ID_CORE, def_keys[i], "Spa:String:JSON", json);
	free(json);
	char* old = pw.def_name[i];
	pw.def_name[i] = xstrdup(name);
	free(old);
	return true;
}

// ---- Registry -------------------------------------------------------------
enum { MAXOBJ = 16384 };

static void node_add(uint32_t id, uint32_t perms, const struct spa_dict* d) {
	static const struct { const char* name; int type; } classes[] = {
	    {"Audio/Sink", NT_AUDIO | NT_SINK}, {"Audio/Source", NT_AUDIO | NT_SOURCE}, {"Audio/Duplex", NT_AUDIO | NT_SINK | NT_SOURCE},
	    {"Stream/Output/Audio", NT_AUDIO | NT_SINK | NT_STREAM}, {"Stream/Input/Audio", NT_AUDIO | NT_SOURCE | NT_STREAM},
	    {"Video/Sink", NT_VIDEO | NT_SINK}, {"Video/Source", NT_VIDEO | NT_SOURCE}};
	Node* n = (Node*) obj_new(&t_node, pw.o);
	QObj* o = &n->o;
	n->px.id = id;
	n->px.perms = perms;
	int type = 0;
	const char* s = spa_dict_lookup(d, PW_KEY_MEDIA_CLASS);
	for (int i = 0; s && i < LEN(classes); i++)
		if (!strcmp(s, classes[i].name)) type = classes[i].type;
	slot_store(o, N_ID, v_int((int) id));
	slot_store(o, N_TYPE, v_int(type));
	slot_store(o, N_SINK, v_bool(type & NT_SINK));
	slot_store(o, N_STREAM, v_bool(type & NT_STREAM));
	if ((s = spa_dict_lookup(d, PW_KEY_NODE_NAME))) put_str(o, N_NAME, s);
	if ((s = spa_dict_lookup(d, PW_KEY_NODE_DESCRIPTION))) put_str(o, N_DESC, s);
	if ((s = spa_dict_lookup(d, PW_KEY_NODE_NICK))) put_str(o, N_NICK, s);
	if ((s = spa_dict_lookup(d, PW_KEY_MEDIA_CATEGORY))) n->monitor = !strcmp(s, "Monitor") || !strcmp(s, "Manager");
	if ((s = spa_dict_lookup(d, PW_KEY_OBJECT_SERIAL)) && !spa_atou64(s, &n->serial, 10))
		warn("PipeWire node %u has an invalid object.serial: %s", id, s);
	if ((s = spa_dict_lookup(d, PW_KEY_DEVICE_ID))) {
		int dev = 0;
		if (!parse_int(s, &dev)) err("PipeWire node %u has a device.id that is not an integer: %s", id, s);
		else {
			for (int i = 0; i < pw.devs.n; i++)
				if (pw.devs.d[i]->px.id == (uint32_t) dev) n->dev = pw.devs.d[i];
			if (!n->dev) err("PipeWire node %u belongs to the unknown device %d.", id, dev);
		}
	}
	if (type & NT_AUDIO) {
		n->audio = (Audio*) obj_new(&t_audio, o);
		n->audio->node = n;
		slot_store(o, N_AUDIO, v_obj(&n->audio->o));
	}
	vec_push(&pw.nodes, n);
	QObj* m = model(P_NODES);
	if (m) model_insert(m, -1, o);
	for (int i = 0; i < 4; i++) {
		const char* name = str_c(n->o.v[N_NAME].s);
		if (*name && pw.def_name[i] && !strcmp(name, pw.def_name[i]) && !slot_obj(pw.o, P_SINK + i)) put(pw.o, P_SINK + i, v_obj(o));
	}
}
static void link_add(uint32_t id, uint32_t perms, const struct spa_dict* d) {
	Link* l = (Link*) obj_new(&t_link, pw.o);
	l->px.id = id;
	l->px.perms = perms;
	slot_store(&l->o, L_ID, v_int((int) id));
	for (int i = 0; i < 2; i++) {
		const char *key = i ? PW_KEY_LINK_INPUT_NODE : PW_KEY_LINK_OUTPUT_NODE, *s = spa_dict_lookup(d, key);
		int v = 0;
		if (s && !parse_int(s, &v)) warn("PipeWire link %u has an invalid %s: %s", id, key, s);
		*(i ? &l->in : &l->out) = (uint32_t) v;
	}
	vec_push(&pw.links, l);
	Group* g = NULL;
	for (int i = 0; i < pw.groups.n && !g; i++)
		if (pw.groups.d[i]->out == l->out && pw.groups.d[i]->in == l->in) g = pw.groups.d[i];
	bool fresh = !g;
	if (fresh) {
		g = (Group*) obj_new(&t_group, pw.o);
		g->out = l->out;
		g->in = l->in;
		vec_push(&pw.groups, g);
	}
	vec_push(&g->links, l);
	QObj *gm = model(P_GROUPS), *lm = model(P_LINKS);
	if (fresh && gm) model_insert(gm, -1, &g->o);
	if (fresh) EACH(i, ltrackers) if (ltracker_wants(ltrackers.d[i], g)) ltracker_update(ltrackers.d[i]);
	if (lm) model_insert(lm, -1, &l->o);
}
static void on_global(void* ud, uint32_t id, uint32_t perms, const char* type, uint32_t ver, const struct spa_dict* props) {
	static const struct spa_dict none;
	if (!props) props = &none;
	if (!pw.reg || !obj_alive(pw.o)) return;
	if (pw.nodes.n + pw.links.n + pw.devs.n >= MAXOBJ) {
		static bool told;
		if (!told) warn("Too many PipeWire objects, ignoring new ones.");
		told = true;
	} else if (!strcmp(type, PW_TYPE_INTERFACE_Metadata)) {
		const char* name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
		if (!name || strcmp(name, "default")) return;
		meta_drop();
		pw.meta = xcalloc(1, sizeof(Px));
		*pw.meta = (Px) {.ops = &meta_ops, .id = id, .perms = perms};
		px_ref(pw.meta);
	} else if (!strcmp(type, PW_TYPE_INTERFACE_Link)) link_add(id, perms, props);
	else if (!strcmp(type, PW_TYPE_INTERFACE_Node)) node_add(id, perms, props);
	else if (!strcmp(type, PW_TYPE_INTERFACE_Device)) {
		Device* d = xcalloc(1, sizeof *d);
		d->px = (Px) {.ops = &dev_ops, .id = id, .perms = perms};
		vec_push(&pw.devs, d);
	}
}
static void on_global_remove(void* ud, uint32_t id) {
	if (pw.meta && pw.meta->id == id) {
		meta_drop();
		return;
	}
	for (int i = 0; i < pw.links.n; i++)
		if (pw.links.d[i]->px.id == id) {
			link_remove(pw.links.d[i]);
			return;
		}
	Node* n = node_by_id(id);
	if (n) {
		node_remove(n);
		return;
	}
	for (int i = 0; i < pw.devs.n; i++)
		if (pw.devs.d[i]->px.id == id) {
			dev_remove(pw.devs.d[i]);
			return;
		}
}
static const struct pw_registry_events reg_events = {.version = PW_VERSION_REGISTRY_EVENTS, .global = on_global,
    .global_remove = on_global_remove};

// ---- Connection -----------------------------------------------------------
static void conn_try(void);
static void conn_fatal(void* ud);
static void conn_appeared(void* ud);

static void on_done(void* ud, uint32_t id, int seq) {
	if (id == PW_ID_CORE) {
		if (seq != pw.seq || pw.stage == 2) return;
		// The first sync ends the list of objects, the second the contents of the metadata bound meanwhile.
		if (pw.stage++ == 0) pw.seq = pw_core_sync(pw.core, PW_ID_CORE, 0);
		else {
			pw.delay = 0;
			put(pw.o, P_READY, v_bool(true));
		}
		return;
	}
	Node* n = node_by_id(id);
	if (!n || !n->seq || n->seq != seq) return;
	n->seq = 0;
	put(&n->o, N_READY, v_bool(true));
}
static void on_error(void* ud, uint32_t id, int seq, int res, const char* msg) {
	if (res == -ENOENT) return; // harmless, happens while objects are being removed
	warn("PipeWire error on object %u: %s (%s)", id, msg ? msg : "?", strerror(-res));
	if (pw.failing) return;
	pw.failing = true;
	loop_defer(conn_fatal, &pw); // the connection cannot be closed from its own callback
}
static const struct pw_core_events core_events = {.version = PW_VERSION_CORE_EVENTS, .done = on_done, .error = on_error};

static void pw_poll(void* ud, int fd, uint32_t events) {
	pw_loop_iterate(pw.loop, 0);
	for (int i = 0; i < pw.devs.n; i++) dev_prune(pw.devs.d[i]);
	EACH(i, monitors) mon_publish(monitors.d[i]);
}
static void conn_down(void) {
	struct pw_registry* reg = pw.reg;
	pw.reg = NULL; // first: signal handlers must not bind anything from here on
	pw.failing = false;
	loop_defer_cancel(conn_fatal, &pw);
	if (pw.src) loop_del_fd(pw.src);
	pw.src = NULL;
	if (reg) {
		spa_hook_remove(&pw.reg_hook);
		P.proxy_destroy((struct pw_proxy*) reg);
	}
	meta_drop();
	for (int i = 0; i < 4; i++) def_set(i, "");
	while (pw.links.n) link_remove(pw.links.d[pw.links.n - 1]);
	while (pw.nodes.n) node_remove(pw.nodes.d[pw.nodes.n - 1]);
	while (pw.devs.n) dev_remove(pw.devs.d[pw.devs.n - 1]);
	pw.stage = pw.seq = 0;
	if (pw.o) put(pw.o, P_READY, v_bool(false));
	if (pw.core) {
		spa_hook_remove(&pw.core_hook);
		P.core_disconnect(pw.core);
	}
	if (pw.ctx) P.context_destroy(pw.ctx);
	if (pw.loop) {
		pw_loop_leave(pw.loop);
		P.loop_destroy(pw.loop);
	}
	pw.core = NULL;
	pw.ctx = NULL;
	pw.loop = NULL;
}

// Whether connecting is worth trying. Sets up the wait for the socket when it is not.
static bool sock_present(void) {
	const char *name = getenv("PIPEWIRE_REMOTE"), *dir = getenv("PIPEWIRE_RUNTIME_DIR");
	if (!name || !*name) name = "pipewire-0";
	if (strpbrk(name, "[:") || !strncmp(name, "internal", 8)) return true; // not a socket name
	if (!dir || !*dir) dir = getenv("XDG_RUNTIME_DIR");
	char user[32], path[4096], sys[4096];
	snprintf(user, sizeof user, "/run/user/%u", (unsigned) getuid());
	if (!dir || !*dir) dir = user;
	bool abs = *name == '/';
	snprintf(path, sizeof path, "%s%s%s", abs ? "" : dir, abs ? "" : "/", name);
	snprintf(sys, sizeof sys, "/run/pipewire/%s", name);
	if (!pw.watch) pw.watch = watch_file(path, false, conn_appeared, NULL);
	return !access(path, F_OK) || (!abs && !access(sys, F_OK));
}
static void conn_retry(void* ud) { conn_try(); }
static void conn_wait(void) {
	if (!sock_present()) return;
	pw.delay = pw.delay > 0 ? MIN(pw.delay * 2, 30000) : 1000;
	timer_start(&pw.retry, pw.delay, 0, conn_retry, NULL);
}
static void conn_fatal(void* ud) {
	conn_down();
	conn_wait();
}
static void conn_try(void) {
	if (pw.core || !lib_load() || !sock_present()) return;
	if (!pw.inited) P.init(NULL, NULL);
	pw.inited = true;
	if ((pw.loop = P.loop_new(NULL))) {
		pw_loop_enter(pw.loop);
		pw.ctx = P.context_new(pw.loop, NULL, 0);
		if (pw.ctx) pw.core = P.context_connect(pw.ctx, NULL, 0);
	}
	if (!pw.core) {
		if (!pw.delay) warn("Failed to connect to PipeWire: %s", strerror(errno));
		conn_fatal(NULL);
		return;
	}
	spa_zero(pw.core_hook);
	pw_core_add_listener(pw.core, &pw.core_hook, &core_events, NULL);
	pw.reg = pw_core_get_registry(pw.core, PW_VERSION_REGISTRY, 0);
	if (!pw.reg) {
		conn_fatal(NULL);
		return;
	}
	spa_zero(pw.reg_hook);
	pw_registry_add_listener(pw.reg, &pw.reg_hook, &reg_events, NULL);
	pw.seq = pw_core_sync(pw.core, PW_ID_CORE, 0);
	pw.src = loop_add_fd(pw_loop_get_fd(pw.loop), EPOLLIN, pw_poll, NULL);
}
static void conn_appeared(void* ud) {
	if (pw.core) return;
	timer_stop(&pw.retry);
	pw.delay = 0;
	conn_try();
}

// ---- Pipewire -------------------------------------------------------------
static void pipewire_init(QObj* o) {
	pw.o = o;
	for (int s = P_NODES; s <= P_GROUPS; s++) slot_store(o, s, v_obj(model_new(o)));
	conn_try();
}
static void pipewire_destroy(QObj* o) {
	conn_down();
	timer_stop(&pw.retry);
	unwatch_file(pw.watch);
	for (int i = 0; i < 4; i++) free(pw.def_name[i]);
	vec_free(&pw.nodes);
	vec_free(&pw.links);
	vec_free(&pw.groups);
	vec_free(&pw.devs);
	if (pw.inited) P.deinit();
	memset(&pw, 0, sizeof pw);
}
static void pref_changed(QObj* o, int slot) {
	emit_name(o, slot == P_CSINK ? "defaultConfiguredAudioSinkChanged" : "defaultConfiguredAudioSourceChanged", 0, NULL);
}
static const PropDef pipewire_props[] = {
    {P_NODES, "nodes", T_OBJ, PF_RO}, {P_LINKS, "links", T_OBJ, PF_RO}, {P_GROUPS, "linkGroups", T_OBJ, PF_RO},
    {P_SINK, "defaultAudioSink", T_OBJ, PF_RO}, {P_SOURCE, "defaultAudioSource", T_OBJ, PF_RO},
    {P_CSINK, "preferredDefaultAudioSink", T_OBJ, .set = pref_set, .changed = pref_changed},
    {P_CSOURCE, "preferredDefaultAudioSource", T_OBJ, .set = pref_set, .changed = pref_changed},
    {P_READY, "ready", T_BOOL, PF_RO},
};
static const SigDef pipewire_sigs[] = {{"defaultConfiguredAudioSinkChanged"}, {"defaultConfiguredAudioSourceChanged"}};
static TypeDef t_pipewire = {.name = "Pipewire", .module = "Quickshell.Services.Pipewire", .size = sizeof(QObj), .nslots = P_NSLOTS,
    PROPS(pipewire_props), SIGS(pipewire_sigs), .fl = TF_SINGLETON, .init = pipewire_init, .destroy = pipewire_destroy};

// ---- Enums ----------------------------------------------------------------
static const EnumDef nodetype_enums[] = {
    {"Untracked", 0}, {"Audio", NT_AUDIO}, {"Video", NT_VIDEO}, {"Stream", NT_STREAM}, {"Source", NT_SOURCE}, {"Sink", NT_SINK},
    {"AudioSink", NT_AUDIO | NT_SINK}, {"AudioSource", NT_AUDIO | NT_SOURCE}, {"AudioDuplex", NT_AUDIO | NT_SINK | NT_SOURCE},
    {"AudioOutStream", NT_AUDIO | NT_SINK | NT_STREAM}, {"AudioInStream", NT_AUDIO | NT_SOURCE | NT_STREAM},
    {"VideoSource", NT_VIDEO | NT_SOURCE}, {"VideoSink", NT_VIDEO | NT_SINK},
};
static JSValue nodetype_to_string(QObj* o, int argc, JSValueConst* argv) {
	int v = js_int(ARG(0));
	if (!v) return js_str("Untracked");
	for (int i = 6; i < LEN(nodetype_enums); i++) // single flags are not node types
		if (nodetype_enums[i].v == v) return js_str(nodetype_enums[i].name);
	return js_str("Invalid");
}
static const EnumDef linkstate_enums[] = {
    {"Error", PW_LINK_STATE_ERROR}, {"Unlinked", PW_LINK_STATE_UNLINKED}, {"Init", PW_LINK_STATE_INIT},
    {"Negotiating", PW_LINK_STATE_NEGOTIATING}, {"Allocating", PW_LINK_STATE_ALLOCATING}, {"Paused", PW_LINK_STATE_PAUSED},
    {"Active", PW_LINK_STATE_ACTIVE},
};
static JSValue linkstate_to_string(QObj* o, int argc, JSValueConst* argv) {
	return js_str(lib_load() ? P.link_state_as_string((enum pw_link_state) js_int(ARG(0))) : "invalid-state");
}
// name, SPA suffix, text
#define CHANNELS(X) \
	X(Unknown, UNKNOWN, "Unknown") X(NA, NA, "N/A") X(Mono, MONO, "Mono") X(FrontCenter, FC, "Front Center") \
	X(FrontLeft, FL, "Front Left") X(FrontRight, FR, "Front Right") X(FrontLeftCenter, FLC, "Front Left Center") \
	X(FrontRightCenter, FRC, "Front Right Center") X(FrontLeftWide, FLW, "Front Left Wide") \
	X(FrontRightWide, FRW, "Front Right Wide") X(FrontCenterHigh, FCH, "Front Center High") \
	X(FrontLeftHigh, FLH, "Front Left High") X(FrontRightHigh, FRH, "Front Right High") \
	X(LowFrequencyEffects, LFE, "Low Frequency Effects") X(LowFrequencyEffects2, LFE2, "Low Frequency Effects 2") \
	X(LowFrequencyEffectsLeft, LLFE, "Low Frequency Effects Left") \
	X(LowFrequencyEffectsRight, RLFE, "Low Frequency Effects Right") X(SideLeft, SL, "Side Left") \
	X(SideRight, SR, "Side Right") X(RearCenter, RC, "Rear Center") X(RearLeft, RL, "Rear Left") \
	X(RearRight, RR, "Rear Right") X(RearLeftCenter, RLC, "Rear Left Center") X(RearRightCenter, RRC, "Rear Right Center") \
	X(TopCenter, TC, "Top Center") X(TopFrontCenter, TFC, "Top Front Center") X(TopFrontLeft, TFL, "Top Front Left") \
	X(TopFrontRight, TFR, "Top Front Right") X(TopFrontLeftCenter, TFLC, "Top Front Left Center") \
	X(TopFrontRightCenter, TFRC, "Top Front Right Center") X(TopSideLeft, TSL, "Top Side Left") \
	X(TopSideRight, TSR, "Top Side Right") X(TopRearCenter, TRC, "Top Rear Center") X(TopRearLeft, TRL, "Top Rear Left") \
	X(TopRearRight, TRR, "Top Rear Right") X(BottomCenter, BC, "Bottom Center") \
	X(BottomLeftCenter, BLC, "Bottom Left Center") X(BottomRightCenter, BRC, "Bottom Right Center")
static const EnumDef channel_enums[] = {
#define X(n, spa, text) {#n, SPA_AUDIO_CHANNEL_##spa},
    CHANNELS(X)
#undef X
    {"AuxRangeStart", SPA_AUDIO_CHANNEL_START_Aux}, {"AuxRangeEnd", SPA_AUDIO_CHANNEL_LAST_Aux},
    {"CustomRangeStart", SPA_AUDIO_CHANNEL_START_Custom},
};
static JSValue channel_to_string(QObj* o, int argc, JSValueConst* argv) {
	int v = js_int(ARG(0));
	switch (v) {
#define X(n, spa, text) case SPA_AUDIO_CHANNEL_##spa: return js_str(text);
		CHANNELS(X)
#undef X
	}
	char buf[32] = "Unknown";
	if (v >= SPA_AUDIO_CHANNEL_START_Aux && v <= SPA_AUDIO_CHANNEL_LAST_Aux)
		snprintf(buf, sizeof buf, "Aux %d", v - SPA_AUDIO_CHANNEL_START_Aux + 1);
	else if (v >= SPA_AUDIO_CHANNEL_START_Custom) snprintf(buf, sizeof buf, "Custom %d", v - SPA_AUDIO_CHANNEL_START_Custom + 1);
	return js_str(buf);
}
#define ENUM_TYPE(var, qml, fn, list) \
	static const MethodDef var##_methods[] = {{"toString", fn, 1}}; \
	static TypeDef var = {.name = qml, .module = "Quickshell.Services.Pipewire", .fl = TF_SINGLETON, .size = sizeof(QObj), \
	    METHODS(var##_methods), ENUMS(list)}
ENUM_TYPE(t_nodetype, "PwNodeType", nodetype_to_string, nodetype_enums);
ENUM_TYPE(t_linkstate, "PwLinkState", linkstate_to_string, linkstate_enums);
ENUM_TYPE(t_channel, "PwAudioChannel", channel_to_string, channel_enums);

void reg_pipewire(void) {
	TypeDef* types[] = {&t_pipewire, &t_node, &t_audio, &t_link, &t_group, &t_ltracker, &t_tracker, &t_monitor, &t_nodetype,
	    &t_linkstate, &t_channel};
	for (int i = 0; i < LEN(types); i++) type_register(types[i]);
}
