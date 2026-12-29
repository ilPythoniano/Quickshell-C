// shared: services one module offers to others. Implementer in brackets.
#pragma once
#include "engine.h"

// [qs_core] Retainable: destroys `o` now, or when its last RetainableLock / Retainable.lock() is released.
// Emits Retainable.dropped, then Retainable.aboutToDestroy. Use for notifications, menu entries, etc.
void retain_destroy(QObj* o);
// [qs_core] Icon name of a desktop entry (id with or without ".desktop"), malloc'd, or NULL.
char* desktop_icon(const char* id);
// [window] Shows a menu (QsMenuHandle) natively at a position in a window. `closed` runs exactly once.
void platform_menu(QObj* menu_handle, QObj* window, double x, double y, void (*closed)(void* ud), void* ud);
// [platform_menu] Closes the open menu, for presses on our other surfaces. True: the press is used up.
bool platform_menu_dismiss(void);
bool platform_menu_key(int key, bool down, bool repeat); // true: the open menu took it
// [window] xdg-activation token for the last input event; fn runs once, token NULL when unavailable.
void activation_token(void (*fn)(void* ud, const char* token), void* ud);
// [qs_menu] Menu access for platform_menu. QsMenuHandle → root entry; entries expose children as a model.
QObj* menu_root(QObj* handle);              // QsMenuEntry or NULL while loading
void menu_ref(QObj* handle, bool on);       // keep it loaded while shown
QObj* menu_children(QObj* entry);           // ObjectModel of QsMenuEntry
void menu_opened(QObj* entry, bool open);   // sends opened/closed
void menu_trigger(QObj* entry);
// [window]
struct WlOut;
struct WlSurf;
int screen_count(void);
QObj* screen_at(int i); // ShellScreen
struct WlOut* screen_output(QObj* screen);
QObj* screen_of_output(struct WlOut* o);
extern void (*win_screens_changed)(void); // set by qs_core
struct WlSurf* win_surf(QObj* window);     // NULL while hidden
QObj* anchor_new(QObj* parent);            // PopupAnchor
QObj* anchor_window(QObj* anchor);
extern void (*anchor_moved)(QObj* anchor);
void win_reload_begin(void);               // see window.c
void win_reload_end(void);
void servers_reload_begin(void);           // see qs_socket.c
void servers_reload_end(void);
void win_shutdown(void);
