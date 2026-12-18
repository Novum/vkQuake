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

#ifndef VKQUAKE_R_SWAPCHAIN_H
#define VKQUAKE_R_SWAPCHAIN_H

#include "core/q_stdinc.h"

#include <vulkan/vulkan_core.h>

#define MAX_SWAP_CHAIN_IMAGES 8

typedef struct
{
	uint32_t		   count;
	const VkImageView *views;
} swapchain_images_t;

typedef struct
{
	uint32_t	index;
	VkImage		image;
	VkSemaphore acquired, rendered;
} swapchain_frame_t;

void	 R_InitSwapchainFunctions (void);
qboolean R_CreateSwapchain (VkPhysicalDevice physical_device, VkSurfaceKHR surface, float vsync, void *exclusive_monitor, swapchain_images_t *images);
void	 R_DestroySwapchain (void);
qboolean R_AcquireSwapchainImage (uint32_t frame_index, float vsync, float max_latency, swapchain_frame_t *frame);
VkResult R_AcquireImage (VkSemaphore acquired, uint64_t timeout, swapchain_frame_t *frame);
void	 R_CheckSwapchainResult (VkResult result);
VkResult R_SubmitFrame (const swapchain_frame_t *frame, const VkCommandBuffer *commands, uint32_t count, VkFence fence);
VkResult R_PresentSwapchainImage (const swapchain_frame_t *frame);

#endif
