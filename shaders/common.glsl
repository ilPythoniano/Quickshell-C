// Shared by the three shaders. Formulas mirror render.c and render_cpu.c. Layouts mirror render_vk.c.
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Words { uvec4 d[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Texels { uint d[]; };
layout(push_constant) uniform Push {
	Words quads;  // two per quad: {x | y << 16, w | h << 16, kind | first texel << 16, clip} {colour, a, b, c}
	Words data;
	ivec2 org;    // device position of the target's first pixel
	uvec2 size;
	uint clips;   // index in data
} pc;

const uint K_SOLID = 0, K_RRECT = 1, K_ARGB = 2, K_A8 = 3, K_MAP = 4, K_A8GRAD = 5, K_BLUR = 6, K_COMP = 7;
const uint RR_AXIS = 1, RR_ROUND = 2;
const uint MAP_NEAREST = 1, MAP_A8 = 2, MAP_RR = 4;

vec4 argb(uint c) { return unpackUnorm4x8(c).bgra; }

// {inverse matrix a b c d} {tx ty flags next} {x0 y0 x1 y1} {radii}
float rr_cov(uint at, vec2 p) {
	uvec4 h = pc.data.d[at + 1];
	vec4 b = uintBitsToFloat(pc.data.d[at + 2]);
	if ((h.z & RR_AXIS) == 0) {
		vec4 m = uintBitsToFloat(pc.data.d[at]);
		p = m.xy * p.x + m.zw * p.y + uintBitsToFloat(h.xy);
	}
	vec2 c = min(p + .5, b.zw) - max(p - .5, b.xy);
	if (c.x <= 0 || c.y <= 0) return 0;
	float cov = min(c.x, 1) * min(c.y, 1);
	if ((h.z & RR_ROUND) == 0) return cov;
	bool right = p.x + p.x > b.x + b.z, low = p.y + p.y > b.y + b.w;
	float r = uintBitsToFloat(pc.data.d[at + 3][low ? right ? 2 : 3 : right ? 1 : 0]);
	vec2 q = vec2(right ? p.x - b.z : b.x - p.x, low ? p.y - b.w : b.y - p.y) + r;
	if (q.x > 0 && q.y > 0) cov = min(cov, max(.5 - (length(q) - r), 0));
	return cov;
}

float clip_cov(uint clip, vec2 p) {
	float c = 1;
	while (clip != ~0u && c > 0) {
		uint at = pc.clips + clip * 4;
		c *= rr_cov(at, p);
		clip = pc.data.d[at + 1].w;
	}
	return c;
}

// One texel; A8 comes back as white with that alpha.
vec4 texel(Texels t, uint stride, bool a8, uvec2 at) {
	if (!a8) return argb(t.d[at.y * stride + at.x]);
	return vec4(float(t.d[at.y * stride + (at.x >> 2)] >> ((at.x & 3) * 8) & 255) / 255);
}

// {pixel to texel matrix a b c d} {tx ty address} {clamp u0 v0 u1 v1} {w h stride in words, flags}, then the
// destination's rounded rect when its edges are not aligned to pixels
vec4 map_sample(uint at, vec2 p) {
	vec4 m = uintBitsToFloat(pc.data.d[at]), lim = uintBitsToFloat(pc.data.d[at + 2]);
	uvec4 o = pc.data.d[at + 1], s = pc.data.d[at + 3];
	precise vec2 uv = m.xy * p.x + (m.zw * p.y + uintBitsToFloat(o.xy)); // the CPU's order: ties fall the same way
	uv = clamp(uv, lim.xy, lim.zw);
	Texels t = Texels(o.zw);
	bool a8 = (s.w & MAP_A8) != 0;
	ivec2 hi = ivec2(s.xy) - 1;
	vec4 c;
	if ((s.w & MAP_NEAREST) != 0) c = texel(t, s.z, a8, uvec2(clamp(ivec2(uv), ivec2(0), hi)));
	else {
		ivec2 f = ivec2((uv - .5) * 256 + .5);
		uvec2 i = uvec2(clamp(f >> 8, ivec2(0), hi)), j = min(i + 1, uvec2(hi));
		vec2 k = vec2(f & 255) / 256;
		c = mix(mix(texel(t, s.z, a8, i), texel(t, s.z, a8, uvec2(j.x, i.y)), k.x),
			mix(texel(t, s.z, a8, uvec2(i.x, j.y)), texel(t, s.z, a8, j), k.x), k.y);
	}
	return (s.w & MAP_RR) != 0 ? c * rr_cov(at + 4, p) : c;
}
