#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_GOOGLE_include_directive : enable

// The sky of a map with clouds in it that are a volume: a plain sky, and the
// clouds over it. Neither of the map's two painted layers is drawn.

layout (push_constant) uniform PushConsts
{
	mat4  mvp;
	vec3  fog_color;
	float fog_density;
	vec3  eye_pos;
	float time;
	float alpha;
}
push_constants;

#define CLOUD_CELLS_SET	  1
#define CLOUD_CURLS_SET	  2
#define CLOUD_UNIFORM_SET 3
#include "volume_cloud.inc"
#include "volume_grain.inc"

layout (location = 0) in vec4 in_texcoord;

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	// The vertex shader has flattened the sky to a third of its height for the layers; the clouds are where they are.
	const vec3	sight = normalize (vec3 (in_texcoord.xy, in_texcoord.z / 3.0));
	const float shift = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));
	const vec4	seen = cloud_march (sight, shift);
	const vec3	behind = cloud_sky (sight);
	out_frag_color = vec4 (behind * (1.0 - seen.a * push_constants.alpha) + seen.rgb * push_constants.alpha, 1.0f);
	// The sky is a smooth shade too, and has the same grain as its clouds.
	out_frag_color.rgb = max (out_frag_color.rgb + volume_grain (gl_FragCoord.xy, clouds.slab.w) * clouds.behind.a, vec3 (0.0));

	if (push_constants.fog_density > 0.0f)
		out_frag_color.rgb = (out_frag_color.rgb * (1.0f - push_constants.fog_density)) + (push_constants.fog_color * push_constants.fog_density);
}
