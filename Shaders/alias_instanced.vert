#version 460
#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_GOOGLE_include_directive : enable

layout (push_constant) uniform PushConsts
{
	mat4  view_projection_matrix;
	vec3  fog_color;
	float fog_density;
}
push_constants;

layout (set = 2, binding = 0) uniform UBO
{
	mat4  model_matrix;
	vec3  shade_vector;
	float blend_factor;
	vec3  light_color;
	float entalpha;
	uint  flags;
}
ubo;

layout (location = 0) in vec2 in_texcoord;
layout (location = 1) in vec4 in_pose1_position;
layout (location = 2) in vec3 in_pose1_normal;
layout (location = 3) in vec4 in_pose2_position;
layout (location = 4) in vec3 in_pose2_normal;
layout (location = 5) in vec3 in_instance_origin;
layout (location = 6) in vec3 in_instance_light;
// Along each world axis, about the instance's origin; ones for no stretch.
layout (location = 7) in vec3 in_instance_stretch;

layout (location = 0) out vec2 out_texcoord;
layout (location = 1) out vec4 out_color;
layout (location = 2) out float out_fog_frag_coord;
#if RADIANCE_LIGHTING
layout (location = 3) out vec3 out_world_position;
layout (location = 4) out vec3 out_world_normal;
#include "radiance_model_normal.glsl"
#endif

out gl_PerVertex
{
	vec4 gl_Position;
};

float r_avertexnormal_dot (vec3 vertexnormal) // from MH
{
	float dot = dot (vertexnormal, ubo.shade_vector);
	// wtf - this reproduces anorm_dots within as reasonable a degree of tolerance as the >= 0 case
	if (dot < 0.0)
		return 1.0 + dot * (13.0 / 44.0);
	else
		return 1.0 + dot;
}

void main ()
{
	out_texcoord = in_texcoord;

	// default : MDL
	//  [0; 1] => [0; 255]
	float to_world_coords_factor = 255.0f;
	float to_world_coords_shift = 0.0f;

	// MD3 :
	//  [0; 1] => [-32768; 32767]
	if ((ubo.flags & 0x4) != 0)
	{
		to_world_coords_factor = 65535.0f;
		to_world_coords_shift = -32768.0f;
	}

	const vec4 lerped_position =
		vec4 (mix (in_pose1_position.xyz, in_pose2_position.xyz, ubo.blend_factor) * to_world_coords_factor + to_world_coords_shift, 1.0f);
	vec4 model_space_position = ubo.model_matrix * lerped_position;
	model_space_position.xyz = model_space_position.xyz * in_instance_stretch + in_instance_origin;
	gl_Position = push_constants.view_projection_matrix * model_space_position;
#if RADIANCE_LIGHTING
	out_world_position = model_space_position.xyz;
	// A stretched surface's normal leans away from the axis it was stretched along.
	out_world_normal = normalize (RC_TransformModelNormal (ubo.model_matrix, mix (in_pose1_normal, in_pose2_normal, ubo.blend_factor)) / in_instance_stretch);
#endif

	if ((ubo.flags & 0x2) == 0)
	{
		float dot1 = r_avertexnormal_dot (in_pose1_normal);
		float dot2 = r_avertexnormal_dot (in_pose2_normal);
		out_color = vec4 (in_instance_light * mix (dot1, dot2, ubo.blend_factor), 1.0);
	}
	else
		out_color = vec4 (in_instance_light, 1.0f);

	out_fog_frag_coord = gl_Position.w;
}
