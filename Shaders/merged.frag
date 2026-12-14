#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_GOOGLE_include_directive : enable

#extension GL_EXT_nonuniform_qualifier : require

// keep in sync with renderer/vulkan.h
#define LMBLOCK_WIDTH  1024
#define LMBLOCK_HEIGHT 1024

layout (push_constant) uniform PushConsts
{
	mat4  mvp;
	vec3  fog_color;
	float fog_density;
	float alpha;
}
push_constants;

layout (set = 0, binding = 1) uniform sampler2D diffuse_images[256];
layout (set = 0, binding = 2) uniform sampler2D lightmaps[256];
layout (set = 0, binding = 3) uniform sampler2D fullbrights[256];

layout (location = 2) flat in uint surface;

#define diffuse_tex	   diffuse_images[nonuniformEXT (surface)]
#define lightmap_tex   lightmaps[nonuniformEXT (surface)]
#define fullbright_tex fullbrights[nonuniformEXT (surface)]

layout (location = 0) in vec4 in_texcoords;
layout (location = 1) in float in_fog_frag_coord;

layout (constant_id = 0) const bool use_fullbright = false;
layout (constant_id = 1) const bool use_alpha_test = false;
layout (constant_id = 2) const bool use_alpha_blend = false;
layout (constant_id = 3) const bool quantize_lm = false;
layout (constant_id = 4) const bool scaled_lm = false;

#include "world_common.inc"

layout (location = 0) out vec4 out_frag_color;

void main ()
{
	out_frag_color = WorldFragmentColor ();
}
