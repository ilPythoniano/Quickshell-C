#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "common.glsl"
layout(location = 0) in flat uvec4 q0;
layout(location = 1) in flat uvec4 q1;
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform texture2D content;
layout(set = 1, binding = 0) uniform texture2D shade;

const uint FX_COLOR = 1, FX_MASK = 2, FX_INVERT = 4, FX_SHADOW = 8, FX_SCALED = 16;

// Pooled images are larger than what was drawn into them: r is the valid part, in device pixels.
vec4 fetch(texture2D t, ivec4 r, ivec2 p) {
	p -= r.xy;
	return any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, r.zw)) ? vec4(0) : texelFetch(t, p, 0);
}

void main() {
	ivec2 p = ivec2(gl_FragCoord.xy) + pc.org;
	uint at = q1.y;
	ivec4 r = ivec4(pc.data.d[at]);
	if ((q0.z & 0xffff) == K_BLUR) { // {source rect} {spread, vertical} {weights...}
		uvec4 h = pc.data.d[at + 1];
		int k = int(h.y), s = int(h.x), i0 = max(-s, r[k] - p[k]), i1 = min(s, r[k] + r[k + 2] - 1 - p[k]);
		vec4 c = vec4(0);
		ivec2 q = p - r.xy;
		for (int i = i0; i <= i1; i++) {
			uint w = uint(abs(i));
			q[k] = p[k] - r[k] + i;
			c += texelFetch(content, q, 0) * uintBitsToFloat(pc.data.d[at + 2 + (w >> 2)][w & 3]);
		}
		o = c;
		return;
	}
	// {content rect} {shadow rect} {flags, opacity, shadow colour, mask} {mask bounds} {contrast saturation colorize brightness} {colour}
	uvec4 h = pc.data.d[at + 2];
	vec4 c = fetch(content, r, p);
	if ((h.x & FX_COLOR) != 0 && c.a > 0) {
		vec4 f = uintBitsToFloat(pc.data.d[at + 4]);
		vec3 tint = uintBitsToFloat(pc.data.d[at + 5].xyz), v = c.rgb * f.x + c.a * (.5 - .5 * f.x + f.w);
		const vec3 luma = vec3(.299, .587, .114);
		v = mix(v, dot(v, luma) * tint, f.z);
		float y = dot(v, luma);
		c.rgb = clamp(y + (v - y) * f.y, vec3(0), vec3(c.a));
	}
	if ((h.x & FX_MASK) != 0) {
		ivec4 b = ivec4(pc.data.d[at + 3]);
		float m = 0;
		if (all(greaterThanEqual(p, b.xy)) && all(lessThan(p, b.xy + b.zw))) m = map_sample(h.w, vec2(p) + .5).a;
		c *= (h.x & FX_INVERT) != 0 ? 1 - m : m;
	}
	if ((h.x & FX_SCALED) != 0) { // {centre, 1 / scale} {centre of the shadow}
		vec4 s = uintBitsToFloat(pc.data.d[at + 6]);
		vec2 u = s.xy + (vec2(p) + .5 - uintBitsToFloat(pc.data.d[at + 7].xy)) * s.z - .5, k = fract(u);
		ivec2 b = ivec2(floor(u));
		ivec4 q = ivec4(pc.data.d[at + 1]);
		float a = mix(mix(fetch(shade, q, b).a, fetch(shade, q, b + ivec2(1, 0)).a, k.x), mix(fetch(shade, q, b + ivec2(0, 1)).a, fetch(shade, q, b + 1).a, k.x), k.y);
		c += argb(h.z) * a * (1 - c.a);
	} else if ((h.x & FX_SHADOW) != 0) c += argb(h.z) * fetch(shade, ivec4(pc.data.d[at + 1]), p).a * (1 - c.a);
	o = c * uintBitsToFloat(h.y) * clip_cov(q0.w, vec2(p) + .5);
}
