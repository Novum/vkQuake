#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_GOOGLE_include_directive : enable

#include "flare.inc"
#include "volume_grain.inc"

layout (push_constant) uniform PushConsts
{
	float seconds;
	float grain; // how much each point of the screen is made lighter or darker than the next, at most
}
push_constants;

layout (location = 0) in vec2 in_uv;
layout (location = 1) flat in vec3 in_tint;
layout (location = 2) flat in float in_kind;

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	vec3 light = flare_shape (int (in_kind), in_uv, in_tint, fract (in_kind) * 6.2831853);
	// As much grain as there is light: where colours are few a smooth glow comes out in bands.
	const float most = max (light.r, max (light.g, light.b));
	light = max (light + volume_grain (gl_FragCoord.xy, push_constants.seconds) * push_constants.grain * min (most * 4.0, 1.0), vec3 (0.0));
	out_frag_color = vec4 (light, 0.0);
}
