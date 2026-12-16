#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

layout (push_constant) uniform PushConsts
{
	float gamma;
	float contrast;
	float knee;
	float rolloff;
}
push_constants;

layout (input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput color_input;

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	vec3 frag = subpassLoad (color_input).rgb * push_constants.contrast;
	vec3 excess = max (frag - push_constants.knee, 0.0);
	frag = min (frag, push_constants.knee) + excess / (1.0 + push_constants.rolloff * excess);
	out_frag_color = vec4 (pow (frag, vec3 (push_constants.gamma)), 1.0);
}
