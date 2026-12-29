// dbus: sd-bus on the event loop, plus the property-mirroring helper every service needs.
#pragma once
#include "engine.h"
#include <systemd/sd-bus.h>

sd_bus* bus_session(void); // NULL (warned once) when unavailable
sd_bus* bus_system(void);
JSValue bus_msg_js(sd_bus_message* m); // next complete value; variants unwrapped, a{s*} → object, ay → ArrayBuffer

// Mirrors one interface of a remote object. `prop` runs for each property, initially and on change, with
// the message positioned inside the variant. `ready` runs once after the first GetAll (ok=false on error).
typedef struct BusObj BusObj;
typedef void (*BusPropFn)(void* ud, const char* name, sd_bus_message* m);
BusObj* busobj_new(sd_bus* b, const char* dest, const char* path, const char* iface, BusPropFn prop, void (*ready)(void* ud, bool ok), void* ud);
void busobj_free(BusObj* o); // no callbacks afterwards
void busobj_refresh(BusObj* o);
void busobj_set(BusObj* o, const char* prop, const char* sig, ...); // one basic value
typedef void (*BusReplyFn)(void* ud, sd_bus_message* m, const char* error); // error NULL on success
void busobj_call(BusObj* o, const char* method, BusReplyFn fn, void* ud, const char* sig, ...); // fn may be NULL
void bus_call(sd_bus* b, const char* dest, const char* path, const char* iface, const char* method, BusReplyFn fn, void* ud, const char* sig, ...);
void bus_cancel(void* ud); // drops pending replies for ud

typedef struct BusWatch BusWatch;
BusWatch* bus_watch_name(sd_bus* b, const char* name, void (*fn)(void* ud, const char* owner), void* ud); // "" = gone
void bus_unwatch(BusWatch* w);

// Menus (com.canonical.dbusmenu); returns a QsMenuHandle object owned by parent.
QObj* dbusmenu_new(QObj* parent, const char* dest, const char* path);
