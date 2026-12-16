/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers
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

#include "quakedef.h"
#include "ssao.h"

/*
===============
R_CreatePipelineLayouts
===============
*/
void R_CreatePipelineLayouts ()
{
	Sys_Printf ("Creating pipeline layouts\n");

	VkResult err;

	{
		// Basic
		VkDescriptorSetLayout basic_descriptor_set_layouts[2] = {
			vulkan_globals.single_texture_set_layout.handle, vulkan_globals.mboit_input_attachment_set_layout.handle};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 22 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (basic_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = basic_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.basic_pipeline_layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.basic_pipeline_layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "basic_pipeline_layout");
		vulkan_globals.basic_pipeline_layout.push_constant_range = push_constant_range;
		vulkan_globals.basic_pipeline_layout.mboit_input_attachment_set = 1;

		basic_descriptor_set_layouts[1] = vulkan_globals.input_attachment_set_layout.handle;
		push_constant_range.size = 22 * sizeof (float);
		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.fte_particle_pipeline_layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.fte_particle_pipeline_layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "fte_particle_pipeline_layout");
		vulkan_globals.fte_particle_pipeline_layout.push_constant_range = push_constant_range;
		vulkan_globals.fte_particle_pipeline_layout.mboit_input_attachment_set = -1;
	}

	{
		// GUI texture plus independently selected sampler
		VkDescriptorSetLayout gui_descriptor_set_layouts[2] = {vulkan_globals.single_texture_set_layout.handle, vulkan_globals.gui_sampler_set_layout.handle};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 22 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (gui_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = gui_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.gui_pipeline_layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.gui_pipeline_layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "gui_pipeline_layout");
		vulkan_globals.gui_pipeline_layout.push_constant_range = push_constant_range;
		vulkan_globals.gui_pipeline_layout.mboit_input_attachment_set = -1;
	}

	{
		// World
		VkDescriptorSetLayout world_descriptor_set_layouts[5] = {
			vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle,
			vulkan_globals.mboit_input_attachment_set_layout.handle, vulkan_globals.bmodel_instances_set_layout.handle};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 22 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (world_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = world_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.world_pipeline_layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.world_pipeline_layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "world_pipeline_layout");
		vulkan_globals.world_pipeline_layout.push_constant_range = push_constant_range;
		vulkan_globals.world_pipeline_layout.mboit_input_attachment_set = 3;

		if (vulkan_globals.merged_draws)
		{
			VkDescriptorSetLayoutBinding bindings[4] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL}};
			VkDescriptorBindingFlags	 flags[4] = {0};
			for (int i = 1; i < 4; i++)
			{
				bindings[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
				flags[i] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
			}
			ZEROED_STRUCT (VkDescriptorSetLayoutBindingFlagsCreateInfo, binding_flags);
			binding_flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
			binding_flags.bindingCount = countof (flags);
			binding_flags.pBindingFlags = flags;
			ZEROED_STRUCT (VkDescriptorSetLayoutCreateInfo, set_info);
			set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			set_info.pNext = &binding_flags;
			set_info.bindingCount = countof (bindings);
			set_info.pBindings = bindings;
			err = vkCreateDescriptorSetLayout (vulkan_globals.device, &set_info, NULL, &vulkan_globals.merged_set_layout);
			if (err != VK_SUCCESS)
				Sys_Error ("Merged descriptor layout failed (%i)", (int)err);

			pipeline_layout_create_info.setLayoutCount = 1;
			pipeline_layout_create_info.pSetLayouts = &vulkan_globals.merged_set_layout;
			err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.merged_pipeline_layout.handle);
			if (err != VK_SUCCESS)
				Sys_Error ("Merged pipeline layout failed (%i)", (int)err);
			vulkan_globals.merged_pipeline_layout.push_constant_range = push_constant_range;
			vulkan_globals.merged_pipeline_layout.mboit_input_attachment_set = -1;
		}
	}

	{
		// Alias
		VkDescriptorSetLayout alias_descriptor_set_layouts[4] = {
			vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle, vulkan_globals.ubo_set_layout.handle,
			vulkan_globals.mboit_input_attachment_set_layout.handle};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 22 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (alias_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = alias_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (
			vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.alias_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName (
			(uint64_t)vulkan_globals.alias_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "alias_pipeline_layout");
		vulkan_globals.alias_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.push_constant_range = push_constant_range;
		vulkan_globals.alias_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.mboit_input_attachment_set = 3;
	}

	{
		// MD5
		VkDescriptorSetLayout md5_descriptor_set_layouts[5] = {
			vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle, vulkan_globals.ubo_set_layout.handle,
			vulkan_globals.joints_buffer_set_layout.handle, vulkan_globals.mboit_input_attachment_set_layout.handle};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 22 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (md5_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = md5_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (
			vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName (
			(uint64_t)vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "md5_pipeline_layout");
		vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.push_constant_range = push_constant_range;
		vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout.mboit_input_attachment_set = 4;
	}

	{
		// Sky
		VkDescriptorSetLayout sky_layer_descriptor_set_layouts[2] = {
			vulkan_globals.single_texture_set_layout.handle,
			vulkan_globals.single_texture_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 27 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = sky_layer_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.sky_pipeline_layout[0].handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.sky_pipeline_layout[0].handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "sky_pipeline_layout");
		vulkan_globals.sky_pipeline_layout[0].push_constant_range = push_constant_range;

		push_constant_range.size = 25 * sizeof (float);
		pipeline_layout_create_info.setLayoutCount = 2;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.sky_pipeline_layout[1].handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.sky_pipeline_layout[1].handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "sky_layer_pipeline_layout");
		vulkan_globals.sky_pipeline_layout[1].push_constant_range = push_constant_range;
	}

	{
		// Postprocess
		VkDescriptorSetLayout postprocess_descriptor_set_layouts[1] = {
			vulkan_globals.input_attachment_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = sizeof (postprocess_push_constants_t);
		push_constant_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = postprocess_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.postprocess_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.postprocess_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "postprocess_pipeline_layout");
		vulkan_globals.postprocess_pipeline.layout.push_constant_range = push_constant_range;
	}

	{
		// Entity-only screen-space occlusion.
		VkDescriptorSetLayout layouts[] = {
			vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle, vulkan_globals.single_texture_set_layout.handle,
			vulkan_globals.single_texture_set_layout.handle};
		VkPushConstantRange		   range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof (ssao_constants_t)};
		VkPipelineLayoutCreateInfo info = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
			.setLayoutCount = countof (layouts),
			.pSetLayouts = layouts,
			.pushConstantRangeCount = 1,
			.pPushConstantRanges = &range,
		};
		if (vkCreatePipelineLayout (vulkan_globals.device, &info, NULL, &ssao_layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create entity SSAO layout");
		ssao_layout.push_constant_range = range;
		ssao_layout.mboit_input_attachment_set = -1;
		layouts[2] = vulkan_globals.single_texture_cs_write_set_layout.handle;
		layouts[3] = vulkan_globals.single_texture_cs_write_set_layout.handle;
		range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		if (vkCreatePipelineLayout (vulkan_globals.device, &info, NULL, &ssao_compute_layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create entity GTAO compute layout");
		ssao_compute_layout.push_constant_range = range;
		ssao_compute_layout.mboit_input_attachment_set = -1;
		ssao_prepare_pipeline.layout = ssao_compute_layout;
		ssao_evaluate_pipelines[0].layout = ssao_compute_layout;
		ssao_filter_pipeline.layout = ssao_compute_layout;
		const VkDescriptorSetLayoutBinding lookup_bindings[] = {
			{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
			{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
		const VkDescriptorSetLayoutCreateInfo lookup_info = {
			.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = countof (lookup_bindings), .pBindings = lookup_bindings};
		ssao_lookup_set_layout.num_combined_image_samplers = 2;
		if (vkCreateDescriptorSetLayout (vulkan_globals.device, &lookup_info, NULL, &ssao_lookup_set_layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create GTAO lookup descriptor layout");
		layouts[1] = ssao_lookup_set_layout.handle;
		if (vkCreatePipelineLayout (vulkan_globals.device, &info, NULL, &ssao_evaluate_pipelines[0].layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create GTAO evaluator pipeline layout");
		for (int i = 1; i < countof (ssao_evaluate_pipelines); ++i)
			ssao_evaluate_pipelines[i].layout = ssao_evaluate_pipelines[0].layout;
		VkDescriptorSetLayoutBinding bindings[7];
		for (int i = 0; i < 7; ++i)
			bindings[i] = (VkDescriptorSetLayoutBinding){
				.binding = i,
				.descriptorCount = 1,
				.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
				.descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
		const VkDescriptorSetLayoutCreateInfo set_info = {
			.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = countof (bindings), .pBindings = bindings};
		ssao_mip_set_layout.num_combined_image_samplers = 1;
		ssao_mip_set_layout.num_storage_images = 6;
		if (vkCreateDescriptorSetLayout (vulkan_globals.device, &set_info, NULL, &ssao_mip_set_layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create entity GTAO mip descriptor layout");
		info.setLayoutCount = 1;
		info.pSetLayouts = &ssao_mip_set_layout.handle;
		ssao_mip_pipeline.layout = ssao_compute_layout;
		if (vkCreatePipelineLayout (vulkan_globals.device, &info, NULL, &ssao_mip_pipeline.layout.handle) != VK_SUCCESS)
			Sys_Error ("Couldn't create entity GTAO mip pipeline layout");
	}

	{
		// WBOIT resolve
		VkDescriptorSetLayout wboit_resolve_descriptor_set_layouts[1] = {
			vulkan_globals.oit_input_attachment_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = wboit_resolve_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 0;
		pipeline_layout_create_info.pPushConstantRanges = NULL;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.wboit_resolve_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.wboit_resolve_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "wboit_resolve_pipeline_layout");
		vulkan_globals.wboit_resolve_pipeline.layout.push_constant_range = push_constant_range;
	}

	{
		// MBOIT resolve
		VkDescriptorSetLayout mboit_resolve_descriptor_set_layouts[1] = {
			vulkan_globals.mboit_input_attachment_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = mboit_resolve_descriptor_set_layouts;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.mboit_resolve_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.mboit_resolve_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "mboit_resolve_pipeline_layout");
		vulkan_globals.mboit_resolve_pipeline.layout.push_constant_range = push_constant_range;
		vulkan_globals.mboit_resolve_pipeline.layout.mboit_input_attachment_set = -1;
	}

	{
		// Screen effects
		VkDescriptorSetLayout screen_effects_descriptor_set_layouts[1] = {
			vulkan_globals.screen_effects_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 3 * sizeof (uint32_t) + 9 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = screen_effects_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.screen_effects_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.screen_effects_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "screen_effects_pipeline_layout");
		vulkan_globals.screen_effects_pipeline.layout.push_constant_range = push_constant_range;
	}

	{
		// Texture warp
		VkDescriptorSetLayout tex_warp_descriptor_set_layouts[2] = {
			vulkan_globals.single_texture_set_layout.handle,
			vulkan_globals.single_texture_cs_write_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 1 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 2;
		pipeline_layout_create_info.pSetLayouts = tex_warp_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.cs_tex_warp_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.cs_tex_warp_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "cs_tex_warp_pipeline_layout");
		vulkan_globals.cs_tex_warp_pipeline.layout.push_constant_range = push_constant_range;
	}

	{
		// Show triangles
		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 0;
		pipeline_layout_create_info.pushConstantRangeCount = 0;

		err = vkCreatePipelineLayout (
			vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.showtris_pipeline[MAIN_RENDER_PASS_STANDARD].layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName (
			(uint64_t)vulkan_globals.showtris_pipeline[MAIN_RENDER_PASS_STANDARD].layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "showtris_pipeline_layout");
		vulkan_globals.showtris_pipeline[MAIN_RENDER_PASS_STANDARD].layout.push_constant_range = push_constant_range;
	}

	{
		// Update lightmaps
		VkDescriptorSetLayout update_lightmap_descriptor_set_layouts[1] = {
			vulkan_globals.lightmap_compute_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 11 * sizeof (uint32_t);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = update_lightmap_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.update_lightmap_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.update_lightmap_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "update_lightmap_pipeline_layout");
		vulkan_globals.update_lightmap_pipeline.layout.push_constant_range = push_constant_range;
	}

	if (vulkan_globals.ray_query)
	{
		// Update lightmaps RT
		VkDescriptorSetLayout update_lightmap_rt_descriptor_set_layouts[2] = {
			vulkan_globals.lightmap_compute_set_layout.handle,
			vulkan_globals.ray_query_push_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 12 * sizeof (uint32_t);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (update_lightmap_rt_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = update_lightmap_rt_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.update_lightmap_rt_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName (
			(uint64_t)vulkan_globals.update_lightmap_rt_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "update_lightmap_rt_pipeline_layout");
		vulkan_globals.update_lightmap_rt_pipeline.layout.push_constant_range = push_constant_range;
	}

	{
		// Indirect draw
		VkDescriptorSetLayout indirect_draw_descriptor_set_layouts[1] = {
			vulkan_globals.indirect_compute_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 8 * sizeof (uint32_t) + 4 * sizeof (vec4_t);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 1;
		pipeline_layout_create_info.pSetLayouts = indirect_draw_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.indirect_draw_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.indirect_draw_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "indirect_draw_pipeline_layout");
		vulkan_globals.indirect_draw_pipeline.layout.push_constant_range = push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.indirect_clear_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.indirect_clear_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "indirect_clear_pipeline_layout");
		vulkan_globals.indirect_clear_pipeline.layout.push_constant_range = push_constant_range;
	}

	if (vulkan_globals.ray_query)
	{
		// Mesh interpolate pipeline (MDL/MD3) - uses buffer device addresses via push constants
		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 40; // sizeof(mesh_interpolate_push_constants_t)
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = 0;
		pipeline_layout_create_info.pSetLayouts = NULL;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.mesh_interpolate_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.mesh_interpolate_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "mesh_interpolate_pipeline_layout");
		vulkan_globals.mesh_interpolate_pipeline.layout.push_constant_range = push_constant_range;

		// Skinning pipeline (MD5) - uses buffer device addresses via push constants
		push_constant_range.size = q_max (sizeof (skinning_push_constants_t), sizeof (mesh_interpolate_push_constants_t));

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.skinning_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.skinning_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "skinning_pipeline_layout");
		vulkan_globals.skinning_pipeline.layout.push_constant_range = push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.skinning_8_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.skinning_8_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "skinning_8_pipeline_layout");
		vulkan_globals.skinning_8_pipeline.layout.push_constant_range = push_constant_range;
	}

#if defined(_DEBUG)
	if (vulkan_globals.ray_query)
	{
		// Ray debug
		VkDescriptorSetLayout ray_debug_descriptor_set_layouts[2] = {
			vulkan_globals.ray_debug_set_layout.handle,
			vulkan_globals.ray_query_push_set_layout.handle,
		};

		ZEROED_STRUCT (VkPushConstantRange, push_constant_range);
		push_constant_range.offset = 0;
		push_constant_range.size = 15 * sizeof (float);
		push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

		ZEROED_STRUCT (VkPipelineLayoutCreateInfo, pipeline_layout_create_info);
		pipeline_layout_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeline_layout_create_info.setLayoutCount = countof (ray_debug_descriptor_set_layouts);
		pipeline_layout_create_info.pSetLayouts = ray_debug_descriptor_set_layouts;
		pipeline_layout_create_info.pushConstantRangeCount = 1;
		pipeline_layout_create_info.pPushConstantRanges = &push_constant_range;

		err = vkCreatePipelineLayout (vulkan_globals.device, &pipeline_layout_create_info, NULL, &vulkan_globals.ray_debug_pipeline.layout.handle);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreatePipelineLayout failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)vulkan_globals.ray_debug_pipeline.layout.handle, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "ray_debug_pipeline_layout");
		vulkan_globals.ray_debug_pipeline.layout.push_constant_range = push_constant_range;
	}
#endif
}

/*
===============
R_CreateShaderModule
===============
*/
static VkShaderModule R_CreateShaderModule (const byte *code, const int size, const char *name)
{
	ZEROED_STRUCT (VkShaderModuleCreateInfo, module_create_info);
	module_create_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	module_create_info.pNext = NULL;
	module_create_info.codeSize = size;
	module_create_info.pCode = (const uint32_t *)code;

	VkShaderModule module;
	VkResult	   err = vkCreateShaderModule (vulkan_globals.device, &module_create_info, NULL, &module);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateShaderModule failed with code %i", (int)err);

	GL_SetObjectName ((uint64_t)module, VK_OBJECT_TYPE_SHADER_MODULE, name);

	return module;
}

typedef struct pipeline_create_infos_s
{
	VkPipelineShaderStageCreateInfo		   shader_stages[2];
	VkPipelineDynamicStateCreateInfo	   dynamic_state;
	VkDynamicState						   dynamic_states[3];
	VkPipelineVertexInputStateCreateInfo   vertex_input_state;
	VkPipelineInputAssemblyStateCreateInfo input_assembly_state;
	VkPipelineViewportStateCreateInfo	   viewport_state;
	VkPipelineRasterizationStateCreateInfo rasterization_state;
	VkPipelineMultisampleStateCreateInfo   multisample_state;
	VkPipelineDepthStencilStateCreateInfo  depth_stencil_state;
	VkPipelineColorBlendStateCreateInfo	   color_blend_state;
	VkPipelineColorBlendAttachmentState	   blend_attachment_states[3];
	VkGraphicsPipelineCreateInfo		   graphics_pipeline;
} pipeline_create_infos_t;

static VkVertexInputAttributeDescription basic_vertex_input_attribute_descriptions[3];
static VkVertexInputBindingDescription	 basic_vertex_binding_description;
static VkVertexInputAttributeDescription draw_pic_vertex_input_attribute_descriptions[4];
static VkVertexInputBindingDescription	 draw_pic_vertex_binding_description;
static VkVertexInputAttributeDescription world_vertex_input_attribute_descriptions[3];
static VkVertexInputBindingDescription	 world_vertex_binding_description;
static VkVertexInputAttributeDescription alias_vertex_input_attribute_descriptions[5];
static VkVertexInputBindingDescription	 alias_vertex_binding_descriptions[3];
static VkVertexInputAttributeDescription md5_vertex_input_attribute_descriptions[8];
static VkVertexInputBindingDescription	 md5_vertex_binding_description;
static VkVertexInputAttributeDescription md5_8_vertex_input_attribute_descriptions[13];
static VkVertexInputBindingDescription	 md5_8_vertex_binding_description;

#define DECLARE_SHADER_MODULE(name) static VkShaderModule name##_module
#define CREATE_SHADER_MODULE(name)                                                 \
	do                                                                             \
	{                                                                              \
		name##_module = R_CreateShaderModule (name##_spv, name##_spv_size, #name); \
	} while (0)
#define CREATE_SHADER_MODULE_COND(name, cond)                                                              \
	do                                                                                                     \
	{                                                                                                      \
		name##_module = cond ? R_CreateShaderModule (name##_spv, name##_spv_size, #name) : VK_NULL_HANDLE; \
	} while (0)
#define DESTROY_SHADER_MODULE(name)                                             \
	do                                                                          \
	{                                                                           \
		if (name##_module != VK_NULL_HANDLE)                                    \
			vkDestroyShaderModule (vulkan_globals.device, name##_module, NULL); \
		name##_module = VK_NULL_HANDLE;                                         \
	} while (0)

DECLARE_SHADER_MODULE (basic_vert);
DECLARE_SHADER_MODULE (basic_frag);
DECLARE_SHADER_MODULE (fte_particles_frag);
DECLARE_SHADER_MODULE (fte_particles_msaa_frag);
DECLARE_SHADER_MODULE (basic_oit_frag);
DECLARE_SHADER_MODULE (basic_mboit_moment_frag);
DECLARE_SHADER_MODULE (basic_mboit_composite_frag);
DECLARE_SHADER_MODULE (basic_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (basic_alphatest_frag);
DECLARE_SHADER_MODULE (basic_notex_frag);
DECLARE_SHADER_MODULE (draw_pic_frag);
DECLARE_SHADER_MODULE (draw_pic_alphatest_frag);
DECLARE_SHADER_MODULE (draw_pic_xbr_frag);
DECLARE_SHADER_MODULE (draw_pic_xbr_alphatest_frag);
DECLARE_SHADER_MODULE (draw_pic_xbr_vert);
DECLARE_SHADER_MODULE (world_vert);
DECLARE_SHADER_MODULE (merged_vert);
DECLARE_SHADER_MODULE (merged_frag);
DECLARE_SHADER_MODULE (world_frag);
DECLARE_SHADER_MODULE (world_oit_frag);
DECLARE_SHADER_MODULE (world_mboit_moment_frag);
DECLARE_SHADER_MODULE (world_mboit_composite_frag);
DECLARE_SHADER_MODULE (world_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (alias_vert);
DECLARE_SHADER_MODULE (alias_frag);
DECLARE_SHADER_MODULE (alias_alphatest_frag);
DECLARE_SHADER_MODULE (alias_oit_frag);
DECLARE_SHADER_MODULE (alias_alphatest_oit_frag);
DECLARE_SHADER_MODULE (alias_mboit_moment_frag);
DECLARE_SHADER_MODULE (alias_mboit_composite_frag);
DECLARE_SHADER_MODULE (alias_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (alias_alphatest_mboit_moment_frag);
DECLARE_SHADER_MODULE (alias_alphatest_mboit_composite_frag);
DECLARE_SHADER_MODULE (alias_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (md5_mboit_composite_frag);
DECLARE_SHADER_MODULE (md5_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (md5_alphatest_mboit_composite_frag);
DECLARE_SHADER_MODULE (md5_alphatest_mboit_composite_msaa_frag);
DECLARE_SHADER_MODULE (md5_vert);
DECLARE_SHADER_MODULE (md5_8_vert);
DECLARE_SHADER_MODULE (md5_debug_vert);
DECLARE_SHADER_MODULE (sky_layer_vert);
DECLARE_SHADER_MODULE (sky_layer_frag);
DECLARE_SHADER_MODULE (sky_box_frag);
DECLARE_SHADER_MODULE (sky_cube_vert);
DECLARE_SHADER_MODULE (sky_cube_frag);
DECLARE_SHADER_MODULE (postprocess_vert);
DECLARE_SHADER_MODULE (postprocess_frag);
DECLARE_SHADER_MODULE (scene_upscale_frag);
DECLARE_SHADER_MODULE (ssao_composite_frag);
DECLARE_SHADER_MODULE (ssao_composite_msaa_frag);
DECLARE_SHADER_MODULE (ssao_prepare_comp);
DECLARE_SHADER_MODULE (ssao_prepare_msaa_comp);
DECLARE_SHADER_MODULE (ssao_evaluate_comp);
DECLARE_SHADER_MODULE (ssao_evaluate_fp16_comp);
DECLARE_SHADER_MODULE (ssao_filter_comp);
DECLARE_SHADER_MODULE (ssao_filter_fp16_comp);
DECLARE_SHADER_MODULE (ssao_mip_comp);
DECLARE_SHADER_MODULE (ssao_mip_fp16_comp);
DECLARE_SHADER_MODULE (ssao_mip_msaa_comp);
DECLARE_SHADER_MODULE (ssao_mip_msaa_fp16_comp);
DECLARE_SHADER_MODULE (wboit_resolve_frag);
DECLARE_SHADER_MODULE (wboit_resolve_msaa_frag);
DECLARE_SHADER_MODULE (mboit_resolve_frag);
DECLARE_SHADER_MODULE (mboit_resolve_msaa_frag);
DECLARE_SHADER_MODULE (screen_effects_8bit_comp);
DECLARE_SHADER_MODULE (screen_effects_10bit_comp);
DECLARE_SHADER_MODULE (cs_tex_warp_comp);
DECLARE_SHADER_MODULE (indirect_comp);
DECLARE_SHADER_MODULE (indirect_clear_comp);
DECLARE_SHADER_MODULE (showtris_vert);
DECLARE_SHADER_MODULE (showtris_frag);
DECLARE_SHADER_MODULE (update_lightmap_8bit_comp);
DECLARE_SHADER_MODULE (update_lightmap_8bit_rt_comp);
DECLARE_SHADER_MODULE (update_lightmap_10bit_comp);
DECLARE_SHADER_MODULE (update_lightmap_10bit_rt_comp);
DECLARE_SHADER_MODULE (ray_debug_comp);
DECLARE_SHADER_MODULE (mesh_interpolate_comp);
DECLARE_SHADER_MODULE (skinning_comp);
DECLARE_SHADER_MODULE (skinning_8_comp);

enum
{
	MAIN_COLOR_ATTACHMENT_COUNT = 1,
	WBOIT_COLOR_ATTACHMENT_COUNT = 2,
	MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT = 2,
	MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT = 1,
};

static void R_SetWBOITBlend (VkPipelineColorBlendAttachmentState *blend_attachment_states)
{
	for (int i = 0; i < 3; ++i)
	{
		blend_attachment_states[i].blendEnable = VK_FALSE;
		blend_attachment_states[i].colorWriteMask = 0;
		blend_attachment_states[i].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
		blend_attachment_states[i].colorBlendOp = VK_BLEND_OP_ADD;
		blend_attachment_states[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
		blend_attachment_states[i].alphaBlendOp = VK_BLEND_OP_ADD;
	}

	blend_attachment_states[0].blendEnable = VK_TRUE;
	blend_attachment_states[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	blend_attachment_states[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;

	blend_attachment_states[1].blendEnable = VK_TRUE;
	blend_attachment_states[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
	blend_attachment_states[1].srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
	blend_attachment_states[1].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	blend_attachment_states[1].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
	blend_attachment_states[1].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}

static void R_SetMBOITMomentBlend (VkPipelineColorBlendAttachmentState *blend_attachment_states)
{
	for (int i = 0; i < 2; ++i)
	{
		blend_attachment_states[i].blendEnable = VK_TRUE;
		blend_attachment_states[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		blend_attachment_states[i].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].colorBlendOp = VK_BLEND_OP_ADD;
		blend_attachment_states[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		blend_attachment_states[i].alphaBlendOp = VK_BLEND_OP_ADD;
	}
	blend_attachment_states[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
}

static void R_SetMBOITCompositeBlend (VkPipelineColorBlendAttachmentState *blend_attachment_states)
{
	blend_attachment_states[0].blendEnable = VK_TRUE;
	blend_attachment_states[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	blend_attachment_states[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment_states[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment_states[0].alphaBlendOp = VK_BLEND_OP_ADD;
}

/*
===============
R_InitVertexAttributes
===============
*/
static void R_InitVertexAttributes ()
{
	{
		basic_vertex_input_attribute_descriptions[0].binding = 0;
		basic_vertex_input_attribute_descriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
		basic_vertex_input_attribute_descriptions[0].location = 0;
		basic_vertex_input_attribute_descriptions[0].offset = 0;
		basic_vertex_input_attribute_descriptions[1].binding = 0;
		basic_vertex_input_attribute_descriptions[1].format = VK_FORMAT_R32G32_SFLOAT;
		basic_vertex_input_attribute_descriptions[1].location = 1;
		basic_vertex_input_attribute_descriptions[1].offset = 12;
		basic_vertex_input_attribute_descriptions[2].binding = 0;
		basic_vertex_input_attribute_descriptions[2].format = VK_FORMAT_R8G8B8A8_UNORM;
		basic_vertex_input_attribute_descriptions[2].location = 2;
		basic_vertex_input_attribute_descriptions[2].offset = 20;

		basic_vertex_binding_description.binding = 0;
		basic_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		basic_vertex_binding_description.stride = 24;
	}

	{
		memcpy (draw_pic_vertex_input_attribute_descriptions, basic_vertex_input_attribute_descriptions, sizeof (basic_vertex_input_attribute_descriptions));
		draw_pic_vertex_input_attribute_descriptions[3].binding = 0;
		draw_pic_vertex_input_attribute_descriptions[3].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		draw_pic_vertex_input_attribute_descriptions[3].location = 3;
		draw_pic_vertex_input_attribute_descriptions[3].offset = offsetof (draw_pic_vertex_t, texture_region);
		draw_pic_vertex_binding_description.binding = 0;
		draw_pic_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		draw_pic_vertex_binding_description.stride = sizeof (draw_pic_vertex_t);
	}

	{
		world_vertex_input_attribute_descriptions[0].binding = 0;
		world_vertex_input_attribute_descriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
		world_vertex_input_attribute_descriptions[0].location = 0;
		world_vertex_input_attribute_descriptions[0].offset = 0;
		world_vertex_input_attribute_descriptions[1].binding = 0;
		world_vertex_input_attribute_descriptions[1].format = VK_FORMAT_R32G32_SFLOAT;
		world_vertex_input_attribute_descriptions[1].location = 1;
		world_vertex_input_attribute_descriptions[1].offset = 12;
		world_vertex_input_attribute_descriptions[2].binding = 0;
		world_vertex_input_attribute_descriptions[2].format = VK_FORMAT_R32G32_SFLOAT;
		world_vertex_input_attribute_descriptions[2].location = 2;
		world_vertex_input_attribute_descriptions[2].offset = 20;

		world_vertex_binding_description.binding = 0;
		world_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		world_vertex_binding_description.stride = 28;
	}

	{
		alias_vertex_input_attribute_descriptions[0].binding = 0;
		alias_vertex_input_attribute_descriptions[0].format = VK_FORMAT_R32G32_SFLOAT;
		alias_vertex_input_attribute_descriptions[0].location = 0;
		alias_vertex_input_attribute_descriptions[0].offset = 0;
		alias_vertex_input_attribute_descriptions[1].binding = 1;
		alias_vertex_input_attribute_descriptions[1].format = VK_FORMAT_R16G16B16A16_UNORM;
		alias_vertex_input_attribute_descriptions[1].location = 1;
		alias_vertex_input_attribute_descriptions[1].offset = 0;
		alias_vertex_input_attribute_descriptions[2].binding = 1;
		alias_vertex_input_attribute_descriptions[2].format = VK_FORMAT_R8G8B8A8_SNORM;
		alias_vertex_input_attribute_descriptions[2].location = 2;
		alias_vertex_input_attribute_descriptions[2].offset = 8;
		alias_vertex_input_attribute_descriptions[3].binding = 2;
		alias_vertex_input_attribute_descriptions[3].format = VK_FORMAT_R16G16B16A16_UNORM;
		alias_vertex_input_attribute_descriptions[3].location = 3;
		alias_vertex_input_attribute_descriptions[3].offset = 0;
		alias_vertex_input_attribute_descriptions[4].binding = 2;
		alias_vertex_input_attribute_descriptions[4].format = VK_FORMAT_R8G8B8A8_SNORM;
		alias_vertex_input_attribute_descriptions[4].location = 4;
		alias_vertex_input_attribute_descriptions[4].offset = 8;

		alias_vertex_binding_descriptions[0].binding = 0;
		alias_vertex_binding_descriptions[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		alias_vertex_binding_descriptions[0].stride = 8;
		alias_vertex_binding_descriptions[1].binding = 1;
		alias_vertex_binding_descriptions[1].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		alias_vertex_binding_descriptions[1].stride = 12;
		alias_vertex_binding_descriptions[2].binding = 2;
		alias_vertex_binding_descriptions[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		alias_vertex_binding_descriptions[2].stride = 12;
	}

	{
		// Matches md5vert_t
		md5_vertex_input_attribute_descriptions[0].binding = 0;
		md5_vertex_input_attribute_descriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
		md5_vertex_input_attribute_descriptions[0].location = 0;
		md5_vertex_input_attribute_descriptions[0].offset = 0;
		md5_vertex_input_attribute_descriptions[1].binding = 0;
		md5_vertex_input_attribute_descriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
		md5_vertex_input_attribute_descriptions[1].location = 1;
		md5_vertex_input_attribute_descriptions[1].offset = 12;
		md5_vertex_input_attribute_descriptions[2].binding = 0;
		md5_vertex_input_attribute_descriptions[2].format = VK_FORMAT_R32G32_SFLOAT;
		md5_vertex_input_attribute_descriptions[2].location = 2;
		md5_vertex_input_attribute_descriptions[2].offset = 24;
		md5_vertex_input_attribute_descriptions[3].binding = 0;
		md5_vertex_input_attribute_descriptions[3].format = VK_FORMAT_R8G8B8A8_UNORM;
		md5_vertex_input_attribute_descriptions[3].location = 3;
		md5_vertex_input_attribute_descriptions[3].offset = 32;
		md5_vertex_input_attribute_descriptions[4].binding = 0;
		md5_vertex_input_attribute_descriptions[4].format = VK_FORMAT_R8G8B8A8_UINT;
		md5_vertex_input_attribute_descriptions[4].location = 4;
		md5_vertex_input_attribute_descriptions[4].offset = 36;
		md5_vertex_input_attribute_descriptions[5].binding = 0;
		md5_vertex_input_attribute_descriptions[5].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_vertex_input_attribute_descriptions[5].location = 5;
		md5_vertex_input_attribute_descriptions[5].offset = (uint32_t)offsetof (md5vert_t, joint_position_x);
		md5_vertex_input_attribute_descriptions[6].binding = 0;
		md5_vertex_input_attribute_descriptions[6].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_vertex_input_attribute_descriptions[6].location = 6;
		md5_vertex_input_attribute_descriptions[6].offset = (uint32_t)offsetof (md5vert_t, joint_position_y);
		md5_vertex_input_attribute_descriptions[7].binding = 0;
		md5_vertex_input_attribute_descriptions[7].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_vertex_input_attribute_descriptions[7].location = 7;
		md5_vertex_input_attribute_descriptions[7].offset = (uint32_t)offsetof (md5vert_t, joint_position_z);

		md5_vertex_binding_description.binding = 0;
		md5_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		md5_vertex_binding_description.stride = sizeof (md5vert_t);
	}

	{
		// Matches md5vert8_t
		md5_8_vertex_input_attribute_descriptions[0].binding = 0;
		md5_8_vertex_input_attribute_descriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[0].location = 0;
		md5_8_vertex_input_attribute_descriptions[0].offset = 0;
		md5_8_vertex_input_attribute_descriptions[1].binding = 0;
		md5_8_vertex_input_attribute_descriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[1].location = 1;
		md5_8_vertex_input_attribute_descriptions[1].offset = 12;
		md5_8_vertex_input_attribute_descriptions[2].binding = 0;
		md5_8_vertex_input_attribute_descriptions[2].format = VK_FORMAT_R32G32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[2].location = 2;
		md5_8_vertex_input_attribute_descriptions[2].offset = 24;
		md5_8_vertex_input_attribute_descriptions[3].binding = 0;
		md5_8_vertex_input_attribute_descriptions[3].format = VK_FORMAT_R8G8B8A8_UNORM;
		md5_8_vertex_input_attribute_descriptions[3].location = 3;
		md5_8_vertex_input_attribute_descriptions[3].offset = 32;
		md5_8_vertex_input_attribute_descriptions[4].binding = 0;
		md5_8_vertex_input_attribute_descriptions[4].format = VK_FORMAT_R8G8B8A8_UNORM;
		md5_8_vertex_input_attribute_descriptions[4].location = 4;
		md5_8_vertex_input_attribute_descriptions[4].offset = 36;
		md5_8_vertex_input_attribute_descriptions[5].binding = 0;
		md5_8_vertex_input_attribute_descriptions[5].format = VK_FORMAT_R8G8B8A8_UINT;
		md5_8_vertex_input_attribute_descriptions[5].location = 5;
		md5_8_vertex_input_attribute_descriptions[5].offset = 40;
		md5_8_vertex_input_attribute_descriptions[6].binding = 0;
		md5_8_vertex_input_attribute_descriptions[6].format = VK_FORMAT_R8G8B8A8_UINT;
		md5_8_vertex_input_attribute_descriptions[6].location = 6;
		md5_8_vertex_input_attribute_descriptions[6].offset = 44;
		const uint32_t influence_group_bytes = NUM_JOINT_INFLUENCES_4_WEIGHT * sizeof (float);
		md5_8_vertex_input_attribute_descriptions[7].binding = 0;
		md5_8_vertex_input_attribute_descriptions[7].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[7].location = 7;
		md5_8_vertex_input_attribute_descriptions[7].offset = (uint32_t)offsetof (md5vert8_t, joint_position_x);
		md5_8_vertex_input_attribute_descriptions[8].binding = 0;
		md5_8_vertex_input_attribute_descriptions[8].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[8].location = 8;
		md5_8_vertex_input_attribute_descriptions[8].offset = (uint32_t)offsetof (md5vert8_t, joint_position_x) + influence_group_bytes;
		md5_8_vertex_input_attribute_descriptions[9].binding = 0;
		md5_8_vertex_input_attribute_descriptions[9].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[9].location = 9;
		md5_8_vertex_input_attribute_descriptions[9].offset = (uint32_t)offsetof (md5vert8_t, joint_position_y);
		md5_8_vertex_input_attribute_descriptions[10].binding = 0;
		md5_8_vertex_input_attribute_descriptions[10].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[10].location = 10;
		md5_8_vertex_input_attribute_descriptions[10].offset = (uint32_t)offsetof (md5vert8_t, joint_position_y) + influence_group_bytes;
		md5_8_vertex_input_attribute_descriptions[11].binding = 0;
		md5_8_vertex_input_attribute_descriptions[11].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[11].location = 11;
		md5_8_vertex_input_attribute_descriptions[11].offset = (uint32_t)offsetof (md5vert8_t, joint_position_z);
		md5_8_vertex_input_attribute_descriptions[12].binding = 0;
		md5_8_vertex_input_attribute_descriptions[12].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		md5_8_vertex_input_attribute_descriptions[12].location = 12;
		md5_8_vertex_input_attribute_descriptions[12].offset = (uint32_t)offsetof (md5vert8_t, joint_position_z) + influence_group_bytes;

		md5_8_vertex_binding_description.binding = 0;
		md5_8_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		md5_8_vertex_binding_description.stride = sizeof (md5vert8_t);
	}
}

/*
===============
R_InitDefaultStates
===============
*/
static void R_SetPipelineRenderPassVariant (pipeline_create_infos_t *infos, subpass_type_t stage, main_render_pass_variant_t variant);

static void R_InitDefaultStates (pipeline_create_infos_t *infos)
{
	memset (infos, 0, sizeof (pipeline_create_infos_t));

	infos->dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	infos->dynamic_state.pDynamicStates = infos->dynamic_states;

	infos->shader_stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	infos->shader_stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	infos->shader_stages[0].module = basic_vert_module;
	infos->shader_stages[0].pName = "main";

	infos->shader_stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	infos->shader_stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	infos->shader_stages[1].module = basic_frag_module;
	infos->shader_stages[1].pName = "main";

	infos->vertex_input_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	infos->vertex_input_state.vertexAttributeDescriptionCount = 3;
	infos->vertex_input_state.pVertexAttributeDescriptions = basic_vertex_input_attribute_descriptions;
	infos->vertex_input_state.vertexBindingDescriptionCount = 1;
	infos->vertex_input_state.pVertexBindingDescriptions = &basic_vertex_binding_description;

	infos->input_assembly_state.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	infos->input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	infos->viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	infos->viewport_state.viewportCount = 1;
	infos->dynamic_states[infos->dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_VIEWPORT;
	infos->viewport_state.scissorCount = 1;
	infos->dynamic_states[infos->dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_SCISSOR;

	infos->rasterization_state.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	infos->rasterization_state.polygonMode = VK_POLYGON_MODE_FILL;
	infos->rasterization_state.cullMode = VK_CULL_MODE_BACK_BIT;
	infos->rasterization_state.frontFace = VK_FRONT_FACE_CLOCKWISE;
	infos->rasterization_state.depthClampEnable = VK_FALSE;
	infos->rasterization_state.rasterizerDiscardEnable = VK_FALSE;
	infos->rasterization_state.depthBiasEnable = VK_FALSE;
	infos->rasterization_state.lineWidth = 1.0f;

	infos->multisample_state.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	infos->multisample_state.rasterizationSamples = vulkan_globals.sample_count;
	// Only opaque geometry pipelines opt into supersampling.
	infos->multisample_state.minSampleShading = 1.0f;

	infos->depth_stencil_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	infos->depth_stencil_state.depthTestEnable = VK_FALSE;
	infos->depth_stencil_state.depthWriteEnable = VK_FALSE;
	infos->depth_stencil_state.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
	infos->depth_stencil_state.depthBoundsTestEnable = VK_FALSE;
	infos->depth_stencil_state.back.failOp = VK_STENCIL_OP_KEEP;
	infos->depth_stencil_state.back.passOp = VK_STENCIL_OP_KEEP;
	infos->depth_stencil_state.back.compareOp = VK_COMPARE_OP_ALWAYS;
	infos->depth_stencil_state.stencilTestEnable = VK_FALSE;
	infos->depth_stencil_state.front = infos->depth_stencil_state.back;

	infos->color_blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	for (int i = 0; i < countof (infos->blend_attachment_states); ++i)
	{
		infos->blend_attachment_states[i].colorWriteMask =
			(i == 0) ? (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT) : 0;
		infos->blend_attachment_states[i].blendEnable = VK_FALSE;
		infos->blend_attachment_states[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		infos->blend_attachment_states[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		infos->blend_attachment_states[i].colorBlendOp = VK_BLEND_OP_ADD;
		infos->blend_attachment_states[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		infos->blend_attachment_states[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		infos->blend_attachment_states[i].alphaBlendOp = VK_BLEND_OP_ADD;
	}
	infos->color_blend_state.attachmentCount = MAIN_COLOR_ATTACHMENT_COUNT;
	infos->color_blend_state.pAttachments = infos->blend_attachment_states;

	infos->graphics_pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	infos->graphics_pipeline.stageCount = 2;
	infos->graphics_pipeline.pStages = infos->shader_stages;
	infos->graphics_pipeline.pVertexInputState = &infos->vertex_input_state;
	infos->graphics_pipeline.pInputAssemblyState = &infos->input_assembly_state;
	infos->graphics_pipeline.pViewportState = &infos->viewport_state;
	infos->graphics_pipeline.pRasterizationState = &infos->rasterization_state;
	infos->graphics_pipeline.pMultisampleState = &infos->multisample_state;
	infos->graphics_pipeline.pDepthStencilState = &infos->depth_stencil_state;
	infos->graphics_pipeline.pColorBlendState = &infos->color_blend_state;
	infos->graphics_pipeline.pDynamicState = &infos->dynamic_state;
	infos->graphics_pipeline.layout = vulkan_globals.basic_pipeline_layout.handle;
	R_SetPipelineRenderPassVariant (infos, SUBPASS_MAIN, MAIN_RENDER_PASS_STANDARD);
}

/*
===============
R_CopyPipelineCreateInfos

Every pipeline is created from an explicit baseline instead of inheriting whatever
the previously created pipeline happened to leave behind in the shared struct.
The copy re-points the nested create info pointers at the destination.
===============
*/
static void R_CopyPipelineCreateInfos (pipeline_create_infos_t *dst, const pipeline_create_infos_t *src)
{
	memcpy (dst, src, sizeof (pipeline_create_infos_t));
	dst->dynamic_state.pDynamicStates = dst->dynamic_states;
	dst->color_blend_state.pAttachments = dst->blend_attachment_states;
	dst->graphics_pipeline.pStages = dst->shader_stages;
	dst->graphics_pipeline.pVertexInputState = &dst->vertex_input_state;
	dst->graphics_pipeline.pInputAssemblyState = &dst->input_assembly_state;
	dst->graphics_pipeline.pViewportState = &dst->viewport_state;
	dst->graphics_pipeline.pRasterizationState = &dst->rasterization_state;
	dst->graphics_pipeline.pMultisampleState = &dst->multisample_state;
	dst->graphics_pipeline.pDepthStencilState = &dst->depth_stencil_state;
	dst->graphics_pipeline.pColorBlendState = &dst->color_blend_state;
	dst->graphics_pipeline.pDynamicState = &dst->dynamic_state;
}

static void R_SetPipelineRenderPassVariant (pipeline_create_infos_t *infos, subpass_type_t stage, main_render_pass_variant_t variant)
{
	const render_pass_binding_t *binding = R_RenderPassBinding (stage, variant);
	infos->graphics_pipeline.renderPass = binding->render_pass[MAIN_RENDER_PASS_STENCIL_CLEAR];
	infos->graphics_pipeline.subpass = binding->subpass;
}

/*
===============
R_CreateGraphicsPipeline
===============
*/
typedef struct pipeline_instance_s
{
	VkPipeline					handle;
	render_pass_binding_t		binding;
	struct pipeline_instance_s *next;
	struct pipeline_instance_s *allocation_next;
} pipeline_instance_t;

static pipeline_instance_t *pipeline_instances;

VkPipeline R_ResolvePipelineInstance (const cb_context_t *cbx, vulkan_pipeline_t pipeline)
{
	for (const pipeline_instance_t *instance = pipeline.alternatives; instance; instance = instance->next)
		if (instance->binding.subpass == cbx->subpass && (instance->binding.render_pass[MAIN_RENDER_PASS_STENCIL_CLEAR] == cbx->render_pass ||
														  instance->binding.render_pass[MAIN_RENDER_PASS_NO_STENCIL] == cbx->render_pass))
			return instance->handle;
	assert (pipeline.base_subpass == cbx->subpass && R_DebugRenderPassCompatible (pipeline.base_render_pass, cbx->render_pass));
	return pipeline.handle;
}

static void R_CreateGraphicsPipeline (vulkan_pipeline_t *pipeline, pipeline_create_infos_t *infos, vulkan_pipeline_layout_t layout, const char *name)
{
	assert (pipeline->handle == VK_NULL_HANDLE);
	infos->graphics_pipeline.layout = layout.handle;
	VkPipelineDepthStencilStateCreateInfo depth_stencil = infos->depth_stencil_state;
	if (r_ssao.value > 0 && depth_stencil.depthTestEnable && depth_stencil.depthWriteEnable && !depth_stencil.stencilTestEnable)
	{
		// Bit 0 belongs to sky. Bit 1 records surviving opaque samples for SSAO.
		depth_stencil.stencilTestEnable = VK_TRUE;
		depth_stencil.front = (VkStencilOpState){VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 2, 2, 2};
		depth_stencil.back = depth_stencil.front;
	}
	infos->graphics_pipeline.pDepthStencilState = &depth_stencil;
	const VkResult err = vkCreateGraphicsPipelines (vulkan_globals.device, VK_NULL_HANDLE, 1, &infos->graphics_pipeline, NULL, &pipeline->handle);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateGraphicsPipelines failed (%s) with code %i", name, (int)err);
	pipeline->layout = layout;
	pipeline->alternatives = NULL;
#ifndef NDEBUG
	pipeline->base_render_pass = infos->graphics_pipeline.renderPass;
	pipeline->base_subpass = infos->graphics_pipeline.subpass;
#endif
	GL_SetObjectName ((uint64_t)pipeline->handle, VK_OBJECT_TYPE_PIPELINE, name);
	for (uint32_t i = 1;; ++i)
	{
		const render_pass_binding_t *binding = R_RenderPassAlternative (infos->graphics_pipeline.renderPass, infos->graphics_pipeline.subpass, i);
		if (!binding)
			break;
		pipeline_instance_t			*instance = Mem_Alloc (sizeof (*instance));
		VkGraphicsPipelineCreateInfo create_info = infos->graphics_pipeline;
		create_info.renderPass = binding->render_pass[MAIN_RENDER_PASS_STENCIL_CLEAR];
		create_info.subpass = binding->subpass;
		const VkResult instance_err = vkCreateGraphicsPipelines (vulkan_globals.device, VK_NULL_HANDLE, 1, &create_info, NULL, &instance->handle);
		if (instance_err != VK_SUCCESS)
			Sys_Error ("vkCreateGraphicsPipelines failed (%s instance) with code %i", name, (int)instance_err);
		instance->binding = *binding;
		instance->next = pipeline->alternatives;
		pipeline->alternatives = instance;
		instance->allocation_next = pipeline_instances;
		pipeline_instances = instance;
		GL_SetObjectName ((uint64_t)instance->handle, VK_OBJECT_TYPE_PIPELINE, name);
	}
	infos->graphics_pipeline.pDepthStencilState = &infos->depth_stencil_state;
}

/*
===============
R_CreateComputePipeline

The pipeline layout must already be stored in pipeline->layout.
===============
*/
static void R_CreateComputePipeline (
	vulkan_pipeline_t *pipeline, VkShaderModule module, VkPipelineShaderStageCreateFlags stage_flags, const VkSpecializationInfo *specialization_info,
	const char *name, bool fail_on_error)
{
	assert (pipeline->handle == VK_NULL_HANDLE);
	assert (pipeline->layout.handle != VK_NULL_HANDLE);

	ZEROED_STRUCT (VkComputePipelineCreateInfo, create_info);
	create_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	create_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	create_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	create_info.stage.flags = stage_flags;
	create_info.stage.module = module;
	create_info.stage.pName = "main";
	create_info.stage.pSpecializationInfo = specialization_info;
	create_info.layout = pipeline->layout.handle;

	const VkResult err = vkCreateComputePipelines (vulkan_globals.device, VK_NULL_HANDLE, 1, &create_info, NULL, &pipeline->handle);
	if (err != VK_SUCCESS)
	{
		pipeline->handle = VK_NULL_HANDLE;
		if (fail_on_error)
			Sys_Error ("vkCreateComputePipelines failed (%s) with code %i", name, (int)err);
		Sys_Printf ("vkCreateComputePipelines failed (%s) with code %i\n", name, (int)err);
		return;
	}
	GL_SetObjectName ((uint64_t)pipeline->handle, VK_OBJECT_TYPE_PIPELINE, name);
}

// Compatible instances are owned here; draw sites only name the logical pipeline.
static vulkan_pipeline_t graphics_pipelines[GRAPHICS_PIPELINE_COUNT][SUBPASS_COUNT][MAIN_RENDER_PASS_VARIANT_COUNT];

static vulkan_pipeline_t R_ResolveGraphicsPipeline (const cb_context_t *cbx, graphics_pipeline_t pipeline)
{
	assert (pipeline >= 0 && pipeline < GRAPHICS_PIPELINE_COUNT);
	assert (cbx->subpass_type >= 0 && cbx->subpass_type < SUBPASS_COUNT);
	assert (cbx->pipeline_variant >= 0 && cbx->pipeline_variant < MAIN_RENDER_PASS_VARIANT_COUNT);
	return graphics_pipelines[pipeline][cbx->subpass_type][cbx->pipeline_variant];
}

bool R_HasGraphicsPipeline (const cb_context_t *cbx, graphics_pipeline_t pipeline)
{
	return R_ResolveGraphicsPipeline (cbx, pipeline).handle != VK_NULL_HANDLE;
}

void R_BindGraphicsPipeline (cb_context_t *cbx, graphics_pipeline_t pipeline)
{
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, R_ResolveGraphicsPipeline (cbx, pipeline));
}

static void R_CreateBasicPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	const struct
	{
		subpass_type_t			   stage;
		main_render_pass_variant_t variant;
		VkSampleCountFlagBits	   rasterization_samples;
		uint32_t				   attachment_count;
	} pipeline_variants[] = {
		{SUBPASS_MAIN, MAIN_RENDER_PASS_STANDARD, vulkan_globals.sample_count, MAIN_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_UI, MAIN_RENDER_PASS_STANDARD, VK_SAMPLE_COUNT_1_BIT, 1},
		{SUBPASS_UI, MAIN_RENDER_PASS_OIT, VK_SAMPLE_COUNT_1_BIT, 1},
		{SUBPASS_UI, MAIN_RENDER_PASS_MBOIT, VK_SAMPLE_COUNT_1_BIT, 1},
		{SUBPASS_MAIN, MAIN_RENDER_PASS_OIT, vulkan_globals.sample_count, MAIN_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_MAIN, MAIN_RENDER_PASS_MBOIT, vulkan_globals.sample_count, MAIN_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_WBOIT, MAIN_RENDER_PASS_OIT, vulkan_globals.sample_count, WBOIT_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_MBOIT_MOMENTS, MAIN_RENDER_PASS_MBOIT, vulkan_globals.sample_count, MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_MBOIT_COMPOSITE, MAIN_RENDER_PASS_MBOIT, vulkan_globals.sample_count, MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT},
		{SUBPASS_OIT_RESOLVE, MAIN_RENDER_PASS_OIT, vulkan_globals.sample_count, 1},
		{SUBPASS_OIT_RESOLVE, MAIN_RENDER_PASS_MBOIT, vulkan_globals.sample_count, 1},
	};

	pipeline_create_infos_t infos;
	for (int entry = 0; entry < countof (pipeline_variants); ++entry)
	{
		const subpass_type_t			 stage = pipeline_variants[entry].stage;
		const main_render_pass_variant_t variant = pipeline_variants[entry].variant;
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, stage, variant);
		infos.multisample_state.rasterizationSamples = pipeline_variants[entry].rasterization_samples;
		infos.color_blend_state.attachmentCount = pipeline_variants[entry].attachment_count;
		infos.shader_stages[1].module = basic_alphatest_frag_module;
		R_CreateGraphicsPipeline (
			&graphics_pipelines[PIPELINE_BASIC_ALPHATEST][stage][variant], &infos, vulkan_globals.basic_pipeline_layout, "basic_alphatest");

		infos.shader_stages[1].module = draw_pic_alphatest_frag_module;
		infos.vertex_input_state.pVertexBindingDescriptions = &draw_pic_vertex_binding_description;
		R_CreateGraphicsPipeline (&graphics_pipelines[PIPELINE_GUI][stage][variant], &infos, vulkan_globals.gui_pipeline_layout, "draw_pic_alphatest");
		infos.shader_stages[1].module = draw_pic_frag_module;
		infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (&graphics_pipelines[PIPELINE_GUI_BLEND][stage][variant], &infos, vulkan_globals.gui_pipeline_layout, "draw_pic");

		infos.shader_stages[0].module = draw_pic_xbr_vert_module;
		infos.shader_stages[1].module = draw_pic_xbr_alphatest_frag_module;
		infos.vertex_input_state.vertexAttributeDescriptionCount = countof (draw_pic_vertex_input_attribute_descriptions);
		infos.vertex_input_state.pVertexAttributeDescriptions = draw_pic_vertex_input_attribute_descriptions;
		infos.blend_attachment_states[0].blendEnable = VK_FALSE;
		R_CreateGraphicsPipeline (&graphics_pipelines[PIPELINE_MENU_XBR][stage][variant], &infos, vulkan_globals.gui_pipeline_layout, "draw_pic_xbr_alphatest");
		infos.shader_stages[1].module = draw_pic_xbr_frag_module;
		infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (&graphics_pipelines[PIPELINE_MENU_XBR_BLEND][stage][variant], &infos, vulkan_globals.gui_pipeline_layout, "draw_pic_xbr");
	}

	for (int entry = 0; entry < countof (pipeline_variants); ++entry)
	{
		const subpass_type_t			 stage = pipeline_variants[entry].stage;
		const main_render_pass_variant_t variant = pipeline_variants[entry].variant;
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, stage, variant);
		infos.multisample_state.rasterizationSamples = pipeline_variants[entry].rasterization_samples;
		infos.color_blend_state.attachmentCount = pipeline_variants[entry].attachment_count;
		infos.shader_stages[1].module = basic_notex_frag_module;
		infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (
			&graphics_pipelines[PIPELINE_BASIC_NOTEX_BLEND][stage][variant], &infos, vulkan_globals.basic_pipeline_layout, "basic_notex_blend");
	}

	for (int entry = 0; entry < countof (pipeline_variants); ++entry)
	{
		const subpass_type_t			 stage = pipeline_variants[entry].stage;
		const main_render_pass_variant_t variant = pipeline_variants[entry].variant;
		const qboolean					 wboit_pass = (stage == SUBPASS_WBOIT);
		const qboolean					 mboit_moment_pass = (stage == SUBPASS_MBOIT_MOMENTS);
		const qboolean					 mboit_composite_pass = (stage == SUBPASS_MBOIT_COMPOSITE);
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, stage, variant);
		infos.multisample_state.rasterizationSamples = pipeline_variants[entry].rasterization_samples;
		infos.color_blend_state.attachmentCount = pipeline_variants[entry].attachment_count;
		infos.shader_stages[1].module =
			wboit_pass			? basic_oit_frag_module
			: mboit_moment_pass ? basic_mboit_moment_frag_module
			: mboit_composite_pass
				? ((vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? basic_mboit_composite_frag_module : basic_mboit_composite_msaa_frag_module)
				: basic_frag_module;
		if (wboit_pass)
			R_SetWBOITBlend (infos.blend_attachment_states);
		else if (mboit_moment_pass)
			R_SetMBOITMomentBlend (infos.blend_attachment_states);
		else if (mboit_composite_pass)
			R_SetMBOITCompositeBlend (infos.blend_attachment_states);
		else
			infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (&graphics_pipelines[PIPELINE_BASIC_BLEND][stage][variant], &infos, vulkan_globals.basic_pipeline_layout, "basic_blend");
	}
}

/*
===============
R_CreateWarpPipelines
===============
*/
static void R_CreateWarpPipelines ()
{
	pipeline_create_infos_t infos;
	R_InitDefaultStates (&infos);

	infos.multisample_state.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	infos.input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	infos.rasterization_state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	infos.color_blend_state.attachmentCount = 1;
	infos.graphics_pipeline.renderPass = vulkan_globals.warp_render_pass;

	R_CreateGraphicsPipeline (&vulkan_globals.raster_tex_warp_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "warp");

	R_CreateComputePipeline (&vulkan_globals.cs_tex_warp_pipeline, cs_tex_warp_comp_module, 0, NULL, "cs_tex_warp", true);
}

/*
===============
R_CreateParticlesPipelines
===============
*/
static void R_CreateParticlesPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.depth_stencil_state.depthTestEnable = VK_TRUE;
	base.blend_attachment_states[0].blendEnable = VK_TRUE;

	pipeline_create_infos_t infos;
	R_CopyPipelineCreateInfos (&infos, &base);
	R_CreateGraphicsPipeline (&vulkan_globals.particle_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "particles");

	for (int variant = MAIN_RENDER_PASS_OIT; variant <= MAIN_RENDER_PASS_MBOIT; ++variant)
	{
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_OIT_RESOLVE, variant);
		R_CreateGraphicsPipeline (
			&vulkan_globals.particle_post_oit_pipeline[variant], &infos, vulkan_globals.basic_pipeline_layout,
			variant == MAIN_RENDER_PASS_MBOIT ? "particles_post_mboit" : "particles_post_oit");
	}

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_WBOIT, MAIN_RENDER_PASS_OIT);
	infos.color_blend_state.attachmentCount = WBOIT_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module = basic_oit_frag_module;
	R_SetWBOITBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.particle_oit_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "particles_oit");

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_MOMENTS, MAIN_RENDER_PASS_MBOIT);
	infos.color_blend_state.attachmentCount = MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module = basic_mboit_moment_frag_module;
	R_SetMBOITMomentBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.particle_mboit_moment_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "particles_mboit_moment");

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_COMPOSITE, MAIN_RENDER_PASS_MBOIT);
	infos.color_blend_state.attachmentCount = MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module =
		(vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? basic_mboit_composite_frag_module : basic_mboit_composite_msaa_frag_module;
	R_SetMBOITCompositeBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.particle_mboit_composite_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "particles_mboit_composite");
}

/*
===============
R_CreateRayDebugPipelines
===============
*/
static void R_CreateRayDebugPipelines ()
{
#if defined(_DEBUG)
	if (!vulkan_globals.ray_query)
		return;

	R_CreateComputePipeline (&vulkan_globals.ray_debug_pipeline, ray_debug_comp_module, 0, NULL, "ray_debug_pipeline", true);
#endif
}

/*
===============
R_CreateAnimComputePipelines
===============
*/
static void R_CreateAnimComputePipelines ()
{
	if (!vulkan_globals.ray_query)
		return;

	R_CreateComputePipeline (&vulkan_globals.mesh_interpolate_pipeline, mesh_interpolate_comp_module, 0, NULL, "mesh_interpolate_pipeline", true);
	R_CreateComputePipeline (&vulkan_globals.skinning_pipeline, skinning_comp_module, 0, NULL, "skinning_pipeline", true);
	R_CreateComputePipeline (&vulkan_globals.skinning_8_pipeline, skinning_8_comp_module, 0, NULL, "skinning_8_pipeline", true);
}

/*
===============
R_CreateFTEParticlesPipelines
===============
*/
static void R_SetFTEParticleBlend (VkPipelineColorBlendAttachmentState *blend_attachment_state, int blend_mode)
{
	static const VkBlendFactor source_blend_factors[8] = {
		VK_BLEND_FACTOR_SRC_ALPHA, // BM_BLEND
		VK_BLEND_FACTOR_SRC_COLOR, // BM_BLENDCOLOUR
		VK_BLEND_FACTOR_SRC_ALPHA, // BM_ADDA
		VK_BLEND_FACTOR_SRC_COLOR, // BM_ADDC
		VK_BLEND_FACTOR_SRC_ALPHA, // BM_SUBTRACT
		VK_BLEND_FACTOR_ZERO,	   // BM_INVMODA
		VK_BLEND_FACTOR_ZERO,	   // BM_INVMODC
		VK_BLEND_FACTOR_ONE		   // BM_PREMUL
	};
	static const VkBlendFactor dest_blend_factors[8] = {
		VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // BM_BLEND
		VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, // BM_BLENDCOLOUR
		VK_BLEND_FACTOR_ONE,				 // BM_ADDA
		VK_BLEND_FACTOR_ONE,				 // BM_ADDC
		VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, // BM_SUBTRACT
		VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // BM_INVMODA
		VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, // BM_INVMODC
		VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA	 // BM_PREMUL
	};

	blend_attachment_state->blendEnable = VK_TRUE;
	blend_attachment_state->colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	blend_attachment_state->srcColorBlendFactor = source_blend_factors[blend_mode];
	blend_attachment_state->dstColorBlendFactor = dest_blend_factors[blend_mode];
	blend_attachment_state->colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment_state->srcAlphaBlendFactor = source_blend_factors[blend_mode];
	blend_attachment_state->dstAlphaBlendFactor = source_blend_factors[blend_mode];
	blend_attachment_state->alphaBlendOp = VK_BLEND_OP_ADD;
}

static void R_CreateFTEParticlesPipelines ()
{
	static const char *fte_particle_pipeline_names[16] = {"fte_particles_blend_tris",
														  "fte_particles_blend_color_tris",
														  "fte_particles_add_color_tris",
														  "fte_particles_add_alpha_tris",
														  "fte_particles_subtract_tris",
														  "fte_particles_inv_modulate_alpha_tris",
														  "fte_particles_inv_modulate_color_tris",
														  "fte_particles_premultiplied_tris",
														  "fte_particles_blend_lines",
														  "fte_particles_blend_color_lines",
														  "fte_particles_add_color_lines",
														  "fte_particles_add_alpha_lines",
														  "fte_particles_subtract_lines",
														  "fte_particles_inv_modulate_alpha_lines",
														  "fte_particles_inv_modulate_color_lines",
														  "fte_particles_premultiplied_lines"};

	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.rasterization_state.cullMode = VK_CULL_MODE_NONE;
	base.rasterization_state.depthBiasEnable = VK_TRUE;
	base.rasterization_state.depthBiasConstantFactor = OFFSET_DECAL;
	base.rasterization_state.depthBiasSlopeFactor = 1.0f;
	base.depth_stencil_state.depthTestEnable = VK_TRUE;

	pipeline_create_infos_t mode_base, infos;
	for (int i = 0; i < 8; ++i)
	{
		const uint32_t				   specialization_data[] = {vulkan_globals.sample_count, i};
		const VkSpecializationMapEntry specialization_entries[] = {{0, 0, sizeof (uint32_t)}, {1, sizeof (uint32_t), sizeof (uint32_t)}};
		const VkSpecializationInfo	   specialization = {
				.mapEntryCount = countof (specialization_entries),
				.pMapEntries = specialization_entries,
				.dataSize = sizeof (specialization_data),
				.pData = specialization_data,
		};
		const int num_topologies = vulkan_globals.non_solid_fill ? 2 : 1;
		for (int lines = 0; lines < num_topologies; ++lines)
		{
			const int mode = i + lines * 8;

			R_CopyPipelineCreateInfos (&mode_base, &base);
			if (lines)
			{
				mode_base.input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
				mode_base.rasterization_state.polygonMode = VK_POLYGON_MODE_LINE;
			}

			for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
			{
				R_CopyPipelineCreateInfos (&infos, &mode_base);
				R_SetPipelineRenderPassVariant (&infos, SUBPASS_FTE_PARTICLES, variant);
				R_SetFTEParticleBlend (&infos.blend_attachment_states[0], i);
				infos.shader_stages[1].module =
					vulkan_globals.sample_count > VK_SAMPLE_COUNT_1_BIT ? fte_particles_msaa_frag_module : fte_particles_frag_module;
				infos.shader_stages[1].pSpecializationInfo = &specialization;
				R_CreateGraphicsPipeline (
					&vulkan_globals.fte_particle_pipelines[variant][mode], &infos, vulkan_globals.fte_particle_pipeline_layout,
					variant ? va ("%s_main_oit", fte_particle_pipeline_names[mode]) : fte_particle_pipeline_names[mode]);
			}
		}
	}
}

/*
===============
R_CreateSpritesPipelines
===============
*/
static void R_CreateSpritesPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.shader_stages[1].module = basic_alphatest_frag_module;
	base.depth_stencil_state.depthTestEnable = VK_TRUE;
	base.depth_stencil_state.depthWriteEnable = VK_TRUE;
	base.dynamic_states[base.dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BIAS;

	pipeline_create_infos_t infos;
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.multisample_state.sampleShadingEnable = vulkan_globals.supersampling;
		R_CreateGraphicsPipeline (
			&vulkan_globals.sprite_pipeline[variant], &infos, vulkan_globals.basic_pipeline_layout, variant ? "sprite_main_oit" : "sprite");
	}

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_WBOIT, MAIN_RENDER_PASS_OIT);
	infos.color_blend_state.attachmentCount = WBOIT_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module = basic_oit_frag_module;
	R_SetWBOITBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.sprite_oit_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "sprite_oit");

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_MOMENTS, MAIN_RENDER_PASS_MBOIT);
	infos.color_blend_state.attachmentCount = MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module = basic_mboit_moment_frag_module;
	R_SetMBOITMomentBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.sprite_mboit_moment_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "sprite_mboit_moment");

	R_CopyPipelineCreateInfos (&infos, &base);
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_COMPOSITE, MAIN_RENDER_PASS_MBOIT);
	infos.color_blend_state.attachmentCount = MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT;
	infos.shader_stages[1].module =
		(vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? basic_mboit_composite_frag_module : basic_mboit_composite_msaa_frag_module;
	R_SetMBOITCompositeBlend (infos.blend_attachment_states);
	R_CreateGraphicsPipeline (&vulkan_globals.sprite_mboit_composite_pipeline, &infos, vulkan_globals.basic_pipeline_layout, "sprite_mboit_composite");
}

/*
===============
R_CreateSkyPipelines
===============
*/
static void R_CreateSkyPipelines ()
{
	for (int i = 0; i < 2; i++)
	{
		pipeline_create_infos_t base;
		R_InitDefaultStates (&base);

		if (i) // indirect vertex buffer has stride 28 (world) instead of 24 (basic)
		{
			base.vertex_input_state.vertexAttributeDescriptionCount = 3;
			base.vertex_input_state.pVertexAttributeDescriptions = world_vertex_input_attribute_descriptions;
			base.vertex_input_state.vertexBindingDescriptionCount = 1;
			base.vertex_input_state.pVertexBindingDescriptions = &world_vertex_binding_description;
		}

		base.depth_stencil_state.depthTestEnable = VK_TRUE;
		base.depth_stencil_state.depthWriteEnable = VK_TRUE;

		pipeline_create_infos_t infos;
		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{

			const char *pass_suffix = (variant == MAIN_RENDER_PASS_MBOIT) ? "_main_mboit" : ((variant == MAIN_RENDER_PASS_OIT) ? "_main_oit" : "");

			R_CopyPipelineCreateInfos (&infos, &base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
			infos.graphics_pipeline.stageCount = 1;
			infos.shader_stages[1].module = VK_NULL_HANDLE;
			infos.depth_stencil_state.stencilTestEnable = VK_TRUE;
			infos.depth_stencil_state.front.compareOp = VK_COMPARE_OP_ALWAYS;
			infos.depth_stencil_state.front.failOp = VK_STENCIL_OP_KEEP;
			infos.depth_stencil_state.front.depthFailOp = VK_STENCIL_OP_KEEP;
			infos.depth_stencil_state.front.passOp = VK_STENCIL_OP_REPLACE;
			infos.depth_stencil_state.front.compareMask = 0xFF;
			infos.depth_stencil_state.front.writeMask = 0xFF;
			infos.depth_stencil_state.front.reference = 0x1;
			infos.blend_attachment_states[0].colorWriteMask = 0; // We only want to write stencil
			R_CreateGraphicsPipeline (
				&vulkan_globals.sky_stencil_pipeline[variant][i], &infos, vulkan_globals.sky_pipeline_layout[0],
				va (i ? "sky_stencil_indirect%s" : "sky_stencil%s", pass_suffix));

			R_CopyPipelineCreateInfos (&infos, &base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
			infos.shader_stages[1].module = basic_notex_frag_module;
			R_CreateGraphicsPipeline (
				&vulkan_globals.sky_color_pipeline[variant][i], &infos, vulkan_globals.sky_pipeline_layout[0],
				va (i ? "sky_color_indirect%s" : "sky_color%s", pass_suffix));

			R_CopyPipelineCreateInfos (&infos, &base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
			infos.shader_stages[0].module = sky_cube_vert_module;
			infos.vertex_input_state.vertexAttributeDescriptionCount = 1;
			infos.shader_stages[1].module = sky_cube_frag_module;
			infos.multisample_state.sampleShadingEnable = vulkan_globals.supersampling;
			R_CreateGraphicsPipeline (
				&vulkan_globals.sky_cube_pipeline[variant][i], &infos, vulkan_globals.sky_pipeline_layout[0],
				va (i ? "sky_cube_indirect%s" : "sky_cube%s", pass_suffix));

			R_CopyPipelineCreateInfos (&infos, &base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
			infos.shader_stages[0].module = sky_layer_vert_module;
			infos.vertex_input_state.vertexAttributeDescriptionCount = 1;
			infos.shader_stages[1].module = sky_layer_frag_module;
			infos.multisample_state.sampleShadingEnable = vulkan_globals.supersampling;
			R_CreateGraphicsPipeline (
				&vulkan_globals.sky_layer_pipeline[variant][i], &infos, vulkan_globals.sky_pipeline_layout[1],
				va (i ? "sky_layer_indirect%s" : "sky_layer%s", pass_suffix));

			if (i == 0)
			{
				R_CopyPipelineCreateInfos (&infos, &base);
				R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
				infos.depth_stencil_state.depthTestEnable = VK_FALSE;
				infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
				infos.depth_stencil_state.stencilTestEnable = VK_TRUE;
				infos.depth_stencil_state.front.compareOp = VK_COMPARE_OP_EQUAL;
				infos.depth_stencil_state.front.failOp = VK_STENCIL_OP_KEEP;
				infos.depth_stencil_state.front.depthFailOp = VK_STENCIL_OP_KEEP;
				infos.depth_stencil_state.front.passOp = VK_STENCIL_OP_KEEP;
				infos.depth_stencil_state.front.compareMask = 0xFF;
				infos.depth_stencil_state.front.writeMask = 0x0;
				infos.depth_stencil_state.front.reference = 0x1;
				infos.shader_stages[1].module = sky_box_frag_module;
				infos.multisample_state.sampleShadingEnable = vulkan_globals.supersampling;
				R_CreateGraphicsPipeline (
					&vulkan_globals.sky_box_pipeline[variant], &infos, vulkan_globals.sky_pipeline_layout[0], va ("sky_box%s", pass_suffix));
			}
		}
	}
}

/*
===============
R_CreateShowTrisPipelines
===============
*/
static void R_CreateShowTrisPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.vertex_input_state.vertexAttributeDescriptionCount = countof (basic_vertex_input_attribute_descriptions);
	base.vertex_input_state.pVertexAttributeDescriptions = basic_vertex_input_attribute_descriptions;
	base.vertex_input_state.vertexBindingDescriptionCount = 1;
	base.vertex_input_state.pVertexBindingDescriptions = &basic_vertex_binding_description;
	base.input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	base.shader_stages[0].module = basic_vert_module;
	base.shader_stages[1].module = basic_notex_frag_module;

	pipeline_create_infos_t infos;
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{

		const char *pass_suffix = (variant == MAIN_RENDER_PASS_MBOIT) ? "_main_mboit" : ((variant == MAIN_RENDER_PASS_OIT) ? "_main_oit" : "");

		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (
			&vulkan_globals.debug_lines_pipeline[variant], &infos, vulkan_globals.basic_pipeline_layout, va ("debug_lines%s", pass_suffix));

		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.vertex_input_state.vertexAttributeDescriptionCount = 0;
		infos.vertex_input_state.pVertexAttributeDescriptions = NULL;
		infos.vertex_input_state.vertexBindingDescriptionCount = 0;
		infos.vertex_input_state.pVertexBindingDescriptions = NULL;
		infos.shader_stages[0].module = md5_debug_vert_module;
		infos.blend_attachment_states[0].blendEnable = VK_TRUE;
		R_CreateGraphicsPipeline (
			&vulkan_globals.md5_debug_pipeline[variant], &infos, vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout,
			va ("md5_debug%s", pass_suffix));
	}

	if (!vulkan_globals.non_solid_fill)
		return;

	base.rasterization_state.cullMode = VK_CULL_MODE_NONE;
	base.rasterization_state.polygonMode = VK_POLYGON_MODE_LINE;
	base.input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkVertexInputAttributeDescription showtris_vertex_input_attribute_descriptions;
	showtris_vertex_input_attribute_descriptions.binding = 0;
	showtris_vertex_input_attribute_descriptions.format = VK_FORMAT_R32G32B32_SFLOAT;
	showtris_vertex_input_attribute_descriptions.location = 0;
	showtris_vertex_input_attribute_descriptions.offset = 0;

	VkVertexInputBindingDescription showtris_vertex_binding_description;
	showtris_vertex_binding_description.binding = 0;
	showtris_vertex_binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	showtris_vertex_binding_description.stride = 24;

	base.vertex_input_state.vertexAttributeDescriptionCount = 1;
	base.vertex_input_state.pVertexAttributeDescriptions = &showtris_vertex_input_attribute_descriptions;
	base.vertex_input_state.vertexBindingDescriptionCount = 1;
	base.vertex_input_state.pVertexBindingDescriptions = &showtris_vertex_binding_description;

	base.shader_stages[0].module = showtris_vert_module;
	base.shader_stages[1].module = showtris_frag_module;

	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{

		const char *pass_suffix = (variant == MAIN_RENDER_PASS_MBOIT) ? "_main_mboit" : ((variant == MAIN_RENDER_PASS_OIT) ? "_main_oit" : "");

		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		R_CreateGraphicsPipeline (&vulkan_globals.showtris_pipeline[variant], &infos, vulkan_globals.basic_pipeline_layout, va ("showtris%s", pass_suffix));

		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.depth_stencil_state.depthTestEnable = VK_TRUE;
		infos.rasterization_state.depthBiasEnable = VK_TRUE;
		infos.rasterization_state.depthBiasConstantFactor = 500.0f;
		infos.rasterization_state.depthBiasSlopeFactor = 0.0f;
		R_CreateGraphicsPipeline (
			&vulkan_globals.showtris_depth_test_pipeline[variant], &infos, vulkan_globals.basic_pipeline_layout, va ("showtris_depth_test%s", pass_suffix));

		// indirect showtris uses the world vertex shader so moved submodels get their instance transform applied
		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.shader_stages[0].module = world_vert_module;
		infos.vertex_input_state.vertexAttributeDescriptionCount = 3;
		infos.vertex_input_state.pVertexAttributeDescriptions = world_vertex_input_attribute_descriptions;
		infos.vertex_input_state.vertexBindingDescriptionCount = 1;
		infos.vertex_input_state.pVertexBindingDescriptions = &world_vertex_binding_description;
		R_CreateGraphicsPipeline (
			&vulkan_globals.showtris_indirect_pipeline[variant], &infos, vulkan_globals.world_pipeline_layout, va ("showtris_indirect%s", pass_suffix));

		R_CopyPipelineCreateInfos (&infos, &base);
		R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
		infos.shader_stages[0].module = world_vert_module;
		infos.vertex_input_state.vertexAttributeDescriptionCount = 3;
		infos.vertex_input_state.pVertexAttributeDescriptions = world_vertex_input_attribute_descriptions;
		infos.vertex_input_state.vertexBindingDescriptionCount = 1;
		infos.vertex_input_state.pVertexBindingDescriptions = &world_vertex_binding_description;
		infos.depth_stencil_state.depthTestEnable = VK_TRUE;
		infos.rasterization_state.depthBiasEnable = VK_TRUE;
		infos.rasterization_state.depthBiasConstantFactor = 500.0f;
		infos.rasterization_state.depthBiasSlopeFactor = 0.0f;
		R_CreateGraphicsPipeline (
			&vulkan_globals.showtris_indirect_depth_test_pipeline[variant], &infos, vulkan_globals.world_pipeline_layout,
			va ("showtris_indirect_depth_test%s", pass_suffix));
	}
}

/*
===============
R_CreateWorldPipelines
===============
*/
static void R_CreateWorldPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.depth_stencil_state.depthTestEnable = VK_TRUE;
	base.depth_stencil_state.depthWriteEnable = VK_TRUE;
	base.rasterization_state.depthBiasEnable = VK_TRUE;
	base.dynamic_states[base.dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BIAS;

	base.vertex_input_state.vertexAttributeDescriptionCount = 3;
	base.vertex_input_state.pVertexAttributeDescriptions = world_vertex_input_attribute_descriptions;
	base.vertex_input_state.vertexBindingDescriptionCount = 1;
	base.vertex_input_state.pVertexBindingDescriptions = &world_vertex_binding_description;

	VkSpecializationMapEntry specialization_entries[5];
	specialization_entries[0].constantID = 0;
	specialization_entries[0].offset = 0;
	specialization_entries[0].size = 4;
	specialization_entries[1].constantID = 1;
	specialization_entries[1].offset = 4;
	specialization_entries[1].size = 4;
	specialization_entries[2].constantID = 2;
	specialization_entries[2].offset = 8;
	specialization_entries[2].size = 4;
	specialization_entries[3].constantID = 3;
	specialization_entries[3].offset = 12;
	specialization_entries[3].size = 4;
	specialization_entries[4].constantID = 4;
	specialization_entries[4].offset = 16;
	specialization_entries[4].size = 4;
	uint32_t specialization_data[5];
	specialization_data[0] = 0;
	specialization_data[1] = 0;
	specialization_data[2] = 0;
	specialization_data[3] = 0;
	specialization_data[4] = vulkan_globals.color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32; // 10-bit lightmap

	VkSpecializationInfo specialization_info;
	specialization_info.mapEntryCount = countof (specialization_entries);
	specialization_info.pMapEntries = specialization_entries;
	specialization_info.dataSize = sizeof (specialization_data);
	specialization_info.pData = specialization_data;

	base.shader_stages[0].module = world_vert_module;
	base.shader_stages[1].pSpecializationInfo = &specialization_info;

	pipeline_create_infos_t infos;
	for (int alpha_blend = 0; alpha_blend < 2; ++alpha_blend)
	{
		for (int alpha_test = 0; alpha_test < 2; ++alpha_test)
		{
			for (int fullbright_enabled = 0; fullbright_enabled < 2; ++fullbright_enabled)
			{
				for (int quantize_lm = 0; quantize_lm < 2; ++quantize_lm)
				{
					const int pipeline_index = fullbright_enabled + (alpha_test * 2) + (alpha_blend * 4) + (quantize_lm * 8);

					specialization_data[0] = fullbright_enabled;
					specialization_data[1] = alpha_test;
					specialization_data[2] = alpha_blend;
					specialization_data[3] = quantize_lm;

					for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
					{
						R_CopyPipelineCreateInfos (&infos, &base);
						R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
						infos.shader_stages[1].module = world_frag_module;
						infos.blend_attachment_states[0].blendEnable = alpha_blend ? VK_TRUE : VK_FALSE;
						infos.multisample_state.sampleShadingEnable = (!alpha_blend && vulkan_globals.supersampling) ? VK_TRUE : VK_FALSE;
						infos.depth_stencil_state.depthWriteEnable = alpha_blend ? VK_FALSE : VK_TRUE;
						R_CreateGraphicsPipeline (
							&vulkan_globals.world_pipelines[variant][pipeline_index], &infos, vulkan_globals.world_pipeline_layout,
							va (variant ? "world_main_oit %d" : "world %d", pipeline_index));

						if (vulkan_globals.merged_draws && !alpha_blend)
						{
							infos.shader_stages[0].module = merged_vert_module;
							infos.shader_stages[1].module = merged_frag_module;
							infos.vertex_input_state.vertexAttributeDescriptionCount = 0;
							infos.vertex_input_state.vertexBindingDescriptionCount = 0;
							R_CreateGraphicsPipeline (
								&vulkan_globals.merged_pipelines[variant][pipeline_index], &infos, vulkan_globals.merged_pipeline_layout,
								va ("merged world %d", pipeline_index));
						}
					}

					if (alpha_blend)
					{
						R_CopyPipelineCreateInfos (&infos, &base);
						R_SetPipelineRenderPassVariant (&infos, SUBPASS_WBOIT, MAIN_RENDER_PASS_OIT);
						infos.color_blend_state.attachmentCount = WBOIT_COLOR_ATTACHMENT_COUNT;
						infos.shader_stages[1].module = world_oit_frag_module;
						infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
						R_SetWBOITBlend (infos.blend_attachment_states);
						R_CreateGraphicsPipeline (
							&vulkan_globals.world_wboit_pipelines[pipeline_index], &infos, vulkan_globals.world_pipeline_layout,
							va ("world_wboit %d", pipeline_index));

						R_CopyPipelineCreateInfos (&infos, &base);
						R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_MOMENTS, MAIN_RENDER_PASS_MBOIT);
						infos.color_blend_state.attachmentCount = MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT;
						infos.shader_stages[1].module = world_mboit_moment_frag_module;
						infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
						R_SetMBOITMomentBlend (infos.blend_attachment_states);
						R_CreateGraphicsPipeline (
							&vulkan_globals.world_mboit_moment_pipelines[pipeline_index], &infos, vulkan_globals.world_pipeline_layout,
							va ("world_mboit_moment %d", pipeline_index));

						R_CopyPipelineCreateInfos (&infos, &base);
						R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_COMPOSITE, MAIN_RENDER_PASS_MBOIT);
						infos.color_blend_state.attachmentCount = MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT;
						infos.shader_stages[1].module =
							(vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? world_mboit_composite_frag_module : world_mboit_composite_msaa_frag_module;
						infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
						R_SetMBOITCompositeBlend (infos.blend_attachment_states);
						R_CreateGraphicsPipeline (
							&vulkan_globals.world_mboit_composite_pipelines[pipeline_index], &infos, vulkan_globals.world_pipeline_layout,
							va ("world_mboit_composite %d", pipeline_index));
					}
				}
			}
		}
	}
}

/*
===============
R_CreateModelPipelineSet
===============
*/
static void R_CreateModelPipelineSet (
	const pipeline_create_infos_t *base, vulkan_pipeline_layout_t layout, vulkan_pipeline_t pipelines[MAIN_RENDER_PASS_VARIANT_COUNT][MODEL_PIPELINE_COUNT],
	vulkan_pipeline_t wboit_pipelines[MODEL_PIPELINE_COUNT], vulkan_pipeline_t mboit_moment_pipelines[MODEL_PIPELINE_COUNT],
	vulkan_pipeline_t mboit_composite_pipelines[MODEL_PIPELINE_COUNT], const VkShaderModule composite_modules[2], const char *name)
{
	pipeline_create_infos_t infos;
	for (int pipeline_index = 0; pipeline_index < MODEL_PIPELINE_SHOWTRIS; ++pipeline_index)
	{
		const qboolean alpha_test = pipeline_index & MODEL_PIPELINE_ALPHA_TEST_BIT;
		const qboolean alpha_blend = pipeline_index & MODEL_PIPELINE_ALPHA_BLEND_BIT;

		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			R_CopyPipelineCreateInfos (&infos, base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
			infos.shader_stages[1].module = alpha_test ? alias_alphatest_frag_module : alias_frag_module;
			infos.blend_attachment_states[0].blendEnable = alpha_blend ? VK_TRUE : VK_FALSE;
			infos.multisample_state.sampleShadingEnable = (!alpha_blend && vulkan_globals.supersampling) ? VK_TRUE : VK_FALSE;
			infos.depth_stencil_state.depthWriteEnable = alpha_blend ? VK_FALSE : VK_TRUE;
			R_CreateGraphicsPipeline (&pipelines[variant][pipeline_index], &infos, layout, va (variant ? "%s_main_oit %d" : "%s %d", name, pipeline_index));
		}

		if (alpha_blend)
		{
			R_CopyPipelineCreateInfos (&infos, base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_WBOIT, MAIN_RENDER_PASS_OIT);
			infos.color_blend_state.attachmentCount = WBOIT_COLOR_ATTACHMENT_COUNT;
			infos.shader_stages[1].module = alpha_test ? alias_alphatest_oit_frag_module : alias_oit_frag_module;
			infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
			R_SetWBOITBlend (infos.blend_attachment_states);
			R_CreateGraphicsPipeline (&wboit_pipelines[pipeline_index], &infos, layout, va ("%s_wboit %d", name, pipeline_index));

			R_CopyPipelineCreateInfos (&infos, base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_MOMENTS, MAIN_RENDER_PASS_MBOIT);
			infos.color_blend_state.attachmentCount = MBOIT_MOMENT_COLOR_ATTACHMENT_COUNT;
			infos.shader_stages[1].module = alpha_test ? alias_alphatest_mboit_moment_frag_module : alias_mboit_moment_frag_module;
			infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
			R_SetMBOITMomentBlend (infos.blend_attachment_states);
			R_CreateGraphicsPipeline (&mboit_moment_pipelines[pipeline_index], &infos, layout, va ("%s_mboit_moment %d", name, pipeline_index));

			R_CopyPipelineCreateInfos (&infos, base);
			R_SetPipelineRenderPassVariant (&infos, SUBPASS_MBOIT_COMPOSITE, MAIN_RENDER_PASS_MBOIT);
			infos.color_blend_state.attachmentCount = MBOIT_COMPOSITE_COLOR_ATTACHMENT_COUNT;
			infos.shader_stages[1].module = composite_modules[!!alpha_test];
			infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
			R_SetMBOITCompositeBlend (infos.blend_attachment_states);
			R_CreateGraphicsPipeline (&mboit_composite_pipelines[pipeline_index], &infos, layout, va ("%s_mboit_composite %d", name, pipeline_index));
		}
	}

	if (vulkan_globals.non_solid_fill)
	{
		for (int pipeline_index = MODEL_PIPELINE_SHOWTRIS; pipeline_index <= MODEL_PIPELINE_SHOWTRIS_DEPTH_TEST; ++pipeline_index)
		{
			const qboolean depth_test = pipeline_index == MODEL_PIPELINE_SHOWTRIS_DEPTH_TEST;
			for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
			{
				R_CopyPipelineCreateInfos (&infos, base);
				R_SetPipelineRenderPassVariant (&infos, SUBPASS_MAIN, variant);
				infos.rasterization_state.cullMode = VK_CULL_MODE_NONE;
				infos.rasterization_state.polygonMode = VK_POLYGON_MODE_LINE;
				infos.depth_stencil_state.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
				infos.depth_stencil_state.depthWriteEnable = VK_FALSE;
				infos.rasterization_state.depthBiasEnable = depth_test ? VK_TRUE : VK_FALSE;
				infos.rasterization_state.depthBiasConstantFactor = 500.0f;
				infos.rasterization_state.depthBiasSlopeFactor = 0.0f;
				infos.shader_stages[1].module = showtris_frag_module;
				R_CreateGraphicsPipeline (
					&pipelines[variant][pipeline_index], &infos, layout, va (variant ? "%s_showtris_main_oit %d" : "%s_showtris %d", name, pipeline_index));
			}
		}
	}
}

/*
===============
R_CreateAliasPipelines
===============
*/
static void R_CreateAliasPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.depth_stencil_state.depthTestEnable = VK_TRUE;
	base.depth_stencil_state.depthWriteEnable = VK_TRUE;

	base.vertex_input_state.vertexAttributeDescriptionCount = 5;
	base.vertex_input_state.pVertexAttributeDescriptions = alias_vertex_input_attribute_descriptions;
	base.vertex_input_state.vertexBindingDescriptionCount = 3;
	base.vertex_input_state.pVertexBindingDescriptions = alias_vertex_binding_descriptions;

	base.shader_stages[0].module = alias_vert_module;

	const vulkan_pipeline_layout_t layout = vulkan_globals.alias_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout;

	const VkShaderModule composite_modules[2] = {
		vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? alias_mboit_composite_frag_module : alias_mboit_composite_msaa_frag_module,
		vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? alias_alphatest_mboit_composite_frag_module : alias_alphatest_mboit_composite_msaa_frag_module,
	};
	R_CreateModelPipelineSet (
		&base, layout, vulkan_globals.alias_pipelines, vulkan_globals.alias_wboit_pipelines, vulkan_globals.alias_mboit_moment_pipelines,
		vulkan_globals.alias_mboit_composite_pipelines, composite_modules, "alias");
}

static void R_CreateMD5PipelineSet (
	vulkan_pipeline_t pipelines[MAIN_RENDER_PASS_VARIANT_COUNT][MODEL_PIPELINE_COUNT], vulkan_pipeline_t wboit_pipelines[MODEL_PIPELINE_COUNT],
	vulkan_pipeline_t mboit_moment_pipelines[MODEL_PIPELINE_COUNT], vulkan_pipeline_t mboit_composite_pipelines[MODEL_PIPELINE_COUNT],
	VkVertexInputAttributeDescription *vertex_attributes, uint32_t vertex_attribute_count, VkVertexInputBindingDescription *vertex_binding,
	VkShaderModule vertex_module, const char *name)
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.depth_stencil_state.depthTestEnable = VK_TRUE;
	base.depth_stencil_state.depthWriteEnable = VK_TRUE;

	base.vertex_input_state.vertexAttributeDescriptionCount = vertex_attribute_count;
	base.vertex_input_state.pVertexAttributeDescriptions = vertex_attributes;
	base.vertex_input_state.vertexBindingDescriptionCount = 1;
	base.vertex_input_state.pVertexBindingDescriptions = vertex_binding;

	base.shader_stages[0].module = vertex_module;

	const vulkan_pipeline_layout_t layout = vulkan_globals.md5_pipelines[MAIN_RENDER_PASS_STANDARD][0].layout;

	// MD5 binds moment input attachments at set 4 because joints occupy set 3.
	const VkShaderModule composite_modules[2] = {
		vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? md5_mboit_composite_frag_module : md5_mboit_composite_msaa_frag_module,
		vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? md5_alphatest_mboit_composite_frag_module : md5_alphatest_mboit_composite_msaa_frag_module,
	};
	R_CreateModelPipelineSet (&base, layout, pipelines, wboit_pipelines, mboit_moment_pipelines, mboit_composite_pipelines, composite_modules, name);
}

static void R_CreateMD5Pipelines ()
{
	R_CreateMD5PipelineSet (
		vulkan_globals.md5_pipelines, vulkan_globals.md5_wboit_pipelines, vulkan_globals.md5_mboit_moment_pipelines,
		vulkan_globals.md5_mboit_composite_pipelines, md5_vertex_input_attribute_descriptions, countof (md5_vertex_input_attribute_descriptions),
		&md5_vertex_binding_description, md5_vert_module, "md5");
	R_CreateMD5PipelineSet (
		vulkan_globals.md5_8_pipelines, vulkan_globals.md5_8_wboit_pipelines, vulkan_globals.md5_8_mboit_moment_pipelines,
		vulkan_globals.md5_8_mboit_composite_pipelines, md5_8_vertex_input_attribute_descriptions, countof (md5_8_vertex_input_attribute_descriptions),
		&md5_8_vertex_binding_description, md5_8_vert_module, "md5_8");
}

/*
===============
R_CreatePostprocessPipelines
===============
*/
static void R_CreatePostprocessPipelines ()
{
	pipeline_create_infos_t base;
	R_InitDefaultStates (&base);

	base.rasterization_state.cullMode = VK_CULL_MODE_NONE;
	base.color_blend_state.attachmentCount = 1;

	base.vertex_input_state.vertexAttributeDescriptionCount = 0;
	base.vertex_input_state.pVertexAttributeDescriptions = NULL;
	base.vertex_input_state.vertexBindingDescriptionCount = 0;
	base.vertex_input_state.pVertexBindingDescriptions = NULL;

	base.shader_stages[0].module = postprocess_vert_module;
	if (r_ssao.value > 0 && !vulkan_globals.ssao_broken)
	{
		pipeline_create_infos_t ssao;
		R_CreateComputePipeline (
			&ssao_prepare_pipeline, vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? ssao_prepare_comp_module : ssao_prepare_msaa_comp_module, 0, NULL,
			"ssao_prepare", false);
		const VkSpecializationMapEntry quality_entry = {.constantID = 0, .offset = 0, .size = sizeof (uint32_t)};
		for (uint32_t quality = 1; quality <= countof (ssao_evaluate_pipelines); ++quality)
		{
			const VkSpecializationInfo specialization = {.mapEntryCount = 1, .pMapEntries = &quality_entry, .dataSize = sizeof (quality), .pData = &quality};
			R_CreateComputePipeline (
				&ssao_evaluate_pipelines[quality - 1], vulkan_globals.shader_float16 ? ssao_evaluate_fp16_comp_module : ssao_evaluate_comp_module, 0,
				&specialization, "ssao_evaluate", false);
		}
		R_CreateComputePipeline (
			&ssao_mip_pipeline,
			vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? (vulkan_globals.shader_float16 ? ssao_mip_fp16_comp_module : ssao_mip_comp_module)
																 : (vulkan_globals.shader_float16 ? ssao_mip_msaa_fp16_comp_module : ssao_mip_msaa_comp_module),
			VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT_EXT | VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT_EXT, NULL,
			"ssao_mip", false);
		R_CreateComputePipeline (
			&ssao_filter_pipeline, vulkan_globals.shader_float16 ? ssao_filter_fp16_comp_module : ssao_filter_comp_module, 0, NULL, "ssao_filter", false);
		vulkan_globals.ssao_broken = !ssao_prepare_pipeline.handle || !ssao_mip_pipeline.handle || !ssao_filter_pipeline.handle;
		for (int i = 0; i < countof (ssao_evaluate_pipelines); ++i)
			vulkan_globals.ssao_broken |= !ssao_evaluate_pipelines[i].handle;
		if (vulkan_globals.ssao_broken)
		{
			Cvar_SetValueQuick (&r_ssao, 0);
			Con_Warning ("Disabling SSAO due to pipeline creation failure\n");
		}
		R_CopyPipelineCreateInfos (&ssao, &base);
		ssao.depth_stencil_state.depthTestEnable = VK_FALSE;
		ssao.depth_stencil_state.depthWriteEnable = VK_FALSE;
		ssao.blend_attachment_states[0].blendEnable = VK_TRUE;
		ssao.blend_attachment_states[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		ssao.blend_attachment_states[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		ssao.blend_attachment_states[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
		ssao.shader_stages[1].module = vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT ? ssao_composite_frag_module : ssao_composite_msaa_frag_module;
		for (int variant = 0; !vulkan_globals.ssao_broken && variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			R_SetPipelineRenderPassVariant (&ssao, SUBPASS_ENTITY_SSAO, variant);
			R_CreateGraphicsPipeline (&ssao_pipelines[variant], &ssao, ssao_layout, "ssao");
		}
	}

	if (vid.render_width != vid.width || vid.render_height != vid.height)
	{
		pipeline_create_infos_t upscale;
		R_CopyPipelineCreateInfos (&upscale, &base);
		upscale.multisample_state.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		upscale.depth_stencil_state.depthTestEnable = VK_FALSE;
		upscale.depth_stencil_state.depthWriteEnable = VK_FALSE;
		upscale.blend_attachment_states[0].blendEnable = VK_FALSE;
		upscale.shader_stages[1].module = scene_upscale_frag_module;
		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			R_SetPipelineRenderPassVariant (&upscale, SUBPASS_UI, variant);
			R_CreateGraphicsPipeline (
				&graphics_pipelines[PIPELINE_SCENE_UPSCALE][SUBPASS_UI][variant], &upscale, vulkan_globals.basic_pipeline_layout, "scene_upscale");
		}
	}

	pipeline_create_infos_t infos;
	R_CopyPipelineCreateInfos (&infos, &base);
	infos.multisample_state.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	infos.depth_stencil_state.depthTestEnable = VK_TRUE;
	infos.depth_stencil_state.depthWriteEnable = VK_TRUE;
	infos.shader_stages[1].module = postprocess_frag_module;
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_POST_PROCESS, MAIN_RENDER_PASS_STANDARD);
	R_CreateGraphicsPipeline (&vulkan_globals.postprocess_pipeline, &infos, vulkan_globals.postprocess_pipeline.layout, "postprocess");

	R_CopyPipelineCreateInfos (&infos, &base);
	infos.blend_attachment_states[0].blendEnable = VK_TRUE;
	infos.blend_attachment_states[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	infos.blend_attachment_states[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	infos.blend_attachment_states[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	infos.blend_attachment_states[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	infos.shader_stages[1].module = (vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? wboit_resolve_frag_module : wboit_resolve_msaa_frag_module;
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_OIT_RESOLVE, MAIN_RENDER_PASS_OIT);
	R_CreateGraphicsPipeline (&vulkan_globals.wboit_resolve_pipeline, &infos, vulkan_globals.wboit_resolve_pipeline.layout, "wboit_resolve");

	R_CopyPipelineCreateInfos (&infos, &base);
	infos.blend_attachment_states[0].blendEnable = VK_TRUE;
	infos.blend_attachment_states[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	infos.blend_attachment_states[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	infos.blend_attachment_states[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	infos.blend_attachment_states[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	infos.shader_stages[1].module = (vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT) ? mboit_resolve_frag_module : mboit_resolve_msaa_frag_module;
	R_SetPipelineRenderPassVariant (&infos, SUBPASS_OIT_RESOLVE, MAIN_RENDER_PASS_MBOIT);
	R_CreateGraphicsPipeline (&vulkan_globals.mboit_resolve_pipeline, &infos, vulkan_globals.mboit_resolve_pipeline.layout, "mboit_resolve");
}

/*
===============
R_CreateScreenEffectsPipelines
===============
*/
static void R_CreateScreenEffectsPipelines ()
{
	const qboolean ten_bit = vulkan_globals.color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;

	R_CreateComputePipeline (
		&vulkan_globals.screen_effects_pipeline, ten_bit ? screen_effects_10bit_comp_module : screen_effects_8bit_comp_module, 0, NULL, "screen_effects", true);
}

/*
===============
R_CreateUpdateLightmapPipelines
===============
*/
static void R_CreateUpdateLightmapPipelines ()
{
	const qboolean ten_bit = vulkan_globals.color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;

	VkSpecializationMapEntry specialization_entry;
	specialization_entry.constantID = 0;
	specialization_entry.offset = 0;
	specialization_entry.size = 4;
	uint32_t			 specialization_data = ten_bit; // 10-bit lightmap
	VkSpecializationInfo specialization_info;
	specialization_info.mapEntryCount = 1;
	specialization_info.pMapEntries = &specialization_entry;
	specialization_info.dataSize = 4;
	specialization_info.pData = &specialization_data;

	R_CreateComputePipeline (
		&vulkan_globals.update_lightmap_pipeline, ten_bit ? update_lightmap_10bit_comp_module : update_lightmap_8bit_comp_module, 0, &specialization_info,
		"update_lightmap", true);

	if (vulkan_globals.ray_query)
		R_CreateComputePipeline (
			&vulkan_globals.update_lightmap_rt_pipeline, ten_bit ? update_lightmap_10bit_rt_comp_module : update_lightmap_8bit_rt_comp_module, 0,
			&specialization_info, "update_lightmap_rt", true);
}

/*
===============
R_CreateIndirectComputePipelines
===============
*/
static void R_CreateIndirectComputePipelines ()
{
	R_CreateComputePipeline (&vulkan_globals.indirect_draw_pipeline, indirect_comp_module, 0, NULL, "indirect_draw", true);
	R_CreateComputePipeline (&vulkan_globals.indirect_clear_pipeline, indirect_clear_comp_module, 0, NULL, "indirect_clear", true);
}

/*
===============
R_CreateShaderModules
===============
*/
static void R_CreateShaderModules ()
{
	CREATE_SHADER_MODULE (basic_vert);
	CREATE_SHADER_MODULE (basic_frag);
	CREATE_SHADER_MODULE (fte_particles_frag);
	CREATE_SHADER_MODULE (fte_particles_msaa_frag);
	CREATE_SHADER_MODULE (basic_oit_frag);
	CREATE_SHADER_MODULE (basic_mboit_moment_frag);
	CREATE_SHADER_MODULE (basic_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (basic_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (basic_alphatest_frag);
	CREATE_SHADER_MODULE (basic_notex_frag);
	CREATE_SHADER_MODULE (draw_pic_frag);
	CREATE_SHADER_MODULE (draw_pic_alphatest_frag);
	CREATE_SHADER_MODULE (draw_pic_xbr_frag);
	CREATE_SHADER_MODULE (draw_pic_xbr_alphatest_frag);
	CREATE_SHADER_MODULE (draw_pic_xbr_vert);
	CREATE_SHADER_MODULE (world_vert);
	CREATE_SHADER_MODULE_COND (merged_vert, vulkan_globals.merged_draws);
	CREATE_SHADER_MODULE_COND (merged_frag, vulkan_globals.merged_draws);
	CREATE_SHADER_MODULE (world_frag);
	CREATE_SHADER_MODULE (world_oit_frag);
	CREATE_SHADER_MODULE (world_mboit_moment_frag);
	CREATE_SHADER_MODULE (world_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (world_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (alias_vert);
	CREATE_SHADER_MODULE (alias_frag);
	CREATE_SHADER_MODULE (alias_alphatest_frag);
	CREATE_SHADER_MODULE (alias_oit_frag);
	CREATE_SHADER_MODULE (alias_alphatest_oit_frag);
	CREATE_SHADER_MODULE (alias_mboit_moment_frag);
	CREATE_SHADER_MODULE (alias_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (alias_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (alias_alphatest_mboit_moment_frag);
	CREATE_SHADER_MODULE (alias_alphatest_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (alias_alphatest_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (md5_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (md5_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (md5_alphatest_mboit_composite_frag);
	CREATE_SHADER_MODULE_COND (md5_alphatest_mboit_composite_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (md5_vert);
	CREATE_SHADER_MODULE (md5_8_vert);
	CREATE_SHADER_MODULE (md5_debug_vert);
	CREATE_SHADER_MODULE (sky_layer_vert);
	CREATE_SHADER_MODULE (sky_layer_frag);
	CREATE_SHADER_MODULE (sky_box_frag);
	CREATE_SHADER_MODULE (sky_cube_vert);
	CREATE_SHADER_MODULE (sky_cube_frag);
	CREATE_SHADER_MODULE (postprocess_vert);
	CREATE_SHADER_MODULE (postprocess_frag);
	CREATE_SHADER_MODULE (scene_upscale_frag);
#ifdef _DEBUG
	if (r_ssao.value > 0)
	{
		if (vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT)
			ssao_composite_frag_module = R_CreateShaderModule (ssao_composite_debug_frag_spv, ssao_composite_debug_frag_spv_size, "ssao_composite_debug_frag");
		else
			ssao_composite_msaa_frag_module =
				R_CreateShaderModule (ssao_composite_msaa_debug_frag_spv, ssao_composite_msaa_debug_frag_spv_size, "ssao_composite_msaa_debug_frag");
	}
#else
	CREATE_SHADER_MODULE_COND (ssao_composite_frag, r_ssao.value > 0 && vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE_COND (ssao_composite_msaa_frag, r_ssao.value > 0 && vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
#endif
	CREATE_SHADER_MODULE_COND (ssao_prepare_comp, r_ssao.value > 0 && vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE_COND (ssao_prepare_msaa_comp, r_ssao.value > 0 && vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE_COND (ssao_evaluate_comp, r_ssao.value > 0 && !vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_evaluate_fp16_comp, r_ssao.value > 0 && vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_mip_comp, r_ssao.value > 0 && vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT && !vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_mip_fp16_comp, r_ssao.value > 0 && vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT && vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_mip_msaa_comp, r_ssao.value > 0 && vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT && !vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (
		ssao_mip_msaa_fp16_comp, r_ssao.value > 0 && vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT && vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_filter_comp, r_ssao.value > 0 && !vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE_COND (ssao_filter_fp16_comp, r_ssao.value > 0 && vulkan_globals.shader_float16);
	CREATE_SHADER_MODULE (wboit_resolve_frag);
	CREATE_SHADER_MODULE_COND (wboit_resolve_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (mboit_resolve_frag);
	CREATE_SHADER_MODULE_COND (mboit_resolve_msaa_frag, vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT);
	CREATE_SHADER_MODULE (screen_effects_8bit_comp);
	CREATE_SHADER_MODULE (screen_effects_10bit_comp);
	CREATE_SHADER_MODULE (cs_tex_warp_comp);
	CREATE_SHADER_MODULE (indirect_comp);
	CREATE_SHADER_MODULE (indirect_clear_comp);
	CREATE_SHADER_MODULE (showtris_vert);
	CREATE_SHADER_MODULE (showtris_frag);
	CREATE_SHADER_MODULE (update_lightmap_8bit_comp);
	CREATE_SHADER_MODULE (update_lightmap_10bit_comp);
	CREATE_SHADER_MODULE_COND (update_lightmap_8bit_rt_comp, vulkan_globals.ray_query);
	CREATE_SHADER_MODULE_COND (update_lightmap_10bit_rt_comp, vulkan_globals.ray_query);
#ifdef _DEBUG
	CREATE_SHADER_MODULE_COND (ray_debug_comp, vulkan_globals.ray_query);
#endif
	CREATE_SHADER_MODULE_COND (mesh_interpolate_comp, vulkan_globals.ray_query);
	CREATE_SHADER_MODULE_COND (skinning_comp, vulkan_globals.ray_query);
	CREATE_SHADER_MODULE_COND (skinning_8_comp, vulkan_globals.ray_query);
}

/*
===============
R_DestroyShaderModules
===============
*/
static void R_DestroyShaderModules ()
{
	DESTROY_SHADER_MODULE (basic_vert);
	DESTROY_SHADER_MODULE (basic_frag);
	DESTROY_SHADER_MODULE (fte_particles_frag);
	DESTROY_SHADER_MODULE (fte_particles_msaa_frag);
	DESTROY_SHADER_MODULE (basic_oit_frag);
	DESTROY_SHADER_MODULE (basic_mboit_moment_frag);
	DESTROY_SHADER_MODULE (basic_mboit_composite_frag);
	DESTROY_SHADER_MODULE (basic_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (basic_alphatest_frag);
	DESTROY_SHADER_MODULE (basic_notex_frag);
	DESTROY_SHADER_MODULE (draw_pic_frag);
	DESTROY_SHADER_MODULE (draw_pic_alphatest_frag);
	DESTROY_SHADER_MODULE (draw_pic_xbr_frag);
	DESTROY_SHADER_MODULE (draw_pic_xbr_alphatest_frag);
	DESTROY_SHADER_MODULE (draw_pic_xbr_vert);
	DESTROY_SHADER_MODULE (world_vert);
	DESTROY_SHADER_MODULE (merged_vert);
	DESTROY_SHADER_MODULE (merged_frag);
	DESTROY_SHADER_MODULE (world_frag);
	DESTROY_SHADER_MODULE (world_oit_frag);
	DESTROY_SHADER_MODULE (world_mboit_moment_frag);
	DESTROY_SHADER_MODULE (world_mboit_composite_frag);
	DESTROY_SHADER_MODULE (world_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (alias_vert);
	DESTROY_SHADER_MODULE (alias_frag);
	DESTROY_SHADER_MODULE (alias_alphatest_frag);
	DESTROY_SHADER_MODULE (alias_oit_frag);
	DESTROY_SHADER_MODULE (alias_alphatest_oit_frag);
	DESTROY_SHADER_MODULE (alias_mboit_moment_frag);
	DESTROY_SHADER_MODULE (alias_mboit_composite_frag);
	DESTROY_SHADER_MODULE (alias_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (alias_alphatest_mboit_moment_frag);
	DESTROY_SHADER_MODULE (alias_alphatest_mboit_composite_frag);
	DESTROY_SHADER_MODULE (alias_alphatest_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (md5_mboit_composite_frag);
	DESTROY_SHADER_MODULE (md5_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (md5_alphatest_mboit_composite_frag);
	DESTROY_SHADER_MODULE (md5_alphatest_mboit_composite_msaa_frag);
	DESTROY_SHADER_MODULE (md5_vert);
	DESTROY_SHADER_MODULE (md5_8_vert);
	DESTROY_SHADER_MODULE (md5_debug_vert);
	DESTROY_SHADER_MODULE (sky_layer_vert);
	DESTROY_SHADER_MODULE (sky_layer_frag);
	DESTROY_SHADER_MODULE (sky_box_frag);
	DESTROY_SHADER_MODULE (sky_cube_vert);
	DESTROY_SHADER_MODULE (sky_cube_frag);
	DESTROY_SHADER_MODULE (postprocess_vert);
	DESTROY_SHADER_MODULE (postprocess_frag);
	DESTROY_SHADER_MODULE (scene_upscale_frag);
	DESTROY_SHADER_MODULE (ssao_composite_frag);
	DESTROY_SHADER_MODULE (ssao_composite_msaa_frag);
	DESTROY_SHADER_MODULE (ssao_prepare_comp);
	DESTROY_SHADER_MODULE (ssao_prepare_msaa_comp);
	DESTROY_SHADER_MODULE (ssao_evaluate_comp);
	DESTROY_SHADER_MODULE (ssao_evaluate_fp16_comp);
	DESTROY_SHADER_MODULE (ssao_mip_comp);
	DESTROY_SHADER_MODULE (ssao_mip_fp16_comp);
	DESTROY_SHADER_MODULE (ssao_mip_msaa_comp);
	DESTROY_SHADER_MODULE (ssao_mip_msaa_fp16_comp);
	DESTROY_SHADER_MODULE (ssao_filter_comp);
	DESTROY_SHADER_MODULE (ssao_filter_fp16_comp);
	DESTROY_SHADER_MODULE (wboit_resolve_frag);
	DESTROY_SHADER_MODULE (wboit_resolve_msaa_frag);
	DESTROY_SHADER_MODULE (mboit_resolve_frag);
	DESTROY_SHADER_MODULE (mboit_resolve_msaa_frag);
	DESTROY_SHADER_MODULE (screen_effects_8bit_comp);
	DESTROY_SHADER_MODULE (screen_effects_10bit_comp);
	DESTROY_SHADER_MODULE (cs_tex_warp_comp);
	DESTROY_SHADER_MODULE (indirect_comp);
	DESTROY_SHADER_MODULE (indirect_clear_comp);
	DESTROY_SHADER_MODULE (showtris_vert);
	DESTROY_SHADER_MODULE (showtris_frag);
	DESTROY_SHADER_MODULE (update_lightmap_8bit_comp);
	DESTROY_SHADER_MODULE (update_lightmap_8bit_rt_comp);
	DESTROY_SHADER_MODULE (update_lightmap_10bit_comp);
	DESTROY_SHADER_MODULE (update_lightmap_10bit_rt_comp);
	DESTROY_SHADER_MODULE (ray_debug_comp);
	DESTROY_SHADER_MODULE (mesh_interpolate_comp);
	DESTROY_SHADER_MODULE (skinning_comp);
	DESTROY_SHADER_MODULE (skinning_8_comp);
}

/*
===============
R_CreatePipelines
===============
*/
void R_CreatePipelines ()
{
	Sys_Printf ("Creating pipelines\n");

	R_CreateShaderModules ();
	R_InitVertexAttributes ();

	R_CreateBasicPipelines ();
	R_CreateWarpPipelines ();
	R_CreateParticlesPipelines ();
	R_CreateFTEParticlesPipelines ();
	R_CreateSpritesPipelines ();
	R_CreateSkyPipelines ();
	R_CreateShowTrisPipelines ();
	R_CreateWorldPipelines ();
	R_CreateAliasPipelines ();
	R_CreateMD5Pipelines ();
	R_CreatePostprocessPipelines ();
	R_CreateScreenEffectsPipelines ();
	R_CreateUpdateLightmapPipelines ();
	R_CreateIndirectComputePipelines ();
	R_CreateRayDebugPipelines ();
	R_CreateAnimComputePipelines ();

	R_DestroyShaderModules ();
}

/*
===============
R_DestroyPipelines
===============
*/
void R_DestroyPipelines (void)
{
	vkDestroyPipeline (vulkan_globals.device, ssao_mip_pipeline.handle, NULL);
	ssao_mip_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, ssao_prepare_pipeline.handle, NULL);
	for (int i = 0; i < countof (ssao_evaluate_pipelines); ++i)
	{
		vkDestroyPipeline (vulkan_globals.device, ssao_evaluate_pipelines[i].handle, NULL);
		ssao_evaluate_pipelines[i].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, ssao_filter_pipeline.handle, NULL);
	ssao_prepare_pipeline.handle = ssao_filter_pipeline.handle = VK_NULL_HANDLE;
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		vkDestroyPipeline (vulkan_globals.device, ssao_pipelines[variant].handle, NULL);
		ssao_pipelines[variant].handle = VK_NULL_HANDLE;
	}
	while (pipeline_instances)
	{
		pipeline_instance_t *instance = pipeline_instances;
		pipeline_instances = instance->allocation_next;
		vkDestroyPipeline (vulkan_globals.device, instance->handle, NULL);
		Mem_Free (instance);
	}
	int i;
	for (int pipeline = 0; pipeline < GRAPHICS_PIPELINE_COUNT; ++pipeline)
		for (int stage = 0; stage < SUBPASS_COUNT; ++stage)
			for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
			{
				vulkan_pipeline_t *instance = &graphics_pipelines[pipeline][stage][variant];
				vkDestroyPipeline (vulkan_globals.device, instance->handle, NULL);
				instance->handle = VK_NULL_HANDLE;
			}
	for (i = 0; i < WORLD_PIPELINE_COUNT; ++i)
	{
		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.world_pipelines[variant][i].handle, NULL);
			vulkan_globals.world_pipelines[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.merged_pipelines[variant][i].handle, NULL);
			vulkan_globals.merged_pipelines[variant][i].handle = VK_NULL_HANDLE;
		}
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.world_wboit_pipelines[i].handle, NULL);
		vulkan_globals.world_wboit_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.world_mboit_moment_pipelines[i].handle, NULL);
		vulkan_globals.world_mboit_moment_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.world_mboit_composite_pipelines[i].handle, NULL);
		vulkan_globals.world_mboit_composite_pipelines[i].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.raster_tex_warp_pipeline.handle, NULL);
	vulkan_globals.raster_tex_warp_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.particle_pipeline.handle, NULL);
	vulkan_globals.particle_pipeline.handle = VK_NULL_HANDLE;
	if (vulkan_globals.particle_oit_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.particle_oit_pipeline.handle, NULL);
		vulkan_globals.particle_oit_pipeline.handle = VK_NULL_HANDLE;
	}
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.particle_post_oit_pipeline[variant].handle, NULL);
		vulkan_globals.particle_post_oit_pipeline[variant].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.particle_mboit_moment_pipeline.handle, NULL);
	vulkan_globals.particle_mboit_moment_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.particle_mboit_composite_pipeline.handle, NULL);
	vulkan_globals.particle_mboit_composite_pipeline.handle = VK_NULL_HANDLE;
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		for (i = 0; i < (vulkan_globals.non_solid_fill ? 16 : 8); ++i)
		{
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.fte_particle_pipelines[variant][i].handle, NULL);
			vulkan_globals.fte_particle_pipelines[variant][i].handle = VK_NULL_HANDLE;
		}
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sprite_pipeline[variant].handle, NULL);
		vulkan_globals.sprite_pipeline[variant].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sprite_oit_pipeline.handle, NULL);
	vulkan_globals.sprite_oit_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sprite_mboit_moment_pipeline.handle, NULL);
	vulkan_globals.sprite_mboit_moment_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sprite_mboit_composite_pipeline.handle, NULL);
	vulkan_globals.sprite_mboit_composite_pipeline.handle = VK_NULL_HANDLE;

	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		for (i = 0; i < 2; ++i)
		{
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sky_stencil_pipeline[variant][i].handle, NULL);
			vulkan_globals.sky_stencil_pipeline[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sky_color_pipeline[variant][i].handle, NULL);
			vulkan_globals.sky_color_pipeline[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sky_cube_pipeline[variant][i].handle, NULL);
			vulkan_globals.sky_cube_pipeline[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sky_layer_pipeline[variant][i].handle, NULL);
			vulkan_globals.sky_layer_pipeline[variant][i].handle = VK_NULL_HANDLE;
		}
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.sky_box_pipeline[variant].handle, NULL);
		vulkan_globals.sky_box_pipeline[variant].handle = VK_NULL_HANDLE;
	}
	for (i = 0; i < MODEL_PIPELINE_COUNT; ++i)
	{
		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.alias_pipelines[variant][i].handle, NULL);
			vulkan_globals.alias_pipelines[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_pipelines[variant][i].handle, NULL);
			vulkan_globals.md5_pipelines[variant][i].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_8_pipelines[variant][i].handle, NULL);
			vulkan_globals.md5_8_pipelines[variant][i].handle = VK_NULL_HANDLE;
		}
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.alias_wboit_pipelines[i].handle, NULL);
		vulkan_globals.alias_wboit_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.alias_mboit_moment_pipelines[i].handle, NULL);
		vulkan_globals.alias_mboit_moment_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.alias_mboit_composite_pipelines[i].handle, NULL);
		vulkan_globals.alias_mboit_composite_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_wboit_pipelines[i].handle, NULL);
		vulkan_globals.md5_wboit_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_mboit_moment_pipelines[i].handle, NULL);
		vulkan_globals.md5_mboit_moment_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_mboit_composite_pipelines[i].handle, NULL);
		vulkan_globals.md5_mboit_composite_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_8_wboit_pipelines[i].handle, NULL);
		vulkan_globals.md5_8_wboit_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_8_mboit_moment_pipelines[i].handle, NULL);
		vulkan_globals.md5_8_mboit_moment_pipelines[i].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_8_mboit_composite_pipelines[i].handle, NULL);
		vulkan_globals.md5_8_mboit_composite_pipelines[i].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.postprocess_pipeline.handle, NULL);
	vulkan_globals.postprocess_pipeline.handle = VK_NULL_HANDLE;
	if (vulkan_globals.wboit_resolve_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.wboit_resolve_pipeline.handle, NULL);
		vulkan_globals.wboit_resolve_pipeline.handle = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_resolve_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.mboit_resolve_pipeline.handle, NULL);
		vulkan_globals.mboit_resolve_pipeline.handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.screen_effects_pipeline.handle, NULL);
	vulkan_globals.screen_effects_pipeline.handle = VK_NULL_HANDLE;

	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.cs_tex_warp_pipeline.handle, NULL);
	vulkan_globals.cs_tex_warp_pipeline.handle = VK_NULL_HANDLE;
	if (vulkan_globals.showtris_pipeline[MAIN_RENDER_PASS_STANDARD].handle != VK_NULL_HANDLE)
	{
		for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		{
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.showtris_pipeline[variant].handle, NULL);
			vulkan_globals.showtris_pipeline[variant].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.showtris_indirect_pipeline[variant].handle, NULL);
			vulkan_globals.showtris_indirect_pipeline[variant].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.showtris_depth_test_pipeline[variant].handle, NULL);
			vulkan_globals.showtris_depth_test_pipeline[variant].handle = VK_NULL_HANDLE;
			vkDestroyPipeline (vulkan_globals.device, vulkan_globals.showtris_indirect_depth_test_pipeline[variant].handle, NULL);
			vulkan_globals.showtris_indirect_depth_test_pipeline[variant].handle = VK_NULL_HANDLE;
		}
	}
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.debug_lines_pipeline[variant].handle, NULL);
		vulkan_globals.debug_lines_pipeline[variant].handle = VK_NULL_HANDLE;
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.md5_debug_pipeline[variant].handle, NULL);
		vulkan_globals.md5_debug_pipeline[variant].handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.update_lightmap_pipeline.handle, NULL);
	vulkan_globals.update_lightmap_pipeline.handle = VK_NULL_HANDLE;
	if (vulkan_globals.update_lightmap_rt_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.update_lightmap_rt_pipeline.handle, NULL);
		vulkan_globals.update_lightmap_rt_pipeline.handle = VK_NULL_HANDLE;
	}
	if (vulkan_globals.ray_debug_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.ray_debug_pipeline.handle, NULL);
		vulkan_globals.ray_debug_pipeline.handle = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mesh_interpolate_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.mesh_interpolate_pipeline.handle, NULL);
		vulkan_globals.mesh_interpolate_pipeline.handle = VK_NULL_HANDLE;
	}
	if (vulkan_globals.skinning_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.skinning_pipeline.handle, NULL);
		vulkan_globals.skinning_pipeline.handle = VK_NULL_HANDLE;
	}
	if (vulkan_globals.skinning_8_pipeline.handle != VK_NULL_HANDLE)
	{
		vkDestroyPipeline (vulkan_globals.device, vulkan_globals.skinning_8_pipeline.handle, NULL);
		vulkan_globals.skinning_8_pipeline.handle = VK_NULL_HANDLE;
	}
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.indirect_draw_pipeline.handle, NULL);
	vulkan_globals.indirect_draw_pipeline.handle = VK_NULL_HANDLE;
	vkDestroyPipeline (vulkan_globals.device, vulkan_globals.indirect_clear_pipeline.handle, NULL);
	vulkan_globals.indirect_clear_pipeline.handle = VK_NULL_HANDLE;
}
