#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

// A part of a lens flare: a square laid on the screen where it is to be.

layout (location = 0) in vec3 in_position; // where on the screen, -1 to 1; and which part it is, with its seed after the point
layout (location = 1) in vec2 in_texcoord;
layout (location = 2) in vec4 in_color; // its colour; a: a quarter of how bright it is

layout (location = 0) out vec2 out_uv;
layout (location = 1) flat out vec3 out_tint;
layout (location = 2) flat out float out_kind;

out gl_PerVertex
{
	vec4 gl_Position;
};

void main ()
{
	gl_Position = vec4 (in_position.xy, 0.0, 1.0);
	out_uv = in_texcoord;
	out_tint = in_color.rgb * in_color.a * 4.0;
	out_kind = in_position.z;
}
