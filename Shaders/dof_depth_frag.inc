#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

// How far each point of the picture is from the eye, written into the
// picture's fourth part, which nothing else uses: what is done to the
// picture afterwards can then tell near from far. Drawn last, over the whole
// view, where the depth of what has been drawn can be read.

layout (constant_id = 0) const uint sample_count = 1;

layout (push_constant) uniform PushConsts
{
	float depth_scale; // what the depth is divided into to give a distance
}
push_constants;

#ifdef MSAA
layout (input_attachment_index = 0, set = 0, binding = 0) uniform subpassInputMS scene_depth;
#else
layout (input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput scene_depth;
#endif

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	// Depth runs from 1 at the nearest to 0 at the furthest; the nearest of what is drawn there.
#ifdef MSAA
	float depth = 0.0;
	for (int sample_index = 0; sample_index < int (sample_count); ++sample_index)
		depth = max (depth, subpassLoad (scene_depth, sample_index).r);
#else
	const float depth = subpassLoad (scene_depth).r;
#endif
	out_frag_color = vec4 (0.0, 0.0, 0.0, depth > 0.0 ? min (push_constants.depth_scale / depth, 60000.0) : 60000.0);
}
