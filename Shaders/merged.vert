#version 460
#extension GL_GOOGLE_include_directive : enable

#include "globals.inc"

layout (push_constant) uniform PushConsts
{
	mat4 mvp;
}
push_constants;

layout (std430, set = 0, binding = 0) restrict readonly buffer vertices_buffer
{
	world_vert_t vertices[];
};

layout (location = 0) out vec4 out_texcoords;
layout (location = 1) out float out_fog_frag_coord;
layout (location = 2) flat out uint out_surface;

void main ()
{
	const uint		   index = uint (gl_VertexIndex);
	const world_vert_t v = vertices[index & 0x00ffffffu];
	out_surface = index >> 24;
	out_texcoords = vec4 (v.u, v.v, v.s, v.t);
	gl_Position = push_constants.mvp * vec4 (v.x, v.y, v.z, 1.0);
	out_fog_frag_coord = gl_Position.w;
}
