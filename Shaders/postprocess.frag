#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_GOOGLE_include_directive : enable
#include "hdr_output.glsl"

// The last of a frame: all that has been drawn, the picture and what is over it, goes to the screen. For a screen
// that can show light brighter than white, what is above 1 is that light, and all of it is sent as HDR10.
layout (push_constant) uniform PushConsts
{
	float gamma;
	float contrast;
	float white; // how many nits white is, for a screen sent HDR10; 0 for an ordinary screen
	float most;	 // the most nits the screen is sent
}
push_constants;

layout (input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput color_input;

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	vec3 frag = subpassLoad (color_input).rgb;
	frag.rgb = max (frag.rgb, vec3 (0.0)) * push_constants.contrast;
	frag = pow (frag, vec3 (push_constants.gamma));
	if (push_constants.white > 0.0) frag = hdr10_signal (frag, push_constants.white, push_constants.most);
	out_frag_color = vec4 (frag, 1.0);
}
