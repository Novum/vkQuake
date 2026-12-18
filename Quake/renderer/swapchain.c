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
#include "swapchain.h"
#include "vulkan_proc.h"

#ifdef _WIN32
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#endif

static uint32_t		  num_images_acquired = 0;
static VkSwapchainKHR vulkan_swapchain;
static uint32_t		  num_swap_chain_images;
static VkSemaphore	  image_acquired_semaphores[DOUBLE_BUFFERED];
static VkSemaphore	  draw_complete_semaphores[MAX_SWAP_CHAIN_IMAGES];
static VkImage		  swapchain_images[MAX_SWAP_CHAIN_IMAGES];
static VkImageView	  swapchain_images_views[MAX_SWAP_CHAIN_IMAGES];

static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR  fpGetPhysicalDeviceSurfaceCapabilitiesKHR;
static PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR fpGetPhysicalDeviceSurfaceCapabilities2KHR;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR		  fpGetPhysicalDeviceSurfaceFormatsKHR;
static PFN_vkGetPhysicalDeviceSurfacePresentModesKHR  fpGetPhysicalDeviceSurfacePresentModesKHR;
static PFN_vkCreateSwapchainKHR						  fpCreateSwapchainKHR;
static PFN_vkDestroySwapchainKHR					  fpDestroySwapchainKHR;
static PFN_vkGetSwapchainImagesKHR					  fpGetSwapchainImagesKHR;
static PFN_vkAcquireNextImageKHR					  fpAcquireNextImageKHR;
static PFN_vkQueuePresentKHR						  fpQueuePresentKHR;
#if defined(VK_KHR_present_wait2)
static PFN_vkWaitForPresent2KHR fpWaitForPresent2KHR;
static uint64_t					current_present_id;
static qboolean					swapchain_present_wait;
#endif
#if defined(VK_EXT_full_screen_exclusive)
static PFN_vkAcquireFullScreenExclusiveModeEXT fpAcquireFullScreenExclusiveModeEXT;
static PFN_vkReleaseFullScreenExclusiveModeEXT fpReleaseFullScreenExclusiveModeEXT;
#endif

void R_InitSwapchainFunctions (void)
{
	fpGetPhysicalDeviceSurfaceCapabilitiesKHR = R_INSTANCE_PROC (vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
	fpGetPhysicalDeviceSurfaceFormatsKHR = R_INSTANCE_PROC (vkGetPhysicalDeviceSurfaceFormatsKHR);
	fpGetPhysicalDeviceSurfacePresentModesKHR = R_INSTANCE_PROC (vkGetPhysicalDeviceSurfacePresentModesKHR);
	if (vulkan_globals.get_surface_capabilities_2)
		fpGetPhysicalDeviceSurfaceCapabilities2KHR = R_INSTANCE_PROC (vkGetPhysicalDeviceSurfaceCapabilities2KHR);

	fpCreateSwapchainKHR = R_DEVICE_PROC (vkCreateSwapchainKHR);
	fpDestroySwapchainKHR = R_DEVICE_PROC (vkDestroySwapchainKHR);
	fpGetSwapchainImagesKHR = R_DEVICE_PROC (vkGetSwapchainImagesKHR);
	fpAcquireNextImageKHR = R_DEVICE_PROC (vkAcquireNextImageKHR);
	fpQueuePresentKHR = R_DEVICE_PROC (vkQueuePresentKHR);

#if defined(VK_EXT_full_screen_exclusive)
	if (vulkan_globals.full_screen_exclusive)
	{
		fpAcquireFullScreenExclusiveModeEXT = R_DEVICE_PROC (vkAcquireFullScreenExclusiveModeEXT);
		fpReleaseFullScreenExclusiveModeEXT = R_DEVICE_PROC (vkReleaseFullScreenExclusiveModeEXT);
	}
#endif
#if defined(VK_KHR_present_wait2)
	if (vulkan_globals.present_wait)
		fpWaitForPresent2KHR = R_DEVICE_PROC (vkWaitForPresent2KHR);
#endif
}

qboolean R_CreateSwapchain (VkPhysicalDevice physical_device, VkSurfaceKHR surface, float vsync, void *exclusive_monitor, swapchain_images_t *images)
{
	VkSurfaceCapabilitiesKHR vulkan_surface_capabilities;
	uint32_t				 i;
	VkResult				 err;

#if defined(VK_EXT_full_screen_exclusive)
	qboolean use_exclusive_full_screen = false;
	ZEROED_STRUCT (VkSurfaceFullScreenExclusiveInfoEXT, full_screen_exclusive_info);
	ZEROED_STRUCT (VkSurfaceFullScreenExclusiveWin32InfoEXT, full_screen_exclusive_win32_info);
	if (exclusive_monitor)
	{
		full_screen_exclusive_win32_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
		full_screen_exclusive_win32_info.pNext = NULL;
		full_screen_exclusive_win32_info.hmonitor = (HMONITOR)exclusive_monitor;

		full_screen_exclusive_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
		full_screen_exclusive_info.pNext = &full_screen_exclusive_win32_info;
		full_screen_exclusive_info.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT;

		ZEROED_STRUCT (VkPhysicalDeviceSurfaceInfo2KHR, surface_info_2);
		surface_info_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
		surface_info_2.pNext = &full_screen_exclusive_info;
		surface_info_2.surface = surface;

		ZEROED_STRUCT (VkSurfaceCapabilitiesFullScreenExclusiveEXT, surface_capabilities_full_screen_exclusive);
		surface_capabilities_full_screen_exclusive.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_FULL_SCREEN_EXCLUSIVE_EXT;
		surface_capabilities_full_screen_exclusive.fullScreenExclusiveSupported = VK_FALSE;

		VkSurfaceCapabilities2KHR surface_capabilitities_2;
		surface_capabilitities_2.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
		surface_capabilitities_2.pNext = &surface_capabilities_full_screen_exclusive;

		err = fpGetPhysicalDeviceSurfaceCapabilities2KHR (physical_device, &surface_info_2, &surface_capabilitities_2);
		if (err != VK_SUCCESS)
			Sys_Error ("Couldn't get surface capabilities with code %i", (int)err);

		vulkan_surface_capabilities = surface_capabilitities_2.surfaceCapabilities;
		use_exclusive_full_screen = surface_capabilities_full_screen_exclusive.fullScreenExclusiveSupported;
	}
	else
#endif
	{
		err = fpGetPhysicalDeviceSurfaceCapabilitiesKHR (physical_device, surface, &vulkan_surface_capabilities);
		if (err != VK_SUCCESS)
			Sys_Error ("Couldn't get surface capabilities with code %i", (int)err);
	}

	if ((vulkan_surface_capabilities.currentExtent.width != 0xFFFFFFFF || vulkan_surface_capabilities.currentExtent.height != 0xFFFFFFFF) &&
		(vulkan_surface_capabilities.currentExtent.width != vid.width || vulkan_surface_capabilities.currentExtent.height != vid.height))
	{
		return false;
	}

#if defined(VK_KHR_present_wait2)
	swapchain_present_wait = false;
	// Present IDs and waits are only needed for frame pacing with vsync enabled.
	if (vulkan_globals.present_wait && (vsync > 0))
	{
		ZEROED_STRUCT (VkSurfaceCapabilitiesPresentId2KHR, present_id_2_capabilities);
		present_id_2_capabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR;
		ZEROED_STRUCT (VkSurfaceCapabilitiesPresentWait2KHR, present_wait_2_capabilities);
		present_wait_2_capabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR;
		present_wait_2_capabilities.pNext = &present_id_2_capabilities;

		ZEROED_STRUCT (VkPhysicalDeviceSurfaceInfo2KHR, present_wait_surface_info);
		present_wait_surface_info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
		present_wait_surface_info.surface = surface;

		ZEROED_STRUCT (VkSurfaceCapabilities2KHR, surface_capabilities_2);
		surface_capabilities_2.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
		surface_capabilities_2.pNext = &present_wait_2_capabilities;

		err = fpGetPhysicalDeviceSurfaceCapabilities2KHR (physical_device, &present_wait_surface_info, &surface_capabilities_2);
		if (err == VK_SUCCESS)
			swapchain_present_wait = present_id_2_capabilities.presentId2Supported && present_wait_2_capabilities.presentWait2Supported;
	}
#endif

	uint32_t format_count;
	err = fpGetPhysicalDeviceSurfaceFormatsKHR (physical_device, surface, &format_count, NULL);
	if (err != VK_SUCCESS)
		Sys_Error ("Couldn't get surface formats with code %i", (int)err);

	VkSurfaceFormatKHR *surface_formats = (VkSurfaceFormatKHR *)Mem_Alloc (format_count * sizeof (VkSurfaceFormatKHR));
	err = fpGetPhysicalDeviceSurfaceFormatsKHR (physical_device, surface, &format_count, surface_formats);
	if (err != VK_SUCCESS)
		Sys_Error ("fpGetPhysicalDeviceSurfaceFormatsKHR failed with code %i", (int)err);

	VkFormat		swap_chain_format = VK_FORMAT_B8G8R8A8_UNORM;
	VkColorSpaceKHR swap_chain_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;

	if (surface_formats[0].format != VK_FORMAT_UNDEFINED || format_count > 1)
	{
		qboolean found_wanted_format = false;
		for (i = 0; i < format_count; ++i)
		{
			if (surface_formats[i].format == swap_chain_format && surface_formats[i].colorSpace == swap_chain_color_space)
			{
				found_wanted_format = true;
				break;
			}
		}

		// If we can't find VK_FORMAT_B8G8R8A8_UNORM/VK_COLOR_SPACE_SRGB_NONLINEAR_KHR select first entry
		// I doubt this will ever happen, but the spec doesn't guarantee it
		if (!found_wanted_format)
		{
			swap_chain_format = surface_formats[0].format;
			swap_chain_color_space = surface_formats[0].colorSpace;
		}
	}

	uint32_t present_mode_count = 0;
	err = fpGetPhysicalDeviceSurfacePresentModesKHR (physical_device, surface, &present_mode_count, NULL);
	if (err != VK_SUCCESS)
		Sys_Error ("fpGetPhysicalDeviceSurfacePresentModesKHR failed with code %i", (int)err);

	VkPresentModeKHR *present_modes = (VkPresentModeKHR *)Mem_Alloc (present_mode_count * sizeof (VkPresentModeKHR));
	err = fpGetPhysicalDeviceSurfacePresentModesKHR (physical_device, surface, &present_mode_count, present_modes);
	if (err != VK_SUCCESS)
		Sys_Error ("fpGetPhysicalDeviceSurfacePresentModesKHR failed with code %i", (int)err);

	// VK_PRESENT_MODE_FIFO_KHR is always supported
	VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
	if (vsync == 0)
	{
		qboolean found_immediate = false;
		qboolean found_mailbox = false;
		for (i = 0; i < present_mode_count; ++i)
		{
			if (present_modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
				found_immediate = true;
			if (present_modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
				found_mailbox = true;
		}

		if (found_mailbox)
			present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
		if (found_immediate)
			present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
	}

	Mem_Free (present_modes);

	switch (present_mode)
	{
	case VK_PRESENT_MODE_FIFO_KHR:
		Sys_Printf ("Using FIFO present mode\n");
		break;
	case VK_PRESENT_MODE_MAILBOX_KHR:
		Sys_Printf ("Using MAILBOX present mode\n");
		break;
	case VK_PRESENT_MODE_IMMEDIATE_KHR:
		Sys_Printf ("Using IMMEDIATE present mode\n");
		break;
	default:
		break;
	}

	ZEROED_STRUCT (VkSwapchainCreateInfoKHR, swapchain_create_info);
	swapchain_create_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	swapchain_create_info.pNext = NULL;
	swapchain_create_info.surface = surface;
	swapchain_create_info.minImageCount = q_max ((vsync >= 2) ? 3 : 2, vulkan_surface_capabilities.minImageCount);
	swapchain_create_info.imageFormat = swap_chain_format;
	swapchain_create_info.imageColorSpace = swap_chain_color_space;
	swapchain_create_info.imageExtent.width = vid.width;
	swapchain_create_info.imageExtent.height = vid.height;
	swapchain_create_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	swapchain_create_info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	swapchain_create_info.imageArrayLayers = 1;
	swapchain_create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	swapchain_create_info.queueFamilyIndexCount = 0;
	swapchain_create_info.pQueueFamilyIndices = NULL;
	swapchain_create_info.presentMode = present_mode;
	swapchain_create_info.clipped = true;
	swapchain_create_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	// Not all devices support ALPHA_OPAQUE
	if (!(vulkan_surface_capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR))
		swapchain_create_info.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
#if defined(VK_KHR_present_wait2)
	if (swapchain_present_wait)
		swapchain_create_info.flags |= VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR | VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR;
#endif

	vulkan_globals.swap_chain_full_screen_exclusive = false;
	vulkan_globals.swap_chain_full_screen_acquired = false;

#if defined(VK_EXT_full_screen_exclusive)
	if (use_exclusive_full_screen)
	{
		swapchain_create_info.pNext = &full_screen_exclusive_info;
		vulkan_globals.swap_chain_full_screen_exclusive = true;
	}
#endif

	vulkan_globals.swap_chain_format = swap_chain_format;
	Mem_Free (surface_formats);

	assert (vulkan_swapchain == VK_NULL_HANDLE);
	err = fpCreateSwapchainKHR (vulkan_globals.device, &swapchain_create_info, NULL, &vulkan_swapchain);
	if (err != VK_SUCCESS)
	{
#if defined(VK_EXT_full_screen_exclusive)
		if (use_exclusive_full_screen)
		{
			// At least one person reported that a driver fails to create the swap chain even though it advertises full screen exclusivity
			swapchain_create_info.pNext = NULL;
			vulkan_globals.swap_chain_full_screen_exclusive = false;
			use_exclusive_full_screen = false;
			err = fpCreateSwapchainKHR (vulkan_globals.device, &swapchain_create_info, NULL, &vulkan_swapchain);
		}
#endif
		if (err != VK_SUCCESS)
		{
			Sys_Error ("Couldn't create swap chain with code %i", (int)err);
		}
	}
	num_images_acquired = 0;
#if defined(VK_KHR_present_wait2)
	current_present_id = 0; // present ids are scoped to the swapchain
#endif

	for (i = 0; i < num_swap_chain_images; ++i)
		assert (swapchain_images[i] == VK_NULL_HANDLE);
	err = fpGetSwapchainImagesKHR (vulkan_globals.device, vulkan_swapchain, &num_swap_chain_images, NULL);
	if (err != VK_SUCCESS || num_swap_chain_images > MAX_SWAP_CHAIN_IMAGES)
		Sys_Error ("Couldn't get swap chain images with code %i", (int)err);

	fpGetSwapchainImagesKHR (vulkan_globals.device, vulkan_swapchain, &num_swap_chain_images, swapchain_images);

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.format = vulkan_globals.swap_chain_format;
	image_view_create_info.components.r = VK_COMPONENT_SWIZZLE_R;
	image_view_create_info.components.g = VK_COMPONENT_SWIZZLE_G;
	image_view_create_info.components.b = VK_COMPONENT_SWIZZLE_B;
	image_view_create_info.components.a = VK_COMPONENT_SWIZZLE_A;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = 1;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = 1;
	image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.flags = 0;

	ZEROED_STRUCT (VkSemaphoreCreateInfo, semaphore_create_info);
	semaphore_create_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

	for (i = 0; i < num_swap_chain_images; ++i)
	{
		GL_SetObjectName ((uint64_t)swapchain_images[i], VK_OBJECT_TYPE_IMAGE, "Swap Chain");

		assert (swapchain_images_views[i] == VK_NULL_HANDLE);
		image_view_create_info.image = swapchain_images[i];
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &swapchain_images_views[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImageView failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)swapchain_images_views[i], VK_OBJECT_TYPE_IMAGE_VIEW, "Swap Chain View");
	}

	for (i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		assert (image_acquired_semaphores[i] == VK_NULL_HANDLE);
		err = vkCreateSemaphore (vulkan_globals.device, &semaphore_create_info, NULL, &image_acquired_semaphores[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateSemaphore failed with code %i", (int)err);
	}

	// one draw complete semaphore per swapchain image, indexed by the acquired image: a present keeps
	// using its wait semaphore until that image is re-acquired, so per frame slot semaphores can be
	// re-signaled too early when the same image doesn't come back for a while
	for (i = 0; i < num_swap_chain_images; ++i)
	{
		assert (draw_complete_semaphores[i] == VK_NULL_HANDLE);
		err = vkCreateSemaphore (vulkan_globals.device, &semaphore_create_info, NULL, &draw_complete_semaphores[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateSemaphore failed with code %i", (int)err);
	}

	images->count = num_swap_chain_images;
	images->views = swapchain_images_views;
	return true;
}

void R_DestroySwapchain (void)
{
	for (uint32_t i = 0; i < num_swap_chain_images; ++i)
	{
		vkDestroyImageView (vulkan_globals.device, swapchain_images_views[i], NULL);
		swapchain_images_views[i] = VK_NULL_HANDLE;

		// Swapchain images do not need to be destroyed
		swapchain_images[i] = VK_NULL_HANDLE;
	}

	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		vkDestroySemaphore (vulkan_globals.device, image_acquired_semaphores[i], NULL);
		image_acquired_semaphores[i] = VK_NULL_HANDLE;
	}

	for (uint32_t i = 0; i < num_swap_chain_images; ++i)
	{
		vkDestroySemaphore (vulkan_globals.device, draw_complete_semaphores[i], NULL);
		draw_complete_semaphores[i] = VK_NULL_HANDLE;
	}

	fpDestroySwapchainKHR (vulkan_globals.device, vulkan_swapchain, NULL);
	vulkan_swapchain = VK_NULL_HANDLE;
}

qboolean R_AcquireSwapchainImage (uint32_t frame_index, float vsync, float max_latency, swapchain_frame_t *frame)
{
#if defined(VK_KHR_present_wait2)
	// cap the number of frames queued for display: DXGI layered swapchains force 3+ images, so
	// under FIFO the acquire alone lets the CPU run several vblanks ahead of scan out
	const uint64_t max_frame_latency = (uint64_t)CLAMP (1, (int)max_latency, 8);
	if (swapchain_present_wait && (max_latency > 0) && (vsync > 0) && (current_present_id + 1 > max_frame_latency))
	{
		ZEROED_STRUCT (VkPresentWait2InfoKHR, present_wait_2_info);
		present_wait_2_info.sType = VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR;
		present_wait_2_info.presentId = current_present_id + 1 - max_frame_latency;
		present_wait_2_info.timeout = 50ull * 1000ull * 1000ull;
		fpWaitForPresent2KHR (vulkan_globals.device, vulkan_swapchain, &present_wait_2_info);
	}
#endif

	if (num_images_acquired >= (num_swap_chain_images - 1))
	{
		return false;
	}

#if defined(VK_EXT_full_screen_exclusive)
	if (VID_GetFullscreen () && vulkan_globals.want_full_screen_exclusive && vulkan_globals.swap_chain_full_screen_exclusive &&
		!vulkan_globals.swap_chain_full_screen_acquired)
	{
		const VkResult result = fpAcquireFullScreenExclusiveModeEXT (vulkan_globals.device, vulkan_swapchain);
		if (result == VK_SUCCESS)
		{
			vulkan_globals.swap_chain_full_screen_acquired = true;
			Sys_Printf ("Full screen exclusive acquired\n");
		}
	}
	else if (!vulkan_globals.want_full_screen_exclusive && vulkan_globals.swap_chain_full_screen_exclusive && vulkan_globals.swap_chain_full_screen_acquired)
	{
		const VkResult result = fpReleaseFullScreenExclusiveModeEXT (vulkan_globals.device, vulkan_swapchain);
		if (result == VK_SUCCESS)
		{
			vulkan_globals.swap_chain_full_screen_acquired = false;
			Sys_Printf ("Full screen exclusive released\n");
		}
	}
#endif

	const VkResult result = R_AcquireImage (image_acquired_semaphores[frame_index], UINT64_MAX, frame);
	R_CheckSwapchainResult (result);
	return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}

VkResult R_AcquireImage (VkSemaphore acquired, uint64_t timeout, swapchain_frame_t *frame)
{
	const VkResult err = fpAcquireNextImageKHR (vulkan_globals.device, vulkan_swapchain, timeout, acquired, VK_NULL_HANDLE, &frame->index);
	if (err != VK_SUCCESS && err != VK_SUBOPTIMAL_KHR)
		return err;

	frame->image = swapchain_images[frame->index];
	frame->acquired = acquired;
	frame->rendered = draw_complete_semaphores[frame->index];
	num_images_acquired += 1;
	return err;
}

VkResult R_SubmitFrame (const swapchain_frame_t *frame, const VkCommandBuffer *commands, uint32_t count, VkFence fence)
{
	const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
	const VkSubmitInfo		   submit = {
				.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
				.waitSemaphoreCount = frame->acquired ? 1 : 0,
				.pWaitSemaphores = &frame->acquired,
				.pWaitDstStageMask = &stage,
				.commandBufferCount = count,
				.pCommandBuffers = commands,
				.signalSemaphoreCount = frame->rendered ? 1 : 0,
				.pSignalSemaphores = &frame->rendered};
	SDL_LockMutex (vulkan_globals.queue_mutex);
	VkResult result = vkQueueSubmit (vulkan_globals.queue, 1, &submit, fence);
	SDL_UnlockMutex (vulkan_globals.queue_mutex);
	return result;
}

VkResult R_PresentSwapchainImage (const swapchain_frame_t *frame)
{
	VkResult err;
	ZEROED_STRUCT (VkPresentInfoKHR, present_info);
	present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	present_info.swapchainCount = 1;
	present_info.pSwapchains = &vulkan_swapchain;
	present_info.pImageIndices = &frame->index;
	present_info.waitSemaphoreCount = 1;
	present_info.pWaitSemaphores = &frame->rendered;
#if defined(VK_KHR_present_wait2)
	ZEROED_STRUCT (VkPresentId2KHR, present_id_info);
	uint64_t next_present_id = current_present_id + 1;
	if (swapchain_present_wait)
	{
		present_id_info.sType = VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR;
		present_id_info.swapchainCount = 1;
		present_id_info.pPresentIds = &next_present_id;
		present_info.pNext = &present_id_info;
	}
#endif
	SDL_LockMutex (vulkan_globals.queue_mutex);
	err = fpQueuePresentKHR (vulkan_globals.queue, &present_info);
	SDL_UnlockMutex (vulkan_globals.queue_mutex);
#if defined(VK_KHR_present_wait2)
	if (swapchain_present_wait)
		current_present_id = next_present_id;
#endif
	num_images_acquired--;
	return err;
}

void R_CheckSwapchainResult (VkResult err)
{
	switch (err)
	{
	case VK_SUCCESS:
		break;
	case VK_ERROR_SURFACE_LOST_KHR:
		vid.surface_lost = true;
		// fall through
	case VK_ERROR_OUT_OF_DATE_KHR:
	case VK_SUBOPTIMAL_KHR:
#if defined(VK_EXT_full_screen_exclusive)
	case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT:
#endif
		vid.restart_next_frame = true;
		break;
	default:
		Sys_Error ("Swapchain operation failed with code %i", (int)err);
	}
}
