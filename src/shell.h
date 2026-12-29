// shell: facts about the running configuration, filled in by main.c, and hooks between it and qs_core.c.
#pragma once
#include "engine.h"
typedef struct Shell {
	char *config, *dir;                   // shell.qml and its directory
	char *id, *app_id, *instance;         // shell id, xdg app id, instance id
	char *data_dir, *state_dir, *cache_dir; // from pragmas, NULL: default; "$BASE" already replaced
	double launched;                      // ms since the epoch
	bool watch_files;
	void (*reload)(bool hard);
	void (*watch_changed)(void);
} Shell;
extern Shell shell;
// Hands state from the old generation to the new one, then emits loaded/reloaded. `old` may be NULL.
void reload_state(QObj* fresh, QObj* old);
void shell_signal(const char* name, const char* arg); // lastWindowClosed, reloadCompleted, reloadFailed
bool shell_popup_inhibited(void); // reads and clears inhibitReloadPopup()
void proc_detached(JSValueConst context); // qs_io.c: a command list or a process context
void reg_desktop(void);
#define QS_VERSION "0.3.2"  // of the original this one behaves like
#define QSC_VERSION "0.1.0" // of this program
