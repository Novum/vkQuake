#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

#define VOLUME_UNIFORM_SET 4
#include "volume.inc"
#include "volume_grain.inc"

layout (constant_id = 0) const uint sample_count = 1;

#ifdef MSAA
layout (input_attachment_index = 0, set = 3, binding = 0) uniform subpassInputMS scene_depth;
#else
layout (input_attachment_index = 0, set = 3, binding = 0) uniform subpassInput scene_depth;
#endif

layout (location = 0) in vec2 in_screen;
layout (location = 0) out vec4 out_frag_color;

void main ()
{
	// Depth runs from 1 at the nearest to 0 at the furthest.
	const vec4 nearest = volume.unproject * vec4 (in_screen, 1.0, 1.0), further = volume.unproject * vec4 (in_screen, 0.5, 1.0);
	const vec3 sight = normalize (further.xyz / further.w - nearest.xyz / nearest.w);
	// The nearest of what is drawn there: it hides what is behind it.
#ifdef MSAA
	float depth = 0.0;
	for (int sample_index = 0; sample_index < int (sample_count); ++sample_index)
		depth = max (depth, subpassLoad (scene_depth, sample_index).r);
#else
	const float depth = subpassLoad (scene_depth).r;
#endif
	float far = 1e9;
	if (depth > 0.0)
	{
		const vec4 there = volume.unproject * vec4 (in_screen, depth, 1.0);
		far = distance (there.xyz / there.w, volume.eye_time.xyz);
	}
	// Each line of sight looks at its own distances, so that the steps do not show as bands.
	const float shift = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));
	const vec4	seen = volume_march (sight, 0.0, far, shift);
	if (seen.a <= 0.0) discard;
	// As much grain as there is of it in the way: none where there is none.
	out_frag_color = vec4 (max (seen.rgb + volume_grain (gl_FragCoord.xy, volume.eye_time.w) * volume.grain.x * seen.a, vec3 (0.0)), seen.a);
}
