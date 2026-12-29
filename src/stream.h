// Quickshell.Io stream parsers (qs_io.c), shared by everything that reads a byte stream.
#pragma once
#include "engine.h"

extern TypeDef t_parser; // DataStreamParser; SplitParser and StdioCollector derive from it

// Hands n new bytes to parser p. `b` belongs to `owner` and keeps what was not consumed. Handlers run in
// here: both objects may be dead on return, so the caller holds a reference and checks obj_alive.
void stream_feed(QObj* owner, QObj* p, Buf* b, const char* d, size_t n);
