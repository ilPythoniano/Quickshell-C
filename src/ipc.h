// ipc: IpcHandler, and the socket through which other processes reach a running shell.
//
// One JSON object per line. Requests: {"cmd":"show|call|prop|listen|kill","target":s,"name":s,"args":[s]}.
// Replies: {"code":n,"out":s,"more":bool}; `code` is the client's exit status, `out` goes to its stdout.
#pragma once
#include "engine.h"
bool ipc_serve(const char* path); // creates the socket, mode 0600; only this user may connect
void ipc_stop(void);
int ipc_request(const char* path, const char* json, bool once); // client side; blocks, prints, returns the exit status
