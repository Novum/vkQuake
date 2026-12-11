/*
Copyright (C) 2016 Axel Gneiting

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#ifndef __SHADERS_H
#define __SHADERS_H

#define DECLARE_SHADER_SPV(name)             \
	extern const unsigned char name##_spv[]; \
	extern const int		   name##_spv_size;

DECLARE_SHADER_SPV (basic_vert);
DECLARE_SHADER_SPV (basic_frag);
DECLARE_SHADER_SPV (fte_particles_frag);
DECLARE_SHADER_SPV (volume_frag);
DECLARE_SHADER_SPV (fte_particles_msaa_frag);
DECLARE_SHADER_SPV (volume_msaa_frag);
DECLARE_SHADER_SPV (godray_frag);
DECLARE_SHADER_SPV (godray_msaa_frag);
DECLARE_SHADER_SPV (basic_oit_frag);
DECLARE_SHADER_SPV (basic_mboit_moment_frag);
DECLARE_SHADER_SPV (basic_mboit_composite_frag);
DECLARE_SHADER_SPV (basic_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (basic_alphatest_frag);
DECLARE_SHADER_SPV (basic_notex_frag);
DECLARE_SHADER_SPV (basic_msdf_frag);
DECLARE_SHADER_SPV (draw_pic_frag);
DECLARE_SHADER_SPV (draw_pic_alphatest_frag);
DECLARE_SHADER_SPV (draw_pic_xbr_frag);
DECLARE_SHADER_SPV (draw_pic_xbr_alphatest_frag);
DECLARE_SHADER_SPV (draw_pic_xbr_vert);
DECLARE_SHADER_SPV (world_vert);
DECLARE_SHADER_SPV (world_frag);
DECLARE_SHADER_SPV (world_oit_frag);
DECLARE_SHADER_SPV (world_mboit_moment_frag);
DECLARE_SHADER_SPV (world_mboit_composite_frag);
DECLARE_SHADER_SPV (world_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_vert);
DECLARE_SHADER_SPV (alias_instanced_vert);
DECLARE_SHADER_SPV (alias_ecs_cull_comp);
DECLARE_SHADER_SPV (radiance_receiver_world_frag);
DECLARE_SHADER_SPV (radiance_receiver_model_frag);
DECLARE_SHADER_SPV (radiance_receiver_model_alphatest_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_sw_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_sw_alphatest_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_rt_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_rt_alphatest_frag);
DECLARE_SHADER_SPV (radiance_receiver_half_comp);
DECLARE_SHADER_SPV (radiance_receiver_half_fast_comp);
DECLARE_SHADER_SPV (radiance_receiver_half_msaa_comp);
DECLARE_SHADER_SPV (radiance_receiver_half_fast_msaa_comp);
DECLARE_SHADER_SPV (radiance_receiver_depth_resolve_frag);
DECLARE_SHADER_SPV (radiance_receiver_reconstruct_comp);
DECLARE_SHADER_SPV (radiance_receiver_filter_comp);
DECLARE_SHADER_SPV (radiance_receiver_diagnostics_comp);
DECLARE_SHADER_SPV (radiance_receiver_direct_fast_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_miss_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_miss_rt_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_no_record_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_miss_no_record_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_light_miss_no_record_rt_comp);
DECLARE_SHADER_SPV (world_receiver_forward_lit_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_alphatest_frag);
DECLARE_SHADER_SPV (world_receiver_forward_lit_rt_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_rt_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_rt_alphatest_frag);
DECLARE_SHADER_SPV (radiance_receiver_soft_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_soft_rt_comp);
DECLARE_SHADER_SPV (radiance_receiver_direct_fast_v2_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_direct_fast_v2_rt_comp);
DECLARE_SHADER_SPV (radiance_receiver_soft_v2_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_soft_v2_rt_comp);
DECLARE_SHADER_SPV (radiance_receiver_direct_fast_rt_comp);
DECLARE_SHADER_SPV (world_receiver_forward_fast_sw_frag);
DECLARE_SHADER_SPV (world_receiver_forward_fast_rt_frag);
DECLARE_SHADER_SPV (radiance_receiver_direct_sw_comp);
DECLARE_SHADER_SPV (radiance_receiver_direct_rt_comp);
DECLARE_SHADER_SPV (world_receiver_forward_sw_frag);
DECLARE_SHADER_SPV (world_receiver_forward_rt_frag);
DECLARE_SHADER_SPV (radiance_trace_sw_comp);
DECLARE_SHADER_SPV (radiance_trace_rt_comp);
DECLARE_SHADER_SPV (radiance_merge_comp);
DECLARE_SHADER_SPV (radiance_split_build_comp);
DECLARE_SHADER_SPV (radiance_split_trace_sw_comp);
DECLARE_SHADER_SPV (radiance_split_trace_rt_comp);
DECLARE_SHADER_SPV (radiance_split_resolve_comp);
DECLARE_SHADER_SPV (world_radiance_vert);
DECLARE_SHADER_SPV (alias_radiance_vert);
DECLARE_SHADER_SPV (alias_instanced_radiance_vert);
DECLARE_SHADER_SPV (md5_radiance_vert);
DECLARE_SHADER_SPV (md5_8_radiance_vert);
DECLARE_SHADER_SPV (world_radiance_sw_frag);
DECLARE_SHADER_SPV (world_radiance_sw_oit_frag);
DECLARE_SHADER_SPV (world_radiance_sw_mboit_moment_frag);
DECLARE_SHADER_SPV (world_radiance_sw_mboit_composite_frag);
DECLARE_SHADER_SPV (world_radiance_sw_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_oit_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_oit_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_radiance_sw_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_radiance_sw_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_radiance_sw_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_radiance_sw_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (world_radiance_rt_frag);
DECLARE_SHADER_SPV (world_radiance_rt_oit_frag);
DECLARE_SHADER_SPV (world_radiance_rt_mboit_moment_frag);
DECLARE_SHADER_SPV (world_radiance_rt_mboit_composite_frag);
DECLARE_SHADER_SPV (world_radiance_rt_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_oit_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_oit_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_radiance_rt_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_radiance_rt_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_radiance_rt_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_radiance_rt_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (world_mesh_radiance_mesh);
DECLARE_SHADER_SPV (world_task_mesh_radiance_mesh);
/* r_openpbr 1 variants of the opaque Radiance forward shaders. */
DECLARE_SHADER_SPV (world_receiver_forward_sw_pbr_frag);
DECLARE_SHADER_SPV (world_receiver_forward_rt_pbr_frag);
DECLARE_SHADER_SPV (world_receiver_forward_fast_sw_pbr_frag);
DECLARE_SHADER_SPV (world_receiver_forward_fast_rt_pbr_frag);
DECLARE_SHADER_SPV (world_receiver_forward_lit_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_alphatest_pbr_frag);
DECLARE_SHADER_SPV (world_receiver_forward_lit_rt_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_rt_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_lit_rt_alphatest_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_sw_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_sw_alphatest_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_rt_pbr_frag);
DECLARE_SHADER_SPV (alias_receiver_forward_fast_rt_alphatest_pbr_frag);
DECLARE_SHADER_SPV (world_radiance_sw_pbr_frag);
DECLARE_SHADER_SPV (world_radiance_rt_pbr_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_pbr_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_pbr_frag);
DECLARE_SHADER_SPV (alias_radiance_sw_alphatest_pbr_frag);
DECLARE_SHADER_SPV (alias_radiance_rt_alphatest_pbr_frag);
DECLARE_SHADER_SPV (alias_frag);
DECLARE_SHADER_SPV (alias_alphatest_frag);
DECLARE_SHADER_SPV (alias_oit_frag);
DECLARE_SHADER_SPV (alias_alphatest_oit_frag);
DECLARE_SHADER_SPV (alias_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (alias_alphatest_mboit_moment_frag);
DECLARE_SHADER_SPV (alias_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (alias_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_alphatest_mboit_composite_frag);
DECLARE_SHADER_SPV (md5_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_SPV (md5_vert);
DECLARE_SHADER_SPV (md5_8_vert);
DECLARE_SHADER_SPV (sky_layer_vert);
DECLARE_SHADER_SPV (sky_layer_frag);
DECLARE_SHADER_SPV (sky_cloud_frag);
DECLARE_SHADER_SPV (flare_frag);
DECLARE_SHADER_SPV (dof_depth_msaa_frag);
DECLARE_SHADER_SPV (dof_depth_frag);
DECLARE_SHADER_SPV (sky_box_frag);
DECLARE_SHADER_SPV (sky_cube_vert);
DECLARE_SHADER_SPV (sky_cube_frag);
DECLARE_SHADER_SPV (postprocess_vert);
DECLARE_SHADER_SPV (volume_vert);
DECLARE_SHADER_SPV (flare_vert);
DECLARE_SHADER_SPV (postprocess_frag);
DECLARE_SHADER_SPV (scene_upscale_frag);
DECLARE_SHADER_SPV (kru_motion_comp);
DECLARE_SHADER_SPV (kru_motion_objects_comp);
DECLARE_SHADER_SPV (kru_splat_comp);
DECLARE_SHADER_SPV (kru_resolve_comp);
DECLARE_SHADER_SPV (ssao_composite_frag);
DECLARE_SHADER_SPV (ssao_composite_debug_frag);
DECLARE_SHADER_SPV (ssao_composite_msaa_debug_frag);
DECLARE_SHADER_SPV (ssao_prepare_comp);
DECLARE_SHADER_SPV (ssao_prepare_msaa_comp);
DECLARE_SHADER_SPV (ssao_evaluate_comp);
DECLARE_SHADER_SPV (ssao_evaluate_fp16_comp);
DECLARE_SHADER_SPV (ssao_mip_comp);
DECLARE_SHADER_SPV (ssao_mip_fp16_comp);
DECLARE_SHADER_SPV (ssao_mip_msaa_comp);
DECLARE_SHADER_SPV (ssao_mip_msaa_fp16_comp);
DECLARE_SHADER_SPV (ssao_filter_comp);
DECLARE_SHADER_SPV (ssao_filter_fp16_comp);
DECLARE_SHADER_SPV (ssao_composite_msaa_frag);
DECLARE_SHADER_SPV (wboit_resolve_frag);
DECLARE_SHADER_SPV (wboit_resolve_msaa_frag);
DECLARE_SHADER_SPV (mboit_resolve_frag);
DECLARE_SHADER_SPV (mboit_resolve_msaa_frag);
DECLARE_SHADER_SPV (screen_effects_8bit_comp);
DECLARE_SHADER_SPV (screen_effects_10bit_comp);
DECLARE_SHADER_SPV (screen_effects_hdr_comp);
DECLARE_SHADER_SPV (cs_tex_warp_comp);
DECLARE_SHADER_SPV (indirect_comp);
DECLARE_SHADER_SPV (indirect_clear_comp);
DECLARE_SHADER_SPV (post_bloom_comp);
DECLARE_SHADER_SPV (post_dof_comp);
DECLARE_SHADER_SPV (post_tent_comp);
DECLARE_SHADER_SPV (meshlet_cull_comp);
DECLARE_SHADER_SPV (meshlet_hiz_comp);
DECLARE_SHADER_SPV (world_mesh_mesh);
DECLARE_SHADER_SPV (world_task_task);
DECLARE_SHADER_SPV (world_task_mesh_mesh);
DECLARE_SHADER_SPV (meshlet_hiz_raster_comp);
DECLARE_SHADER_SPV (meshlet_hiz_reduce_comp);
DECLARE_SHADER_SPV (showtris_vert);
DECLARE_SHADER_SPV (showtris_frag);
DECLARE_SHADER_SPV (md5_debug_vert);
DECLARE_SHADER_SPV (update_lightmap_8bit_comp);
DECLARE_SHADER_SPV (update_lightmap_8bit_rt_comp);
DECLARE_SHADER_SPV (update_lightmap_10bit_comp);
DECLARE_SHADER_SPV (update_lightmap_10bit_rt_comp);
DECLARE_SHADER_SPV (ray_debug_comp);
DECLARE_SHADER_SPV (ray_debug_hdr_comp);
DECLARE_SHADER_SPV (mesh_interpolate_comp);
DECLARE_SHADER_SPV (skinning_comp);
DECLARE_SHADER_SPV (skinning_8_comp);

#undef DECLARE_SHADER_SPV

#endif
