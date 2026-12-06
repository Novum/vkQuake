#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

layout (location = 0) out vec2 out_screen;

out gl_PerVertex
{
	vec4 gl_Position;
};

// One triangle over the whole of the view.
void main ()
{
	const vec2 corner = vec2 ((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
	gl_Position = vec4 (corner, 0.0, 1.0);
	out_screen = corner;
}
