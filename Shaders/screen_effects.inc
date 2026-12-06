#extension GL_EXT_control_flow_attributes : enable
#include "radiance_highlight.glsl"
#include "agx.glsl"
#include "lens_ghost.glsl"

#define NUM_PALETTE_OCTREE_NODES 184

struct OctreeNode
{
	uvec4 children[2];
};

layout (set = 0, binding = 0) uniform sampler2D input_tex;
layout (set = 0, binding = 1) uniform sampler2D blue_noise_tex;
layout (set = 0, binding = 3) uniform samplerBuffer palette_colors;
layout (set = 0, binding = 4) uniform PaletteOctree
{
	OctreeNode nodes[NUM_PALETTE_OCTREE_NODES];
}
palette_octree;
layout (set = 0, binding = 5) uniform sampler2D bloom_tex; // the glow about what is bright, as light
layout (set = 0, binding = 6) uniform sampler2D dof_tex;	// the picture out of focus, and how much of it each place is to have

layout (push_constant) uniform PushConsts
{
	uvec2 clamp_size;
	vec2  screen_size_rcp;
	float aspect_ratio;
	float time;
	uint  flags;
	float poly_blend_r;
	float poly_blend_g;
	float poly_blend_b;
	float poly_blend_a;
	float menu_alpha;
	float hdr_contrast;
	float bloom;	// how much of the glow is added
	float exposure; // what the light of the picture is multiplied by before it is made into what a screen shows
	float headroom; // how many times as bright as white the screen can show, where it can show more than white
	float ghost;	   // how much of the picture's bright part is thrown back across it by the lens
	float ghost_least; // how much brighter than where the glow begins a thing is before it is thrown back, as light
	float ghost_blur;	// how soft what is thrown back is: a size of the glow's image, 0 the sharpest
	float ghost_panini; // how far it is bent as a Panini picture is, 0 to 1
	float ghost_tan;	// the tangent of half the angle the picture takes in across
	float saturation;	// colour strength about its brightness: 1 as it is, 0 grey
}
push_constants;

float blue_noise (ivec2 u)
{
	return texelFetch (blue_noise_tex, ivec2 (uint (u.x) % 64, uint (u.y) % 64), 0).r;
}

#define SCREEN_EFFECT_FLAG_WATER_WARP 0x4
#define SCREEN_EFFECT_FLAG_PALETTIZE  0x8
#define SCREEN_EFFECT_FLAG_MENU		  0x10
#define SCREEN_EFFECT_FLAG_HDR        0x20
#define SCREEN_EFFECT_FLAG_AGX        0x40
#define SCREEN_EFFECT_FLAG_AGX_PUNCHY 0x80
#define SCREEN_EFFECT_FLAG_BLOOM      0x100
#define SCREEN_EFFECT_FLAG_DOF        0x200
#define SCREEN_EFFECT_FLAG_HDR_OUT    0x400
#define SCREEN_EFFECT_FLAG_GHOST      0x800

// What a screen is to show for a point of the picture. The picture is kept as the numbers a screen is sent,
// and may go above what a screen has. The glow is added to it as light, and the whole is then brought within
// the screen's range: by AgX, or by the shoulder the picture has always had. For a screen that can show light
// brighter than white the range is that much more, and the numbers go above 1: 1 is white still.
vec3 screen_effects_grade (vec3 color, vec2 uv, bool glow)
{
	color = max (color, vec3 (0.0));
	const uint flags = push_constants.flags;
	if ((flags & (SCREEN_EFFECT_FLAG_AGX | SCREEN_EFFECT_FLAG_BLOOM | SCREEN_EFFECT_FLAG_GHOST)) != 0)
	{
		vec3 light = pow (color, vec3 (2.2));
		if (glow && (flags & SCREEN_EFFECT_FLAG_BLOOM) != 0) light += textureLod (bloom_tex, uv, 0.0).rgb * push_constants.bloom;
		// And the lens throws the bright part of the picture back across it, through the middle of the frame.
		if (glow && (flags & SCREEN_EFFECT_FLAG_GHOST) != 0) light += lens_ghost (bloom_tex, uv, push_constants.ghost_least, push_constants.ghost_blur, push_constants.ghost_panini,
								  vec2 (push_constants.ghost_tan, push_constants.ghost_tan / max (push_constants.aspect_ratio, 1e-3))) *
					 push_constants.ghost;
		if ((flags & SCREEN_EFFECT_FLAG_AGX) != 0)
		{
			const float punch = (flags & SCREEN_EFFECT_FLAG_AGX_PUNCHY) != 0 ? 1.0 : 0.0;
			if ((flags & SCREEN_EFFECT_FLAG_HDR_OUT) != 0) color = agx_display_hdr (light * push_constants.exposure, punch, push_constants.headroom);
			else color = agx_display (light * push_constants.exposure, punch);
		}
		else color = pow (light, vec3 (1.0 / 2.2));
	}
	if ((flags & SCREEN_EFFECT_FLAG_AGX) == 0)
	{
		// The shoulder is under white, or under the most the screen has.
		const float top = (flags & SCREEN_EFFECT_FLAG_HDR_OUT) != 0 ? pow (max (push_constants.headroom, 1.0), 1.0 / 2.2) : 1.0;
		if ((flags & SCREEN_EFFECT_FLAG_HDR) != 0) color = RC_CompressHighlights (color / top, push_constants.hdr_contrast) * top;
	}
	if (push_constants.saturation != 1.0)
	{
		const float luma = dot (color, vec3 (0.2126, 0.7152, 0.0722));
		color = max (mix (vec3 (luma), color, push_constants.saturation), vec3 (0.0));
	}
	return color;
}

layout (local_size_x = 8, local_size_y = 8) in;
void main ()
{
	const uint pos_x = gl_GlobalInvocationID.x;
	const uint pos_y = gl_GlobalInvocationID.y;

	vec4 color = vec4 (0.0f, 0.0f, 0.0f, 0.0f);

	[[branch]] if ((push_constants.flags & SCREEN_EFFECT_FLAG_WATER_WARP) != 0)
	{
		const float cycle_x = 3.14159f * 5.0f;
		const float cycle_y = cycle_x * push_constants.aspect_ratio;
		const float amp_x = 1.0f / 300.0f;
		const float amp_y = amp_x * push_constants.aspect_ratio;

		const float pos_x_norm = float (pos_x) * push_constants.screen_size_rcp.x;
		const float pos_y_norm = float (pos_y) * push_constants.screen_size_rcp.y;

		const float tex_x = (pos_x_norm + (sin (pos_y_norm * cycle_x + push_constants.time) * amp_x)) * (1.0f - amp_x * 2.0f) + amp_x;
		const float tex_y = (pos_y_norm + (sin (pos_x_norm * cycle_y + push_constants.time) * amp_y)) * (1.0f - amp_y * 2.0f) + amp_y;

		color = texture (input_tex, vec2 (tex_x, tex_y));
	}
	else
		color = texelFetch (input_tex, ivec2 (min (push_constants.clamp_size.x, pos_x), min (push_constants.clamp_size.y, pos_y)), 0);
	[[branch]] if ((push_constants.flags & SCREEN_EFFECT_FLAG_DOF) != 0)
	{
		// What is out of focus has the picture out of focus laid over it. The picture's fourth part was how far each point is: it is not that any more.
		const vec4 soft = textureLod (dof_tex, (vec2 (pos_x, pos_y) + 0.5) * push_constants.screen_size_rcp, 0.0);
		color = vec4 (mix (color.rgb, soft.rgb, soft.a), 1.0);
	}
	if ((push_constants.flags & (SCREEN_EFFECT_FLAG_HDR | SCREEN_EFFECT_FLAG_AGX | SCREEN_EFFECT_FLAG_BLOOM | SCREEN_EFFECT_FLAG_GHOST)) != 0)
		color.rgb = screen_effects_grade (color.rgb, (vec2 (pos_x, pos_y) + 0.5) * push_constants.screen_size_rcp, true);

	[[branch]] if ((push_constants.flags & SCREEN_EFFECT_FLAG_PALETTIZE) != 0)
	{
		color.rgb = clamp (color.rgb, vec3 (0.0), vec3 (1.0));
		uvec3 search_color = uvec3 (color.rgb * 255.0f);
		uint  current_node_offset = 0;
		uint  current_shift = 7;
		uvec3 node_coords = uvec3 (0u);
		[[loop]] while (true)
		{
			const uvec3 node_offsets = (search_color - node_coords) >> current_shift;
			const uint	child_index = node_offsets.r + node_offsets.g * 2 + node_offsets.b * 4;
			const uint	offset = palette_octree.nodes[current_node_offset].children[child_index / 4][child_index % 4];
			[[branch]] if ((offset & (1u << 31)) == 0)
			{
				node_coords = node_coords + (node_offsets << current_shift);
				current_shift -= 1;
				current_node_offset = offset;
			}
			else
			{
				const uint num_colors = offset & 0xF;
				const uint colors_offset = (offset >> 4) & 0xFFFF;
				vec3	   best_color = texelFetch (palette_colors, int (colors_offset)).rgb;
				vec3	   second_best_color = best_color;
				float	   best_dist_sq = dot (color.rgb - best_color, color.rgb - best_color);
				float	   second_best_dist_sq = 1e38f;
				[[loop]] for (int i = 1; i < num_colors; ++i)
				{
					vec3  palette_color = texelFetch (palette_colors, int (colors_offset + i)).rgb;
					float dist_sq = dot (color.rgb - palette_color, color.rgb - palette_color);
					[[flatten]] if (dist_sq < best_dist_sq)
					{
						second_best_dist_sq = best_dist_sq;
						second_best_color = best_color;
						best_color = palette_color;
						best_dist_sq = dist_sq;
					}
					else if (dist_sq < second_best_dist_sq)
					{
						second_best_color = palette_color;
						second_best_dist_sq = dist_sq;
					}
				}

				float luma[3][3];
				[[unroll]] for (int y = -1; y <= 1; ++y)
				{
					[[unroll]] for (int x = -1; x <= 1; ++x)
					{
						ivec2 sample_pos = clamp (ivec2 (pos_x, pos_y) + ivec2 (x, y), ivec2 (0), ivec2 (push_constants.clamp_size));
						vec3  rgb = texelFetch (input_tex, sample_pos, 0).rgb;
						if ((push_constants.flags & (SCREEN_EFFECT_FLAG_HDR | SCREEN_EFFECT_FLAG_AGX)) != 0)
							rgb = screen_effects_grade (rgb, vec2 (0.0), false);
						rgb = clamp (rgb, vec3 (0.0), vec3 (1.0));
						luma[x + 1][y + 1] = (rgb.r + rgb.g + rgb.b) / 3.0f;
					}
				}

				// Run a sobel filter because we don't want to apply too much dithering to very smooth screen areas.
				float s[2] = {1.0f, 2.0f};
				vec2  sobel_xy = vec2 (
					 (s[0] * luma[0][0]) - (s[0] * luma[2][0]) + (s[1] * luma[0][1]) - (s[1] * luma[2][1]) + (s[0] * luma[0][2]) - (s[0] * luma[2][2]),
					 (s[0] * luma[0][0]) - (s[0] * luma[0][2]) + (s[1] * luma[1][0]) - (s[1] * luma[1][2]) + (s[0] * luma[2][0]) - (s[0] * luma[2][2]));
				float sobel = dot (sobel_xy, sobel_xy);

				float p = clamp ((5.0f - (sobel * 1e4f)), 1.0f, 5.0f);
				float a = pow (best_dist_sq, p);
				float b = pow (second_best_dist_sq, p);
				float ratio = a / (a + b);

				const float noise = blue_noise (ivec2 (pos_x, pos_y));
				color.rgb = (ratio <= noise) ? best_color : second_best_color;
				break;
			}
		}
	}

	color.rgb = mix (color.rgb, vec3 (push_constants.poly_blend_r, push_constants.poly_blend_g, push_constants.poly_blend_b), push_constants.poly_blend_a);
	[[branch]] if ((push_constants.flags & SCREEN_EFFECT_FLAG_MENU) != 0)
		color.rgb = mix (color.rgb, mix (color.rgb, vec3 (color.r * 0.3f + color.g * 0.59f + color.b * 0.11f), 0.5f) * 0.6f, push_constants.menu_alpha);

	if ((pos_x <= push_constants.clamp_size.x) && (pos_y <= push_constants.clamp_size.y))
		imageStore (output_image, ivec2 (pos_x, pos_y), color);
}
