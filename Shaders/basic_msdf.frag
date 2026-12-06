#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable

// Multi-channel signed distance field text, drawn with the basic vertex
// shader and pipeline layout. The four floats after the matrix hold fog for
// the other basic shaders; here the first is the atlas distance range in
// texels, and the caller restores them after drawing.

layout (push_constant) uniform PushConsts
{
	mat4 mvp;
	vec4 msdf;
}
push_constants;

layout (set = 0, binding = 0) uniform sampler2D tex;

layout (location = 0) in vec4 in_texcoord;
layout (location = 1) in vec4 in_color;
layout (location = 2) in float in_fog_frag_coord;

layout (location = 0) out vec4 out_frag_color;

float Median (vec3 v)
{
	return max (min (v.r, v.g), min (max (v.r, v.g), v.b));
}

void main ()
{
	// Width of the distance range in screen pixels, from how fast the texture
	// coordinate moves across the screen. Below one pixel an edge cannot be
	// antialiased, so clamp there.
	vec2  unit_range = vec2 (push_constants.msdf.x) / vec2 (textureSize (tex, 0));
	vec2  screen_tex_size = vec2 (1.0) / max (fwidth (in_texcoord.xy), vec2 (1e-8));
	float screen_range = max (0.5 * dot (unit_range, screen_tex_size), 1.0);

	float signed_distance = Median (texture (tex, in_texcoord.xy).rgb) - 0.5;
	float coverage = clamp (signed_distance * screen_range + 0.5, 0.0, 1.0);
	out_frag_color = vec4 (in_color.rgb, in_color.a * coverage);
}
