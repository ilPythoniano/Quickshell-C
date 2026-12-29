// adapter: base of the types that turn a FileView's contents into properties. Subtypes set the hooks in `init`.
#pragma once
#include "engine.h"

typedef struct {
	QObj o;
	void (*load)(QObj* o, const char* d, size_t n); // the data can go away as soon as a slot is set
	void (*save)(QObj* o, Buf* out);
} Adapter;
extern TypeDef t_adapter;
