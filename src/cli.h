// cli: command line, running-instance bookkeeping, and the commands that talk to other instances.
#pragma once
#include "base.h"
typedef struct Cli {
	enum { CMD_RUN, CMD_LOG, CMD_LIST, CMD_KILL, CMD_SHOW, CMD_CALL, CMD_PROP, CMD_LISTEN, CMD_WAIT } cmd;
	const char *path, *name, *manifest, *id, *rules, *read_rules, *file;
	const char *target, *entry; // ipc
	Vec(const char*) args;
	long pid, tail;             // -1: not given
	int verbose;
	bool newest, any_display, no_duplicate, daemonize, all, json, dead, follow;
} Cli;
bool cli_parse(Cli* c, int argc, char** argv, int* code); // false: exit with *code
int cli_command(Cli* c);           // everything but CMD_RUN; returns the exit status
char* cli_config(const Cli* c);    // absolute path of the QML file, or NULL after printing why
bool cli_running(Cli* c);          // is another instance of this configuration alive on this display?
void cli_log_rules(const char* rules, LogLevel dflt); // QT_LOGGING_RULES syntax

// The directory of this process: info.json (locked while alive), log, ipc.sock.
char* instance_create(const char* id, const char* shell_id, const char* app_id, const char* config, double launched);
