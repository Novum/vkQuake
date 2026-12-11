#ifndef KRU_COMMON_GLSL
#define KRU_COMMON_GLSL

layout (set = 0, binding = 0) uniform sampler2D kru_current_color;
layout (set = 0, binding = 1) uniform sampler2D kru_current_depth;
layout (set = 0, binding = 2) uniform sampler2D kru_current_motion;
layout (set = 0, binding = 3) uniform sampler2D kru_history_color;
layout (set = 0, binding = 4) uniform sampler2D kru_history_stats;
layout (set = 0, binding = 5) uniform sampler2D kru_history_geometry;

layout (push_constant) uniform KruParameters
{
	ivec2 render_size;
	ivec2 output_size;
	vec2  jitter;
	uint  use_history;
	uint  flags;
	vec2  depth_params;
	vec2  unused;
}
kru;

const uint KRU_LINEAR_COLOR = 1u;
const uint KRU_LINEAR_DEPTH = 2u;
const uint64_t KRU_NO_WINNER = ~uint64_t (0);

bool KruFinite (float value)
{
	return !isnan (value) && !isinf (value);
}

bool KruFinite (vec2 value)
{
	return !any (isnan (value)) && !any (isinf (value));
}

vec3 KruDecodeColor (vec3 color)
{
	if ((kru.flags & KRU_LINEAR_COLOR) != 0u)
		return color;
	return pow (max (color, vec3 (0.0)), vec3 (2.2));
}

float KruDecodeDepth (float depth)
{
	if (!KruFinite (depth))
		return kru.depth_params.y;
	if ((kru.flags & KRU_LINEAR_DEPTH) != 0u)
		return depth;
	// Quiver's reversed infinite perspective stores near / view depth.
	return min (kru.depth_params.x / max (depth, 1.0e-8), kru.depth_params.y);
}

#endif
