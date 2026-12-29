// pathview: positions, directions and attributes along a Path; PathView, PathAnimation, PathInterpolator.
#pragma once
#include "scene.h"

typedef struct PathSeg { double p[8], len; } PathSeg; // one cubic
typedef struct PathMark { double orig, pc, scale; } PathMark; // after each curve: part of the length, value given by PathPercent
typedef struct Track {
	QObj* path;            // referenced
	bool stale;
	double len;
	Vec(PathSeg) seg;
	Vec(PathMark) mk;
	Vec(JSAtom) names;     // attributes
	Vec(double) val;       // per mark: the attributes, then the percentage; NaN: not given
	Vec(double) pts;       // evenly spaced points: x, y
	int at; double at_len; // track_walk: current segment and the length before it
	const double* from;    // start point of a path that has none
	void (*changed)(void* ud);
	void* ud;
} Track;
void track_set(Track* t, QObj* path, void (*changed)(void* ud), void* ud); // NULL path: frees everything
void track_build(Track* t);                                    // brings it up to date
void track_point(Track* t, double pc, double* x, double* y);
void track_walk(Track* t, double pc, double* x, double* y, double* angle); // degrees, counterclockwise
JSValue path_point_at(QObj* path, int argc, JSValueConst* argv); // Path.pointAtPercent()
double track_attr(const Track* t, int name, double pc);

typedef struct Mover { Track t; double rot; bool has_rot; double from[2]; } Mover; // a running PathAnimation
typedef struct MoveSpec { int orient; double ax, ay, entry, exit, end_rot; } MoveSpec; // end_rot: NaN when not given
void mover_step(Mover* m, Item* it, double v, bool rev, const MoveSpec* s);

// shape.c
const Path* path_curves(QObj* path, const double* from, const int** ends, int* n); // ends: number of operations after each curve element
enum { PATHEL_END = -1, PATHEL_OTHER, PATHEL_CURVE, PATHEL_ATTR, PATHEL_PERCENT };
int path_element(const QObj* path, int i, const char** name, double* value);
