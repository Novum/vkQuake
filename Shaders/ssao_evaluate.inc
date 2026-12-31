// MIT License
//
// Copyright (c) 2016-2021 Intel Corporation
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

// Specialize loop bounds while retaining the original sampling arithmetic.
layout (constant_id = 0) const uint quality = 1;

layout (local_size_x = 8, local_size_y = 8) in;
layout (set = 0, binding = 0) uniform sampler2D world_depth;
layout (set = 1, binding = 0) uniform usampler2D hilbert_lut;
layout (set = 1, binding = 1) uniform usampler2D depth_mismatch;
layout (r8, set = 2, binding = 0) uniform writeonly image2D out_working_ao_term;
layout (r8, set = 3, binding = 0) uniform writeonly image2D out_working_edges;
#include "gtao.inc"
#include "thread_group_tiling.inc"

// Luma XeGTAO.hlsl
#ifndef VISIBILITY_BITMASK
#define VISIBILITY_BITMASK 1
#endif

// Luma XeGTAO.hlsl
#ifndef VIEW_CENTERED_SLICES_ENABLED
#define VIEW_CENTERED_SLICES_ENABLED 1
#endif

// Precision boundaries follow XeGTAO_MainPass and its helpers (see gtao.inc).

vec3 compute_viewspace_position (vec2 screen_pos, float viewspace_depth)
{
	vec3 ret;
	ret.xy = (pc.viewport.zw * screen_pos.xy + pc.projection.xy) * viewspace_depth;
	ret.z = viewspace_depth;
	return ret;
}

half4 calculate_edges (half center_z, half left_z, half right_z, half top_z, half bottom_z)
{
	half4 edges_lrtb = half4 (left_z, right_z, top_z, bottom_z) - center_z;
	half  slope_lr = (edges_lrtb.y - edges_lrtb.x) * half (0.5);
	half  slope_tb = (edges_lrtb.w - edges_lrtb.z) * half (0.5);
	half4 edges_lrtb_slope_adjusted = edges_lrtb + half4 (slope_lr, -slope_lr, slope_tb, -slope_tb);
	edges_lrtb = min (abs (edges_lrtb), abs (edges_lrtb_slope_adjusted));
	return clamp (half (1.25) - edges_lrtb / (center_z * half (0.011)), half (0.0), half (1.0));
}

half pack_edges (half4 edges_lrtb)
{
	edges_lrtb = round (clamp (edges_lrtb, half (0.0), half (1.0)) * half (2.9));
	return dot (edges_lrtb, half4 (64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}

vec3 calculate_normal (vec4 edges_lrtb, vec3 pix_center_pos, vec3 pix_l_pos, vec3 pix_r_pos, vec3 pix_t_pos, vec3 pix_b_pos)
{
	vec4 accepted_normals =
		clamp (vec4 (edges_lrtb.x * edges_lrtb.z, edges_lrtb.z * edges_lrtb.y, edges_lrtb.y * edges_lrtb.w, edges_lrtb.w * edges_lrtb.x) + 0.01, 0.0, 1.0);
	pix_l_pos = normalize (pix_l_pos - pix_center_pos);
	pix_r_pos = normalize (pix_r_pos - pix_center_pos);
	pix_t_pos = normalize (pix_t_pos - pix_center_pos);
	pix_b_pos = normalize (pix_b_pos - pix_center_pos);
	vec3 pixel_normal = accepted_normals.x * cross (pix_l_pos, pix_t_pos) + accepted_normals.y * cross (pix_t_pos, pix_r_pos) +
						accepted_normals.z * cross (pix_r_pos, pix_b_pos) + accepted_normals.w * cross (pix_b_pos, pix_l_pos);
	pixel_normal = normalize (pixel_normal);
	return pixel_normal;
}

half fast_sqrt (float x)
{
	return half (intBitsToFloat (0x1fbd1df5 + (floatBitsToInt (x) >> 1)));
}

half fast_acos (half in_x)
{
	half pi = half (3.141593);
	half half_pi = half (1.570796);
	half x = abs (in_x);
	half res = half (-0.156583) * x + half_pi;
	res *= fast_sqrt (half (1.0) - x);
	return (in_x >= half (0.0)) ? res : pi - res;
}

// Bound the receiver's samples in source tiles, including the coarsest depth
// sampling grid. Tags require exactly matching encoded world and scene depths.
bool matching_depth_footprint (uvec2 pixel, vec2 pixel_size, float radius)
{
	if (!(radius >= 0.0))
		return false;
	ivec2 size = textureSize (world_depth, 0);
	ivec2 coarse_size = textureSize (world_depth, 4);
	// Include the minimum sample offset, rounding, and FP16 coordinate error.
	float extent = ceil (radius * 1.02 + 4.0);
	vec2  uv_min = max ((vec2 (pixel) + 0.5 - extent) * pixel_size, vec2 (0.0));
	vec2  uv_max = min ((vec2 (pixel) + 0.5 + extent) * pixel_size, vec2 (1.0));
	ivec2 first = (min (ivec2 (uv_min * vec2 (coarse_size)), coarse_size - 1) * 16) >> 7;
	ivec2 last = min (ivec2 (uv_max * vec2 (size)), size - 1) >> 7;
	ivec2 first_word = first >> ivec2 (3, 2);
	ivec2 last_word = last >> ivec2 (3, 2);
	for (int y = first_word.y; y <= last_word.y; ++y)
	{
		uint y0 = uint (max (first.y - y * 4, 0));
		uint y1 = uint (min (last.y - y * 4, 3));
		uint rows = (0xffffffffu << (y0 * 8u)) & (0xffffffffu >> ((3u - y1) * 8u));
		for (int x = first_word.x; x <= last_word.x; ++x)
		{
			uint flags = texelFetch (depth_mismatch, ivec2 (x, y), 0).r;
			uint x0 = uint (max (first.x - x * 8, 0));
			uint x1 = uint (min (last.x - x * 8, 7));
			uint columns = ((0xffu << x0) & (0xffu >> (7u - x1))) * 0x01010101u;
			if ((flags & rows & columns) != 0u)
				return false;
		}
	}
	return true;
}

#if VISIBILITY_BITMASK > 0
#define SECTOR_COUNT 32u
#define THICKNESS_RATIO 0.55
uint vb_update_sectors (float min_horizon, float max_horizon)
{
	uint start = uint (min_horizon * float (SECTOR_COUNT));
	uint angle = uint (round ((max_horizon - min_horizon) * float (SECTOR_COUNT)));
	if (angle == 0u) 
		return 0u;
	uint angle_bitfield = 0xffffffffu >> (SECTOR_COUNT - angle);
	return angle_bitfield << start;
}
uint vb_process_sample (vec3 delta, half3 view_vec, half n, float sampling_direction, float effect_radius)
{
	float distance_squared = dot (delta, delta);
	if (distance_squared <= 0.0 || distance_squared >= effect_radius * effect_radius)
		return 0u;

	vec3 view = normalize (vec3 (view_vec));
	vec3 delta_back = delta - view * (effect_radius * THICKNESS_RATIO);
	if (dot (delta_back, delta_back) <= 0.0)
		return 0u;

	vec2 horizon_cos = vec2 (dot (normalize (delta), view), dot (normalize (delta_back), view));
	vec2 horizon = vec2 (fast_acos (half (horizon_cos.x)), fast_acos (half (horizon_cos.y)));
	horizon = smoothstep (0.0, 1.0, (sampling_direction * -horizon - float (n) + 1.570796) / 3.141593);
	horizon = sampling_direction >= 0.0 ? horizon.yx : horizon.xy;

	return vb_update_sectors (horizon.x, horizon.y);
}
#endif

#if VIEW_CENTERED_SLICES_ENABLED > 0
vec3 vcs_direction(vec3 viewVec, float cosAngle, float sinAngle)
{
	float k = 1.0 / (1.0 - viewVec.z);
	float xy = -viewVec.x * viewVec.y * k;
	vec3 axisX = vec3 (1.0 - viewVec.x * viewVec.x * k, xy, viewVec.x);
	vec3 axisY = vec3 (xy, 1.0 - viewVec.y * viewVec.y * k, viewVec.y);
	return axisX * cosAngle + axisY * sinAngle;
}

vec2 vcs_project_slice(vec3 sliceDir, vec3 pixCenterPos, vec2 viewMulPixelSize)
{
	return normalize ((sliceDir.xy * pixCenterPos.z - pixCenterPos.xy * sliceDir.z) / viewMulPixelSize);
}
#endif

void main ()
{
	uvec2		   pixel = tiled_global_invocation_id ();
	gtao_constants c = get_gtao_constants ();
	if (any (greaterThanEqual (pixel, uvec2 (c.viewport_size))))
		return;
	if (texelFetch (world_depth, ivec2 (pixel), 0).x >= 65504.0)
	{
		imageStore (out_working_ao_term, ivec2 (pixel), vec4 (2.0 / 3.0));
		imageStore (out_working_edges, ivec2 (pixel), vec4 (0));
		return;
	}
	uint  index = texelFetch (hilbert_lut, ivec2 (pixel & 63u), 0).r;
	index += int(pc.settings.z);
	half2 noise = half2 (fract (0.5 + float (index) * vec2 (0.75487766624669276, 0.56984029099805326)));
	// HalfRes: 4x3x2; Medium 2x3x2; High: 3x3x2.
	half  slice_count = half (quality == 1u ? 4u : quality);
	half  steps_per_slice = half (3.0);

	vec2 normalized_screen_pos = (pixel + vec2 (0.5)) * c.viewport_pixel_size;

	half4 values_ul = half4 (textureGather (world_depth, pixel * c.viewport_pixel_size, 0));
	half4 values_br = half4 (textureGatherOffset (world_depth, pixel * c.viewport_pixel_size, ivec2 (1, 1), 0));

	half viewspace_z = values_ul.y;

	half pix_lz = values_ul.x;
	half pix_tz = values_ul.z;
	half pix_rz = values_br.z;
	half pix_bz = values_br.x;

	half4 edges_lrtb = calculate_edges (viewspace_z, pix_lz, pix_rz, pix_tz, pix_bz);
	imageStore (out_working_edges, ivec2 (pixel), vec4 (pack_edges (edges_lrtb)));

	half effect_radius = half (c.effect_radius);
#if VISIBILITY_BITMASK == 0
	effect_radius *= half (1.457);
#endif

	half mask_z = viewspace_z * half (0.99920);
	half mask_radius = effect_radius / half (float (mask_z) * c.ndc_to_view_mul_x_pixel_size.x);
	if (matching_depth_footprint (pixel, c.viewport_pixel_size, float (mask_radius)))
	{
		imageStore (out_working_ao_term, ivec2 (pixel), vec4 (2.0 / 3.0));
		return;
	}

	vec3  center = compute_viewspace_position (normalized_screen_pos, viewspace_z);
	vec3  left = compute_viewspace_position (normalized_screen_pos + vec2 (-1, 0) * c.viewport_pixel_size, pix_lz);
	vec3  right = compute_viewspace_position (normalized_screen_pos + vec2 (1, 0) * c.viewport_pixel_size, pix_rz);
	vec3  top = compute_viewspace_position (normalized_screen_pos + vec2 (0, -1) * c.viewport_pixel_size, pix_tz);
	vec3  bottom = compute_viewspace_position (normalized_screen_pos + vec2 (0, 1) * c.viewport_pixel_size, pix_bz);
	half3 viewspace_normal = half3 (calculate_normal (vec4 (edges_lrtb), center, left, right, top, bottom));

	// XeGTAO bias for FP16 depth storage.
	viewspace_z *= half (0.99920);

	vec3  pix_center_pos = compute_viewspace_position (normalized_screen_pos, viewspace_z);
	half3 view_vec = half3 (normalize (-pix_center_pos));

	half sample_distribution_power = half (2.0);

#if VISIBILITY_BITMASK == 0
	half falloff_range = half (0.615) * effect_radius;
	half falloff_from = effect_radius * (half (1.0) - half (c.effect_falloff_range));

	half falloff_mul = half (-1.0) / falloff_range;
	half falloff_add = falloff_from / falloff_range + half (1.0);
#endif

	half world_visibility = half (0.0);
	half scene_visibility = half (0.0);

	half noise_slice = noise.x;
	half noise_sample = noise.y;

	// Keep the near-sample exclusion and small-radius fade in full-resolution pixels.
	half resolution_scale = quality == 1u ? half (2.0) : half (1.0);
	half pixel_too_close_threshold = half (1.3) / resolution_scale;

	vec2 pixel_dir_rb_viewspace_size_at_center_z = vec2 (viewspace_z) * c.ndc_to_view_mul_x_pixel_size;

	half screenspace_radius = effect_radius / half (pixel_dir_rb_viewspace_size_at_center_z.x);

#if VISIBILITY_BITMASK == 0
	half small_radius_fade = clamp ((half (10.0) - screenspace_radius * resolution_scale) / half (100.0), half (0.0), half (1.0)) * half (0.5);
	world_visibility += small_radius_fade;
	scene_visibility += small_radius_fade;
#endif

	half min_s = pixel_too_close_threshold / screenspace_radius;

	for (half slice = half (0.0); slice < half (quality == 1u ? 4u : quality); slice++)
	{
		half slice_k = (slice + noise_slice) / slice_count;

		half  phi = slice_k * half (3.1415926535897932384626433832795);
		half  cos_phi = cos (phi);
		half  sin_phi = sin (phi);

#if VIEW_CENTERED_SLICES_ENABLED == 0
		half2 omega = half2 (cos_phi, -sin_phi);
#else
	vec3  slice_dir = vcs_direction (normalize (-pix_center_pos), float (cos_phi), float (sin_phi));
	half3 ortho_direction_vec = half3 (slice_dir);
	half2 omega = half2 (vcs_project_slice (slice_dir, pix_center_pos, c.ndc_to_view_mul_x_pixel_size));
#endif

		omega *= screenspace_radius;

#if VIEW_CENTERED_SLICES_ENABLED == 0
		half3 direction_vec = half3 (cos_phi, sin_phi, half (0.0));

		half3 ortho_direction_vec = direction_vec - (dot (direction_vec, view_vec) * view_vec);
#endif

		half3 axis_vec = normalize (cross (ortho_direction_vec, view_vec));

		half3 projected_normal_vec = viewspace_normal - axis_vec * dot (viewspace_normal, axis_vec);

		half sign_norm = sign (dot (ortho_direction_vec, projected_normal_vec));

		half projected_normal_vec_length = length (projected_normal_vec);
		half cos_norm = clamp (dot (projected_normal_vec, view_vec) / projected_normal_vec_length, half (0.0), half (1.0));

		half n = sign_norm * fast_acos (cos_norm);

#if VISIBILITY_BITMASK == 1
		uint global_occluded_bitfield_world = 0u;
		uint global_occluded_bitfield_scene = 0u;
#else
		half low_horizon_cos0 = cos (n + half (1.5707963267948966192313216916398));
		half low_horizon_cos1 = cos (n - half (1.5707963267948966192313216916398));

		half world_horizon_cos0 = low_horizon_cos0;
		half world_horizon_cos1 = low_horizon_cos1;
		half scene_horizon_cos0 = low_horizon_cos0;
		half scene_horizon_cos1 = low_horizon_cos1;
#endif

		for (half step = half (0.0); step < half (3.0); step++)
		{
			half step_base_noise = (slice + step * steps_per_slice) * half (0.6180339887498948482);
			half step_noise = fract (noise_sample + step_base_noise);

			half s = (step + step_noise) / (steps_per_slice);

			s = pow (s, sample_distribution_power);

			s += min_s;

			half2 sample_offset = s * omega;

			half sample_offset_length = length (sample_offset);

			half mip_level = half (clamp (float (log2 (sample_offset_length)) - c.depth_mip_sampling_offset, 0.0, 5.0));

			sample_offset = round (sample_offset) * half2 (c.viewport_pixel_size);

			vec2 sample_screen_pos0 = normalized_screen_pos + vec2 (sample_offset);
			vec2 sample_depth0 = vec2 (half2 (textureLod (world_depth, sample_screen_pos0, float (mip_level)).xy));
			vec3 world_sample_pos0 = compute_viewspace_position (sample_screen_pos0, sample_depth0.x);

			vec2 sample_screen_pos1 = normalized_screen_pos - vec2 (sample_offset);
			vec2 sample_depth1 = vec2 (half2 (textureLod (world_depth, sample_screen_pos1, float (mip_level)).xy));
			vec3 world_sample_pos1 = compute_viewspace_position (sample_screen_pos1, sample_depth1.x);

			vec3 world_sample_delta0 = world_sample_pos0 - pix_center_pos;
			vec3 world_sample_delta1 = world_sample_pos1 - pix_center_pos;

			bool in_bounds0 = all (greaterThanEqual (sample_screen_pos0, vec2 (0))) && all (lessThanEqual (sample_screen_pos0, vec2 (1)));
			bool in_bounds1 = all (greaterThanEqual (sample_screen_pos1, vec2 (0))) && all (lessThanEqual (sample_screen_pos1, vec2 (1)));

#if VISIBILITY_BITMASK == 0
			half world_sample_dist0 = half (length (world_sample_delta0));
			half world_sample_dist1 = half (length (world_sample_delta1));

			half3 world_sample_horizon_vec0 = half3 (world_sample_delta0 / float (world_sample_dist0));
			half3 world_sample_horizon_vec1 = half3 (world_sample_delta1 / float (world_sample_dist1));
			half  world_weight0 = clamp (world_sample_dist0 * falloff_mul + falloff_add, half (0.0), half (1.0));
			half  world_weight1 = clamp (world_sample_dist1 * falloff_mul + falloff_add, half (0.0), half (1.0));
			world_weight0 *= sample_depth0.x < 65504.0 && in_bounds0 ? half (1.0) : half (0.0);
			world_weight1 *= sample_depth1.x < 65504.0 && in_bounds1 ? half (1.0) : half (0.0);

			half world_shc0 = dot (world_sample_horizon_vec0, view_vec);
			half world_shc1 = dot (world_sample_horizon_vec1, view_vec);

			world_shc0 = mix (low_horizon_cos0, world_shc0, world_weight0);
			world_shc1 = mix (low_horizon_cos1, world_shc1, world_weight1);

			// Equal depths have identical sample contributions, even if earlier samples made the horizons differ.
			half scene_shc0 = world_shc0;
			half scene_shc1 = world_shc1;
			if (sample_depth0.x != sample_depth0.y)
			{
				vec3  scene_sample_pos0 = compute_viewspace_position (sample_screen_pos0, sample_depth0.y);
				vec3  scene_sample_delta0 = scene_sample_pos0 - pix_center_pos;
				half  scene_sample_dist0 = half (length (scene_sample_delta0));
				half3 scene_sample_horizon_vec0 = half3 (scene_sample_delta0 / float (scene_sample_dist0));
				half  scene_weight0 = clamp (scene_sample_dist0 * falloff_mul + falloff_add, half (0.0), half (1.0));
				scene_weight0 *= sample_depth0.y < 65504.0 && in_bounds0 ? half (1.0) : half (0.0);
				scene_shc0 = dot (scene_sample_horizon_vec0, view_vec);
				scene_shc0 = mix (low_horizon_cos0, scene_shc0, scene_weight0);
			}
			if (sample_depth1.x != sample_depth1.y)
			{
				vec3  scene_sample_pos1 = compute_viewspace_position (sample_screen_pos1, sample_depth1.y);
				vec3  scene_sample_delta1 = scene_sample_pos1 - pix_center_pos;
				half  scene_sample_dist1 = half (length (scene_sample_delta1));
				half3 scene_sample_horizon_vec1 = half3 (scene_sample_delta1 / float (scene_sample_dist1));
				half  scene_weight1 = clamp (scene_sample_dist1 * falloff_mul + falloff_add, half (0.0), half (1.0));
				scene_weight1 *= sample_depth1.y < 65504.0 && in_bounds1 ? half (1.0) : half (0.0);
				scene_shc1 = dot (scene_sample_horizon_vec1, view_vec);
				scene_shc1 = mix (low_horizon_cos1, scene_shc1, scene_weight1);
			}

			world_horizon_cos0 = max (world_horizon_cos0, world_shc0);
			world_horizon_cos1 = max (world_horizon_cos1, world_shc1);
			scene_horizon_cos0 = max (scene_horizon_cos0, scene_shc0);
			scene_horizon_cos1 = max (scene_horizon_cos1, scene_shc1);
#else
			uint world_sectors0 = in_bounds0 && sample_depth0.x < 65504.0 ? vb_process_sample (world_sample_delta0, view_vec, n, -1.0, float (effect_radius)) : 0u;
			uint world_sectors1 = in_bounds1 && sample_depth1.x < 65504.0 ? vb_process_sample (world_sample_delta1, view_vec, n,  1.0, float (effect_radius)) : 0u;

			uint scene_sectors0 = world_sectors0;
			uint scene_sectors1 = world_sectors1;

			if (sample_depth0.x != sample_depth0.y)
			{
				scene_sectors0 = 0u;
				if (in_bounds0 && sample_depth0.y < 65504.0)
				{
					vec3 scene_delta = compute_viewspace_position (sample_screen_pos0, sample_depth0.y) - pix_center_pos;
					scene_sectors0 = vb_process_sample (scene_delta, view_vec, n, -1.0, float (effect_radius));
				}
			}
			if (sample_depth1.x != sample_depth1.y)
			{
				scene_sectors1 = 0u;
				if (in_bounds1 && sample_depth1.y < 65504.0)
				{
					vec3 scene_delta = compute_viewspace_position (sample_screen_pos1, sample_depth1.y) - pix_center_pos;
					scene_sectors1 = vb_process_sample (scene_delta, view_vec, n, 1.0, float (effect_radius));
				}
			}

			global_occluded_bitfield_world |= world_sectors0 | world_sectors1;
			global_occluded_bitfield_scene |= scene_sectors0 | scene_sectors1;
#endif
		}

#if VISIBILITY_BITMASK == 0
		projected_normal_vec_length = mix (projected_normal_vec_length, half (1.0), half (0.05));

		half world_h0 = -fast_acos (world_horizon_cos1);
		half world_h1 = fast_acos (world_horizon_cos0);

		half world_iarc0 = (cos_norm + half (2.0) * world_h0 * sin (n) - cos (half (2.0) * world_h0 - n)) / half (4.0);
		half world_iarc1 = (cos_norm + half (2.0) * world_h1 * sin (n) - cos (half (2.0) * world_h1 - n)) / half (4.0);

		// Matching horizons have identical arc integrals, even if earlier slices differed.
		half scene_iarc0 = world_iarc0;
		half scene_iarc1 = world_iarc1;
		if (scene_horizon_cos0 != world_horizon_cos0 || scene_horizon_cos1 != world_horizon_cos1)
		{
			half scene_h0 = -fast_acos (scene_horizon_cos1);
			half scene_h1 = fast_acos (scene_horizon_cos0);
			scene_iarc0 = (cos_norm + half (2.0) * scene_h0 * sin (n) - cos (half (2.0) * scene_h0 - n)) / half (4.0);
			scene_iarc1 = (cos_norm + half (2.0) * scene_h1 * sin (n) - cos (half (2.0) * scene_h1 - n)) / half (4.0);
		}
		half world_local_visibility = projected_normal_vec_length * (world_iarc0 + world_iarc1);
		world_visibility += world_local_visibility;
		half scene_local_visibility = projected_normal_vec_length * (scene_iarc0 + scene_iarc1);
		scene_visibility += scene_local_visibility;
#else
		world_visibility += half (SECTOR_COUNT - uint (bitCount (global_occluded_bitfield_world)));
		scene_visibility += half (SECTOR_COUNT - uint (bitCount (global_occluded_bitfield_scene)));
#endif
	}
	// Divide out world-only occlusion so only the entities' additional occlusion remains.
	// The world/scene ratio is vkQuake-specific; retain its FP32 division before XeGTAO output processing.
	half visibility = half (clamp (float (scene_visibility) / max (float (world_visibility), 1e-5), 0.0, 1.0));
	// Fewer horizon samples underestimate occlusion; compensate without changing the radius or sample count.
	half visibility_power = quality < 3u ? half (3.5) : half (c.final_value_power);
	visibility = pow (visibility, visibility_power);
	visibility = max (half (0.03), visibility);

	visibility = clamp (visibility / half (1.5), half (0.0), half (1.0));
	imageStore (out_working_ao_term, ivec2 (pixel), vec4 (visibility));
}
