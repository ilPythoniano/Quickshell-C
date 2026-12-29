#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in flat uvec4 q0;
layout(location = 1) in flat uvec4 q1;
layout(location = 0) out vec4 o;

const float TAU = 6.28318530718;

// {inverse matrix} {tx ty kind stops} {x0 y0 x1 y1} {r0 r1 - -}, then {position, colour} pairs, two per word
vec4 gradient(uint at, vec2 p) {
	vec4 m = uintBitsToFloat(pc.data.d[at]), g = uintBitsToFloat(pc.data.d[at + 2]);
	uvec4 h = pc.data.d[at + 1];
	vec2 r = uintBitsToFloat(pc.data.d[at + 3].xy);
	precise vec2 l = m.xy * p.x + (m.zw * p.y + uintBitsToFloat(h.xy)); // the CPU's order: a seam falls the same way
	float t;
	if (h.z == 1) {
		vec2 d = g.zw - g.xy;
		float q = dot(d, d);
		t = q > 0 ? dot(l - g.xy, d) / q : 0;
	} else if (h.z == 3) {
		vec2 d = vec2(g.y - l.y, l.x - g.x);
		t = (d.x == 0 && d.y == 0 ? 0 : atan(d.x, d.y)) / TAU - r.x / 360;
		t -= floor(t + 1e-6); // on the seam this atan may land just below 0
	} else {
		vec2 c = g.xy - g.zw, q = l - g.zw;
		float dr = r.x - r.y, A = dot(c, c) - dr * dr, B = dot(q, c) + r.y * dr, C = dot(q, q) - r.y * r.y, disc = B * B - A * C;
		if (abs(A) < 1e-6) t = B != 0 ? C / (2 * B) : 1;
		else t = disc < 0 ? 1 : (B + (A < 0 ? -1. : 1.) * sqrt(disc)) / A;
	}
	t = floor(clamp(t, 0, 1) * 1023 + .5) / 1023; // the CPU looks colours up in a table of 1024
	uvec2 a = uvec2(0), b = uvec2(0);
	for (uint i = 0; i < h.w; i++) {
		uvec4 w = pc.data.d[at + 4 + (i >> 1)];
		b = (i & 1) == 0 ? w.xy : w.zw;
		if (i == 0) a = b;
		if (uintBitsToFloat(b.x) > t) break;
		a = b;
	}
	float u = uintBitsToFloat(a.x), v = uintBitsToFloat(b.x);
	return mix(argb(a.y), argb(b.y), v > u ? clamp((t - u) / (v - u), 0, 1) : 0);
}

void main() {
	vec2 p = gl_FragCoord.xy + vec2(pc.org);
	uint kind = q0.z & 0xffff;
	vec4 c = argb(q1.x);
	if (kind == K_RRECT) { // q1: fill, border, data, gradient
		float co = rr_cov(q1.z, p), ci = co;
		if (q1.w != ~0u) c = gradient(q1.w, p) * c.a;
		if (q1.y != 0) {
			ci = min(co, rr_cov(q1.z + 4, p));
			c = c * ci + argb(q1.y) * (co - ci);
		} else c *= co;
	} else if (kind == K_MAP) { // q1: tint, data, is a mask
		vec4 s = map_sample(q1.y, p);
		c = q1.z != 0 ? c * s.a : s * c.a;
	} else if (kind != K_SOLID) { // q1: tint, stride in words, address. K_A8GRAD: the tint's low 24 bits index the gradient
		// Helper invocations lie outside the quad: unclamped, their wild address makes the whole load return 0.
		uvec2 at = uvec2(clamp(ivec2(gl_FragCoord.xy) + pc.org - (ivec2(q0.x << 16, q0.x) >> 16), ivec2(0), ivec2(q0.y & 0xffff, q0.y >> 16) - 1));
		at.x += q0.z >> 16;
		vec4 s = texel(Texels(q1.zw), q1.y, kind != K_ARGB, at);
		if (kind == K_A8GRAD) c = gradient(q1.x & 0xffffff, p) * (c.a * s.a);
		else c = kind == K_A8 ? c * s.a : s * c.a;
	}
	o = c * clip_cov(q0.w, p);
}
