/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers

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

// loading.c -- loading plaques and delayed savegame presentation

#include "quakedef.h"
#include "swapchain.h"

#define LOADING_SCREEN_DELAY_MS 100
#define LOADING_SCREEN_MAX_FPS  60

qboolean		scr_disabled_for_loading;
static qboolean scr_drawloading;
static qboolean scr_drawstartuploading = true;
static double	scr_disabled_time;

void SCR_DrawLoadingPlaque (cb_context_t *cbx)
{
	const float	   old_con_current = scr_con_current;
	const qboolean old_con_forcedup = con_forcedup;

	scr_con_current = glheight;
	con_forcedup = true;
	Draw_ConsoleBackground (cbx);
	con_forcedup = old_con_forcedup;
	scr_con_current = old_con_current;

	GL_SetCanvas (cbx, CANVAS_MENU);
	// The startup splash is id1 artwork. Mods get their own loading picture.
	if (scr_drawstartuploading && !COM_GetGameNames (false)[0])
	{
		qpic_t	   *pic = Draw_CachePic ("gfx/qplaque.lmp");
		const float size = pic->width * 1.5f;
		const float height = (float)pic->width / pic->height;
		Draw_SubPic (cbx, (320 - size) / 2, (240 - 48 - size) / 2, size, size, pic, 0, 1 - height, 1, height, NULL, 1.0f);
	}
	else
	{
		qpic_t *pic = Draw_CachePic ("gfx/loading.lmp");
		Draw_Pic (cbx, (320 - pic->width) / 2, (240 - 48 - pic->height) / 2, pic, 1.0f, false);
	}
}

static void SCR_FreezeScreen (void)
{
	GL_SynchronizeEndRenderingTask ();
	scr_disabled_for_loading = true;
	scr_disabled_time = realtime;
}

qboolean SCR_DrawsLoadingPlaque (void)
{
	return scr_drawloading || (scr_drawstartuploading && cls.state == ca_disconnected);
}

qboolean SCR_IsScreenFrozen (void)
{
	if (scr_disabled_for_loading && realtime - scr_disabled_time > 60)
	{
		SCR_EndLoadingPlaque ();
		Con_Printf ("load failed.\n");
	}
	return scr_disabled_for_loading;
}

// Record the plaque before the loader starts changing the world. Only the
// main thread touches the picture cache, UI state and dynamic vertex buffer.
// The frozen screen keeps that buffer's frame slot alive until we rejoin.
static struct
{
	SDL_Thread	   *thread;
	SDL_Semaphore  *stop;
	double			deadline;
	VkCommandPool	pool;
	VkCommandBuffer commands[MAX_SWAP_CHAIN_IMAGES];
	VkSemaphore		acquired;
	VkFence			fence;
	qboolean		submitted;
} loading;

static void SCR_RecordLoadingFrame (VkCommandBuffer cmd, VkFramebuffer framebuffer, main_render_pass_variant_t variant)
{
	cb_context_t cbx = {.cb = cmd, .current_canvas = CANVAS_INVALID};
	R_ConfigureRenderContext (&cbx, SCBX_GUI, variant, MAIN_RENDER_PASS_STENCIL_CLEAR);

	const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	if (vkBeginCommandBuffer (cmd, &begin) != VK_SUCCESS)
		Sys_Error ("Couldn't begin loading screen commands");

	// At native resolution the UI pass normally loads the scene. There is
	// no scene here and the console background covers the entire attachment.
	if (vid.width == vid.render_width && vid.height == vid.render_height)
	{
		const VkImageMemoryBarrier barrier = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
			.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = vulkan_globals.color_buffers[0],
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	}

	const VkRenderPassBeginInfo pass = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = cbx.render_pass,
		.framebuffer = framebuffer,
		.renderArea = {{0, 0}, {vid.width, vid.height}}};
	vkCmdBeginRenderPass (cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdSetScissor (cmd, 0, 1, &pass.renderArea);
	R_BindGraphicsPipeline (&cbx, PIPELINE_BASIC_BLEND);
	SCR_DrawLoadingPlaque (&cbx);
	vkCmdNextSubpass (cmd, VK_SUBPASS_CONTENTS_INLINE);
	R_ConfigureRenderContext (&cbx, SCBX_POST_PROCESS, variant, MAIN_RENDER_PASS_STENCIL_CLEAR);
	R_DrawPostprocess (&cbx);
	vkCmdEndRenderPass (cmd);
	if (vkEndCommandBuffer (cmd) != VK_SUCCESS)
		Sys_Error ("Couldn't record loading screen commands");
}

static int SDLCALL SCR_LoadingThread (void *unused)
{
	double next = loading.deadline;
	for (;;)
	{
		// A short load can cancel the first wait without submitting a frame.
		const double now = Sys_DoubleTime ();
		if (SDL_WaitSemaphoreTimeout (loading.stop, (int)ceil (q_max (0.0, next - now) * 1000)))
			return VK_SUCCESS;
		if (Sys_DoubleTime () < next)
			continue;

		swapchain_frame_t frame;
		const VkResult	  acquired = R_AcquireImage (loading.acquired, 0, &frame);
		if (acquired == VK_NOT_READY || acquired == VK_TIMEOUT)
		{
			next = Sys_DoubleTime () + 1.0 / LOADING_SCREEN_MAX_FPS;
			continue;
		}
		if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
			return acquired;

		// Finish an acquired image even if signon completes meanwhile.
		VkResult result = R_SubmitFrame (&frame, &loading.commands[frame.index], 1, loading.fence);
		if (result != VK_SUCCESS)
			return result;

		loading.submitted = true;
		next = Sys_DoubleTime () + 1.0 / LOADING_SCREEN_MAX_FPS;
		const VkResult presented = R_PresentSwapchainImage (&frame);
		result = vkWaitForFences (vulkan_globals.device, 1, &loading.fence, VK_TRUE, UINT64_MAX);
		if (result != VK_SUCCESS)
			return result;
		if (presented != VK_SUCCESS)
			return presented;
		if (acquired == VK_SUBOPTIMAL_KHR)
			return acquired;
		result = vkResetFences (vulkan_globals.device, 1, &loading.fence);
		if (result != VK_SUCCESS)
			return result;
	}
}

// Video restarts and sampler changes invalidate the recorded commands.
// Stop presenting without unfreezing the screen until signon completes.
void SCR_StopLoadingThread (void)
{
	if (!loading.stop)
		return;
	int result = VK_SUCCESS;
	if (loading.thread)
	{
		SDL_SignalSemaphore (loading.stop);
		SDL_WaitThread (loading.thread, &result);
		if (loading.submitted)
			vulkan_globals.device_idle = false; // Presentation can outlive the submission fence.
	}
	SDL_DestroySemaphore (loading.stop);
	vkDestroyFence (vulkan_globals.device, loading.fence, NULL);
	vkDestroySemaphore (vulkan_globals.device, loading.acquired, NULL);
	vkDestroyCommandPool (vulkan_globals.device, loading.pool, NULL);
	memset (&loading, 0, sizeof (loading));
	R_CheckSwapchainResult (result);
}

void SCR_BeginSaveLoad (void)
{
	if (cls.state == ca_dedicated)
		return;

	SCR_StopLoadingThread ();
	loading.deadline = Sys_DoubleTime () + LOADING_SCREEN_DELAY_MS / 1000.0;
	scr_drawstartuploading = false;
	Con_ClearNotify ();
	SCR_CenterPrintClear ();
	SCR_FreezeScreen ();
	scr_con_current = 0;

	const VkFramebuffer		  *framebuffers;
	main_render_pass_variant_t variant;
	const uint32_t			   count = R_GetUIFramebuffers (&framebuffers, &variant);
	if (!count || in_update_screen || !glwidth || !glheight)
		return;

	const VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = vulkan_globals.gfx_queue_family_index};
	const VkSemaphoreCreateInfo	  semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	const VkFenceCreateInfo		  fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	loading.stop = SDL_CreateSemaphore (0);
	if (!loading.stop)
		return;
	if (vkCreateCommandPool (vulkan_globals.device, &pool, NULL, &loading.pool) != VK_SUCCESS ||
		vkCreateSemaphore (vulkan_globals.device, &semaphore, NULL, &loading.acquired) != VK_SUCCESS ||
		vkCreateFence (vulkan_globals.device, &fence, NULL, &loading.fence) != VK_SUCCESS)
		Sys_Error ("Couldn't create loading screen resources");

	const VkCommandBufferAllocateInfo alloc = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = loading.pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = count};
	if (vkAllocateCommandBuffers (vulkan_globals.device, &alloc, loading.commands) != VK_SUCCESS)
		Sys_Error ("Couldn't allocate loading screen commands");

	// Append to the frozen frame's vertex buffer. Keep the new writes out
	// of the last non-coherent atom the GPU may still be reading.
	R_VertexAllocate ((int)vulkan_globals.device_properties.limits.nonCoherentAtomSize, NULL, NULL);
	for (uint32_t i = 0; i < count; ++i)
		SCR_RecordLoadingFrame (loading.commands[i], framebuffers[i], variant);
	R_SubmitStagingBuffers ();
	R_FlushDynamicBuffers ();
	loading.thread = SDL_CreateThread (SCR_LoadingThread, "Loading screen", NULL);
	if (!loading.thread)
		SCR_StopLoadingThread ();
}

/*
===============
SCR_BeginLoadingPlaque

================
*/
void SCR_BeginLoadingPlaque (void)
{
	SCR_StopLoadingThread ();
	S_StopAllSounds (true, false);

	if (cls.state == ca_dedicated)
		return;

	// Draw a clean loading frame and freeze screen updates until loading finishes.
	Con_ClearNotify ();
	SCR_CenterPrintClear ();

	// map/connect/load stop the demo loop before getting here, so this only stays set for the initial attract loads
	if (cls.demonum == -1)
		scr_drawstartuploading = false;

	scr_drawloading = true;
	SCR_UpdateScreen (false);
	scr_drawloading = false;
	scr_con_current = 0;

	SCR_FreezeScreen ();
}

/*
===============
SCR_EndStartupLoadingPlaque

================
*/
void SCR_EndStartupLoadingPlaque (void)
{
	scr_drawstartuploading = false;
}

/*
===============
SCR_EndLoadingPlaque

================
*/
void SCR_EndLoadingPlaque (void)
{
	SCR_StopLoadingThread ();
	scr_disabled_for_loading = false;
	Con_ClearNotify ();
}
