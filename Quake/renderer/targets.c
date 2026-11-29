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
#include "targets.h"

static VkImage		   depth_buffer;
static vulkan_memory_t depth_buffer_memory;
static VkImageView	   depth_buffer_view;
static vulkan_memory_t color_buffers_memory[NUM_COLOR_BUFFERS];
static VkImageView	   color_buffers_view[NUM_COLOR_BUFFERS];
static vulkan_memory_t oit_accum_buffer_memory;
static vulkan_memory_t oit_reveal_buffer_memory;
static VkImageView	   oit_accum_buffer_view;
static VkImageView	   oit_reveal_buffer_view;
static vulkan_memory_t mboit_b0_buffer_memory;
static vulkan_memory_t mboit_moments0_buffer_memory;
static vulkan_memory_t mboit_color_buffer_memory;
static VkImageView	   mboit_b0_buffer_view;
static VkImageView	   mboit_moments0_buffer_view;
static VkImageView	   mboit_color_buffer_view;
static VkImage		   msaa_color_buffer;
static vulkan_memory_t msaa_color_buffer_memory;
static VkImageView	   msaa_color_buffer_view;
static VkImage		   ui_color_buffer;
static VkImageView	   ui_color_buffer_view;
static vulkan_memory_t ui_color_buffer_memory;

static void GL_CreateOITBuffers (void);

/*
===============
GL_CreateDepthBuffer
===============
*/
static void GL_CreateDepthBuffer (void)
{
	Sys_Printf ("Creating depth buffer\n");

	if (depth_buffer != VK_NULL_HANDLE)
		return;

	VkResult err;

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.pNext = NULL;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = vulkan_globals.depth_format;
	image_create_info.extent.width = vid.render_width;
	image_create_info.extent.height = vid.render_height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = vulkan_globals.sample_count;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
	if (r_ssao.value > 0)
		image_create_info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;

	assert (depth_buffer == VK_NULL_HANDLE);
	err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &depth_buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImage failed with code %i", (int)err);

	GL_SetObjectName ((uint64_t)depth_buffer, VK_OBJECT_TYPE_IMAGE, "Depth Buffer");

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, depth_buffer, &memory_requirements);

	ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
	dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
	dedicated_allocation_info.image = depth_buffer;

	ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
	memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory_allocate_info.allocationSize = memory_requirements.size;
	memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	if (vulkan_globals.dedicated_allocation)
		memory_allocate_info.pNext = &dedicated_allocation_info;

	assert (depth_buffer_memory.handle == VK_NULL_HANDLE);
	R_AllocateVulkanMemory (&depth_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
	GL_SetObjectName ((uint64_t)depth_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "Depth Buffer");

	err = vkBindImageMemory (vulkan_globals.device, depth_buffer, depth_buffer_memory.handle, 0);
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindImageMemory failed with code %i", (int)err);

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.format = vulkan_globals.depth_format;
	image_view_create_info.image = depth_buffer;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = 1;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = 1;
	image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.flags = 0;

	assert (depth_buffer_view == VK_NULL_HANDLE);
	err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &depth_buffer_view);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImageView failed with code %i", (int)err);

	GL_SetObjectName ((uint64_t)depth_buffer_view, VK_OBJECT_TYPE_IMAGE_VIEW, "Depth Buffer View");
	vulkan_globals.particle_depth_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.input_attachment_set_layout);
	const VkDescriptorImageInfo depth_info = {VK_NULL_HANDLE, depth_buffer_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet	depth_write = {
		 .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		 .dstSet = vulkan_globals.particle_depth_descriptor_set,
		 .dstBinding = 0,
		 .descriptorCount = 1,
		 .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,
		 .pImageInfo = &depth_info,
	 };
	vkUpdateDescriptorSets (vulkan_globals.device, 1, &depth_write, 0, NULL);
}

/*
===============
GL_CreateUIColorBuffer
===============
*/
static void GL_CreateUIColorBuffer (void)
{
	VkResult err;

	Sys_Printf ("Creating native UI color buffer\n");

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.pNext = NULL;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = vulkan_globals.color_format;
	image_create_info.extent.width = vid.width;
	image_create_info.extent.height = vid.height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

	assert (ui_color_buffer == VK_NULL_HANDLE);
	err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &ui_color_buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImage failed with code %i", (int)err);

	GL_SetObjectName ((uint64_t)ui_color_buffer, VK_OBJECT_TYPE_IMAGE, "UI Color Buffer");

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, ui_color_buffer, &memory_requirements);

	ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
	dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
	dedicated_allocation_info.image = ui_color_buffer;

	ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
	memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory_allocate_info.allocationSize = memory_requirements.size;
	memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	if (vulkan_globals.dedicated_allocation)
		memory_allocate_info.pNext = &dedicated_allocation_info;

	assert (ui_color_buffer_memory.handle == VK_NULL_HANDLE);
	R_AllocateVulkanMemory (&ui_color_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
	GL_SetObjectName ((uint64_t)ui_color_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "UI Color Buffer");

	err = vkBindImageMemory (vulkan_globals.device, ui_color_buffer, ui_color_buffer_memory.handle, 0);
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindImageMemory failed with code %i", (int)err);

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.format = vulkan_globals.color_format;
	image_view_create_info.image = ui_color_buffer;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = 1;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = 1;
	image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.flags = 0;

	assert (ui_color_buffer_view == VK_NULL_HANDLE);
	err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &ui_color_buffer_view);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImageView failed with code %i", (int)err);

	GL_SetObjectName ((uint64_t)ui_color_buffer_view, VK_OBJECT_TYPE_IMAGE_VIEW, "UI Color Buffer View");
}

static void GL_CreateColorBuffer (VkPhysicalDevice physical_device)
{
	VkResult err;
	int		 i;

	Sys_Printf ("Creating color buffer\n");

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.pNext = NULL;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = vulkan_globals.color_format;
	image_create_info.extent.width = vid.render_width;
	image_create_info.extent.height = vid.render_height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage =
		VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;

	for (i = 0; i < NUM_COLOR_BUFFERS; ++i)
	{
		assert (vulkan_globals.color_buffers[i] == VK_NULL_HANDLE);
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &vulkan_globals.color_buffers[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImage failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)vulkan_globals.color_buffers[i], VK_OBJECT_TYPE_IMAGE, va ("Color Buffer %d", i));

		VkMemoryRequirements memory_requirements;
		vkGetImageMemoryRequirements (vulkan_globals.device, vulkan_globals.color_buffers[i], &memory_requirements);

		ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
		dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
		dedicated_allocation_info.image = vulkan_globals.color_buffers[i];

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = memory_requirements.size;
		memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

		if (vulkan_globals.dedicated_allocation)
			memory_allocate_info.pNext = &dedicated_allocation_info;

		assert (color_buffers_memory[i].handle == VK_NULL_HANDLE);
		R_AllocateVulkanMemory (&color_buffers_memory[i], &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
		GL_SetObjectName ((uint64_t)color_buffers_memory[i].handle, VK_OBJECT_TYPE_DEVICE_MEMORY, va ("Color Buffer %d", i));

		err = vkBindImageMemory (vulkan_globals.device, vulkan_globals.color_buffers[i], color_buffers_memory[i].handle, 0);
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindImageMemory failed with code %i", (int)err);

		ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
		image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		image_view_create_info.format = vulkan_globals.color_format;
		image_view_create_info.image = vulkan_globals.color_buffers[i];
		image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_view_create_info.subresourceRange.baseMipLevel = 0;
		image_view_create_info.subresourceRange.levelCount = 1;
		image_view_create_info.subresourceRange.baseArrayLayer = 0;
		image_view_create_info.subresourceRange.layerCount = 1;
		image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		image_view_create_info.flags = 0;

		assert (color_buffers_view[i] == VK_NULL_HANDLE);
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &color_buffers_view[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImageView failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)color_buffers_view[i], VK_OBJECT_TYPE_IMAGE_VIEW, va ("Color Buffer View %d", i));
	}

	vulkan_globals.sample_count = VK_SAMPLE_COUNT_1_BIT;
	vulkan_globals.supersampling = false;

	{
		const int fsaa = (int)vid_fsaa.value;

		VkImageFormatProperties image_format_properties;
		vkGetPhysicalDeviceImageFormatProperties (
			physical_device, vulkan_globals.color_format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, image_create_info.usage, 0, &image_format_properties);

		// Workaround: Intel advertises 16 samples but crashes when using it.
		if ((fsaa >= 16) && (image_format_properties.sampleCounts & VK_SAMPLE_COUNT_16_BIT) && (vulkan_globals.device_properties.vendorID != 0x8086))
			vulkan_globals.sample_count = VK_SAMPLE_COUNT_16_BIT;
		else if ((fsaa >= 8) && (image_format_properties.sampleCounts & VK_SAMPLE_COUNT_8_BIT))
			vulkan_globals.sample_count = VK_SAMPLE_COUNT_8_BIT;
		else if ((fsaa >= 4) && (image_format_properties.sampleCounts & VK_SAMPLE_COUNT_4_BIT))
			vulkan_globals.sample_count = VK_SAMPLE_COUNT_4_BIT;
		else if ((fsaa >= 2) && (image_format_properties.sampleCounts & VK_SAMPLE_COUNT_2_BIT))
			vulkan_globals.sample_count = VK_SAMPLE_COUNT_2_BIT;

		switch (vulkan_globals.sample_count)
		{
		case VK_SAMPLE_COUNT_2_BIT:
			Sys_Printf ("2 AA Samples\n");
			break;
		case VK_SAMPLE_COUNT_4_BIT:
			Sys_Printf ("4 AA Samples\n");
			break;
		case VK_SAMPLE_COUNT_8_BIT:
			Sys_Printf ("8 AA Samples\n");
			break;
		case VK_SAMPLE_COUNT_16_BIT:
			Sys_Printf ("16 AA Samples\n");
			break;
		default:
			break;
		}
	}

	if (vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT)
	{
		vulkan_globals.supersampling = (vulkan_globals.device_features.sampleRateShading && vid_fsaamode.value >= 1) ? true : false;

		if (vulkan_globals.supersampling)
			Sys_Printf ("Supersampling enabled\n");

		image_create_info.samples = vulkan_globals.sample_count;
		image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

		assert (msaa_color_buffer == VK_NULL_HANDLE);
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &msaa_color_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImage failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)msaa_color_buffer, VK_OBJECT_TYPE_IMAGE, "MSAA Color Buffer");

		VkMemoryRequirements memory_requirements;
		vkGetImageMemoryRequirements (vulkan_globals.device, msaa_color_buffer, &memory_requirements);

		ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
		dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
		dedicated_allocation_info.image = msaa_color_buffer;

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = memory_requirements.size;
		memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

		if (vulkan_globals.dedicated_allocation)
			memory_allocate_info.pNext = &dedicated_allocation_info;

		assert (msaa_color_buffer_memory.handle == VK_NULL_HANDLE);
		R_AllocateVulkanMemory (&msaa_color_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
		GL_SetObjectName ((uint64_t)msaa_color_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "MSAA Color Buffer");

		err = vkBindImageMemory (vulkan_globals.device, msaa_color_buffer, msaa_color_buffer_memory.handle, 0);
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindImageMemory failed with code %i", (int)err);

		ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
		image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		image_view_create_info.format = vulkan_globals.color_format;
		image_view_create_info.image = msaa_color_buffer;
		image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_view_create_info.subresourceRange.baseMipLevel = 0;
		image_view_create_info.subresourceRange.levelCount = 1;
		image_view_create_info.subresourceRange.baseArrayLayer = 0;
		image_view_create_info.subresourceRange.layerCount = 1;
		image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		image_view_create_info.flags = 0;

		assert (msaa_color_buffer_view == VK_NULL_HANDLE);
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &msaa_color_buffer_view);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImageView failed with code %i", (int)err);
	}
	else
		Sys_Printf ("AA disabled\n");

	if (R_UseOIT ())
		GL_CreateOITBuffers ();
}

static void GL_CreateOITImage (VkImage *image, vulkan_memory_t *memory, VkImageView *view, VkFormat format, const char *name)
{
	VkResult err;

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.extent.width = vid.render_width;
	image_create_info.extent.height = vid.render_height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = vulkan_globals.sample_count;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
	image_create_info.format = format;

	assert (*image == VK_NULL_HANDLE);
	err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, image);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImage failed with code %i", (int)err);
	GL_SetObjectName ((uint64_t)*image, VK_OBJECT_TYPE_IMAGE, name);

	{
		VkMemoryRequirements memory_requirements;
		vkGetImageMemoryRequirements (vulkan_globals.device, *image, &memory_requirements);

		ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
		dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
		dedicated_allocation_info.image = *image;

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = memory_requirements.size;
		memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

		if (vulkan_globals.dedicated_allocation)
			memory_allocate_info.pNext = &dedicated_allocation_info;

		assert (memory->handle == VK_NULL_HANDLE);
		R_AllocateVulkanMemory (memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
		GL_SetObjectName ((uint64_t)memory->handle, VK_OBJECT_TYPE_DEVICE_MEMORY, name);

		err = vkBindImageMemory (vulkan_globals.device, *image, memory->handle, 0);
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindImageMemory failed with code %i", (int)err);
	}

	{
		ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
		image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		image_view_create_info.format = format;
		image_view_create_info.image = *image;
		image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_view_create_info.subresourceRange.baseMipLevel = 0;
		image_view_create_info.subresourceRange.levelCount = 1;
		image_view_create_info.subresourceRange.baseArrayLayer = 0;
		image_view_create_info.subresourceRange.layerCount = 1;
		image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;

		assert (*view == VK_NULL_HANDLE);
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, view);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImageView failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)*view, VK_OBJECT_TYPE_IMAGE_VIEW, va ("%s View", name));
	}
}

/*
===============
GL_CreateOITBuffers
===============
*/
static void GL_CreateOITBuffers (void)
{
	VkResult err;

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.extent.width = vid.render_width;
	image_create_info.extent.height = vid.render_height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = vulkan_globals.sample_count;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

	if (R_UseWBOIT ())
	{
		image_create_info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
		assert (vulkan_globals.oit_accum_buffer == VK_NULL_HANDLE);
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &vulkan_globals.oit_accum_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImage failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)vulkan_globals.oit_accum_buffer, VK_OBJECT_TYPE_IMAGE, "OIT Accum Buffer");

		{
			VkMemoryRequirements memory_requirements;
			vkGetImageMemoryRequirements (vulkan_globals.device, vulkan_globals.oit_accum_buffer, &memory_requirements);

			ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
			dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
			dedicated_allocation_info.image = vulkan_globals.oit_accum_buffer;

			ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
			memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			memory_allocate_info.allocationSize = memory_requirements.size;
			memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

			if (vulkan_globals.dedicated_allocation)
				memory_allocate_info.pNext = &dedicated_allocation_info;

			assert (oit_accum_buffer_memory.handle == VK_NULL_HANDLE);
			R_AllocateVulkanMemory (&oit_accum_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
			GL_SetObjectName ((uint64_t)oit_accum_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "OIT Accum Buffer");

			err = vkBindImageMemory (vulkan_globals.device, vulkan_globals.oit_accum_buffer, oit_accum_buffer_memory.handle, 0);
			if (err != VK_SUCCESS)
				Sys_Error ("vkBindImageMemory failed with code %i", (int)err);
		}

		{
			ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
			image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			image_view_create_info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
			image_view_create_info.image = vulkan_globals.oit_accum_buffer;
			image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			image_view_create_info.subresourceRange.baseMipLevel = 0;
			image_view_create_info.subresourceRange.levelCount = 1;
			image_view_create_info.subresourceRange.baseArrayLayer = 0;
			image_view_create_info.subresourceRange.layerCount = 1;
			image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
			image_view_create_info.flags = 0;

			assert (oit_accum_buffer_view == VK_NULL_HANDLE);
			err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &oit_accum_buffer_view);
			if (err != VK_SUCCESS)
				Sys_Error ("vkCreateImageView failed with code %i", (int)err);

			GL_SetObjectName ((uint64_t)oit_accum_buffer_view, VK_OBJECT_TYPE_IMAGE_VIEW, "OIT Accum Buffer View");
		}

		image_create_info.format = VK_FORMAT_R8_UNORM;
		assert (vulkan_globals.oit_reveal_buffer == VK_NULL_HANDLE);
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &vulkan_globals.oit_reveal_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImage failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)vulkan_globals.oit_reveal_buffer, VK_OBJECT_TYPE_IMAGE, "OIT Reveal Buffer");

		{
			VkMemoryRequirements memory_requirements;
			vkGetImageMemoryRequirements (vulkan_globals.device, vulkan_globals.oit_reveal_buffer, &memory_requirements);

			ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
			dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
			dedicated_allocation_info.image = vulkan_globals.oit_reveal_buffer;

			ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
			memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			memory_allocate_info.allocationSize = memory_requirements.size;
			memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

			if (vulkan_globals.dedicated_allocation)
				memory_allocate_info.pNext = &dedicated_allocation_info;

			assert (oit_reveal_buffer_memory.handle == VK_NULL_HANDLE);
			R_AllocateVulkanMemory (&oit_reveal_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
			GL_SetObjectName ((uint64_t)oit_reveal_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "OIT Reveal Buffer");

			err = vkBindImageMemory (vulkan_globals.device, vulkan_globals.oit_reveal_buffer, oit_reveal_buffer_memory.handle, 0);
			if (err != VK_SUCCESS)
				Sys_Error ("vkBindImageMemory failed with code %i", (int)err);
		}

		{
			ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
			image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			image_view_create_info.format = VK_FORMAT_R8_UNORM;
			image_view_create_info.image = vulkan_globals.oit_reveal_buffer;
			image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			image_view_create_info.subresourceRange.baseMipLevel = 0;
			image_view_create_info.subresourceRange.levelCount = 1;
			image_view_create_info.subresourceRange.baseArrayLayer = 0;
			image_view_create_info.subresourceRange.layerCount = 1;
			image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
			image_view_create_info.flags = 0;

			assert (oit_reveal_buffer_view == VK_NULL_HANDLE);
			err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &oit_reveal_buffer_view);
			if (err != VK_SUCCESS)
				Sys_Error ("vkCreateImageView failed with code %i", (int)err);

			GL_SetObjectName ((uint64_t)oit_reveal_buffer_view, VK_OBJECT_TYPE_IMAGE_VIEW, "OIT Reveal Buffer View");
		}
	}

	if (R_UseMBOIT ())
	{
		GL_CreateOITImage (&vulkan_globals.mboit_b0_buffer, &mboit_b0_buffer_memory, &mboit_b0_buffer_view, VK_FORMAT_R32_SFLOAT, "MBOIT B0 Buffer");
		GL_CreateOITImage (
			&vulkan_globals.mboit_moments0_buffer, &mboit_moments0_buffer_memory, &mboit_moments0_buffer_view, VK_FORMAT_R32G32B32A32_SFLOAT,
			"MBOIT Moments 0 Buffer");
		GL_CreateOITImage (
			&vulkan_globals.mboit_color_buffer, &mboit_color_buffer_memory, &mboit_color_buffer_view, VK_FORMAT_R16G16B16A16_SFLOAT, "MBOIT Color Buffer");
	}
}

/*
===============
GL_DestroyOITBuffers
===============
*/
static void GL_DestroyOITBuffers (void)
{
	if (oit_accum_buffer_view != VK_NULL_HANDLE)
	{
		vkDestroyImageView (vulkan_globals.device, oit_accum_buffer_view, NULL);
		oit_accum_buffer_view = VK_NULL_HANDLE;
	}
	if (vulkan_globals.oit_accum_buffer != VK_NULL_HANDLE)
	{
		vkDestroyImage (vulkan_globals.device, vulkan_globals.oit_accum_buffer, NULL);
		vulkan_globals.oit_accum_buffer = VK_NULL_HANDLE;
	}
	if (oit_accum_buffer_memory.handle != VK_NULL_HANDLE)
		R_FreeVulkanMemory (&oit_accum_buffer_memory, &num_vulkan_misc_allocations);

	if (oit_reveal_buffer_view != VK_NULL_HANDLE)
	{
		vkDestroyImageView (vulkan_globals.device, oit_reveal_buffer_view, NULL);
		oit_reveal_buffer_view = VK_NULL_HANDLE;
	}
	if (vulkan_globals.oit_reveal_buffer != VK_NULL_HANDLE)
	{
		vkDestroyImage (vulkan_globals.device, vulkan_globals.oit_reveal_buffer, NULL);
		vulkan_globals.oit_reveal_buffer = VK_NULL_HANDLE;
	}
	if (oit_reveal_buffer_memory.handle != VK_NULL_HANDLE)
		R_FreeVulkanMemory (&oit_reveal_buffer_memory, &num_vulkan_misc_allocations);

	if (mboit_b0_buffer_view != VK_NULL_HANDLE)
	{
		vkDestroyImageView (vulkan_globals.device, mboit_b0_buffer_view, NULL);
		mboit_b0_buffer_view = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_b0_buffer != VK_NULL_HANDLE)
	{
		vkDestroyImage (vulkan_globals.device, vulkan_globals.mboit_b0_buffer, NULL);
		vulkan_globals.mboit_b0_buffer = VK_NULL_HANDLE;
	}
	if (mboit_b0_buffer_memory.handle != VK_NULL_HANDLE)
		R_FreeVulkanMemory (&mboit_b0_buffer_memory, &num_vulkan_misc_allocations);

	if (mboit_moments0_buffer_view != VK_NULL_HANDLE)
	{
		vkDestroyImageView (vulkan_globals.device, mboit_moments0_buffer_view, NULL);
		mboit_moments0_buffer_view = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_moments0_buffer != VK_NULL_HANDLE)
	{
		vkDestroyImage (vulkan_globals.device, vulkan_globals.mboit_moments0_buffer, NULL);
		vulkan_globals.mboit_moments0_buffer = VK_NULL_HANDLE;
	}
	if (mboit_moments0_buffer_memory.handle != VK_NULL_HANDLE)
		R_FreeVulkanMemory (&mboit_moments0_buffer_memory, &num_vulkan_misc_allocations);

	if (mboit_color_buffer_view != VK_NULL_HANDLE)
	{
		vkDestroyImageView (vulkan_globals.device, mboit_color_buffer_view, NULL);
		mboit_color_buffer_view = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_color_buffer != VK_NULL_HANDLE)
	{
		vkDestroyImage (vulkan_globals.device, vulkan_globals.mboit_color_buffer, NULL);
		vulkan_globals.mboit_color_buffer = VK_NULL_HANDLE;
	}
	if (mboit_color_buffer_memory.handle != VK_NULL_HANDLE)
		R_FreeVulkanMemory (&mboit_color_buffer_memory, &num_vulkan_misc_allocations);
}

void R_UpdateRenderTargetDescriptors (VkBuffer palette_octree_buffer, VkBufferView palette_buffer_view)
{
	GL_WaitForDeviceIdle ();

	if (vulkan_globals.scene_upscale_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.scene_upscale_descriptor_set, &vulkan_globals.single_texture_set_layout);
		vulkan_globals.scene_upscale_descriptor_set = VK_NULL_HANDLE;
	}
	if (ui_color_buffer)
	{
		vulkan_globals.scene_upscale_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.single_texture_set_layout);
		const VkDescriptorImageInfo scene_info = {vulkan_globals.gui_linear_sampler, color_buffers_view[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkWriteDescriptorSet	write = {
			 .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			 .dstSet = vulkan_globals.scene_upscale_descriptor_set,
			 .dstBinding = 0,
			 .descriptorCount = 1,
			 .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			 .pImageInfo = &scene_info};
		vkUpdateDescriptorSets (vulkan_globals.device, 1, &write, 0, NULL);
	}

	if (vulkan_globals.postprocess_descriptor_set != VK_NULL_HANDLE)
		R_FreeDescriptorSet (vulkan_globals.postprocess_descriptor_set, &vulkan_globals.input_attachment_set_layout);
	vulkan_globals.postprocess_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.input_attachment_set_layout);

	ZEROED_STRUCT (VkDescriptorImageInfo, image_info);
	image_info.imageView = ui_color_buffer_view ? ui_color_buffer_view : color_buffers_view[0];
	image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	ZEROED_STRUCT (VkWriteDescriptorSet, input_attachment_write);
	input_attachment_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	input_attachment_write.dstBinding = 0;
	input_attachment_write.dstArrayElement = 0;
	input_attachment_write.descriptorCount = 1;
	input_attachment_write.descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
	input_attachment_write.dstSet = vulkan_globals.postprocess_descriptor_set;
	input_attachment_write.pImageInfo = &image_info;
	vkUpdateDescriptorSets (vulkan_globals.device, 1, &input_attachment_write, 0, NULL);

	if (vulkan_globals.wboit_resolve_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.wboit_resolve_descriptor_set, &vulkan_globals.oit_input_attachment_set_layout);
		vulkan_globals.wboit_resolve_descriptor_set = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_input_attachment_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.mboit_input_attachment_descriptor_set, &vulkan_globals.mboit_input_attachment_set_layout);
		vulkan_globals.mboit_input_attachment_descriptor_set = VK_NULL_HANDLE;
	}
	if (R_UseWBOIT ())
	{
		vulkan_globals.wboit_resolve_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.oit_input_attachment_set_layout);

		ZEROED_STRUCT_ARRAY (VkDescriptorImageInfo, oit_image_infos, 2);
		oit_image_infos[0].imageView = oit_accum_buffer_view;
		oit_image_infos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		oit_image_infos[1].imageView = oit_reveal_buffer_view;
		oit_image_infos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, oit_writes, 2);
		for (int i = 0; i < 2; ++i)
		{
			oit_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			oit_writes[i].dstBinding = i;
			oit_writes[i].dstArrayElement = 0;
			oit_writes[i].descriptorCount = 1;
			oit_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
			oit_writes[i].dstSet = vulkan_globals.wboit_resolve_descriptor_set;
			oit_writes[i].pImageInfo = &oit_image_infos[i];
		}
		vkUpdateDescriptorSets (vulkan_globals.device, countof (oit_writes), oit_writes, 0, NULL);
	}
	else if (R_UseMBOIT ())
	{
		vulkan_globals.mboit_input_attachment_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.mboit_input_attachment_set_layout);

		ZEROED_STRUCT_ARRAY (VkDescriptorImageInfo, mboit_image_infos, 3);
		mboit_image_infos[0].imageView = mboit_b0_buffer_view;
		mboit_image_infos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		mboit_image_infos[1].imageView = mboit_moments0_buffer_view;
		mboit_image_infos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		mboit_image_infos[2].imageView = mboit_color_buffer_view;
		mboit_image_infos[2].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, mboit_writes, 3);
		for (int i = 0; i < 3; ++i)
		{
			mboit_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			mboit_writes[i].dstBinding = i;
			mboit_writes[i].dstArrayElement = 0;
			mboit_writes[i].descriptorCount = 1;
			mboit_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
			mboit_writes[i].dstSet = vulkan_globals.mboit_input_attachment_descriptor_set;
			mboit_writes[i].pImageInfo = &mboit_image_infos[i];
		}
		vkUpdateDescriptorSets (vulkan_globals.device, countof (mboit_writes), mboit_writes, 0, NULL);
	}

	if (vulkan_globals.screen_effects_desc_set != VK_NULL_HANDLE)
		R_FreeDescriptorSet (vulkan_globals.screen_effects_desc_set, &vulkan_globals.screen_effects_set_layout);
	vulkan_globals.screen_effects_desc_set = R_AllocateDescriptorSet (&vulkan_globals.screen_effects_set_layout);

	ZEROED_STRUCT (VkDescriptorImageInfo, input_image_info);
	input_image_info.imageView = color_buffers_view[1];
	input_image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	input_image_info.sampler = vulkan_globals.linear_sampler;

	ZEROED_STRUCT (VkDescriptorImageInfo, output_image_info);
	output_image_info.imageView = color_buffers_view[0];
	output_image_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

	ZEROED_STRUCT (VkDescriptorBufferInfo, palette_octree_info);
	palette_octree_info.buffer = palette_octree_buffer;
	palette_octree_info.offset = 0;
	palette_octree_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT (VkDescriptorImageInfo, blue_noise_image_info);
	blue_noise_image_info.imageView = bluenoisetexture->image_view;
	blue_noise_image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	blue_noise_image_info.sampler = vulkan_globals.linear_sampler;

	ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, screen_effects_writes, 5);
	screen_effects_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[0].dstBinding = 0;
	screen_effects_writes[0].dstArrayElement = 0;
	screen_effects_writes[0].descriptorCount = 1;
	screen_effects_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[0].dstSet = vulkan_globals.screen_effects_desc_set;
	screen_effects_writes[0].pImageInfo = &input_image_info;

	screen_effects_writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[1].dstBinding = 1;
	screen_effects_writes[1].dstArrayElement = 0;
	screen_effects_writes[1].descriptorCount = 1;
	screen_effects_writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[1].dstSet = vulkan_globals.screen_effects_desc_set;
	screen_effects_writes[1].pImageInfo = &blue_noise_image_info;

	screen_effects_writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[2].dstBinding = 2;
	screen_effects_writes[2].dstArrayElement = 0;
	screen_effects_writes[2].descriptorCount = 1;
	screen_effects_writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	screen_effects_writes[2].dstSet = vulkan_globals.screen_effects_desc_set;
	screen_effects_writes[2].pImageInfo = &output_image_info;

	screen_effects_writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[3].dstBinding = 3;
	screen_effects_writes[3].dstArrayElement = 0;
	screen_effects_writes[3].descriptorCount = 1;
	screen_effects_writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
	screen_effects_writes[3].dstSet = vulkan_globals.screen_effects_desc_set;
	screen_effects_writes[3].pTexelBufferView = &palette_buffer_view;

	screen_effects_writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[4].dstBinding = 4;
	screen_effects_writes[4].dstArrayElement = 0;
	screen_effects_writes[4].descriptorCount = 1;
	screen_effects_writes[4].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	screen_effects_writes[4].dstSet = vulkan_globals.screen_effects_desc_set;
	screen_effects_writes[4].pBufferInfo = &palette_octree_info;

	vkUpdateDescriptorSets (vulkan_globals.device, countof (screen_effects_writes), screen_effects_writes, 0, NULL);

#if defined(_DEBUG)
	if (vulkan_globals.ray_query)
	{
		if (vulkan_globals.ray_debug_desc_set != VK_NULL_HANDLE)
			R_FreeDescriptorSet (vulkan_globals.ray_debug_desc_set, &vulkan_globals.ray_debug_set_layout);
		vulkan_globals.ray_debug_desc_set = R_AllocateDescriptorSet (&vulkan_globals.ray_debug_set_layout);

		ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, ray_debug_writes, 1);

		ray_debug_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ray_debug_writes[0].dstBinding = 0;
		ray_debug_writes[0].dstArrayElement = 0;
		ray_debug_writes[0].descriptorCount = 1;
		ray_debug_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		ray_debug_writes[0].dstSet = vulkan_globals.ray_debug_desc_set;
		ray_debug_writes[0].pImageInfo = &output_image_info;

		vkUpdateDescriptorSets (vulkan_globals.device, countof (ray_debug_writes), ray_debug_writes, 0, NULL);
	}
#endif
}

static void GL_CreateFrameBuffers (uint32_t image_count, const VkImageView *swapchain_views)
{
	const render_framebuffer_images_t images = {
		.width = vid.width,
		.height = vid.height,
		.render_width = vid.render_width,
		.render_height = vid.render_height,
		.ui_color = ui_color_buffer_view ? ui_color_buffer_view : color_buffers_view[0],
		.color = {color_buffers_view[0], color_buffers_view[1]},
		.depth = depth_buffer_view,
		.msaa_color = msaa_color_buffer_view,
		.oit_accum = oit_accum_buffer_view,
		.oit_reveal = oit_reveal_buffer_view,
		.mboit_b0 = mboit_b0_buffer_view,
		.mboit_moments = mboit_moments0_buffer_view,
		.mboit_color = mboit_color_buffer_view,
		.swapchain_count = image_count,
		.swapchain = swapchain_views,
	};
	R_CreateFrameBuffers (&images);
}

void R_CreateRenderTargets (VkPhysicalDevice physical_device, uint32_t image_count, const VkImageView *swapchain_views)
{
	GL_CreateColorBuffer (physical_device);
	if (vid.render_width != vid.width || vid.render_height != vid.height)
		GL_CreateUIColorBuffer ();
	GL_CreateDepthBuffer ();
	R_CreateSSAO (depth_buffer);
	R_CreateRenderPasses ();
	GL_CreateFrameBuffers (image_count, swapchain_views);
}

void R_DestroyRenderTargets (void)
{
	if (vulkan_globals.postprocess_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.postprocess_descriptor_set, &vulkan_globals.input_attachment_set_layout);
		vulkan_globals.postprocess_descriptor_set = VK_NULL_HANDLE;
	}
	if (vulkan_globals.wboit_resolve_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.wboit_resolve_descriptor_set, &vulkan_globals.oit_input_attachment_set_layout);
		vulkan_globals.wboit_resolve_descriptor_set = VK_NULL_HANDLE;
	}
	if (vulkan_globals.mboit_input_attachment_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.mboit_input_attachment_descriptor_set, &vulkan_globals.mboit_input_attachment_set_layout);
		vulkan_globals.mboit_input_attachment_descriptor_set = VK_NULL_HANDLE;
	}

	if (vulkan_globals.screen_effects_desc_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.screen_effects_desc_set, &vulkan_globals.screen_effects_set_layout);
		vulkan_globals.screen_effects_desc_set = VK_NULL_HANDLE;
	}

	R_DestroyFrameBuffers ();

	if (vulkan_globals.scene_upscale_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.scene_upscale_descriptor_set, &vulkan_globals.single_texture_set_layout);
		vulkan_globals.scene_upscale_descriptor_set = VK_NULL_HANDLE;
	}
	if (ui_color_buffer)
	{
		vkDestroyImageView (vulkan_globals.device, ui_color_buffer_view, NULL);
		vkDestroyImage (vulkan_globals.device, ui_color_buffer, NULL);
		R_FreeVulkanMemory (&ui_color_buffer_memory, &num_vulkan_misc_allocations);
		ui_color_buffer_view = VK_NULL_HANDLE;
		ui_color_buffer = VK_NULL_HANDLE;
	}

	if (msaa_color_buffer)
	{
		vkDestroyImageView (vulkan_globals.device, msaa_color_buffer_view, NULL);
		vkDestroyImage (vulkan_globals.device, msaa_color_buffer, NULL);
		R_FreeVulkanMemory (&msaa_color_buffer_memory, &num_vulkan_misc_allocations);

		msaa_color_buffer_view = VK_NULL_HANDLE;
		msaa_color_buffer = VK_NULL_HANDLE;
	}

	GL_DestroyOITBuffers ();

	for (int i = 0; i < NUM_COLOR_BUFFERS; ++i)
	{
		vkDestroyImageView (vulkan_globals.device, color_buffers_view[i], NULL);
		vkDestroyImage (vulkan_globals.device, vulkan_globals.color_buffers[i], NULL);
		R_FreeVulkanMemory (&color_buffers_memory[i], &num_vulkan_misc_allocations);

		color_buffers_view[i] = VK_NULL_HANDLE;
		vulkan_globals.color_buffers[i] = VK_NULL_HANDLE;
	}

	if (vulkan_globals.particle_depth_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.particle_depth_descriptor_set, &vulkan_globals.input_attachment_set_layout);
		vulkan_globals.particle_depth_descriptor_set = VK_NULL_HANDLE;
	}
	vkDestroyImageView (vulkan_globals.device, depth_buffer_view, NULL);
	R_DestroySSAO ();
	vkDestroyImage (vulkan_globals.device, depth_buffer, NULL);
	R_FreeVulkanMemory (&depth_buffer_memory, &num_vulkan_misc_allocations);

	depth_buffer_view = VK_NULL_HANDLE;
	depth_buffer = VK_NULL_HANDLE;
}
