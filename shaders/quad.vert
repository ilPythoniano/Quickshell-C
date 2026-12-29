#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out flat uvec4 q0;
layout(location = 1) out flat uvec4 q1;

void main() {
	q0 = pc.quads.d[gl_InstanceIndex * 2];
	q1 = pc.quads.d[gl_InstanceIndex * 2 + 1];
	ivec2 p = ivec2(q0.x << 16, q0.x) >> 16; // signed
	p += ivec2(q0.y & 0xffff, q0.y >> 16) * ivec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
	gl_Position = vec4(vec2(p - pc.org) / vec2(pc.size) * 2 - 1, 0, 1);
}
