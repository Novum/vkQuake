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
// gl_vidsdl.c -- SDL vid component

#include "quakedef.h"
#include "hdr_output.h"
#include "radiance_receiver_live.h"
#include "radiance_receiver_experimental.h"
_Static_assert (DOUBLE_BUFFERED == RC_RECEIVER_LIVE_SLOTS, "receiver slot count must match frame fences");
#include "bsp_meshlet.h"
#include "r_ssao.h"
#include "r_kru.h"
#include "radiance_runtime.h"
#define NO_SDL_VULKAN_TYPEDEFS
#include "cfgfile.h"
#include "bgmusic.h"
#include "editor.h"
#include "resource.h"
#include "palette.h"
#include "menu.h"
#include "steam.h"

#ifdef USE_SDL3
#include <SDL3/SDL_vulkan.h>
#else
#if defined(SDL_FRAMEWORK) || defined(NO_SDL_CONFIG)
#include <SDL2/SDL_vulkan.h>
#else
#include "SDL_vulkan.h"
#endif
#endif

#ifdef _WIN32
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#endif

#include <float.h>
#include <time.h>

#define MAX_MODE_LIST  600 // johnfitz -- was 30
#define MAX_BPPS_LIST  5
#define MAX_RATES_LIST 20
#define MAXWIDTH	   10000
#define MAXHEIGHT	   10000

#define MAX_SWAP_CHAIN_IMAGES 8
#define REQUIRED_COLOR_BUFFER_FEATURES                                                                                             \
	(VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | \
	 VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)

#define DEFAULT_REFRESHRATE 60

typedef struct
{
	int	  width;
	int	  height;
	float refreshrate;
} vmode_t;

static vmode_t *modelist = NULL;
static int		nummodes;

static qboolean vid_initialized = false;
static qboolean vid_staging_ready = false;
static qboolean has_focus = true;
static uint32_t num_images_acquired = 0;

static SDL_Window *draw_context;

static qboolean vid_locked = false; // johnfitz
static qboolean vid_changed = false;

static void VID_Menu_RebuildModeList (void); // johnfitz
static void VID_Restart_f (void);

static void ClearAllStates (void);
static void GL_InitInstance (void);
static void GL_InitDevice (void);
static VkResult GL_TryCreateFrameBuffers (void);
static void GL_DestroyOITBuffers (void);
static void GL_DestroyRenderResources (void);

viddef_t		vid; // global video state
modestate_t		modestate = MS_UNINIT;
extern qboolean scr_initialized;

extern VkAccelerationStructureKHR bmodel_tlas;

//====================================

// johnfitz -- new cvars
static cvar_t vid_fullscreen = {"vid_fullscreen", "1", CVAR_ARCHIVE}; // QuakeSpasm, was "1"
static cvar_t vid_width = {"vid_width", "1280", CVAR_ARCHIVE};		  // QuakeSpasm, was 640
static cvar_t r_width = {"r_width", "-1", CVAR_ARCHIVE};
static cvar_t r_height = {"r_height", "-1", CVAR_ARCHIVE};
static cvar_t r_upscalefilter = {"r_upscalefilter", "0", CVAR_ARCHIVE};
static qboolean kru_requested;
static qboolean kru_sample_depth;

static int GL_SceneUpscaleFilter (void)
{
	return r_upscalefilter.value >= 2 ? 2 : r_upscalefilter.value >= 1 ? 1 : 0;
}
/* In place of multisampling: the picture is drawn this many times its size each way and brought down to it through
 * a 2x2 tent (Shaders/tent_resolve.glsl). Its size is the screen's, or r_width by r_height: from that it is put on
 * the screen as it would be without the tent. 1 or less is not at all. See docs/tent.md. */
cvar_t		  r_tent = {"r_tent", "0", CVAR_ARCHIVE};
static bool	  tent_failed; /* there was no room for the larger picture: not tried again until r_tent is put off */
static int	  internal_width, internal_height; /* the size the picture is wanted at, which the tent brings it down to */
/* The larger picture's lighting is found at the size it would have had without the tent, and laid on the larger
 * picture. 1 has it found at the larger picture's size as well, which is most of what the tent costs. */
static cvar_t r_tent_lighting = {"r_tent_lighting", "0", CVAR_ARCHIVE};
static cvar_t r_radiance_hdr = {"r_radiance_hdr", "1", CVAR_ARCHIVE};
static bool radiance_hdr_failed;
static cvar_t vid_height = {"vid_height", "720", CVAR_ARCHIVE}; // QuakeSpasm, was 480
static cvar_t vid_refreshrate = {"vid_refreshrate", "60", CVAR_ARCHIVE};
static cvar_t vid_vsync = {"vid_vsync", "1", CVAR_ARCHIVE};
static cvar_t vid_maxframelatency = {"vid_maxframelatency", "2", CVAR_ARCHIVE};		// max frames queued for display under vsync, 0 = uncapped
static cvar_t vid_desktopfullscreen = {"vid_desktopfullscreen", "1", CVAR_ARCHIVE}; // QuakeSpasm
static cvar_t vid_borderless = {"vid_borderless", "0", CVAR_ARCHIVE};				// QuakeSpasm
cvar_t		  vid_palettize = {"vid_palettize", "0", CVAR_ARCHIVE};
/* The screen is sent HDR10, where it and the system can take it: light brighter than white is shown as that. Taken up at vid_restart. */
static cvar_t vid_hdr = {"vid_hdr", "0", CVAR_ARCHIVE};
/* How many nits white is: what is drawn over the picture, and all of the picture that an ordinary screen shows as it is. */
static cvar_t vid_hdr_white = {"vid_hdr_white", "203", CVAR_ARCHIVE};
/* The most nits the screen is sent: what the screen itself gives at most is best. */
static cvar_t vid_hdr_peak = {"vid_hdr_peak", "1000", CVAR_ARCHIVE};
cvar_t		  vid_filter = {"vid_filter", "1", CVAR_ARCHIVE};
cvar_t		  vid_anisotropic = {"vid_anisotropic", "1", CVAR_ARCHIVE};
cvar_t		  vid_fsaa = {"vid_fsaa", "4", CVAR_ARCHIVE};
cvar_t		  vid_fsaamode = {"vid_fsaamode", "0", CVAR_ARCHIVE};
cvar_t		  vid_gamma = {"gamma", "0.9", CVAR_ARCHIVE};		// johnfitz -- moved here from view.c
cvar_t		  vid_contrast = {"contrast", "1.4", CVAR_ARCHIVE}; // QuakeSpasm, MarkV
#if defined(_DEBUG)
static cvar_t r_raydebug = {"r_raydebug", "0", 0};
#endif

static VkInstance				vulkan_instance;
static VkPhysicalDevice			vulkan_physical_device;
static VkSurfaceKHR				vulkan_surface;
static qboolean					surface_lost;
static VkSurfaceCapabilitiesKHR vulkan_surface_capabilities;
static VkSwapchainKHR			vulkan_swapchain;

static uint32_t			num_swap_chain_images;
static qboolean			render_resources_created = false;
static uint32_t			current_cb_index;
static VkCommandPool	primary_command_pools[PCBX_NUM];
static VkCommandPool   *secondary_command_pools[SCBX_NUM];
static VkCommandPool	transient_command_pool;
static VkCommandBuffer	primary_command_buffers[PCBX_NUM][DOUBLE_BUFFERED];
static VkCommandBuffer *secondary_command_buffers[SCBX_NUM][DOUBLE_BUFFERED];
static VkFence			command_buffer_fences[DOUBLE_BUFFERED];
static qboolean			frame_submitted[DOUBLE_BUFFERED];
static bool             radiance_commands_ready[DOUBLE_BUFFERED];
static VkQueryPool		timestamp_query_pool;
static qboolean			timestamps_written[DOUBLE_BUFFERED];
static qboolean			frame_timing_enabled;
static uint64_t			timestamp_mask;
static bool				gpu_measure_active, gpu_measure_written[DOUBLE_BUFFERED];
static double			gpu_measure_ms;
static unsigned int		gpu_measure_samples;
#define GPU_MEASURE_HISTORY_CAPACITY 65536u
static float            gpu_measure_history[GPU_MEASURE_HISTORY_CAPACITY];
/* Optional graphics-stage timing. Queries live in the same fenced slots as
 * whole-frame timing. World/entity ranges can overlap GPU work and must not
 * be summed as though they partition the frame. */
#define GPU_QUERY_STRIDE 22u
static bool             gpu_stage_active, gpu_stage_frame_enabled, gpu_stage_written[DOUBLE_BUFFERED];
static double           gpu_stage_ms[2];
static unsigned int     gpu_stage_samples;
static float            gpu_stage_history[2][GPU_MEASURE_HISTORY_CAPACITY];
static double           gpu_receiver_ms[4];
static unsigned int     gpu_receiver_samples;
static float            gpu_receiver_history[4][GPU_MEASURE_HISTORY_CAPACITY];
/* Horizontal, vertical and copy intervals inside receiver_filter. */
static double           gpu_filter_pass_ms[3];
static unsigned int     gpu_filter_pass_samples;
static float            gpu_filter_pass_history[3][GPU_MEASURE_HISTORY_CAPACITY];
static double           gpu_kru_ms[2];
static unsigned int     gpu_kru_samples;
static float            gpu_kru_history[2][GPU_MEASURE_HISTORY_CAPACITY];
static double           gpu_post_ms[3];
static unsigned int     gpu_post_samples;
static float            gpu_post_history[3][GPU_MEASURE_HISTORY_CAPACITY];
static VkSemaphore		image_aquired_semaphores[DOUBLE_BUFFERED];
static VkSemaphore		draw_complete_semaphores[MAX_SWAP_CHAIN_IMAGES];
static VkImage			swapchain_images[MAX_SWAP_CHAIN_IMAGES];
static VkImageView		swapchain_images_views[MAX_SWAP_CHAIN_IMAGES];
static VkImage			depth_buffer;
static vulkan_memory_t	depth_buffer_memory;
static VkImageView		depth_buffer_view;
static VkImage			ui_depth_buffer;
static vulkan_memory_t	ui_depth_buffer_memory;
static VkImageView		ui_depth_buffer_view;
static vulkan_memory_t	color_buffers_memory[NUM_COLOR_BUFFERS];
static VkImageView		color_buffers_view[NUM_COLOR_BUFFERS];
static vulkan_memory_t	oit_accum_buffer_memory;
static vulkan_memory_t	oit_reveal_buffer_memory;
static VkImageView		oit_accum_buffer_view;
static VkImageView		oit_reveal_buffer_view;
static vulkan_memory_t	mboit_b0_buffer_memory;
static vulkan_memory_t	mboit_moments0_buffer_memory;
static vulkan_memory_t	mboit_color_buffer_memory;
static VkImageView		mboit_b0_buffer_view;
static VkImageView		mboit_moments0_buffer_view;
static VkImageView		mboit_color_buffer_view;
static VkImage			msaa_color_buffer;
static vulkan_memory_t	msaa_color_buffer_memory;
static VkImageView		msaa_color_buffer_view;
static VkDescriptorSet	postprocess_descriptor_set;
static VkImage			ui_color_buffer;
static VkImageView		ui_color_buffer_view;
static vulkan_memory_t	ui_color_buffer_memory;
static VkDescriptorSet	scene_upscale_descriptor_set;
static VkDescriptorSet	wboit_resolve_descriptor_set;
static VkBuffer			palette_colors_buffer;
static VkBufferView		palette_buffer_view;
static VkBuffer			palette_octree_buffer;

static PFN_vkGetInstanceProcAddr					  fpGetInstanceProcAddr;
static PFN_vkGetDeviceProcAddr						  fpGetDeviceProcAddr;
static PFN_vkDestroySurfaceKHR						  fpDestroySurfaceKHR;
static PFN_vkGetPhysicalDeviceSurfaceSupportKHR		  fpGetPhysicalDeviceSurfaceSupportKHR;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR  fpGetPhysicalDeviceSurfaceCapabilitiesKHR;
static PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR fpGetPhysicalDeviceSurfaceCapabilities2KHR;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR		  fpGetPhysicalDeviceSurfaceFormatsKHR;
static PFN_vkGetPhysicalDeviceSurfacePresentModesKHR  fpGetPhysicalDeviceSurfacePresentModesKHR;
static PFN_vkCreateSwapchainKHR						  fpCreateSwapchainKHR;
static PFN_vkSetHdrMetadataEXT						  fpSetHdrMetadataEXT; /* NULL where the device has no way to be told what an HDR picture was made for */
static qboolean									  hdr_metadata_extension;
static PFN_vkDestroySwapchainKHR					  fpDestroySwapchainKHR;
static PFN_vkGetSwapchainImagesKHR					  fpGetSwapchainImagesKHR;
static PFN_vkAcquireNextImageKHR					  fpAcquireNextImageKHR;
static PFN_vkQueuePresentKHR						  fpQueuePresentKHR;
#if defined(VK_KHR_present_wait2)
static PFN_vkWaitForPresent2KHR fpWaitForPresent2KHR;
static uint64_t					current_present_id;
static qboolean					swapchain_present_wait;
#endif
static PFN_vkEnumerateInstanceVersion	  fpEnumerateInstanceVersion;
static PFN_vkGetPhysicalDeviceFeatures2	  fpGetPhysicalDeviceFeatures2;
static PFN_vkGetPhysicalDeviceProperties2 fpGetPhysicalDeviceProperties2;
static PFN_vkGetPhysicalDeviceMemoryProperties2 fpGetPhysicalDeviceMemoryProperties2; /* NULL where the instance has none */
#if defined(VK_EXT_full_screen_exclusive)
static PFN_vkAcquireFullScreenExclusiveModeEXT fpAcquireFullScreenExclusiveModeEXT;
static PFN_vkReleaseFullScreenExclusiveModeEXT fpReleaseFullScreenExclusiveModeEXT;
#endif

#ifdef _DEBUG
static PFN_vkCreateDebugUtilsMessengerEXT fpCreateDebugUtilsMessengerEXT;
PFN_vkSetDebugUtilsObjectNameEXT		  fpSetDebugUtilsObjectNameEXT;

VkDebugUtilsMessengerEXT debug_utils_messenger;

VkBool32 VKAPI_PTR DebugMessageCallback (
	VkDebugUtilsMessageSeverityFlagBitsEXT message_severity, VkDebugUtilsMessageTypeFlagsEXT message_types,
	const VkDebugUtilsMessengerCallbackDataEXT *callback_data, void *user_data)
{
	Sys_Printf ("%s\n", callback_data->pMessage);
	return VK_FALSE;
}
#endif

// Swap chain
static uint32_t current_swapchain_buffer;

// Screenshots
qboolean	take_screenshot = false;
static char screenshot_ext[4];
char		screenshot_imagename[MAX_OSPATH]; // johnfitz -- was [80]
int			screenshot_quality;

task_handle_t prev_end_rendering_task = INVALID_TASK_HANDLE;

#define GET_INSTANCE_PROC_ADDR(entrypoint)                                                              \
	{                                                                                                   \
		fp##entrypoint = (PFN_vk##entrypoint)fpGetInstanceProcAddr (vulkan_instance, "vk" #entrypoint); \
		if (fp##entrypoint == NULL)                                                                     \
			Sys_Error ("vkGetInstanceProcAddr failed to find vk" #entrypoint);                          \
	}

#define GET_GLOBAL_INSTANCE_PROC_ADDR(_var, entrypoint)                                               \
	{                                                                                                 \
		vulkan_globals._var = (PFN_##entrypoint)fpGetInstanceProcAddr (vulkan_instance, #entrypoint); \
		if (vulkan_globals._var == NULL)                                                              \
			Sys_Error ("vkGetInstanceProcAddr failed to find " #entrypoint);                          \
	}

#define GET_DEVICE_PROC_ADDR(entrypoint)                                                                    \
	{                                                                                                       \
		fp##entrypoint = (PFN_vk##entrypoint)fpGetDeviceProcAddr (vulkan_globals.device, "vk" #entrypoint); \
		if (fp##entrypoint == NULL)                                                                         \
			Sys_Error ("vkGetDeviceProcAddr failed to find vk" #entrypoint);                                \
	}

#define GET_GLOBAL_DEVICE_PROC_ADDR(_var, entrypoint)                                                     \
	{                                                                                                     \
		vulkan_globals._var = (PFN_##entrypoint)fpGetDeviceProcAddr (vulkan_globals.device, #entrypoint); \
		if (vulkan_globals._var == NULL)                                                                  \
			Sys_Error ("vkGetDeviceProcAddr failed to find " #entrypoint);                                \
	}

/*
================
VID_Gamma_Init -- call on init
================
*/
static void VID_Gamma_Init (void)
{
	Cvar_RegisterVariable (&vid_gamma);
	Cvar_RegisterVariable (&vid_contrast);
}

/*
======================
VID_GetCurrentWidth
======================
*/
static int VID_GetCurrentWidth (void)
{
	int w = 0, h = 0;
#ifdef USE_SDL3
	SDL_GetWindowSizeInPixels (draw_context, &w, &h);
#else
	SDL_Vulkan_GetDrawableSize (draw_context, &w, &h);
#endif
	return w;
}

/*
=======================
VID_GetCurrentHeight
=======================
*/
static int VID_GetCurrentHeight (void)
{
	int w = 0, h = 0;
#ifdef USE_SDL3
	SDL_GetWindowSizeInPixels (draw_context, &w, &h);
#else
	SDL_Vulkan_GetDrawableSize (draw_context, &w, &h);
#endif
	return h;
}

/*
================
VID_GetCurrentWindowWidth

Window size in points; vid.width / vid.height are in pixels.
================
*/
static int VID_GetCurrentWindowWidth (void)
{
	int w = 0, h = 0;
	SDL_GetWindowSize (draw_context, &w, &h);
	return w;
}

/*
================
VID_GetCurrentWindowHeight
================
*/
static int VID_GetCurrentWindowHeight (void)
{
	int w = 0, h = 0;
	SDL_GetWindowSize (draw_context, &w, &h);
	return h;
}

/*
====================
VID_GetCurrentRefreshRate
====================
*/
static SDL_DisplayMode VID_GetDesktopDisplayMode (void)
{
#ifdef USE_SDL3
	const SDL_DisplayID	   display = draw_context ? SDL_GetDisplayForWindow (draw_context) : SDL_GetPrimaryDisplay ();
	const SDL_DisplayMode *mode = display ? SDL_GetDesktopDisplayMode (display) : NULL;
	if (!mode)
		Sys_Error ("Could not get desktop display mode: %s", SDL_GetError ());
	return *mode;
#else
	const int		display = draw_context ? SDL_GetWindowDisplayIndex (draw_context) : 0;
	SDL_DisplayMode mode;
	if (display < 0 || SDL_GetDesktopDisplayMode (display, &mode) != 0)
		Sys_Error ("Could not get desktop display mode: %s", SDL_GetError ());
	return mode;
#endif
}

static float VID_GetCurrentRefreshRate (void)
{
#ifdef USE_SDL3
	SDL_DisplayID		   current_display;
	const SDL_DisplayMode *mode;

	current_display = SDL_GetDisplayForWindow (draw_context);
	if (current_display == 0)
		current_display = SDL_GetPrimaryDisplay ();

	mode = SDL_GetCurrentDisplayMode (current_display);
	if (!mode)
		return DEFAULT_REFRESHRATE;

	return mode->refresh_rate;
#else
	int				current_display;
	SDL_DisplayMode mode;

	current_display = SDL_GetWindowDisplayIndex (draw_context);
	if (current_display < 0)
		current_display = 0;

	if (SDL_GetCurrentDisplayMode (current_display, &mode) != 0)
		return DEFAULT_REFRESHRATE;

	return mode.refresh_rate;
#endif
}

/*
====================
VID_GetCurrentBPP
====================
*/
static int VID_GetCurrentBPP (void)
{
	const Uint32 pixelFormat = SDL_GetWindowPixelFormat (draw_context);
	return SDL_BITSPERPIXEL (pixelFormat);
}

/*
====================
VID_GetFullscreen

returns true if we are in regular fullscreen or "desktop fullscren"
====================
*/
static qboolean VID_GetFullscreen (void)
{
	return (SDL_GetWindowFlags (draw_context) & SDL_WINDOW_FULLSCREEN) != 0;
}

/*
====================
VID_GetDesktopFullscreen

returns true if we are specifically in "desktop fullscreen" mode
====================
*/
static qboolean VID_GetDesktopFullscreen (void)
{
#ifdef USE_SDL3
	// In SDL3, check if fullscreen mode is NULL (desktop fullscreen) or has a mode (exclusive fullscreen)
	return SDL_GetWindowFullscreenMode (draw_context) == NULL && (SDL_GetWindowFlags (draw_context) & SDL_WINDOW_FULLSCREEN);
#else
	return (SDL_GetWindowFlags (draw_context) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
#endif
}

/*
====================
VID_GetWindow

used by pl_win.c
====================
*/
void *VID_GetWindow (void)
{
	return draw_context;
}

/*
====================
VID_HasMouseOrInputFocus
====================
*/
qboolean VID_HasMouseOrInputFocus (void)
{
	return (SDL_GetWindowFlags (draw_context) & (SDL_WINDOW_MOUSE_FOCUS | SDL_WINDOW_INPUT_FOCUS)) != 0;
}

/*
====================
VID_IsMinimized
====================
*/
qboolean VID_IsMinimized (void)
{
#ifdef USE_SDL3
	return (SDL_GetWindowFlags (draw_context) & SDL_WINDOW_MINIMIZED) != 0;
#else
	return !(SDL_GetWindowFlags (draw_context) & SDL_WINDOW_SHOWN);
#endif
}

/*
================
VID_SDL_GetDisplayMode

Returns a pointer to a SDL_DisplayMode structure with the requested size.
Returns NULL if the size is not available at all.

SDL3: searches the display the window is on (the primary display before the
window exists) and picks the available mode with the closest refresh rate.
SDL2: requires an exact refresh rate match on the primary display.

This is passed to SDL_SetWindowFullscreenMode to specify a pixel format
with the requested bpp. If we didn't care about bpp we could just pass NULL.
================
*/
static const SDL_DisplayMode *VID_SDL_GetDisplayMode (int width, int height, float refreshrate)
{
#ifdef USE_SDL3
	static SDL_DisplayMode result;
	qboolean			   found = false;
	float				   best_dist = FLT_MAX;
	int					   i;

	SDL_DisplayID display = draw_context ? SDL_GetDisplayForWindow (draw_context) : 0;
	if (display == 0)
		display = SDL_GetPrimaryDisplay ();

	int				  count = 0;
	SDL_DisplayMode **modes = (SDL_DisplayMode **)SDL_GetFullscreenDisplayModes (display, &count);
	if (!modes)
		return NULL;

	for (i = 0; i < count; i++)
	{
		const SDL_DisplayMode *mode = modes[i];
		if (mode->w != width || mode->h != height || SDL_BITSPERPIXEL (mode->format) < 24)
			continue;

		const float dist = fabsf (mode->refresh_rate - refreshrate);
		if (dist < best_dist)
		{
			best_dist = dist;
			// copy before SDL_free: the mode structs live inside the same
			// allocation as the returned pointer array
			result = *mode;
			found = true;
		}
	}
	SDL_free (modes);
	return found ? &result : NULL;
#else
	static SDL_DisplayMode mode;
	const int			   sdlmodes = SDL_GetNumDisplayModes (0);
	int					   i;

	for (i = 0; i < sdlmodes; i++)
	{
		if (SDL_GetDisplayMode (0, i, &mode) != 0)
			continue;

		if (mode.w == width && mode.h == height && SDL_BITSPERPIXEL (mode.format) >= 24 && mode.refresh_rate == refreshrate)
		{
			return &mode;
		}
	}
	return NULL;
#endif
}

/*
================
VID_ValidMode
================
*/
static qboolean VID_ValidMode (int width, int height, float refreshrate, qboolean fullscreen)
{
	// Borderless desktop fullscreen uses the current desktop mode.
	if (fullscreen && vid_fullscreen.value == 1 && vid_desktopfullscreen.value)
		return true;

	if (width < 320)
		return false;

	if (height < 200)
		return false;

	if (fullscreen && VID_SDL_GetDisplayMode (width, height, refreshrate) == NULL)
		return false;

	return true;
}

/*
================
VID_SetMode
================
*/
static qboolean VID_SetMode (int width, int height, float refreshrate, qboolean fullscreen)
{
	int	   temp;
	Uint32 flags;
	char   caption[50];
	int	   previous_display;

	// so Con_Printfs don't mess us up by forcing vid and snd updates
	temp = scr_disabled_for_loading;
	scr_disabled_for_loading = true;

	CDAudio_Pause ();
	BGM_Pause ();

	q_snprintf (caption, sizeof (caption), ENGINE_NAME_AND_VER);

	/* Create the window if needed, hidden */
	if (!draw_context)
	{
		flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN;

#ifdef USE_SDL3
		flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif

		if (vid_borderless.value)
			flags |= SDL_WINDOW_BORDERLESS;
		else if (!fullscreen)
			flags |= SDL_WINDOW_RESIZABLE;

#ifdef USE_SDL3
		draw_context = SDL_CreateWindow (caption, width, height, flags);
#else
		draw_context = SDL_CreateWindow (caption, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, width, height, flags);
#endif
		if (!draw_context)
			Sys_Error ("Couldn't create window: %s", SDL_GetError ());

#ifdef USE_SDL3
		previous_display = 0;
#else
		previous_display = -1;
#endif
	}
	else
	{
#ifdef USE_SDL3
		previous_display = SDL_GetDisplayForWindow (draw_context);
#else
		previous_display = SDL_GetWindowDisplayIndex (draw_context);
#endif
	}

	/* Ensure the window is not fullscreen */
	if (VID_GetFullscreen ())
	{
		qboolean ok;
#ifdef USE_SDL3
		ok = SDL_SetWindowFullscreen (draw_context, false);
#else
		ok = SDL_SetWindowFullscreen (draw_context, 0) == 0;
#endif
		if (!ok)
			Sys_Error ("Couldn't set fullscreen state mode: %s", SDL_GetError ());
	}

	/* Set window size and display mode */
	SDL_SetWindowSize (draw_context, width, height);
	if (previous_display >= 0)
		SDL_SetWindowPosition (draw_context, SDL_WINDOWPOS_CENTERED_DISPLAY (previous_display), SDL_WINDOWPOS_CENTERED_DISPLAY (previous_display));
	else
		SDL_SetWindowPosition (draw_context, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

#ifdef USE_SDL3
	// Set fullscreen mode: NULL for desktop fullscreen, specific mode for exclusive fullscreen
	if (vid_fullscreen.value == 1 && vid_desktopfullscreen.value)
		SDL_SetWindowFullscreenMode (draw_context, NULL);
	else
		SDL_SetWindowFullscreenMode (draw_context, VID_SDL_GetDisplayMode (width, height, refreshrate));
	SDL_SetWindowBordered (draw_context, vid_borderless.value ? false : true);
#else
	SDL_SetWindowDisplayMode (draw_context, VID_SDL_GetDisplayMode (width, height, refreshrate));
	SDL_SetWindowBordered (draw_context, vid_borderless.value ? SDL_FALSE : SDL_TRUE);
#endif

	/* Make window fullscreen if needed, and show the window */

	if (fullscreen)
	{
#ifdef USE_SDL3
		if (!SDL_SetWindowFullscreen (draw_context, true))
			Sys_Error ("Couldn't set fullscreen state mode: %s", SDL_GetError ());
#else
		Uint32 fullscreen_flag = (vid_fullscreen.value == 1 && vid_desktopfullscreen.value) ? SDL_WINDOW_FULLSCREEN_DESKTOP : SDL_WINDOW_FULLSCREEN;
		if (SDL_SetWindowFullscreen (draw_context, fullscreen_flag) != 0)
			Sys_Error ("Couldn't set fullscreen state mode: %s", SDL_GetError ());
#endif
	}

	SDL_ShowWindow (draw_context);
	SDL_RaiseWindow (draw_context);

#ifdef USE_SDL3
	// window size, position and fullscreen changes are asynchronous requests
	// on some platforms (X11, Wayland); wait until they are actually applied
	// so the sizes queried below are correct
	SDL_SyncWindow (draw_context);
#endif

	vid.width = VID_GetCurrentWidth ();
	vid.height = VID_GetCurrentHeight ();
	vid.conwidth = vid.width & 0xFFFFFFF8;
	vid.conheight = vid.conwidth * vid.height / vid.width;

	modestate = VID_GetFullscreen () ? MS_FULLSCREEN : MS_WINDOWED;

	CDAudio_Resume ();
	BGM_Resume ();
	scr_disabled_for_loading = temp;

	// fix the leftover Alt from any Alt-Tab or the like that switched us away
	ClearAllStates ();

	vid.recalc_refdef = 1;

	// no pending changes
	vid_changed = false;

	SCR_UpdateRelativeScale ();

	return true;
}

/*
===================
VID_Changed_f -- kristian -- notify us that a value has changed that requires a vid_restart
===================
*/
static void VID_Changed_f (cvar_t *var)
{
	vid_changed = true;
}

/*
===================
VID_FilterChanged_f
===================
*/
static void VID_FilterChanged_f (cvar_t *var)
{
	R_InitSamplers ();
}

/*
===================
VID_FSAAChanged_f
===================
*/
static void VID_FSAAChanged_f (cvar_t *var)
{
	VID_Restart (false);
}

/*
===================
VID_VsyncChanged_f -- vsync only needs the swapchain recreated, apply it immediately
===================
*/
static void VID_VsyncChanged_f (cvar_t *var)
{
	VID_Restart (false);
}

/*
================
VID_Test -- johnfitz -- like vid_restart, but asks for confirmation after switching modes
================
*/
static void VID_Test (void)
{
	int	  old_width, old_height, old_fullscreen;
	float old_refreshrate;

	if (vid_locked || !vid_changed)
		return;
	//
	// now try the switch
	//
	old_width = VID_GetCurrentWindowWidth ();
	old_height = VID_GetCurrentWindowHeight ();
	old_refreshrate = VID_GetCurrentRefreshRate ();
	old_fullscreen = VID_GetFullscreen () ? (vulkan_globals.swap_chain_full_screen_exclusive ? 2 : 1) : 0;
	VID_Restart (true);

	// pop up confirmation dialoge
	if (!SCR_ModalMessage ("Would you like to keep this\nvideo mode? (y/n)\n", 5.0f))
	{
		// revert cvars and mode
		Cvar_SetValueQuick (&vid_width, old_width);
		Cvar_SetValueQuick (&vid_height, old_height);
		Cvar_SetValueQuick (&vid_refreshrate, old_refreshrate);
		Cvar_SetValueQuick (&vid_fullscreen, old_fullscreen);
		VID_Restart (true);
	}
}

/*
================
VID_Unlock -- johnfitz
================
*/
static void VID_Unlock (void)
{
	vid_locked = false;
	VID_SyncCvars ();
}

/*
================
VID_Lock -- ericw

Subsequent changes to vid_* mode settings, and vid_restart commands, will
be ignored until the "vid_unlock" command is run.

Used when changing gamedirs so the current settings override what was saved
in the config.cfg.
================
*/
void VID_Lock (void)
{
	vid_locked = true;
}

//==============================================================================
//
//	Vulkan Stuff
//
//==============================================================================

/*
===============
GL_SetObjectName
===============
*/
void GL_SetObjectName (uint64_t object, VkObjectType object_type, const char *name)
{
#ifdef _DEBUG
	if (fpSetDebugUtilsObjectNameEXT && name)
	{
		ZEROED_STRUCT (VkDebugUtilsObjectNameInfoEXT, nameInfo);
		nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
		nameInfo.objectType = object_type;
		nameInfo.objectHandle = object;
		nameInfo.pObjectName = name;
		fpSetDebugUtilsObjectNameEXT (vulkan_globals.device, &nameInfo);
	};
#endif
}

/*
===============
GL_CreateSurface
===============
*/
static void GL_CreateSurface (void)
{
#ifdef USE_SDL3
	if (!SDL_Vulkan_CreateSurface (draw_context, vulkan_instance, NULL, &vulkan_surface))
		Sys_Error ("Couldn't create Vulkan surface: %s", SDL_GetError ());
#else
	if (!SDL_Vulkan_CreateSurface (draw_context, vulkan_instance, &vulkan_surface))
		Sys_Error ("Couldn't create Vulkan surface: %s", SDL_GetError ());
#endif
}

/*
===============
GL_InitInstance
===============
*/
static void GL_InitInstance (void)
{
	VkResult	 err;
	uint32_t	 i;
	unsigned int sdl_extension_count;
	vulkan_globals.debug_utils = false;

#ifdef USE_SDL3
	const char *const *sdl_extensions = SDL_Vulkan_GetInstanceExtensions (&sdl_extension_count);
	if (!sdl_extensions)
		Sys_Error ("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError ());

	const char **const instance_extensions = Mem_Alloc (sizeof (const char *) * (sdl_extension_count + 5));
	for (i = 0; i < sdl_extension_count; i++)
		instance_extensions[i] = sdl_extensions[i];
#else
	if (!SDL_Vulkan_GetInstanceExtensions (draw_context, &sdl_extension_count, NULL))
		Sys_Error ("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError ());

	const char **const instance_extensions = Mem_Alloc (sizeof (const char *) * (sdl_extension_count + 5));
	if (!SDL_Vulkan_GetInstanceExtensions (draw_context, &sdl_extension_count, instance_extensions))
		Sys_Error ("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError ());
#endif

	uint32_t instance_extension_count;
	err = vkEnumerateInstanceExtensionProperties (NULL, &instance_extension_count, NULL);

	uint32_t additionalExtensionCount = 0;

	vulkan_globals.get_surface_capabilities_2 = false;
	vulkan_globals.get_physical_device_properties_2 = false;
	vulkan_globals.swapchain_colorspace = false;
	if (err == VK_SUCCESS || instance_extension_count > 0)
	{
		VkExtensionProperties *extension_props = (VkExtensionProperties *)Mem_Alloc (sizeof (VkExtensionProperties) * instance_extension_count);
		err = vkEnumerateInstanceExtensionProperties (NULL, &instance_extension_count, extension_props);

		for (i = 0; i < instance_extension_count; ++i)
		{
			if (strcmp (VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, extension_props[i].extensionName) == 0)
				vulkan_globals.get_surface_capabilities_2 = true;
			if (strcmp (VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, extension_props[i].extensionName) == 0)
				vulkan_globals.get_physical_device_properties_2 = true;
			if (strcmp (VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME, extension_props[i].extensionName) == 0)
				vulkan_globals.swapchain_colorspace = true;
#ifdef _DEBUG
			if (strcmp (VK_EXT_DEBUG_UTILS_EXTENSION_NAME, extension_props[i].extensionName) == 0)
				vulkan_globals.debug_utils = true;
#endif
		}

		Mem_Free (extension_props);
	}

	vulkan_globals.vulkan_1_1_available = false;
	fpGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr ();
	GET_INSTANCE_PROC_ADDR (EnumerateInstanceVersion);
	if (fpEnumerateInstanceVersion)
	{
		uint32_t api_version = 0;
		fpEnumerateInstanceVersion (&api_version);
		if (api_version >= VK_MAKE_VERSION (1, 1, 0))
		{
			Con_Printf ("Using Vulkan 1.1\n");
			vulkan_globals.vulkan_1_1_available = true;
		}
	}

	ZEROED_STRUCT (VkApplicationInfo, application_info);
	application_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	application_info.pApplicationName = "vkQuake";
	application_info.applicationVersion = 1;
	application_info.pEngineName = "vkQuake";
	application_info.engineVersion = 1;
	application_info.apiVersion = vulkan_globals.vulkan_1_1_available ? VK_MAKE_VERSION (1, 1, 0) : VK_MAKE_VERSION (1, 0, 0);

	ZEROED_STRUCT (VkInstanceCreateInfo, instance_create_info);
	instance_create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	instance_create_info.pApplicationInfo = &application_info;
	instance_create_info.ppEnabledExtensionNames = instance_extensions;

	if (vulkan_globals.get_surface_capabilities_2)
		instance_extensions[sdl_extension_count + additionalExtensionCount++] = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
	if (vulkan_globals.get_physical_device_properties_2)
		instance_extensions[sdl_extension_count + additionalExtensionCount++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
	/* Without it a surface names no colours but an ordinary screen's. */
	if (vulkan_globals.swapchain_colorspace)
		instance_extensions[sdl_extension_count + additionalExtensionCount++] = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;

#ifdef _DEBUG
	if (vulkan_globals.debug_utils)
		instance_extensions[sdl_extension_count + additionalExtensionCount++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;

	const VkValidationFeatureEnableEXT sync_validation_enables[] = {
		VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT,
	};
	const VkValidationFeatureEnableEXT gpu_validation_enables[] = {
		VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT,
		VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_RESERVE_BINDING_SLOT_EXT,
	};
	const VkValidationFeatureDisableEXT gpu_validation_disables[] = {
		VK_VALIDATION_FEATURE_DISABLE_CORE_CHECKS_EXT,
		VK_VALIDATION_FEATURE_DISABLE_API_PARAMETERS_EXT,
		VK_VALIDATION_FEATURE_DISABLE_OBJECT_LIFETIMES_EXT,
		VK_VALIDATION_FEATURE_DISABLE_THREAD_SAFETY_EXT,
	};

	ZEROED_STRUCT (VkValidationFeaturesEXT, validation_features);
	const char *const layer_names[] = {"VK_LAYER_KHRONOS_validation"};
	if (vulkan_globals.validation)
	{
		Con_Printf ("Using VK_LAYER_KHRONOS_validation\n");
		instance_create_info.enabledLayerCount = 1;
		instance_create_info.ppEnabledLayerNames = layer_names;
		if (vulkan_globals.validation >= 2)
		{
			instance_extensions[sdl_extension_count + additionalExtensionCount++] = VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME;
			validation_features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
			if (vulkan_globals.validation == 2)
			{
				validation_features.enabledValidationFeatureCount = countof (sync_validation_enables);
				validation_features.pEnabledValidationFeatures = sync_validation_enables;
			}
			else
			{
				validation_features.enabledValidationFeatureCount = countof (gpu_validation_enables);
				validation_features.pEnabledValidationFeatures = gpu_validation_enables;
				validation_features.disabledValidationFeatureCount = countof (gpu_validation_disables);
				validation_features.pDisabledValidationFeatures = gpu_validation_disables;
			}
			instance_create_info.pNext = &validation_features;
		}
	}
#endif

	instance_create_info.enabledExtensionCount = sdl_extension_count + additionalExtensionCount;

	err = vkCreateInstance (&instance_create_info, NULL, &vulkan_instance);
	if (err != VK_SUCCESS)
		Sys_Error ("Couldn't create Vulkan instance with code %i", (int)err);

#ifdef _DEBUG
	if (vulkan_globals.validation == 2)
		Con_Printf (" VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT\n");
	else if (vulkan_globals.validation == 3)
	{
		Con_Printf (" VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT\n");
		Con_Printf (" VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_RESERVE_BINDING_SLOT_EXT\n");
		Con_Printf (" VK_VALIDATION_FEATURE_DISABLE_CORE_CHECKS_EXT\n");
		Con_Printf (" VK_VALIDATION_FEATURE_DISABLE_API_PARAMETERS_EXT\n");
		Con_Printf (" VK_VALIDATION_FEATURE_DISABLE_OBJECT_LIFETIMES_EXT\n");
		Con_Printf (" VK_VALIDATION_FEATURE_DISABLE_THREAD_SAFETY_EXT\n");
	}
#endif

	GL_CreateSurface ();

	GET_INSTANCE_PROC_ADDR (GetDeviceProcAddr);
	GET_INSTANCE_PROC_ADDR (DestroySurfaceKHR);
	GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceSurfaceSupportKHR);
	GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceSurfaceCapabilitiesKHR);
	GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceSurfaceFormatsKHR);
	GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceSurfacePresentModesKHR);
	GET_INSTANCE_PROC_ADDR (GetSwapchainImagesKHR);

	if (vulkan_globals.get_physical_device_properties_2)
	{
		GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceProperties2);
		GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceFeatures2);
		/* Only the memory budget asks for it, so its absence is not an error. */
		fpGetPhysicalDeviceMemoryProperties2 =
			(PFN_vkGetPhysicalDeviceMemoryProperties2)fpGetInstanceProcAddr (vulkan_instance, "vkGetPhysicalDeviceMemoryProperties2");
		if (!fpGetPhysicalDeviceMemoryProperties2)
			fpGetPhysicalDeviceMemoryProperties2 =
				(PFN_vkGetPhysicalDeviceMemoryProperties2)fpGetInstanceProcAddr (vulkan_instance, "vkGetPhysicalDeviceMemoryProperties2KHR");
	}

	if (vulkan_globals.get_surface_capabilities_2)
		GET_INSTANCE_PROC_ADDR (GetPhysicalDeviceSurfaceCapabilities2KHR);

	Con_Printf ("Instance extensions:\n");
	for (i = 0; i < (sdl_extension_count + additionalExtensionCount); ++i)
		Con_Printf (" %s\n", instance_extensions[i]);
	Con_Printf ("\n");

#ifdef _DEBUG
	if (vulkan_globals.validation && vulkan_globals.debug_utils)
	{
		Con_Printf ("Creating debug report callback\n");
		GET_INSTANCE_PROC_ADDR (CreateDebugUtilsMessengerEXT);
		if (fpCreateDebugUtilsMessengerEXT)
		{
			ZEROED_STRUCT (VkDebugUtilsMessengerCreateInfoEXT, debug_utils_messenger_create_info);
			debug_utils_messenger_create_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
			debug_utils_messenger_create_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
			debug_utils_messenger_create_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
			debug_utils_messenger_create_info.pfnUserCallback = DebugMessageCallback;

			err = fpCreateDebugUtilsMessengerEXT (vulkan_instance, &debug_utils_messenger_create_info, NULL, &debug_utils_messenger);
			if (err != VK_SUCCESS)
				Sys_Error ("Could not create debug report callback with code %i", (int)err);
		}
	}
#endif

	Mem_Free ((void *)instance_extensions);
}

enum
{
	DRIVER_ID_AMD_PROPRIETARY = 1,
	DRIVER_ID_AMD_OPEN_SOURCE = 2,
	DRIVER_ID_MESA_RADV = 3,
	DRIVER_ID_NVIDIA_PROPRIETARY = 4,
	DRIVER_ID_INTEL_PROPRIETARY_WINDOWS = 5,
	DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6,
	DRIVER_ID_IMAGINATION_PROPRIETARY = 7,
	DRIVER_ID_QUALCOMM_PROPRIETARY = 8,
	DRIVER_ID_ARM_PROPRIETARY = 9,
	DRIVER_ID_GOOGLE_SWIFTSHADER = 10,
	DRIVER_ID_GGP_PROPRIETARY = 11,
	DRIVER_ID_BROADCOM_PROPRIETARY = 12,
	DRIVER_ID_MESA_LLVMPIPE = 13,
	DRIVER_ID_MOLTENVK = 14,
	DRIVER_ID_COREAVI_PROPRIETARY = 15,
	DRIVER_ID_JUICE_PROPRIETARY = 16,
	DRIVER_ID_VERISILICON_PROPRIETARY = 17,
	DRIVER_ID_MESA_TURNIP = 18,
	DRIVER_ID_MESA_V3DV = 19,
	DRIVER_ID_MESA_PANVK = 20,
	DRIVER_ID_SAMSUNG_PROPRIETARY = 21,
	DRIVER_ID_MESA_VENUS = 22,
};

/*
===============
GetDeviceVendorFromDriverProperties
===============
*/
static const char *GetDeviceVendorFromDriverProperties (VkPhysicalDeviceDriverProperties *driver_properties)
{
	switch ((int)driver_properties->driverID)
	{
	case DRIVER_ID_AMD_PROPRIETARY:
	case DRIVER_ID_AMD_OPEN_SOURCE:
	case DRIVER_ID_MESA_RADV:
		return "AMD";
	case DRIVER_ID_NVIDIA_PROPRIETARY:
		return "NVIDIA";
	case DRIVER_ID_INTEL_PROPRIETARY_WINDOWS:
	case DRIVER_ID_INTEL_OPEN_SOURCE_MESA:
		return "Intel";
	case DRIVER_ID_IMAGINATION_PROPRIETARY:
		return "ImgTec";
	case DRIVER_ID_QUALCOMM_PROPRIETARY:
	case DRIVER_ID_MESA_TURNIP:
		return "Qualcomm";
	case DRIVER_ID_ARM_PROPRIETARY:
	case DRIVER_ID_MESA_PANVK:
		return "ARM";
	case DRIVER_ID_GOOGLE_SWIFTSHADER:
	case DRIVER_ID_GGP_PROPRIETARY:
		return "Google";
	case DRIVER_ID_BROADCOM_PROPRIETARY:
		return "Broadcom";
	case DRIVER_ID_MESA_V3DV:
		return "Raspberry Pi";
	case DRIVER_ID_MESA_LLVMPIPE:
	case DRIVER_ID_MESA_VENUS:
		return "MESA";
	case DRIVER_ID_MOLTENVK:
		return "MoltenVK";
	case DRIVER_ID_SAMSUNG_PROPRIETARY:
		return "Samsung";
	default:
		return NULL;
	}
}

/*
===============
GetDeviceVendorFromDeviceProperties
===============
*/
static const char *GetDeviceVendorFromDeviceProperties (void)
{
	switch (vulkan_globals.device_properties.vendorID)
	{
	case 0x8086:
		return "Intel";
	case 0x10DE:
		return "NVIDIA";
	case 0x1002:
		return "AMD";
	case 0x1010:
		return "ImgTec";
	case 0x13B5:
		return "ARM";
	case 0x5143:
		return "Qualcomm";
	}

	return NULL;
}

#if defined(VK_KHR_fragment_shading_rate)
static VkSampleCountFlags GL_FragmentShadingRate2x2Samples (void)
{
	const PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR get_rates =
		(PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR)fpGetInstanceProcAddr (vulkan_instance, "vkGetPhysicalDeviceFragmentShadingRatesKHR");
	uint32_t count = 0;
	if (!get_rates || get_rates (vulkan_physical_device, &count, NULL) != VK_SUCCESS || !count)
		return 0;
	VkPhysicalDeviceFragmentShadingRateKHR *rates = Mem_Alloc (count * sizeof (*rates));
	if (!rates)
		return 0;
	for (uint32_t i = 0; i < count; ++i)
		rates[i] = (VkPhysicalDeviceFragmentShadingRateKHR){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR};
	VkSampleCountFlags samples = 0;
	if (get_rates (vulkan_physical_device, &count, rates) == VK_SUCCESS)
		for (uint32_t i = 0; i < count; ++i)
			if (rates[i].fragmentSize.width == 2 && rates[i].fragmentSize.height == 2)
				samples |= rates[i].sampleCounts;
	Mem_Free (rates);
	return samples;
}
#endif

/*
===============
GL_InitDevice
===============
*/
static void GL_InitDevice (void)
{
	VkResult err;
	uint32_t i;
	int		 arg_index;
	int		 device_index = 0;

	qboolean subgroup_size_control = false;

	uint32_t physical_device_count;
	err = vkEnumeratePhysicalDevices (vulkan_instance, &physical_device_count, NULL);
	if (err != VK_SUCCESS || physical_device_count == 0)
		Sys_Error ("Couldn't find any Vulkan devices with code %i", (int)err);

	arg_index = COM_CheckParm ("-device");
	if (arg_index && (arg_index < (com_argc - 1)))
	{
		const char *device_num = com_argv[arg_index + 1];
		device_index = CLAMP (0, atoi (device_num) - 1, (int)physical_device_count - 1);
	}

	VkPhysicalDevice *physical_devices = (VkPhysicalDevice *)Mem_Alloc (sizeof (VkPhysicalDevice) * physical_device_count);
	vkEnumeratePhysicalDevices (vulkan_instance, &physical_device_count, physical_devices);
	if (!arg_index)
	{
		// If no device was specified by command line pick first discrete GPU
		for (i = 0; i < physical_device_count; ++i)
		{
			VkPhysicalDeviceProperties device_properties;
			vkGetPhysicalDeviceProperties (physical_devices[i], &device_properties);
			if (device_properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			{
				device_index = (int)i;
				break;
			}
		}
	}
	vulkan_physical_device = physical_devices[device_index];
	Mem_Free (physical_devices);

	qboolean found_swapchain_extension = false;
	vulkan_globals.dedicated_allocation = false;
	vulkan_globals.memory_budget = false;
	vulkan_globals.full_screen_exclusive = false;
	vulkan_globals.swap_chain_full_screen_acquired = false;
	vulkan_globals.screen_effects_sops = false;
	vulkan_globals.shader_float16 = false;
	vulkan_globals.ray_query = false;
	qboolean push_descriptor = false;

	vkGetPhysicalDeviceMemoryProperties (vulkan_physical_device, &vulkan_globals.memory_properties);
	vkGetPhysicalDeviceProperties (vulkan_physical_device, &vulkan_globals.device_properties);

	qboolean shader_float16_available = false;
	qboolean shader_atomic_int64_available = false;
	qboolean driver_properties_available = false;
	qboolean present_id = false;
	qboolean present_wait = false;
	qboolean descriptor_indexing_available = false;
#if defined(VK_KHR_fragment_shading_rate)
	qboolean fragment_shading_rate_available = false;
	qboolean create_renderpass2_available = false;
	vulkan_globals.fragment_shading_rate_2x2_samples = 0;
	vulkan_globals.vk_cmd_set_fragment_shading_rate = NULL;
#endif
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	qboolean mesh_shader_extension = false;
	qboolean spirv_1_4_extension = false;
	qboolean shader_float_controls_extension = false;
#endif
	uint32_t device_extension_count;
	err = vkEnumerateDeviceExtensionProperties (vulkan_physical_device, NULL, &device_extension_count, NULL);

	if (err == VK_SUCCESS || device_extension_count > 0)
	{
		VkExtensionProperties *device_extensions = (VkExtensionProperties *)Mem_Alloc (sizeof (VkExtensionProperties) * device_extension_count);
		err = vkEnumerateDeviceExtensionProperties (vulkan_physical_device, NULL, &device_extension_count, device_extensions);

		for (i = 0; i < device_extension_count; ++i)
		{
			if (strcmp (VK_EXT_HDR_METADATA_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				hdr_metadata_extension = true;
			if (strcmp (VK_KHR_SWAPCHAIN_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				found_swapchain_extension = true;
			if (strcmp (VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				vulkan_globals.dedicated_allocation = true;
			if (fpGetPhysicalDeviceMemoryProperties2 && strcmp (VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				vulkan_globals.memory_budget = true;
			if (vulkan_globals.get_physical_device_properties_2 && strcmp (VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				driver_properties_available = true;
			if (strcmp (VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				subgroup_size_control = true;
#if defined(VK_EXT_full_screen_exclusive)
			if (strcmp (VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				vulkan_globals.full_screen_exclusive = true;
#endif
			if (strcmp (VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				shader_float16_available = true;
			if (strcmp (VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				shader_atomic_int64_available = true;
			if (strcmp (VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				push_descriptor = true;
			if (strcmp (VK_KHR_RAY_QUERY_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				vulkan_globals.ray_query = true;
			if (strcmp (VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				descriptor_indexing_available = true;
#if defined(VK_KHR_fragment_shading_rate)
			if (strcmp (VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				fragment_shading_rate_available = true;
			if (strcmp (VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				create_renderpass2_available = true;
#endif
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
			if (strcmp (VK_EXT_MESH_SHADER_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				mesh_shader_extension = true;
			if (strcmp (VK_KHR_SPIRV_1_4_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				spirv_1_4_extension = true;
			if (strcmp (VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				shader_float_controls_extension = true;
#endif
#if defined(VK_KHR_present_wait2)
			if (strcmp (VK_KHR_PRESENT_ID_2_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				present_id = true;
			if (strcmp (VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME, device_extensions[i].extensionName) == 0)
				present_wait = true;
#endif
		}

		Mem_Free (device_extensions);
	}

	const char *vendor = NULL;
	ZEROED_STRUCT (VkPhysicalDeviceDriverProperties, driver_properties);
	if (driver_properties_available)
	{
		driver_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;

		ZEROED_STRUCT (VkPhysicalDeviceProperties2, physical_device_properties_2);
		physical_device_properties_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		physical_device_properties_2.pNext = &driver_properties;
		fpGetPhysicalDeviceProperties2 (vulkan_physical_device, &physical_device_properties_2);

		vendor = GetDeviceVendorFromDriverProperties (&driver_properties);
	}

	if (!vendor)
		vendor = GetDeviceVendorFromDeviceProperties ();

	if (vendor)
		Con_Printf ("Vendor: %s\n", vendor);
	else
		Con_Printf ("Vendor: Unknown (0x%x)\n", vulkan_globals.device_properties.vendorID);

	Con_Printf ("Device: %s\n", vulkan_globals.device_properties.deviceName);

	if (driver_properties_available)
		Con_Printf ("Driver: %s %s\n", driver_properties.driverName, driver_properties.driverInfo);

	if (!found_swapchain_extension)
		Sys_Error ("Couldn't find %s extension", VK_KHR_SWAPCHAIN_EXTENSION_NAME);

	qboolean found_graphics_queue = false;

	uint32_t vulkan_queue_count;
	vkGetPhysicalDeviceQueueFamilyProperties (vulkan_physical_device, &vulkan_queue_count, NULL);
	if (vulkan_queue_count == 0)
	{
		Sys_Error ("Couldn't find any Vulkan queues");
	}

	VkQueueFamilyProperties *queue_family_properties = (VkQueueFamilyProperties *)Mem_Alloc (vulkan_queue_count * sizeof (VkQueueFamilyProperties));
	vkGetPhysicalDeviceQueueFamilyProperties (vulkan_physical_device, &vulkan_queue_count, queue_family_properties);

	// Iterate over each queue to learn whether it supports presenting:
	VkBool32 *queue_supports_present = (VkBool32 *)Mem_Alloc (vulkan_queue_count * sizeof (VkBool32));
	for (i = 0; i < vulkan_queue_count; ++i)
		fpGetPhysicalDeviceSurfaceSupportKHR (vulkan_physical_device, i, vulkan_surface, &queue_supports_present[i]);

	for (i = 0; i < vulkan_queue_count; ++i)
	{
		if (((queue_family_properties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) && queue_supports_present[i])
		{
			found_graphics_queue = true;
			vulkan_globals.gfx_queue_family_index = i;
			const uint32_t bits = queue_family_properties[i].timestampValidBits;
			timestamp_mask = bits ? UINT64_MAX >> (64 - bits) : 0;
			break;
		}
	}

	Mem_Free (queue_supports_present);
	Mem_Free (queue_family_properties);

	if (!found_graphics_queue)
		Sys_Error ("Couldn't find graphics queue");

	float queue_priorities[] = {0.0};
	ZEROED_STRUCT (VkDeviceQueueCreateInfo, queue_create_info);
	queue_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queue_create_info.queueFamilyIndex = vulkan_globals.gfx_queue_family_index;
	queue_create_info.queueCount = 1;
	queue_create_info.pQueuePriorities = queue_priorities;

	ZEROED_STRUCT (VkPhysicalDeviceSubgroupProperties, physical_device_subgroup_properties);
	ZEROED_STRUCT (VkPhysicalDeviceSubgroupSizeControlPropertiesEXT, physical_device_subgroup_size_control_properties);
	ZEROED_STRUCT (VkPhysicalDeviceSubgroupSizeControlFeaturesEXT, subgroup_size_control_features);
	ZEROED_STRUCT (VkPhysicalDeviceBufferDeviceAddressFeaturesKHR, buffer_device_address_features);
	ZEROED_STRUCT (VkPhysicalDeviceAccelerationStructureFeaturesKHR, acceleration_structure_features);
	ZEROED_STRUCT (VkPhysicalDeviceRayQueryFeaturesKHR, ray_query_features);
	ZEROED_STRUCT (VkPhysicalDeviceDescriptorIndexingFeatures, descriptor_indexing_features);
	ZEROED_STRUCT (VkPhysicalDeviceShaderFloat16Int8Features, shader_float16_features);
	ZEROED_STRUCT (VkPhysicalDeviceShaderAtomicInt64Features, shader_atomic_int64_features);
#if defined(VK_KHR_fragment_shading_rate)
	ZEROED_STRUCT (VkPhysicalDeviceFragmentShadingRateFeaturesKHR, fragment_shading_rate_features);
#endif
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	ZEROED_STRUCT (VkPhysicalDeviceMeshShaderFeaturesEXT, mesh_shader_features);
	ZEROED_STRUCT (VkPhysicalDeviceMeshShaderPropertiesEXT, mesh_shader_properties);
	mesh_shader_extension = mesh_shader_extension && spirv_1_4_extension && shader_float_controls_extension;
#endif
#if defined(VK_KHR_present_wait2)
	ZEROED_STRUCT (VkPhysicalDevicePresentId2FeaturesKHR, present_id_features);
	ZEROED_STRUCT (VkPhysicalDevicePresentWait2FeaturesKHR, present_wait_features);
#endif
	memset (&vulkan_globals.physical_device_acceleration_structure_properties, 0, sizeof (vulkan_globals.physical_device_acceleration_structure_properties));
	if (vulkan_globals.vulkan_1_1_available)
	{
		ZEROED_STRUCT (VkPhysicalDeviceProperties2KHR, physical_device_properties_2);
		physical_device_properties_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		void **device_properties_next = &physical_device_properties_2.pNext;

#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
		if (mesh_shader_extension)
		{
			mesh_shader_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
			CHAIN_PNEXT (device_properties_next, mesh_shader_properties);
		}
#endif

		if (subgroup_size_control)
		{
			physical_device_subgroup_size_control_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES_EXT;
			CHAIN_PNEXT (device_properties_next, physical_device_subgroup_size_control_properties);
			physical_device_subgroup_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
			CHAIN_PNEXT (device_properties_next, physical_device_subgroup_properties);
		}
		if (vulkan_globals.ray_query)
		{
			vulkan_globals.physical_device_acceleration_structure_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
			CHAIN_PNEXT (device_properties_next, vulkan_globals.physical_device_acceleration_structure_properties);
		}

		fpGetPhysicalDeviceProperties2 (vulkan_physical_device, &physical_device_properties_2);

		ZEROED_STRUCT (VkPhysicalDeviceFeatures2, physical_device_features_2);
		physical_device_features_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		void **device_features_next = &physical_device_features_2.pNext;

#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
		if (mesh_shader_extension)
		{
			mesh_shader_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
			CHAIN_PNEXT (device_features_next, mesh_shader_features);
		}
#endif

		if (shader_float16_available)
		{
			shader_float16_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
			CHAIN_PNEXT (device_features_next, shader_float16_features);
		}
		if (shader_atomic_int64_available)
		{
			shader_atomic_int64_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES;
			CHAIN_PNEXT (device_features_next, shader_atomic_int64_features);
		}
#if defined(VK_KHR_fragment_shading_rate)
		if (fragment_shading_rate_available && create_renderpass2_available)
		{
			fragment_shading_rate_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, fragment_shading_rate_features);
		}
#endif

		if (subgroup_size_control)
		{
			subgroup_size_control_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT;
			CHAIN_PNEXT (device_features_next, subgroup_size_control_features);
		}
		if (vulkan_globals.ray_query)
		{
			buffer_device_address_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, buffer_device_address_features);
			acceleration_structure_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, acceleration_structure_features);
			ray_query_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, ray_query_features);
		}
		if (descriptor_indexing_available)
		{
			descriptor_indexing_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
			CHAIN_PNEXT (device_features_next, descriptor_indexing_features);
		}
#if defined(VK_KHR_present_wait2)
		if (present_id && present_wait)
		{
			present_id_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, present_id_features);
			present_wait_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR;
			CHAIN_PNEXT (device_features_next, present_wait_features);
		}
#endif

		fpGetPhysicalDeviceFeatures2 (vulkan_physical_device, &physical_device_features_2);
		vulkan_globals.device_features = physical_device_features_2.features;
	}
	else
		vkGetPhysicalDeviceFeatures (vulkan_physical_device, &vulkan_globals.device_features);

	vulkan_globals.descriptor_indexing = descriptor_indexing_available &&
		descriptor_indexing_features.shaderSampledImageArrayNonUniformIndexing &&
		descriptor_indexing_features.descriptorBindingSampledImageUpdateAfterBind &&
		descriptor_indexing_features.descriptorBindingPartiallyBound;
	if (vulkan_globals.descriptor_indexing)
		Con_Printf ("Using bindless descriptor indexing\n");

#ifdef __APPLE__ // MoltenVK lies about this
	vulkan_globals.device_features.sampleRateShading = false;
#endif

	vulkan_globals.shader_float16 = shader_float16_features.shaderFloat16;
	if (vulkan_globals.shader_float16)
		Con_Printf ("Using FP16 shader arithmetic\n");

	vulkan_globals.screen_effects_sops =
		vulkan_globals.vulkan_1_1_available && subgroup_size_control && subgroup_size_control_features.subgroupSizeControl &&
		subgroup_size_control_features.computeFullSubgroups && ((physical_device_subgroup_properties.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0) &&
		((physical_device_subgroup_properties.supportedOperations & VK_SUBGROUP_FEATURE_SHUFFLE_BIT) != 0)
		// Shader only supports subgroup sizes from 4 to 64. 128 can't be supported because Vulkan spec states that workgroup size
		// in x dimension must be a multiple of the subgroup size for VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT_EXT.
		&& (physical_device_subgroup_size_control_properties.minSubgroupSize >= 4) && (physical_device_subgroup_size_control_properties.maxSubgroupSize <= 64);
	if (vulkan_globals.screen_effects_sops)
		Con_Printf ("Using subgroup operations\n");

	vulkan_globals.ray_query = vulkan_globals.ray_query && push_descriptor && acceleration_structure_features.accelerationStructure &&
							   ray_query_features.rayQuery && buffer_device_address_features.bufferDeviceAddress;
	if (vulkan_globals.ray_query)
		Con_Printf ("Using ray queries\n");

#if defined(VK_EXT_mesh_shader)
	vulkan_globals.mesh_shader = false;
	vulkan_globals.mesh_shader_max_workgroups = 0;
	vulkan_globals.task_shader = false;
	vulkan_globals.task_shader_max_workgroups = 0;
	vulkan_globals.vk_cmd_draw_mesh_tasks = NULL;
#if defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	// The engine requests Vulkan 1.1, so enable SPIR-V 1.4 and its float
	// controls dependency as extensions even on newer physical devices.
	vulkan_globals.mesh_shader = vulkan_globals.vulkan_1_1_available && mesh_shader_extension && mesh_shader_features.meshShader &&
		mesh_shader_properties.maxMeshOutputVertices >= BSP_MESHLET_MAX_VERTICES &&
		mesh_shader_properties.maxMeshOutputPrimitives >= BSP_MESHLET_MAX_TRIANGLES && mesh_shader_properties.maxMeshWorkGroupInvocations >= 32 &&
		mesh_shader_properties.maxMeshWorkGroupSize[0] >= 32 && mesh_shader_properties.maxMeshWorkGroupCount[0] > 0 &&
		mesh_shader_properties.maxMeshWorkGroupTotalCount > 0 && mesh_shader_properties.maxMeshSharedMemorySize >= 1024 &&
		mesh_shader_properties.maxMeshOutputMemorySize >= 8192 && mesh_shader_properties.maxMeshOutputComponents >= 9 &&
		vulkan_globals.device_properties.limits.maxBoundDescriptorSets >= 5 &&
		vulkan_globals.device_properties.limits.maxPerStageDescriptorStorageBuffers >= 4 &&
		vulkan_globals.device_properties.limits.maxDescriptorSetStorageBuffers >= 4;
	if (vulkan_globals.mesh_shader)
		vulkan_globals.mesh_shader_max_workgroups = q_min (mesh_shader_properties.maxMeshWorkGroupCount[0], mesh_shader_properties.maxMeshWorkGroupTotalCount);
#if defined(HAVE_WORLD_TASK_SHADER)
	// One task workgroup considers up to 32 meshlets and emits at most 32
	// mesh workgroups. Check both task draw limits and emitted mesh limits.
	vulkan_globals.task_shader = vulkan_globals.mesh_shader && mesh_shader_features.taskShader &&
		mesh_shader_properties.maxTaskWorkGroupInvocations >= 32 && mesh_shader_properties.maxTaskWorkGroupSize[0] >= 32 &&
		mesh_shader_properties.maxTaskWorkGroupCount[0] > 0 && mesh_shader_properties.maxTaskWorkGroupTotalCount > 0 &&
		mesh_shader_properties.maxMeshWorkGroupCount[0] >= 32 && mesh_shader_properties.maxMeshWorkGroupTotalCount >= 32 &&
		mesh_shader_properties.maxTaskPayloadSize >= 128 && mesh_shader_properties.maxTaskSharedMemorySize >= 1024 &&
		mesh_shader_properties.maxTaskPayloadAndSharedMemorySize >= 1152 &&
		mesh_shader_properties.maxMeshPayloadAndSharedMemorySize >= 1152 && mesh_shader_properties.maxMeshPayloadAndOutputMemorySize >= 8320;
	if (vulkan_globals.task_shader)
		vulkan_globals.task_shader_max_workgroups = q_min (mesh_shader_properties.maxTaskWorkGroupCount[0], mesh_shader_properties.maxTaskWorkGroupTotalCount);
#endif
#endif
#endif

	vulkan_globals.present_wait = false;
#if defined(VK_KHR_present_wait2)
	vulkan_globals.present_wait = vulkan_globals.vulkan_1_1_available && vulkan_globals.get_surface_capabilities_2 && present_id && present_wait &&
								  present_id_features.presentId2 && present_wait_features.presentWait2;
	if (vulkan_globals.present_wait)
		Con_Printf ("Using present wait\n");
#endif

	const char *device_extensions[32] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
	uint32_t	numEnabledExtensions = 1;
	vulkan_globals.kru_supported = shader_atomic_int64_features.shaderBufferInt64Atomics &&
		vulkan_globals.device_features.shaderInt64 && vulkan_globals.device_features.shaderStorageImageExtendedFormats;
	const VkFormat kru_formats[] = {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
	for (size_t i = 0; vulkan_globals.kru_supported && i < countof (kru_formats); ++i)
	{
		VkFormatProperties format;
		vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, kru_formats[i], &format);
		const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
			(kru_formats[i] == VK_FORMAT_R16G16B16A16_SFLOAT ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT : 0);
		vulkan_globals.kru_supported = (format.optimalTilingFeatures & features) == features;
	}
	if (vulkan_globals.kru_supported)
		device_extensions[numEnabledExtensions++] = VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME;
	if (vulkan_globals.shader_float16)
		device_extensions[numEnabledExtensions++] = VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME;
	if (vulkan_globals.dedicated_allocation)
	{
		device_extensions[numEnabledExtensions++] = VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME;
	}
	if (vulkan_globals.memory_budget)
		device_extensions[numEnabledExtensions++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
	if (vulkan_globals.screen_effects_sops)
		device_extensions[numEnabledExtensions++] = VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME;
#if defined(VK_EXT_full_screen_exclusive)
	if (vulkan_globals.full_screen_exclusive)
		device_extensions[numEnabledExtensions++] = VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME;
#endif
	if (hdr_metadata_extension)
		device_extensions[numEnabledExtensions++] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
#if defined(VK_KHR_present_wait2)
	if (vulkan_globals.present_wait)
	{
		device_extensions[numEnabledExtensions++] = VK_KHR_PRESENT_ID_2_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME;
	}
#endif
	if (vulkan_globals.ray_query)
	{
		device_extensions[numEnabledExtensions++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_SPIRV_1_4_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_RAY_QUERY_EXTENSION_NAME;
	}
	if (vulkan_globals.descriptor_indexing && !vulkan_globals.ray_query)
		device_extensions[numEnabledExtensions++] = VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME;
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	const uint32_t extensions_without_mesh = numEnabledExtensions;
	if (vulkan_globals.mesh_shader)
	{
		// The ray-query extension list already includes both dependencies.
		if (!vulkan_globals.ray_query)
		{
			device_extensions[numEnabledExtensions++] = VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME;
			device_extensions[numEnabledExtensions++] = VK_KHR_SPIRV_1_4_EXTENSION_NAME;
		}
		device_extensions[numEnabledExtensions++] = VK_EXT_MESH_SHADER_EXTENSION_NAME;
	}
#endif
#if defined(VK_KHR_fragment_shading_rate)
	const uint32_t extensions_without_shading_rate = numEnabledExtensions;
	if (vulkan_globals.ray_query && fragment_shading_rate_features.pipelineFragmentShadingRate)
		vulkan_globals.fragment_shading_rate_2x2_samples = GL_FragmentShadingRate2x2Samples ();
	if (vulkan_globals.fragment_shading_rate_2x2_samples)
	{
		// The engine requests Vulkan 1.1, so renderpass2 is an extension dependency.
		device_extensions[numEnabledExtensions++] = VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME;
		device_extensions[numEnabledExtensions++] = VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME;
	}
#endif

	const VkBool32 extended_format_support = vulkan_globals.device_features.shaderStorageImageExtendedFormats;
	const VkBool32 independent_blend = vulkan_globals.device_features.independentBlend;
	const VkBool32 sampler_anisotropic = vulkan_globals.device_features.samplerAnisotropy;

	ZEROED_STRUCT (VkPhysicalDeviceFeatures, device_features);
	device_features.shaderStorageImageExtendedFormats = extended_format_support;
	device_features.shaderInt64 = vulkan_globals.kru_supported;
	device_features.independentBlend = independent_blend;
	device_features.samplerAnisotropy = sampler_anisotropic;
	device_features.sampleRateShading = vulkan_globals.device_features.sampleRateShading;
	device_features.fillModeNonSolid = vulkan_globals.device_features.fillModeNonSolid;
	device_features.multiDrawIndirect = vulkan_globals.device_features.multiDrawIndirect;
	device_features.geometryShader = vulkan_globals.device_features.geometryShader;
	device_features.textureCompressionBC = vulkan_globals.device_features.textureCompressionBC;
	vulkan_globals.texture_compression_bc = (device_features.textureCompressionBC == VK_TRUE) ? true : false;

	vulkan_globals.non_solid_fill = (device_features.fillModeNonSolid == VK_TRUE) ? true : false;
	vulkan_globals.multi_draw_indirect = (device_features.multiDrawIndirect == VK_TRUE) ? true : false;

	ZEROED_STRUCT (VkDeviceCreateInfo, device_create_info);
	device_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	void **device_create_info_next = (void **)&device_create_info.pNext;
	if (vulkan_globals.kru_supported)
	{
		shader_atomic_int64_features.pNext = NULL;
		shader_atomic_int64_features.shaderSharedInt64Atomics = VK_FALSE;
		CHAIN_PNEXT (device_create_info_next, shader_atomic_int64_features);
	}
	if (vulkan_globals.shader_float16)
	{
		shader_float16_features.pNext = NULL;
		shader_float16_features.shaderInt8 = VK_FALSE;
		CHAIN_PNEXT (device_create_info_next, shader_float16_features);
	}
	if (vulkan_globals.screen_effects_sops)
		CHAIN_PNEXT (device_create_info_next, subgroup_size_control_features);
	if (vulkan_globals.ray_query)
	{
		CHAIN_PNEXT (device_create_info_next, buffer_device_address_features);
		CHAIN_PNEXT (device_create_info_next, acceleration_structure_features);
		CHAIN_PNEXT (device_create_info_next, ray_query_features);
	}
	if (vulkan_globals.descriptor_indexing)
		CHAIN_PNEXT (device_create_info_next, descriptor_indexing_features);
#if defined(VK_KHR_present_wait)
	if (vulkan_globals.present_wait)
	{
		CHAIN_PNEXT (device_create_info_next, present_id_features);
		CHAIN_PNEXT (device_create_info_next, present_wait_features);
	}
#endif
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	// Device creation can retry without the mesh extension and feature chain.
	void **mesh_feature_link = device_create_info_next;
	if (vulkan_globals.mesh_shader)
	{
		mesh_shader_features.pNext = NULL;
		mesh_shader_features.taskShader = vulkan_globals.task_shader;
		mesh_shader_features.meshShader = VK_TRUE;
		mesh_shader_features.multiviewMeshShader = VK_FALSE;
		mesh_shader_features.primitiveFragmentShadingRateMeshShader = VK_FALSE;
		mesh_shader_features.meshShaderQueries = VK_FALSE;
		CHAIN_PNEXT (device_create_info_next, mesh_shader_features);
	}
#endif
#if defined(VK_KHR_fragment_shading_rate)
	void **shading_rate_feature_link = device_create_info_next;
	if (vulkan_globals.fragment_shading_rate_2x2_samples)
	{
		fragment_shading_rate_features.pNext = NULL;
		fragment_shading_rate_features.primitiveFragmentShadingRate = VK_FALSE;
		fragment_shading_rate_features.attachmentFragmentShadingRate = VK_FALSE;
		CHAIN_PNEXT (device_create_info_next, fragment_shading_rate_features);
	}
#endif
	device_create_info.queueCreateInfoCount = 1;
	device_create_info.pQueueCreateInfos = &queue_create_info;
	device_create_info.enabledExtensionCount = numEnabledExtensions;
	device_create_info.ppEnabledExtensionNames = device_extensions;
	device_create_info.pEnabledFeatures = &device_features;

	err = vkCreateDevice (vulkan_physical_device, &device_create_info, NULL, &vulkan_globals.device);
#if defined(VK_KHR_fragment_shading_rate)
	if (err != VK_SUCCESS && vulkan_globals.fragment_shading_rate_2x2_samples)
	{
		Con_Warning ("Fragment shading rate device creation failed (%i); retrying without it\n", (int)err);
		vulkan_globals.fragment_shading_rate_2x2_samples = 0;
		*shading_rate_feature_link = NULL;
		numEnabledExtensions = extensions_without_shading_rate;
		device_create_info.enabledExtensionCount = numEnabledExtensions;
		err = vkCreateDevice (vulkan_physical_device, &device_create_info, NULL, &vulkan_globals.device);
	}
#endif
#if defined(VK_EXT_mesh_shader) && defined(VK_KHR_spirv_1_4) && defined(VK_KHR_shader_float_controls) && defined(HAVE_WORLD_MESH_SHADER)
	if (err != VK_SUCCESS && vulkan_globals.task_shader)
	{
		Con_Warning ("Task shader device creation failed (%i); retrying with mesh shaders only\n", (int)err);
		vulkan_globals.task_shader = false;
		vulkan_globals.task_shader_max_workgroups = 0;
		mesh_shader_features.taskShader = VK_FALSE;
		err = vkCreateDevice (vulkan_physical_device, &device_create_info, NULL, &vulkan_globals.device);
	}
	if (err != VK_SUCCESS && vulkan_globals.mesh_shader)
	{
		Con_Warning ("Mesh shader device creation failed (%i); retrying without mesh shaders\n", (int)err);
		vulkan_globals.mesh_shader = false;
		vulkan_globals.mesh_shader_max_workgroups = 0;
		vulkan_globals.task_shader = false;
		vulkan_globals.task_shader_max_workgroups = 0;
		*mesh_feature_link = NULL;
		numEnabledExtensions = extensions_without_mesh;
		device_create_info.enabledExtensionCount = numEnabledExtensions;
		err = vkCreateDevice (vulkan_physical_device, &device_create_info, NULL, &vulkan_globals.device);
	}
#endif
	if (err != VK_SUCCESS)
		Sys_Error ("Couldn't create Vulkan device with code %i", (int)err);

#if defined(VK_KHR_fragment_shading_rate)
	if (vulkan_globals.fragment_shading_rate_2x2_samples)
	{
		vulkan_globals.vk_cmd_set_fragment_shading_rate =
			(PFN_vkCmdSetFragmentShadingRateKHR)fpGetDeviceProcAddr (vulkan_globals.device, "vkCmdSetFragmentShadingRateKHR");
		if (!vulkan_globals.vk_cmd_set_fragment_shading_rate)
			vulkan_globals.fragment_shading_rate_2x2_samples = 0;
	}
#endif
#if defined(VK_EXT_mesh_shader)
	if (vulkan_globals.mesh_shader)
	{
		vulkan_globals.vk_cmd_draw_mesh_tasks = (PFN_vkCmdDrawMeshTasksEXT)fpGetDeviceProcAddr (vulkan_globals.device, "vkCmdDrawMeshTasksEXT");
		if (!vulkan_globals.vk_cmd_draw_mesh_tasks)
		{
			vulkan_globals.mesh_shader = false;
			vulkan_globals.mesh_shader_max_workgroups = 0;
			vulkan_globals.task_shader = false;
			vulkan_globals.task_shader_max_workgroups = 0;
		}
		else
			Con_Printf ("Mesh shaders available\n");
	}
#endif

	GET_DEVICE_PROC_ADDR (CreateSwapchainKHR);
	GET_DEVICE_PROC_ADDR (DestroySwapchainKHR);
	GET_DEVICE_PROC_ADDR (GetSwapchainImagesKHR);
	GET_DEVICE_PROC_ADDR (AcquireNextImageKHR);
	GET_DEVICE_PROC_ADDR (QueuePresentKHR);

	Con_Printf ("Device extensions:\n");
	for (i = 0; i < numEnabledExtensions; ++i)
		Con_Printf (" %s\n", device_extensions[i]);

#if defined(VK_EXT_full_screen_exclusive)
	if (vulkan_globals.full_screen_exclusive)
	{
		GET_DEVICE_PROC_ADDR (AcquireFullScreenExclusiveModeEXT);
		GET_DEVICE_PROC_ADDR (ReleaseFullScreenExclusiveModeEXT);
	}
#endif
#if defined(VK_KHR_present_wait2)
	if (vulkan_globals.present_wait)
		GET_DEVICE_PROC_ADDR (WaitForPresent2KHR);
#endif
	/* Not asked for with the macro: a device without it is no error, and the screen is then told nothing. */
	fpSetHdrMetadataEXT = hdr_metadata_extension ? (PFN_vkSetHdrMetadataEXT)fpGetDeviceProcAddr (vulkan_globals.device, "vkSetHdrMetadataEXT") : NULL;
	if (vulkan_globals.ray_query)
	{
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_get_buffer_device_address, vkGetBufferDeviceAddressKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_get_acceleration_structure_build_sizes, vkGetAccelerationStructureBuildSizesKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_create_acceleration_structure, vkCreateAccelerationStructureKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_destroy_acceleration_structure, vkDestroyAccelerationStructureKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_build_acceleration_structures, vkCmdBuildAccelerationStructuresKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_push_descriptor_set, vkCmdPushDescriptorSetKHR);
		GET_GLOBAL_DEVICE_PROC_ADDR (vk_get_acceleration_structure_device_address, vkGetAccelerationStructureDeviceAddressKHR);
	}
#ifdef _DEBUG
	if (vulkan_globals.debug_utils)
	{
		GET_INSTANCE_PROC_ADDR (SetDebugUtilsObjectNameEXT);
		GET_GLOBAL_INSTANCE_PROC_ADDR (vk_cmd_begin_debug_utils_label, vkCmdBeginDebugUtilsLabelEXT);
		GET_GLOBAL_INSTANCE_PROC_ADDR (vk_cmd_end_debug_utils_label, vkCmdEndDebugUtilsLabelEXT);
	}
#endif

	vkGetDeviceQueue (vulkan_globals.device, vulkan_globals.gfx_queue_family_index, 0, &vulkan_globals.queue);
	vulkan_globals.queue_mutex = SDL_CreateMutex ();

	VkFormatProperties format_properties;

	// Find color buffer format
	vulkan_globals.color_format = VK_FORMAT_R8G8B8A8_UNORM;

	if (extended_format_support == VK_TRUE)
	{
		vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, VK_FORMAT_A2B10G10R10_UNORM_PACK32, &format_properties);
		qboolean a2_b10_g10_r10_support = (format_properties.optimalTilingFeatures & REQUIRED_COLOR_BUFFER_FEATURES) == REQUIRED_COLOR_BUFFER_FEATURES;

		if (a2_b10_g10_r10_support)
		{
			Con_Printf ("Using A2B10G10R10 color buffer format\n");
			vulkan_globals.color_format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
		}
	}

	// Find depth format
	vulkan_globals.scene_color_format = vulkan_globals.color_format;
	vulkan_globals.ui_color_format = vulkan_globals.color_format;
	vulkan_globals.scene_hdr_active = false;
	vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, VK_FORMAT_R16G16B16A16_SFLOAT, &format_properties);
	vulkan_globals.scene_hdr_supported = (format_properties.optimalTilingFeatures & REQUIRED_COLOR_BUFFER_FEATURES) == REQUIRED_COLOR_BUFFER_FEATURES;

	// Find depth format
	vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, VK_FORMAT_D24_UNORM_S8_UINT, &format_properties);
	qboolean x8_d24_support = (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
	vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, VK_FORMAT_D32_SFLOAT_S8_UINT, &format_properties);
	qboolean d32_support = (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;

	vulkan_globals.depth_format = VK_FORMAT_UNDEFINED;
	if (d32_support)
	{
		Con_Printf ("Using D32_S8 depth buffer format\n");
		vulkan_globals.depth_format = VK_FORMAT_D32_SFLOAT_S8_UINT;
	}
	else if (x8_d24_support)
	{
		Con_Printf ("Using D24_S8 depth buffer format\n");
		vulkan_globals.depth_format = VK_FORMAT_D24_UNORM_S8_UINT;
	}
	else
	{
		// This cannot happen with a compliant Vulkan driver. The spec requires support for one of the formats.
		Sys_Error ("Cannot find VK_FORMAT_D24_UNORM_S8_UINT or VK_FORMAT_D32_SFLOAT_S8_UINT depth buffer format");
	}
	/* Avoid an unnecessary stencil component in the native UI depth buffer. */
	vkGetPhysicalDeviceFormatProperties (vulkan_physical_device, VK_FORMAT_D32_SFLOAT, &format_properties);
	vulkan_globals.ui_depth_format = (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
		? VK_FORMAT_D32_SFLOAT : vulkan_globals.depth_format;

	Con_Printf ("\n");

	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_bind_pipeline, vkCmdBindPipeline);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_push_constants, vkCmdPushConstants);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_bind_descriptor_sets, vkCmdBindDescriptorSets);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_bind_index_buffer, vkCmdBindIndexBuffer);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_bind_vertex_buffers, vkCmdBindVertexBuffers);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_draw, vkCmdDraw);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_draw_indexed, vkCmdDrawIndexed);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_draw_indexed_indirect, vkCmdDrawIndexedIndirect);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_pipeline_barrier, vkCmdPipelineBarrier);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_copy_buffer_to_image, vkCmdCopyBufferToImage);
	GET_GLOBAL_DEVICE_PROC_ADDR (vk_cmd_dispatch, vkCmdDispatch);
}

/*
===============
GL_InitCommandBuffers
===============
*/
static void GL_InitCommandBuffers (void)
{
	Con_Printf ("Creating command buffers\n");

	VkResult err;

	{
		ZEROED_STRUCT (VkCommandPoolCreateInfo, command_pool_create_info);
		command_pool_create_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		command_pool_create_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		command_pool_create_info.queueFamilyIndex = vulkan_globals.gfx_queue_family_index;
		err = vkCreateCommandPool (vulkan_globals.device, &command_pool_create_info, NULL, &transient_command_pool);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateCommandPool failed with code %i", (int)err);
	}

	ZEROED_STRUCT (VkCommandPoolCreateInfo, command_pool_create_info);
	command_pool_create_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	command_pool_create_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	command_pool_create_info.queueFamilyIndex = vulkan_globals.gfx_queue_family_index;

	for (int pcbx_index = 0; pcbx_index < PCBX_NUM; ++pcbx_index)
	{
		err = vkCreateCommandPool (vulkan_globals.device, &command_pool_create_info, NULL, &primary_command_pools[pcbx_index]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateCommandPool failed with code %i", (int)err);

		ZEROED_STRUCT (VkCommandBufferAllocateInfo, command_buffer_allocate_info);
		command_buffer_allocate_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		command_buffer_allocate_info.commandPool = primary_command_pools[pcbx_index];
		command_buffer_allocate_info.commandBufferCount = DOUBLE_BUFFERED;

		err = vkAllocateCommandBuffers (vulkan_globals.device, &command_buffer_allocate_info, primary_command_buffers[pcbx_index]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkAllocateCommandBuffers failed with code %i", (int)err);
		for (int i = 0; i < DOUBLE_BUFFERED; ++i)
			GL_SetObjectName (
				(uint64_t)(uintptr_t)primary_command_buffers[pcbx_index][i], VK_OBJECT_TYPE_COMMAND_BUFFER, va ("PCBX index: %d cb_index: %d", pcbx_index, i));
	}

	for (int scbx_index = 0; scbx_index < SCBX_NUM; ++scbx_index)
	{
		const int multiplicity = SECONDARY_CB_MULTIPLICITY[scbx_index];
		vulkan_globals.secondary_cb_contexts[scbx_index] = Mem_Alloc (multiplicity * sizeof (cb_context_t));
		secondary_command_pools[scbx_index] = Mem_Alloc (multiplicity * sizeof (VkCommandPool));
		for (int i = 0; i < DOUBLE_BUFFERED; ++i)
			secondary_command_buffers[scbx_index][i] = Mem_Alloc (multiplicity * sizeof (VkCommandBuffer));
		for (int i = 0; i < multiplicity; ++i)
		{
			err = vkCreateCommandPool (vulkan_globals.device, &command_pool_create_info, NULL, &secondary_command_pools[scbx_index][i]);
			if (err != VK_SUCCESS)
				Sys_Error ("vkCreateCommandPool failed with code %i", (int)err);

			ZEROED_STRUCT (VkCommandBufferAllocateInfo, command_buffer_allocate_info);
			command_buffer_allocate_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			command_buffer_allocate_info.commandPool = secondary_command_pools[scbx_index][i];
			command_buffer_allocate_info.commandBufferCount = DOUBLE_BUFFERED;
			command_buffer_allocate_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;

			VkCommandBuffer command_buffers[DOUBLE_BUFFERED];
			err = vkAllocateCommandBuffers (vulkan_globals.device, &command_buffer_allocate_info, command_buffers);
			if (err != VK_SUCCESS)
				Sys_Error ("vkAllocateCommandBuffers failed with code %i", (int)err);
			for (int j = 0; j < DOUBLE_BUFFERED; ++j)
			{
				secondary_command_buffers[scbx_index][j][i] = command_buffers[j];
				GL_SetObjectName (
					(uint64_t)(uintptr_t)command_buffers[j], VK_OBJECT_TYPE_COMMAND_BUFFER, va ("SCBX index: %d sub_index: %d cb_index: %d", scbx_index, i, j));
			}
		}
	}

	ZEROED_STRUCT (VkFenceCreateInfo, fence_create_info);
	fence_create_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	/* A never-submitted slot is already safe to reuse, just like a completed
	 * slot; expose that fact to subsystems checking the same fence. */
	fence_create_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;

	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		err = vkCreateFence (vulkan_globals.device, &fence_create_info, NULL, &command_buffer_fences[i]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateFence failed with code %i", (int)err);
	}
}

/* Create one image attachment without publishing invalid driver outputs. */
static VkResult GL_TryCreateAttachment (VkImage *image, vulkan_memory_t *memory, VkImageView *view,
	const VkImageCreateInfo *info, VkImageAspectFlags aspect, const char *name)
{
	if (*image || memory->handle || *view) return VK_ERROR_INITIALIZATION_FAILED;
	VkImage created_image = VK_NULL_HANDLE;
	VkResult err = vkCreateImage (vulkan_globals.device, info, NULL, &created_image);
	if (err != VK_SUCCESS) return err;
	*image = created_image;
	GL_SetObjectName ((uint64_t)*image, VK_OBJECT_TYPE_IMAGE, name);
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, *image, &requirements);
	const int memory_type = GL_TryMemoryTypeFromProperties (requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	if (memory_type < 0) { err = VK_ERROR_FEATURE_NOT_PRESENT; goto fail; }
	const VkMemoryDedicatedAllocateInfoKHR dedicated = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR, .image = *image,
	};
	const VkMemoryAllocateInfo allocation = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = vulkan_globals.dedicated_allocation ? &dedicated : NULL,
		.allocationSize = requirements.size, .memoryTypeIndex = (uint32_t)memory_type,
	};
	err = R_TryAllocateVulkanMemory (memory, &allocation, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
	if (err != VK_SUCCESS) goto fail;
	GL_SetObjectName ((uint64_t)memory->handle, VK_OBJECT_TYPE_DEVICE_MEMORY, name);
	err = vkBindImageMemory (vulkan_globals.device, *image, memory->handle, 0);
	if (err != VK_SUCCESS) goto fail;
	const VkImageViewCreateInfo view_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D, .format = info->format,
		.subresourceRange = {aspect, 0, 1, 0, 1},
	};
	VkImageView created_view = VK_NULL_HANDLE;
	err = vkCreateImageView (vulkan_globals.device, &view_info, NULL, &created_view);
	if (err != VK_SUCCESS) goto fail;
	*view = created_view;
	GL_SetObjectName ((uint64_t)*view, VK_OBJECT_TYPE_IMAGE_VIEW, name);
	return VK_SUCCESS;
fail:
	if (*image) vkDestroyImage (vulkan_globals.device, *image, NULL);
	if (memory->handle) R_FreeVulkanMemory (memory, &num_vulkan_misc_allocations);
	*image = VK_NULL_HANDLE;
	return err;
}

static void GL_DestroyAttachment (VkImage *image, vulkan_memory_t *memory, VkImageView *view)
{
	if (*view) vkDestroyImageView (vulkan_globals.device, *view, NULL);
	if (*image) vkDestroyImage (vulkan_globals.device, *image, NULL);
	if (memory->handle) R_FreeVulkanMemory (memory, &num_vulkan_misc_allocations);
	*view = VK_NULL_HANDLE;
	*image = VK_NULL_HANDLE;
}

static VkResult GL_TryCreateDepthImage (void)
{
	VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = vulkan_globals.depth_format, .extent = {vid.render_width, vid.render_height, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = vulkan_globals.sample_count,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
	};
	if (r_ssao.value > 0 || kru_sample_depth) info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
	return GL_TryCreateAttachment (&depth_buffer, &depth_buffer_memory, &depth_buffer_view, &info,
		VK_IMAGE_ASPECT_DEPTH_BIT, "Depth Buffer");
}

static VkResult GL_TryCreateDepthBuffer (void)
{
	if (vulkan_globals.particle_depth_descriptor_set) return VK_ERROR_INITIALIZATION_FAILED;
	VkResult err = GL_TryCreateDepthImage ();
	if (err != VK_SUCCESS) return err;
	err = R_TryAllocateDescriptorSet (&vulkan_globals.input_attachment_set_layout, &vulkan_globals.particle_depth_descriptor_set);
	if (err != VK_SUCCESS)
	{
		GL_DestroyAttachment (&depth_buffer, &depth_buffer_memory, &depth_buffer_view);
		return err;
	}
	const VkDescriptorImageInfo depth_info = {VK_NULL_HANDLE, depth_buffer_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet depth_write = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vulkan_globals.particle_depth_descriptor_set,
		.dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = &depth_info,
	};
	vkUpdateDescriptorSets (vulkan_globals.device, 1, &depth_write, 0, NULL);
	return VK_SUCCESS;
}

static VkResult GL_TryCreateUIDepthBuffer (void)
{
	const VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = vulkan_globals.ui_depth_format, .extent = {vid.width, vid.height, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
	};
	return GL_TryCreateAttachment (&ui_depth_buffer, &ui_depth_buffer_memory, &ui_depth_buffer_view, &info,
		VK_IMAGE_ASPECT_DEPTH_BIT, "UI Depth Buffer");
}

/*
===============
GL_CreateUIColorBuffer
===============
*/
static void GL_DestroyUIColorBuffer (void)
{
	if (ui_color_buffer_view) vkDestroyImageView (vulkan_globals.device, ui_color_buffer_view, NULL);
	if (ui_color_buffer) vkDestroyImage (vulkan_globals.device, ui_color_buffer, NULL);
	if (ui_color_buffer_memory.handle) R_FreeVulkanMemory (&ui_color_buffer_memory, &num_vulkan_misc_allocations);
	ui_color_buffer_view = VK_NULL_HANDLE;
	ui_color_buffer = VK_NULL_HANDLE;
}

/* Leave no partial image behind on failure. This allows a future optional
 * render target to fall back without first terminating the process. */
static VkResult GL_TryCreateUIColorBuffer (void)
{
	if (ui_color_buffer || ui_color_buffer_memory.handle || ui_color_buffer_view)
		return VK_ERROR_INITIALIZATION_FAILED;
	VkResult err;

	Sys_Printf ("Creating native UI color buffer\n");

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.pNext = NULL;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = vulkan_globals.ui_color_format;
	image_create_info.extent.width = vid.width;
	image_create_info.extent.height = vid.height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

	assert (ui_color_buffer == VK_NULL_HANDLE);
	VkImage created_image = VK_NULL_HANDLE;
	err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &created_image);
	if (err != VK_SUCCESS)
		goto fail;
	ui_color_buffer = created_image;

	GL_SetObjectName ((uint64_t)ui_color_buffer, VK_OBJECT_TYPE_IMAGE, "UI Color Buffer");

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, ui_color_buffer, &memory_requirements);

	ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
	dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
	dedicated_allocation_info.image = ui_color_buffer;

	ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
	memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory_allocate_info.allocationSize = memory_requirements.size;
	int memory_type = GL_TryMemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	if (memory_type < 0) { err = VK_ERROR_FEATURE_NOT_PRESENT; goto fail; }
	memory_allocate_info.memoryTypeIndex = (uint32_t)memory_type;

	if (vulkan_globals.dedicated_allocation)
		memory_allocate_info.pNext = &dedicated_allocation_info;

	assert (ui_color_buffer_memory.handle == VK_NULL_HANDLE);
	err = R_TryAllocateVulkanMemory (&ui_color_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
	if (err != VK_SUCCESS) goto fail;
	GL_SetObjectName ((uint64_t)ui_color_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "UI Color Buffer");

	err = vkBindImageMemory (vulkan_globals.device, ui_color_buffer, ui_color_buffer_memory.handle, 0);
	if (err != VK_SUCCESS)
		goto fail;

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.format = vulkan_globals.ui_color_format;
	image_view_create_info.image = ui_color_buffer;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = 1;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = 1;
	image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.flags = 0;

	assert (ui_color_buffer_view == VK_NULL_HANDLE);
	VkImageView created_view = VK_NULL_HANDLE;
	err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &created_view);
	if (err != VK_SUCCESS)
		goto fail;
	ui_color_buffer_view = created_view;

	GL_SetObjectName ((uint64_t)ui_color_buffer_view, VK_OBJECT_TYPE_IMAGE_VIEW, "UI Color Buffer View");
	return VK_SUCCESS;
fail:
	GL_DestroyUIColorBuffer ();
	return err;
}

static void GL_DestroyColorBuffers (void)
{
	if (msaa_color_buffer_view) vkDestroyImageView (vulkan_globals.device, msaa_color_buffer_view, NULL);
	if (msaa_color_buffer) vkDestroyImage (vulkan_globals.device, msaa_color_buffer, NULL);
	if (msaa_color_buffer_memory.handle) R_FreeVulkanMemory (&msaa_color_buffer_memory, &num_vulkan_misc_allocations);
	msaa_color_buffer_view = VK_NULL_HANDLE;
	msaa_color_buffer = VK_NULL_HANDLE;
	for (int i = 0; i < NUM_COLOR_BUFFERS; ++i)
	{
		if (color_buffers_view[i]) vkDestroyImageView (vulkan_globals.device, color_buffers_view[i], NULL);
		if (vulkan_globals.color_buffers[i]) vkDestroyImage (vulkan_globals.device, vulkan_globals.color_buffers[i], NULL);
		if (color_buffers_memory[i].handle) R_FreeVulkanMemory (&color_buffers_memory[i], &num_vulkan_misc_allocations);
		color_buffers_view[i] = VK_NULL_HANDLE;
		vulkan_globals.color_buffers[i] = VK_NULL_HANDLE;
	}
}

static VkResult GL_TryCreateColorBuffer (void)
{
	if (msaa_color_buffer || msaa_color_buffer_memory.handle || msaa_color_buffer_view)
		return VK_ERROR_INITIALIZATION_FAILED;
	for (int index = 0; index < NUM_COLOR_BUFFERS; ++index)
		if (vulkan_globals.color_buffers[index] || color_buffers_memory[index].handle || color_buffers_view[index])
			return VK_ERROR_INITIALIZATION_FAILED;
	VkResult err;
	int		 i;

	Sys_Printf ("Creating color buffer\n");

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.pNext = NULL;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = vulkan_globals.scene_color_format;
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
		VkImage created_image = VK_NULL_HANDLE;
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &created_image);
		if (err != VK_SUCCESS)
			goto fail;
		vulkan_globals.color_buffers[i] = created_image;

		GL_SetObjectName ((uint64_t)vulkan_globals.color_buffers[i], VK_OBJECT_TYPE_IMAGE, va ("Color Buffer %d", i));

		VkMemoryRequirements memory_requirements;
		vkGetImageMemoryRequirements (vulkan_globals.device, vulkan_globals.color_buffers[i], &memory_requirements);

		ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
		dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
		dedicated_allocation_info.image = vulkan_globals.color_buffers[i];

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = memory_requirements.size;
		int memory_type = GL_TryMemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
		if (memory_type < 0) { err = VK_ERROR_FEATURE_NOT_PRESENT; goto fail; }
		memory_allocate_info.memoryTypeIndex = (uint32_t)memory_type;

		if (vulkan_globals.dedicated_allocation)
			memory_allocate_info.pNext = &dedicated_allocation_info;

		assert (color_buffers_memory[i].handle == VK_NULL_HANDLE);
		err = R_TryAllocateVulkanMemory (&color_buffers_memory[i], &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
		if (err != VK_SUCCESS) goto fail;
		GL_SetObjectName ((uint64_t)color_buffers_memory[i].handle, VK_OBJECT_TYPE_DEVICE_MEMORY, va ("Color Buffer %d", i));

		err = vkBindImageMemory (vulkan_globals.device, vulkan_globals.color_buffers[i], color_buffers_memory[i].handle, 0);
		if (err != VK_SUCCESS)
			goto fail;

		ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
		image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		image_view_create_info.format = vulkan_globals.scene_color_format;
		image_view_create_info.image = vulkan_globals.color_buffers[i];
		image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_view_create_info.subresourceRange.baseMipLevel = 0;
		image_view_create_info.subresourceRange.levelCount = 1;
		image_view_create_info.subresourceRange.baseArrayLayer = 0;
		image_view_create_info.subresourceRange.layerCount = 1;
		image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		image_view_create_info.flags = 0;

		assert (color_buffers_view[i] == VK_NULL_HANDLE);
		VkImageView created_view = VK_NULL_HANDLE;
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &created_view);
		if (err != VK_SUCCESS)
			goto fail;
		color_buffers_view[i] = created_view;

		GL_SetObjectName ((uint64_t)color_buffers_view[i], VK_OBJECT_TYPE_IMAGE_VIEW, va ("Color Buffer View %d", i));
	}

	vulkan_globals.sample_count = VK_SAMPLE_COUNT_1_BIT;
	vulkan_globals.supersampling = false;

	{
		/* A picture brought down through the tent has its many samples already: it is not multisampled as well. */
		const int fsaa = VID_TentScale () > 1 ? 0 : (int)vid_fsaa.value;

		VkImageFormatProperties image_format_properties = {0};
		vkGetPhysicalDeviceImageFormatProperties (
			vulkan_physical_device, vulkan_globals.scene_color_format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, image_create_info.usage, 0,
			&image_format_properties);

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
		VkImage created_image = VK_NULL_HANDLE;
		err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &created_image);
		if (err != VK_SUCCESS)
			goto fail;
		msaa_color_buffer = created_image;

		GL_SetObjectName ((uint64_t)msaa_color_buffer, VK_OBJECT_TYPE_IMAGE, "MSAA Color Buffer");

		VkMemoryRequirements memory_requirements;
		vkGetImageMemoryRequirements (vulkan_globals.device, msaa_color_buffer, &memory_requirements);

		ZEROED_STRUCT (VkMemoryDedicatedAllocateInfoKHR, dedicated_allocation_info);
		dedicated_allocation_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR;
		dedicated_allocation_info.image = msaa_color_buffer;

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = memory_requirements.size;
		int memory_type = GL_TryMemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
		if (memory_type < 0) { err = VK_ERROR_FEATURE_NOT_PRESENT; goto fail; }
		memory_allocate_info.memoryTypeIndex = (uint32_t)memory_type;

		if (vulkan_globals.dedicated_allocation)
			memory_allocate_info.pNext = &dedicated_allocation_info;

		assert (msaa_color_buffer_memory.handle == VK_NULL_HANDLE);
		err = R_TryAllocateVulkanMemory (&msaa_color_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations);
		if (err != VK_SUCCESS) goto fail;
		GL_SetObjectName ((uint64_t)msaa_color_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "MSAA Color Buffer");

		err = vkBindImageMemory (vulkan_globals.device, msaa_color_buffer, msaa_color_buffer_memory.handle, 0);
		if (err != VK_SUCCESS)
			goto fail;

		ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
		image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		image_view_create_info.format = vulkan_globals.scene_color_format;
		image_view_create_info.image = msaa_color_buffer;
		image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_view_create_info.subresourceRange.baseMipLevel = 0;
		image_view_create_info.subresourceRange.levelCount = 1;
		image_view_create_info.subresourceRange.baseArrayLayer = 0;
		image_view_create_info.subresourceRange.layerCount = 1;
		image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		image_view_create_info.flags = 0;

		assert (msaa_color_buffer_view == VK_NULL_HANDLE);
		VkImageView created_view = VK_NULL_HANDLE;
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &created_view);
		if (err != VK_SUCCESS)
			goto fail;
		msaa_color_buffer_view = created_view;
	}
	else
		Sys_Printf ("AA disabled\n");

	return VK_SUCCESS;
fail:
	GL_DestroyColorBuffers ();
	vulkan_globals.sample_count = VK_SAMPLE_COUNT_1_BIT;
	vulkan_globals.supersampling = false;
	return err;
}

static VkResult GL_TryCreateOITImage (VkImage *image, vulkan_memory_t *memory, VkImageView *view, VkFormat format, const char *name)
{
	const VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = format, .extent = {vid.render_width, vid.render_height, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = vulkan_globals.sample_count,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
	};
	return GL_TryCreateAttachment (image, memory, view, &info, VK_IMAGE_ASPECT_COLOR_BIT, name);
}

static VkResult GL_TryCreateOITBuffers (void)
{
	/* Refuse to overwrite any prior allocations, including a different mode. */
	if (vulkan_globals.oit_accum_buffer || oit_accum_buffer_memory.handle || oit_accum_buffer_view ||
		vulkan_globals.oit_reveal_buffer || oit_reveal_buffer_memory.handle || oit_reveal_buffer_view ||
		vulkan_globals.mboit_b0_buffer || mboit_b0_buffer_memory.handle || mboit_b0_buffer_view ||
		vulkan_globals.mboit_moments0_buffer || mboit_moments0_buffer_memory.handle || mboit_moments0_buffer_view ||
		vulkan_globals.mboit_color_buffer || mboit_color_buffer_memory.handle || mboit_color_buffer_view)
		return VK_ERROR_INITIALIZATION_FAILED;
	VkResult err = VK_SUCCESS;
	if (R_UseWBOIT ())
	{
		err = GL_TryCreateOITImage (&vulkan_globals.oit_accum_buffer, &oit_accum_buffer_memory, &oit_accum_buffer_view, VK_FORMAT_R16G16B16A16_SFLOAT, "OIT Accum Buffer");
		if (err != VK_SUCCESS) goto fail;
		err = GL_TryCreateOITImage (&vulkan_globals.oit_reveal_buffer, &oit_reveal_buffer_memory, &oit_reveal_buffer_view, VK_FORMAT_R8_UNORM, "OIT Reveal Buffer");
		if (err != VK_SUCCESS) goto fail;
	}
	else if (R_UseMBOIT ())
	{
		err = GL_TryCreateOITImage (&vulkan_globals.mboit_b0_buffer, &mboit_b0_buffer_memory, &mboit_b0_buffer_view, VK_FORMAT_R32_SFLOAT, "MBOIT B0 Buffer");
		if (err != VK_SUCCESS) goto fail;
		err = GL_TryCreateOITImage (&vulkan_globals.mboit_moments0_buffer, &mboit_moments0_buffer_memory, &mboit_moments0_buffer_view, VK_FORMAT_R32G32B32A32_SFLOAT, "MBOIT Moments 0 Buffer");
		if (err != VK_SUCCESS) goto fail;
		err = GL_TryCreateOITImage (&vulkan_globals.mboit_color_buffer, &mboit_color_buffer_memory, &mboit_color_buffer_view, VK_FORMAT_R16G16B16A16_SFLOAT, "MBOIT Color Buffer");
		if (err != VK_SUCCESS) goto fail;
	}
	return VK_SUCCESS;
fail:
	GL_DestroyOITBuffers ();
	return err;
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

/*
===============
GL_UpdateDescriptorSets
===============
*/
/* The caller must synchronize prior use before replacing scene descriptors. */
static VkResult GL_TryUpdateDescriptorSets (void)
{
	if (!render_resources_created) return VK_SUCCESS;
	VkDescriptorSet new_upscale = VK_NULL_HANDLE, new_postprocess = VK_NULL_HANDLE;
	VkDescriptorSet new_wboit = VK_NULL_HANDLE, new_mboit = VK_NULL_HANDLE, new_effects = VK_NULL_HANDLE;
#if defined(_DEBUG)
	VkDescriptorSet new_ray_debug = VK_NULL_HANDLE;
#endif
	VkResult err;
	if (ui_color_buffer && (err = R_TryAllocateDescriptorSet (&vulkan_globals.single_texture_set_layout, &new_upscale)) != VK_SUCCESS) goto fail;
	if ((err = R_TryAllocateDescriptorSet (&vulkan_globals.input_attachment_set_layout, &new_postprocess)) != VK_SUCCESS) goto fail;
	if (R_UseWBOIT () && (err = R_TryAllocateDescriptorSet (&vulkan_globals.oit_input_attachment_set_layout, &new_wboit)) != VK_SUCCESS) goto fail;
	if (R_UseMBOIT () && (err = R_TryAllocateDescriptorSet (&vulkan_globals.mboit_input_attachment_set_layout, &new_mboit)) != VK_SUCCESS) goto fail;
	if ((err = R_TryAllocateDescriptorSet (&vulkan_globals.screen_effects_set_layout, &new_effects)) != VK_SUCCESS) goto fail;
#if defined(_DEBUG)
	if (vulkan_globals.ray_query && (err = R_TryAllocateDescriptorSet (&vulkan_globals.ray_debug_set_layout, &new_ray_debug)) != VK_SUCCESS) goto fail;
#endif
	if (ui_color_buffer)
	{

		const VkImageView			through_tent = R_Post_TentView ();
		const VkDescriptorImageInfo scene_info = {vulkan_globals.gui_linear_sampler, through_tent ? through_tent : color_buffers_view[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkWriteDescriptorSet	write = {
			 .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			 .dstSet = new_upscale,
			 .dstBinding = 0,
			 .descriptorCount = 1,
			 .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			 .pImageInfo = &scene_info};
		vkUpdateDescriptorSets (vulkan_globals.device, 1, &write, 0, NULL);
	}

	ZEROED_STRUCT (VkDescriptorImageInfo, image_info);
	image_info.imageView = ui_color_buffer_view ? ui_color_buffer_view : color_buffers_view[0];
	image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	ZEROED_STRUCT (VkWriteDescriptorSet, input_attachment_write);
	input_attachment_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	input_attachment_write.dstBinding = 0;
	input_attachment_write.dstArrayElement = 0;
	input_attachment_write.descriptorCount = 1;
	input_attachment_write.descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
	input_attachment_write.dstSet = new_postprocess;
	input_attachment_write.pImageInfo = &image_info;
	vkUpdateDescriptorSets (vulkan_globals.device, 1, &input_attachment_write, 0, NULL);

	if (R_UseWBOIT ())
	{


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
			oit_writes[i].dstSet = new_wboit;
			oit_writes[i].pImageInfo = &oit_image_infos[i];
		}
		vkUpdateDescriptorSets (vulkan_globals.device, countof (oit_writes), oit_writes, 0, NULL);
	}
	else if (R_UseMBOIT ())
	{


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
			mboit_writes[i].dstSet = new_mboit;
			mboit_writes[i].pImageInfo = &mboit_image_infos[i];
		}
		vkUpdateDescriptorSets (vulkan_globals.device, countof (mboit_writes), mboit_writes, 0, NULL);
	}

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

	/* The glow about what is bright, if there is one; anything at all in its place if not, since it is then not read. */
	ZEROED_STRUCT (VkDescriptorImageInfo, bloom_image_info);
	bloom_image_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	if (!R_Post_BloomTexture (&bloom_image_info.imageView, &bloom_image_info.sampler)) bloom_image_info = blue_noise_image_info;

	/* And the picture out of focus, likewise. */
	ZEROED_STRUCT (VkDescriptorImageInfo, dof_image_info);
	dof_image_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	if (!R_Post_DofTexture (&dof_image_info.imageView, &dof_image_info.sampler)) dof_image_info = blue_noise_image_info;

	ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, screen_effects_writes, 7);
	screen_effects_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[0].dstBinding = 0;
	screen_effects_writes[0].dstArrayElement = 0;
	screen_effects_writes[0].descriptorCount = 1;
	screen_effects_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[0].dstSet = new_effects;
	screen_effects_writes[0].pImageInfo = &input_image_info;

	screen_effects_writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[1].dstBinding = 1;
	screen_effects_writes[1].dstArrayElement = 0;
	screen_effects_writes[1].descriptorCount = 1;
	screen_effects_writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[1].dstSet = new_effects;
	screen_effects_writes[1].pImageInfo = &blue_noise_image_info;

	screen_effects_writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[2].dstBinding = 2;
	screen_effects_writes[2].dstArrayElement = 0;
	screen_effects_writes[2].descriptorCount = 1;
	screen_effects_writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	screen_effects_writes[2].dstSet = new_effects;
	screen_effects_writes[2].pImageInfo = &output_image_info;

	screen_effects_writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[3].dstBinding = 3;
	screen_effects_writes[3].dstArrayElement = 0;
	screen_effects_writes[3].descriptorCount = 1;
	screen_effects_writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
	screen_effects_writes[3].dstSet = new_effects;
	screen_effects_writes[3].pTexelBufferView = &palette_buffer_view;

	screen_effects_writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[4].dstBinding = 4;
	screen_effects_writes[4].dstArrayElement = 0;
	screen_effects_writes[4].descriptorCount = 1;
	screen_effects_writes[4].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	screen_effects_writes[4].dstSet = new_effects;
	screen_effects_writes[4].pBufferInfo = &palette_octree_info;

	screen_effects_writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[5].dstBinding = 5;
	screen_effects_writes[5].dstArrayElement = 0;
	screen_effects_writes[5].descriptorCount = 1;
	screen_effects_writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[5].dstSet = new_effects;
	screen_effects_writes[5].pImageInfo = &bloom_image_info;

	screen_effects_writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	screen_effects_writes[6].dstBinding = 6;
	screen_effects_writes[6].dstArrayElement = 0;
	screen_effects_writes[6].descriptorCount = 1;
	screen_effects_writes[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	screen_effects_writes[6].dstSet = new_effects;
	screen_effects_writes[6].pImageInfo = &dof_image_info;

	vkUpdateDescriptorSets (vulkan_globals.device, countof (screen_effects_writes), screen_effects_writes, 0, NULL);

#if defined(_DEBUG)
	if (vulkan_globals.ray_query)
	{
		ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, ray_debug_writes, 1);

		ray_debug_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ray_debug_writes[0].dstBinding = 0;
		ray_debug_writes[0].dstArrayElement = 0;
		ray_debug_writes[0].descriptorCount = 1;
		ray_debug_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		ray_debug_writes[0].dstSet = new_ray_debug;
		ray_debug_writes[0].pImageInfo = &output_image_info;

		vkUpdateDescriptorSets (vulkan_globals.device, countof (ray_debug_writes), ray_debug_writes, 0, NULL);
	}
#endif

	if (scene_upscale_descriptor_set) R_FreeDescriptorSet (scene_upscale_descriptor_set, &vulkan_globals.single_texture_set_layout);
	if (postprocess_descriptor_set) R_FreeDescriptorSet (postprocess_descriptor_set, &vulkan_globals.input_attachment_set_layout);
	if (wboit_resolve_descriptor_set) R_FreeDescriptorSet (wboit_resolve_descriptor_set, &vulkan_globals.oit_input_attachment_set_layout);
	if (vulkan_globals.mboit_input_attachment_descriptor_set) R_FreeDescriptorSet (vulkan_globals.mboit_input_attachment_descriptor_set, &vulkan_globals.mboit_input_attachment_set_layout);
	if (vulkan_globals.screen_effects_desc_set) R_FreeDescriptorSet (vulkan_globals.screen_effects_desc_set, &vulkan_globals.screen_effects_set_layout);
	scene_upscale_descriptor_set = new_upscale;
	postprocess_descriptor_set = new_postprocess;
	wboit_resolve_descriptor_set = new_wboit;
	vulkan_globals.mboit_input_attachment_descriptor_set = new_mboit;
	vulkan_globals.screen_effects_desc_set = new_effects;
#if defined(_DEBUG)
	if (vulkan_globals.ray_debug_desc_set) R_FreeDescriptorSet (vulkan_globals.ray_debug_desc_set, &vulkan_globals.ray_debug_set_layout);
	vulkan_globals.ray_debug_desc_set = new_ray_debug;
#endif
	return VK_SUCCESS;
fail:
	if (new_upscale) R_FreeDescriptorSet (new_upscale, &vulkan_globals.single_texture_set_layout);
	if (new_postprocess) R_FreeDescriptorSet (new_postprocess, &vulkan_globals.input_attachment_set_layout);
	if (new_wboit) R_FreeDescriptorSet (new_wboit, &vulkan_globals.oit_input_attachment_set_layout);
	if (new_mboit) R_FreeDescriptorSet (new_mboit, &vulkan_globals.mboit_input_attachment_set_layout);
	if (new_effects) R_FreeDescriptorSet (new_effects, &vulkan_globals.screen_effects_set_layout);
#if defined(_DEBUG)
	if (new_ray_debug) R_FreeDescriptorSet (new_ray_debug, &vulkan_globals.ray_debug_set_layout);
#endif
	return err;
}

void GL_UpdateDescriptorSets (void)
{
	if (!render_resources_created) return;
	GL_WaitForDeviceIdle ();
	VkResult err = GL_TryUpdateDescriptorSets ();
	if (err != VK_SUCCESS) Sys_Error ("Couldn't update scene descriptor sets: %i", (int)err);
}

/* How many times as bright as white the screen can show, or 0 for a screen that is sent an ordinary picture. */
static float VID_HdrHeadroom (void)
{
	return HdrOutput_Headroom (vulkan_globals.hdr_output, vid_hdr_white.value, vid_hdr_peak.value);
}

/*
===============
GL_CreateSwapChain
===============
*/
static qboolean GL_CreateSwapChain (void)
{
	uint32_t i;
	VkResult err;

#if defined(VK_EXT_full_screen_exclusive)
	qboolean use_exclusive_full_screen = false;
	qboolean try_use_exclusive_full_screen =
		vulkan_globals.full_screen_exclusive && vulkan_globals.want_full_screen_exclusive && has_focus && VID_GetFullscreen ();
	ZEROED_STRUCT (VkSurfaceFullScreenExclusiveInfoEXT, full_screen_exclusive_info);
	ZEROED_STRUCT (VkSurfaceFullScreenExclusiveWin32InfoEXT, full_screen_exclusive_win32_info);
	if (try_use_exclusive_full_screen)
	{
		HWND hwnd = (HWND)SDL_GetPointerProperty (SDL_GetWindowProperties (draw_context), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);

		HMONITOR monitor = MonitorFromWindow (hwnd, MONITOR_DEFAULTTOPRIMARY);

		full_screen_exclusive_win32_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
		full_screen_exclusive_win32_info.pNext = NULL;
		full_screen_exclusive_win32_info.hmonitor = monitor;

		full_screen_exclusive_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
		full_screen_exclusive_info.pNext = &full_screen_exclusive_win32_info;
		full_screen_exclusive_info.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT;

		ZEROED_STRUCT (VkPhysicalDeviceSurfaceInfo2KHR, surface_info_2);
		surface_info_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
		surface_info_2.pNext = &full_screen_exclusive_info;
		surface_info_2.surface = vulkan_surface;

		ZEROED_STRUCT (VkSurfaceCapabilitiesFullScreenExclusiveEXT, surface_capabilities_full_screen_exclusive);
		surface_capabilities_full_screen_exclusive.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_FULL_SCREEN_EXCLUSIVE_EXT;
		surface_capabilities_full_screen_exclusive.fullScreenExclusiveSupported = VK_FALSE;

		VkSurfaceCapabilities2KHR surface_capabilitities_2;
		surface_capabilitities_2.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
		surface_capabilitities_2.pNext = &surface_capabilities_full_screen_exclusive;

		err = fpGetPhysicalDeviceSurfaceCapabilities2KHR (vulkan_physical_device, &surface_info_2, &surface_capabilitities_2);
		if (err != VK_SUCCESS)
			Sys_Error ("Couldn't get surface capabilities with code %i", (int)err);

		vulkan_surface_capabilities = surface_capabilitities_2.surfaceCapabilities;
		use_exclusive_full_screen = surface_capabilities_full_screen_exclusive.fullScreenExclusiveSupported;
	}
	else
#endif
	{
		err = fpGetPhysicalDeviceSurfaceCapabilitiesKHR (vulkan_physical_device, vulkan_surface, &vulkan_surface_capabilities);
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
	if (vulkan_globals.present_wait && (vid_vsync.value > 0))
	{
		ZEROED_STRUCT (VkSurfaceCapabilitiesPresentId2KHR, present_id_2_capabilities);
		present_id_2_capabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR;
		ZEROED_STRUCT (VkSurfaceCapabilitiesPresentWait2KHR, present_wait_2_capabilities);
		present_wait_2_capabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR;
		present_wait_2_capabilities.pNext = &present_id_2_capabilities;

		ZEROED_STRUCT (VkPhysicalDeviceSurfaceInfo2KHR, present_wait_surface_info);
		present_wait_surface_info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
		present_wait_surface_info.surface = vulkan_surface;

		ZEROED_STRUCT (VkSurfaceCapabilities2KHR, surface_capabilities_2);
		surface_capabilities_2.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
		surface_capabilities_2.pNext = &present_wait_2_capabilities;

		err = fpGetPhysicalDeviceSurfaceCapabilities2KHR (vulkan_physical_device, &present_wait_surface_info, &surface_capabilities_2);
		if (err == VK_SUCCESS)
			swapchain_present_wait = present_id_2_capabilities.presentId2Supported && present_wait_2_capabilities.presentWait2Supported;
	}
#endif

	uint32_t format_count;
	err = fpGetPhysicalDeviceSurfaceFormatsKHR (vulkan_physical_device, vulkan_surface, &format_count, NULL);
	if (err != VK_SUCCESS)
		Sys_Error ("Couldn't get surface formats with code %i", (int)err);

	VkSurfaceFormatKHR *surface_formats = (VkSurfaceFormatKHR *)Mem_Alloc (format_count * sizeof (VkSurfaceFormatKHR));
	err = fpGetPhysicalDeviceSurfaceFormatsKHR (vulkan_physical_device, vulkan_surface, &format_count, surface_formats);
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

	/* A screen that shows light brighter than white is sent HDR10: ten bits a colour, in the colours of Rec. 2020 through
	 * the curve of ST 2084. The picture has such light only when it is kept as floating point, which is asked of the
	 * device as well. */
	vulkan_globals.hdr_output = false;
	if (vid_hdr.value > 0)
	{
		if (vulkan_globals.swapchain_colorspace && vulkan_globals.scene_hdr_supported)
			for (i = 0; i < format_count && !vulkan_globals.hdr_output; ++i)
				if (surface_formats[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
					(surface_formats[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || surface_formats[i].format == VK_FORMAT_A2R10G10B10_UNORM_PACK32))
				{
					swap_chain_format = surface_formats[i].format;
					swap_chain_color_space = surface_formats[i].colorSpace;
					vulkan_globals.hdr_output = true;
				}
		if (vulkan_globals.hdr_output)
			Sys_Printf ("Using HDR10 output: white at %g nits, %g at most\n", vid_hdr_white.value, vid_hdr_peak.value);
		else
			Con_Printf ("vid_hdr: no HDR10 surface is offered; the screen is sent an ordinary picture\n");
	}

	uint32_t present_mode_count = 0;
	err = fpGetPhysicalDeviceSurfacePresentModesKHR (vulkan_physical_device, vulkan_surface, &present_mode_count, NULL);
	if (err != VK_SUCCESS)
		Sys_Error ("fpGetPhysicalDeviceSurfacePresentModesKHR failed with code %i", (int)err);

	VkPresentModeKHR *present_modes = (VkPresentModeKHR *)Mem_Alloc (present_mode_count * sizeof (VkPresentModeKHR));
	err = fpGetPhysicalDeviceSurfacePresentModesKHR (vulkan_physical_device, vulkan_surface, &present_mode_count, present_modes);
	if (err != VK_SUCCESS)
		Sys_Error ("fpGetPhysicalDeviceSurfacePresentModesKHR failed with code %i", (int)err);

	// VK_PRESENT_MODE_FIFO_KHR is always supported
	VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
	if (vid_vsync.value == 0)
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
	swapchain_create_info.surface = vulkan_surface;
	swapchain_create_info.minImageCount = q_max ((vid_vsync.value >= 2) ? 3 : 2, vulkan_surface_capabilities.minImageCount);
	/* In vsync-off MAILBOX mode a third image lets the compositor retain one
	 * while rendering and presentation continue with the others. Preserve
	 * the existing modes and honor the surface's image-count limit. */
	if (vid_vsync.value == 0 && present_mode == VK_PRESENT_MODE_MAILBOX_KHR && swapchain_create_info.minImageCount < 3 &&
		(!vulkan_surface_capabilities.maxImageCount || vulkan_surface_capabilities.maxImageCount >= 3) && MAX_SWAP_CHAIN_IMAGES >= 3)
		swapchain_create_info.minImageCount = 3;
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

	/* What the HDR picture is made for: the colours of Rec. 2020 with white at D65, and no light brighter than the most
	 * the screen is to be sent. A system that shows the picture on a screen with less brings it down to that screen from
	 * these numbers, and does not have to guess. */
	if (vulkan_globals.hdr_output && fpSetHdrMetadataEXT)
	{
		const float most = CLAMP (40.0f, vid_hdr_white.value, 1000.0f) * VID_HdrHeadroom ();
		const VkHdrMetadataEXT made_for = {
			.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
			.displayPrimaryRed = {0.708f, 0.292f},
			.displayPrimaryGreen = {0.170f, 0.797f},
			.displayPrimaryBlue = {0.131f, 0.046f},
			.whitePoint = {0.3127f, 0.3290f},
			.maxLuminance = most,
			.minLuminance = 0.0f,
			.maxContentLightLevel = most,
			.maxFrameAverageLightLevel = 0.0f, /* not known: it is as the scene is */
		};
		fpSetHdrMetadataEXT (vulkan_globals.device, 1, &vulkan_swapchain, &made_for);
	}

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
		assert (image_aquired_semaphores[i] == VK_NULL_HANDLE);
		err = vkCreateSemaphore (vulkan_globals.device, &semaphore_create_info, NULL, &image_aquired_semaphores[i]);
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

	return true;
}

/*
===============
GL_CreateMainFrameBuffers
===============
*/
static VkResult GL_TryCreateFrameBuffers (void)
{
	const render_framebuffer_images_t images = {
		.width = vid.width,
		.height = vid.height,
		.render_width = vid.render_width,
		.render_height = vid.render_height,
		.ui_color = ui_color_buffer_view ? ui_color_buffer_view : color_buffers_view[0],
		.ui_depth = ui_depth_buffer_view,
		.color = {color_buffers_view[0], color_buffers_view[1]},
		.depth = depth_buffer_view,
		.msaa_color = msaa_color_buffer_view,
		.oit_accum = oit_accum_buffer_view,
		.oit_reveal = oit_reveal_buffer_view,
		.mboit_b0 = mboit_b0_buffer_view,
		.mboit_moments = mboit_moments0_buffer_view,
		.mboit_color = mboit_color_buffer_view,
		.swapchain_count = num_swap_chain_images,
		.swapchain = swapchain_images_views,
	};
	return R_TryCreateFrameBuffers (&images);
}

/* Own all format-dependent resources as one unpublished attempt. In
 * particular, no SSAO upload is recorded until the entire attempt succeeds,
 * so rollback never destroys an image referenced by pending GPU work. */
static VkResult GL_TryCreateSceneResources (void)
{
	VkResult err;
	bool passes = false, pipelines = false;
	/* Do not let rollback consume resources belonging to another attempt. */
	if (render_resources_created || msaa_color_buffer || msaa_color_buffer_view || msaa_color_buffer_memory.handle ||
		ui_color_buffer || ui_color_buffer_view || ui_color_buffer_memory.handle ||
		depth_buffer || depth_buffer_view || depth_buffer_memory.handle || ui_depth_buffer || ui_depth_buffer_view || ui_depth_buffer_memory.handle ||
		vulkan_globals.particle_depth_descriptor_set || scene_upscale_descriptor_set || postprocess_descriptor_set ||
		wboit_resolve_descriptor_set || vulkan_globals.mboit_input_attachment_descriptor_set || vulkan_globals.screen_effects_desc_set ||
		vulkan_globals.oit_accum_buffer || oit_accum_buffer_view || oit_accum_buffer_memory.handle ||
		vulkan_globals.oit_reveal_buffer || oit_reveal_buffer_view || oit_reveal_buffer_memory.handle ||
		vulkan_globals.mboit_b0_buffer || mboit_b0_buffer_view || mboit_b0_buffer_memory.handle ||
		vulkan_globals.mboit_moments0_buffer || mboit_moments0_buffer_view || mboit_moments0_buffer_memory.handle ||
		vulkan_globals.mboit_color_buffer || mboit_color_buffer_view || mboit_color_buffer_memory.handle)
	{
		Sys_Printf ("Scene resource slots still occupied: render %d msaa %d ui %d depth %d ui-depth %d descriptors %d OIT %d\n",
			(int)render_resources_created, !!(msaa_color_buffer || msaa_color_buffer_view || msaa_color_buffer_memory.handle),
			!!(ui_color_buffer || ui_color_buffer_view || ui_color_buffer_memory.handle), !!(depth_buffer || depth_buffer_view || depth_buffer_memory.handle),
			!!(ui_depth_buffer || ui_depth_buffer_view || ui_depth_buffer_memory.handle),
			!!(vulkan_globals.particle_depth_descriptor_set || scene_upscale_descriptor_set || postprocess_descriptor_set ||
			wboit_resolve_descriptor_set || vulkan_globals.mboit_input_attachment_descriptor_set || vulkan_globals.screen_effects_desc_set),
			!!(vulkan_globals.oit_accum_buffer || vulkan_globals.oit_reveal_buffer || vulkan_globals.mboit_b0_buffer || vulkan_globals.mboit_moments0_buffer || vulkan_globals.mboit_color_buffer));
		return VK_ERROR_INITIALIZATION_FAILED;
	}
#if defined(_DEBUG)
	if (vulkan_globals.ray_debug_desc_set) { Sys_Printf ("Scene ray-debug descriptor still occupied\n"); return VK_ERROR_INITIALIZATION_FAILED; }
#endif
	for (int i = 0; i < NUM_COLOR_BUFFERS; ++i)
		if (vulkan_globals.color_buffers[i] || color_buffers_view[i] || color_buffers_memory[i].handle)
		{ Sys_Printf ("Scene color buffer %d still occupied\n", i); return VK_ERROR_INITIALIZATION_FAILED; }
	err = GL_TryCreateColorBuffer ();
	if (err != VK_SUCCESS) goto fail;
	if (R_UseOIT ()) { err = GL_TryCreateOITBuffers (); if (err != VK_SUCCESS) goto fail; }
	if (vulkan_globals.scene_hdr_active || vid.render_width != vid.width || vid.render_height != vid.height)
	{ err = GL_TryCreateUIColorBuffer (); if (err != VK_SUCCESS) goto fail; }
	kru_requested = r_upscalefilter.value >= 2;
	kru_sample_depth = false;
	const bool upscaling = vid.render_width <= vid.width && vid.render_height <= vid.height &&
		(vid.render_width < vid.width || vid.render_height < vid.height);
	if (kru_requested && upscaling && vid.render_width == internal_width && vid.render_height == internal_height)
	{
		VkImageFormatProperties format;
		kru_sample_depth = vulkan_globals.kru_supported && vulkan_globals.sample_count == VK_SAMPLE_COUNT_1_BIT &&
			vkGetPhysicalDeviceImageFormatProperties (vulkan_physical_device, vulkan_globals.depth_format, VK_IMAGE_TYPE_2D,
				VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
				0, &format) == VK_SUCCESS;
	}
	Sys_Printf ("Creating depth buffer\n");
	err = GL_TryCreateDepthBuffer ();
	if (err != VK_SUCCESS && kru_sample_depth && r_ssao.value <= 0)
	{
		kru_sample_depth = false;
		err = GL_TryCreateDepthBuffer ();
	}
	if (err != VK_SUCCESS) goto fail;
	err = GL_TryCreateUIDepthBuffer (); if (err != VK_SUCCESS) goto fail;
	err = R_TryCreateSSAO (depth_buffer); if (err != VK_SUCCESS) goto fail;
	R_Post_Create (color_buffers_view[1], vid.render_width, vid.render_height); /* without it there is no glow, and no harm */
	/* A picture drawn larger than it is wanted is brought down through the tent, and that is what is put on the screen. */
	if (internal_width > 0 && internal_height > 0 && (vid.render_width > internal_width || vid.render_height > internal_height) &&
		!R_Post_CreateTent (color_buffers_view[0], vulkan_globals.color_buffers[0], internal_width, internal_height))
	{
		err = VK_ERROR_OUT_OF_DEVICE_MEMORY;
		goto fail;
	}
	if (kru_sample_depth && R_KRU_Create (color_buffers_view[0], depth_buffer, depth_buffer_view, vid.render_width, vid.render_height, vid.width, vid.height))
		Con_Printf ("KRU temporal upscale: %dx%d to %dx%d\n", vid.render_width, vid.render_height, vid.width, vid.height);
	else if (kru_requested && upscaling)
		Con_Printf ("KRU unavailable for this video mode; using smooth upscale\n");
	err = R_TryCreateRenderPasses (); if (err != VK_SUCCESS) goto fail;
	passes = true;
	err = GL_TryCreateFrameBuffers (); if (err != VK_SUCCESS) goto fail;
	if (!R_TryCreatePipelines ()) { err = VK_ERROR_INITIALIZATION_FAILED; goto fail; }
	pipelines = true;
	render_resources_created = true;
	err = GL_TryUpdateDescriptorSets ();
	if (err != VK_SUCCESS) goto fail;
	R_FinalizeSSAO ();
	return VK_SUCCESS;
fail:
	render_resources_created = false;
	R_KRU_Destroy ();
	if (pipelines) R_DestroyPipelines ();
	R_DestroyFrameBuffers ();
	if (passes) R_DestroyRenderPasses ();
	R_DestroySSAO ();
	R_Post_Destroy ();
	if (vulkan_globals.particle_depth_descriptor_set)
	{
		R_FreeDescriptorSet (vulkan_globals.particle_depth_descriptor_set, &vulkan_globals.input_attachment_set_layout);
		vulkan_globals.particle_depth_descriptor_set = VK_NULL_HANDLE;
	}
	GL_DestroyAttachment (&ui_depth_buffer, &ui_depth_buffer_memory, &ui_depth_buffer_view);
	GL_DestroyAttachment (&depth_buffer, &depth_buffer_memory, &depth_buffer_view);
	GL_DestroyUIColorBuffer ();
	GL_DestroyOITBuffers ();
	GL_DestroyColorBuffers ();
	return err;
}

/*
===============
GL_CreateRenderResources
===============
*/
/* The size the picture is wanted at before it is put on the screen: the screen's, or what r_width and r_height ask for. */
static void VID_GetInternalSize (int *width, int *height)
{
	*width = vid.width;
	*height = vid.height;
	if (r_width.value > 0 && r_height.value > 0)
	{
		*width = (int)CLAMP (q_min (320, vid.width), r_width.value, vid.width);
		*height = (int)CLAMP (q_min (200, vid.height), r_height.value, vid.height);
	}
}

/* How many times that size the picture is drawn each way, to be brought down to it through the tent: 1 for not at
 * all. No more than three times, and no side longer than 8192 or than the device has. */
float VID_TentScale (void)
{
	int width, height;
	VID_GetInternalSize (&width, &height);
	if (tent_failed || !(r_tent.value > 1) || width <= 0 || height <= 0) return 1;
	const float longest = (float)q_min (8192u, vulkan_globals.device_properties.limits.maxImageDimension2D);
	const float most = q_min (3.0f, longest / (float)q_max (width, height));
	const float scale = q_min (r_tent.value, most);
	/* So little more than once that no pixel is added is not at all. */
	if ((int)(width * scale + 0.5f) <= width && (int)(height * scale + 0.5f) <= height) return 1;
	return scale;
}

/* How many times the size its lighting is found at the picture is drawn, each way, for the tent. */
float VID_TentLightingScale (void)
{
	return r_tent_lighting.value > 0 ? 1 : VID_TentScale ();
}

/* The size the picture is drawn at: the size it is wanted at, or for the tent that many times it. */
static void VID_GetRenderSize (int *width, int *height)
{
	VID_GetInternalSize (width, height);
	const float tent = VID_TentScale ();
	if (tent > 1)
	{
		*width = (int)(*width * tent + 0.5f);
		*height = (int)(*height * tent + 0.5f);
	}
}

/* A failed optional HDR attempt must not be retried every frame. Toggling the
 * preference off clears the latch, allowing the user to try again. */
static VkResult GL_TryCreatePreferredSceneResources (bool hdr_requested)
{
	if (!hdr_requested) radiance_hdr_failed = false;
	vulkan_globals.scene_hdr_active = hdr_requested && vulkan_globals.scene_hdr_supported && !radiance_hdr_failed;
	vulkan_globals.scene_color_format = vulkan_globals.scene_hdr_active ? VK_FORMAT_R16G16B16A16_SFLOAT : vulkan_globals.color_format;
	/* For a screen sent HDR10, what is drawn over the picture is drawn on floating point too: the picture under it has light brighter than white. */
	vulkan_globals.ui_color_format = vulkan_globals.scene_hdr_active && vulkan_globals.hdr_output ? VK_FORMAT_R16G16B16A16_SFLOAT : vulkan_globals.color_format;
	VkResult err = GL_TryCreateSceneResources ();
	if (err != VK_SUCCESS && vulkan_globals.scene_hdr_active)
	{
		Con_Printf ("Radiance HDR resources unavailable (%d); using the classic scene target\n", (int)err);
		radiance_hdr_failed = true;
		vulkan_globals.scene_hdr_active = false;
		vulkan_globals.scene_color_format = vulkan_globals.color_format;
		vulkan_globals.ui_color_format = vulkan_globals.color_format;
		err = GL_TryCreateSceneResources ();
	}
	return err;
}

static void GL_CreateRenderResources (void)
{
	if (sv.active && cls.signon < 1) // server has loaded the map but client hasn't called R_NewMap yet - wait until next frame
		return;

	if (!GL_CreateSwapChain ())
	{
		render_resources_created = false;
		return;
	}

	VID_GetRenderSize (&vid.render_width, &vid.render_height);
	VID_GetInternalSize (&internal_width, &internal_height);
	const bool hdr_had_failed = radiance_hdr_failed;
	VkResult   err = GL_TryCreatePreferredSceneResources (r_radiance.value > 0 && r_radiance_hdr.value > 0);
	if (err != VK_SUCCESS && VID_TentScale () > 1)
	{
		/* The larger picture is what there was no room for: the picture is drawn at the screen's size, as it was before. */
		Con_Printf ("No room for a picture %g times its size (%d); r_tent is left out\n", VID_TentScale (), (int)err);
		tent_failed = true;
		radiance_hdr_failed = hdr_had_failed;
		VID_GetRenderSize (&vid.render_width, &vid.render_height);
		err = GL_TryCreatePreferredSceneResources (r_radiance.value > 0 && r_radiance_hdr.value > 0);
	}
	if (err != VK_SUCCESS) Sys_Error ("Couldn't create renderer resources: %i", (int)err);
	Sys_Printf ("Scene target format: %s\n", vulkan_globals.scene_hdr_active ? "RGBA16F" : "classic UNORM");
}

/*
===============
GL_DestroyMainRenderPasses
===============
*/

/*
===============
GL_DestroyRenderResources
===============
*/
static void GL_DestroyRenderResources (void)
{
	render_resources_created = false;

	GL_WaitForDeviceIdle ();

	if (!RCReceiverLive_Shutdown ()) Sys_Error ("Receiver slots still in use during renderer shutdown");
	R_ReceiverExperimentalShutdown ();
	R_RadianceFrameShutdown ();
	R_KRU_Destroy ();
	R_DestroyPipelines ();

	if (postprocess_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (postprocess_descriptor_set, &vulkan_globals.input_attachment_set_layout);
		postprocess_descriptor_set = VK_NULL_HANDLE;
	}
	if (wboit_resolve_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (wboit_resolve_descriptor_set, &vulkan_globals.oit_input_attachment_set_layout);
		wboit_resolve_descriptor_set = VK_NULL_HANDLE;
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
#if defined(_DEBUG)
	if (vulkan_globals.ray_debug_desc_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.ray_debug_desc_set, &vulkan_globals.ray_debug_set_layout);
		vulkan_globals.ray_debug_desc_set = VK_NULL_HANDLE;
	}
#endif

	R_DestroyFrameBuffers ();
	GL_DestroyAttachment (&ui_depth_buffer, &ui_depth_buffer_memory, &ui_depth_buffer_view);

	if (scene_upscale_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (scene_upscale_descriptor_set, &vulkan_globals.single_texture_set_layout);
		scene_upscale_descriptor_set = VK_NULL_HANDLE;
	}
	GL_DestroyUIColorBuffer ();

	GL_DestroyOITBuffers ();
	GL_DestroyColorBuffers ();

	if (vulkan_globals.particle_depth_descriptor_set != VK_NULL_HANDLE)
	{
		R_FreeDescriptorSet (vulkan_globals.particle_depth_descriptor_set, &vulkan_globals.input_attachment_set_layout);
		vulkan_globals.particle_depth_descriptor_set = VK_NULL_HANDLE;
	}
	R_DestroySSAO ();
	R_Post_Destroy ();
	GL_DestroyAttachment (&depth_buffer, &depth_buffer_memory, &depth_buffer_view);

	for (uint32_t i = 0; i < num_swap_chain_images; ++i)
	{
		vkDestroyImageView (vulkan_globals.device, swapchain_images_views[i], NULL);
		swapchain_images_views[i] = VK_NULL_HANDLE;

		// Swapchain images do not need to be destroyed
		swapchain_images[i] = VK_NULL_HANDLE;
	}

	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		vkDestroySemaphore (vulkan_globals.device, image_aquired_semaphores[i], NULL);
		image_aquired_semaphores[i] = VK_NULL_HANDLE;
	}

	for (uint32_t i = 0; i < num_swap_chain_images; ++i)
	{
		vkDestroySemaphore (vulkan_globals.device, draw_complete_semaphores[i], NULL);
		draw_complete_semaphores[i] = VK_NULL_HANDLE;
	}

	fpDestroySwapchainKHR (vulkan_globals.device, vulkan_swapchain, NULL);
	vulkan_swapchain = VK_NULL_HANDLE;

	R_DestroyRenderPasses ();
}

uint32_t GL_RenderFrameSlot (void)
{
	return current_cb_index;
}

VkQueryPool GL_GPUStageWorldQueries (uint32_t *first_query)
{
	if (!gpu_stage_frame_enabled || !timestamp_query_pool)
		return VK_NULL_HANDLE;
	*first_query = current_cb_index * GPU_QUERY_STRIDE + 2;
	return timestamp_query_pool;
}

VkQueryPool GL_GPUReceiverStageQueries (uint32_t *first_query)
{
	if (!gpu_stage_frame_enabled || !timestamp_query_pool)
		return VK_NULL_HANDLE;
	*first_query = current_cb_index * GPU_QUERY_STRIDE + 6;
	return timestamp_query_pool;
}

VkQueryPool GL_GPUKRUQueries (uint32_t *first_query)
{
	if (!gpu_stage_frame_enabled || !timestamp_query_pool)
		return VK_NULL_HANDLE;
	*first_query = current_cb_index * GPU_QUERY_STRIDE + 15;
	return timestamp_query_pool;
}

VkQueryPool GL_GPUPostQueries (uint32_t *first_query)
{
	if (!gpu_stage_frame_enabled || !timestamp_query_pool)
		return VK_NULL_HANDLE;
	*first_query = current_cb_index * GPU_QUERY_STRIDE + 18;
	return timestamp_query_pool;
}

/*
=================
GL_QueryMemoryBudget

What the device says this process may use of the heap a memory type is in, and
what it uses of it now. False on a device that does not say; `size` is set
either way.
=================
*/
qboolean GL_QueryMemoryBudget (uint32_t memory_type_index, VkDeviceSize *size, VkDeviceSize *budget, VkDeviceSize *usage)
{
	const uint32_t heap = vulkan_globals.memory_properties.memoryTypes[memory_type_index].heapIndex;
	*size = vulkan_globals.memory_properties.memoryHeaps[heap].size;
	*budget = *usage = 0;
	if (!vulkan_globals.memory_budget || !fpGetPhysicalDeviceMemoryProperties2)
		return false;
	ZEROED_STRUCT (VkPhysicalDeviceMemoryBudgetPropertiesEXT, budget_properties);
	budget_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
	ZEROED_STRUCT (VkPhysicalDeviceMemoryProperties2, properties);
	properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
	properties.pNext = &budget_properties;
	fpGetPhysicalDeviceMemoryProperties2 (vulkan_physical_device, &properties);
	*budget = budget_properties.heapBudget[heap];
	*usage = budget_properties.heapUsage[heap];
	return *budget > 0;
}

/*
=================
GL_BeginRenderingTask
=================
*/
void GL_BeginRenderingTask (void *unused)
{
	VkResult err;

	// Keep the profiling decision stable until this frame has been submitted.
	frame_timing_enabled = scr_speeds.value != 0 || gpu_measure_active || gpu_stage_active;
	gpu_stage_frame_enabled = gpu_stage_active;

	// Wait for this slot's previous GPU submission to finish before reusing
	// its command buffers and frame allocations.
	if (frame_submitted[current_cb_index])
	{
		const double wait_start = frame_timing_enabled ? Sys_DoubleTime () : 0.0;
		err = vkWaitForFences (vulkan_globals.device, 1, &command_buffer_fences[current_cb_index], VK_TRUE, UINT64_MAX);
		if (err != VK_SUCCESS)
			Sys_Error ("vkWaitForFences failed with code %i", (int)err);
		if (frame_timing_enabled)
			rs_gpuwaitaccum_us += (uint32_t)((Sys_DoubleTime () - wait_start) * 1000000.0);
	}

	/* Keep the completed fence signaled while fallible per-frame preparation
	 * checks slot ownership. Reset immediately before the next submission. */
	R_ReceiverExperimentalDiagnosticsCollect (current_cb_index);
	radiance_commands_ready[current_cb_index] = false;
	RCReceiverLive_Begin (current_cb_index);

	// Optional measurement uses the same fence-completed queries as scr_speeds
	// without scr_speeds' change of world rendering path.
	if (frame_timing_enabled && !timestamp_query_pool && timestamp_mask && vulkan_globals.device_properties.limits.timestampComputeAndGraphics &&
		(vulkan_globals.device_properties.limits.timestampPeriod > 0.0f))
	{
		ZEROED_STRUCT (VkQueryPoolCreateInfo, query_pool_create_info);
		query_pool_create_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
		query_pool_create_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
		query_pool_create_info.queryCount = GPU_QUERY_STRIDE * DOUBLE_BUFFERED;
		err = vkCreateQueryPool (vulkan_globals.device, &query_pool_create_info, NULL, &timestamp_query_pool);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateQueryPool failed with code %i", (int)err);
	}

	// The fence wait above guarantees this slot's previous timestamps are available.
	rs_gputime_us = 0;
	if (frame_timing_enabled && timestamps_written[current_cb_index])
	{
		uint64_t timestamps[2];
		if (vkGetQueryPoolResults (
				vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE, 2, sizeof (timestamps), timestamps, sizeof (uint64_t),
				VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
		{
			double ns = (double)((timestamps[1] - timestamps[0]) & timestamp_mask) * vulkan_globals.device_properties.limits.timestampPeriod;
			rs_gputime_us = (uint32_t)(ns / 1000.0);
			if (gpu_measure_active && gpu_measure_written[current_cb_index])
			{
				gpu_measure_ms += ns / 1000000.0;
				if (gpu_measure_samples < GPU_MEASURE_HISTORY_CAPACITY)
					gpu_measure_history[gpu_measure_samples] = (float)(ns / 1000000.0);
				++gpu_measure_samples;
			}
		}
		if (gpu_stage_active && gpu_stage_written[current_cb_index])
		{
			uint64_t post_times[4];
			if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 18, 4,
				sizeof (post_times), post_times, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				const double ms_per_tick = vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
				for (unsigned i = 0; i < countof (gpu_post_ms); ++i)
				{
					const double ms = (double)((post_times[i + 1] - post_times[i]) & timestamp_mask) * ms_per_tick;
					gpu_post_ms[i] += ms;
					if (gpu_post_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_post_history[i][gpu_post_samples] = (float)ms;
				}
				++gpu_post_samples;
			}
			uint64_t kru_times[3];
			if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 15, 3,
				sizeof (kru_times), kru_times, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				for (unsigned i = 0; i < countof (gpu_kru_ms); ++i)
				{
					double ms = (double)((kru_times[2] - kru_times[i]) & timestamp_mask) *
						vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
					gpu_kru_ms[i] += ms;
					if (gpu_kru_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_kru_history[i][gpu_kru_samples] = (float)ms;
				}
				++gpu_kru_samples;
			}
			uint64_t stage[4];
			if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 2, 4,
				sizeof (stage), stage, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				for (unsigned i = 0; i < 2; ++i)
				{
					double ms = (double)((stage[2 * i + 1] - stage[2 * i]) & timestamp_mask) *
						vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
					gpu_stage_ms[i] += ms;
					if (gpu_stage_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_stage_history[i][gpu_stage_samples] = (float)ms;
				}
				++gpu_stage_samples;
			}
			uint64_t receiver[6];
			/* Unsupported/full-resolution frames leave these queries unwritten.
			 * Fence completion permits a nonblocking read of submitted receivers. */
			if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 6, 6,
				sizeof (receiver), receiver, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				for (unsigned i = 0; i < 3; ++i)
				{
					double ms = (double)((receiver[2 * i + 1] - receiver[2 * i]) & timestamp_mask) *
						vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
					gpu_receiver_ms[i] += ms;
					if (gpu_receiver_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_receiver_history[i][gpu_receiver_samples] = (float)ms;
				}
				/* Frames without the full-resolution light pass leave this unwritten. */
				uint64_t light_end;
				double light_ms = 0.0;
				if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 14, 1,
					sizeof (light_end), &light_end, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
					light_ms = (double)((light_end - receiver[5]) & timestamp_mask) * vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
				gpu_receiver_ms[3] += light_ms;
				if (gpu_receiver_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_receiver_history[3][gpu_receiver_samples] = (float)light_ms;
				++gpu_receiver_samples;
				uint64_t passes[2];
				/* One-pass frames leave these unwritten, so read them separately. */
				if (vkGetQueryPoolResults (vulkan_globals.device, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE + 12, 2,
					sizeof (passes), passes, sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
				{
					const uint64_t bounds[4] = {receiver[4], passes[0], passes[1], receiver[5]};
					for (unsigned i = 0; i < 3; ++i)
					{
						double ms = (double)((bounds[i + 1] - bounds[i]) & timestamp_mask) *
							vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
						gpu_filter_pass_ms[i] += ms;
						if (gpu_filter_pass_samples < GPU_MEASURE_HISTORY_CAPACITY) gpu_filter_pass_history[i][gpu_filter_pass_samples] = (float)ms;
					}
					++gpu_filter_pass_samples;
				}
			}
		}
	}
	timestamps_written[current_cb_index] = false;
	gpu_stage_written[current_cb_index] = false;

	R_CollectDynamicBufferGarbage ();
	R_CollectMeshBufferGarbage ();
	R_CollectTLASGarbage ();
	TexMgr_CollectGarbage ();

	for (int pcbx_index = 0; pcbx_index < PCBX_NUM; ++pcbx_index)
	{
		cb_context_t *cbx = &vulkan_globals.primary_cb_contexts[pcbx_index];
		cbx->cb = primary_command_buffers[pcbx_index][current_cb_index];
		cbx->current_canvas = CANVAS_INVALID;
		memset (&cbx->current_pipeline, 0, sizeof (cbx->current_pipeline));

		ZEROED_STRUCT (VkCommandBufferBeginInfo, command_buffer_begin_info);
		command_buffer_begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		command_buffer_begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

		err = vkBeginCommandBuffer (cbx->cb, &command_buffer_begin_info);
		if (err != VK_SUCCESS)
			Sys_Error ("vkBeginCommandBuffer failed with code %i", (int)err);

		R_BeginDebugUtilsLabel (cbx, "Primary CB");
	}

	if (frame_timing_enabled && (timestamp_query_pool != VK_NULL_HANDLE))
	{
		VkCommandBuffer first_cb = vulkan_globals.primary_cb_contexts[0].cb;
		vkCmdResetQueryPool (first_cb, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE, GPU_QUERY_STRIDE);
		vkCmdWriteTimestamp (first_cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamp_query_pool, current_cb_index * GPU_QUERY_STRIDE);
	}

	for (int scbx_index = 0; scbx_index < SCBX_NUM; ++scbx_index)
	{
		for (int i = 0; i < SECONDARY_CB_MULTIPLICITY[scbx_index]; ++i)
		{
			cb_context_t *cbx = &vulkan_globals.secondary_cb_contexts[scbx_index][i];
			cbx->cb = secondary_command_buffers[scbx_index][current_cb_index][i];
			cbx->current_canvas = CANVAS_INVALID;
			memset (&cbx->current_pipeline, 0, sizeof (cbx->current_pipeline));

			{
				const main_render_pass_stencil_t main_render_pass_stencil = Sky_NeedStencil () ? MAIN_RENDER_PASS_STENCIL_CLEAR : MAIN_RENDER_PASS_NO_STENCIL;
				const main_render_pass_variant_t main_pass_variant = R_UseMBOIT ()	 ? MAIN_RENDER_PASS_MBOIT
																	 : R_UseWBOIT () ? MAIN_RENDER_PASS_OIT
																					 : MAIN_RENDER_PASS_STANDARD;
				R_ConfigureRenderContext (cbx, scbx_index, main_pass_variant, main_render_pass_stencil);
			}

			ZEROED_STRUCT (VkCommandBufferInheritanceInfo, inheritance_info);
			inheritance_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
			inheritance_info.renderPass = cbx->render_pass;
			inheritance_info.subpass = cbx->subpass;

			ZEROED_STRUCT (VkCommandBufferBeginInfo, command_buffer_begin_info);
			command_buffer_begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			command_buffer_begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
			command_buffer_begin_info.pInheritanceInfo = &inheritance_info;

			err = vkBeginCommandBuffer (cbx->cb, &command_buffer_begin_info);
			if (err != VK_SUCCESS)
				Sys_Error ("vkBeginCommandBuffer failed with code %i", (int)err);

			R_BeginDebugUtilsLabel (cbx, va ("CBX %d", scbx_index));
			if (gpu_stage_frame_enabled && timestamp_query_pool && i == 0 && (scbx_index == SCBX_WORLD || scbx_index == SCBX_ENTITIES))
				vkCmdWriteTimestamp (cbx->cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamp_query_pool,
					current_cb_index * GPU_QUERY_STRIDE + (scbx_index == SCBX_WORLD ? 2 : 4));

			const qboolean ui = cbx->subpass_type == SUBPASS_UI || cbx->subpass_type == SUBPASS_POST_PROCESS;
			VkRect2D	   render_area;
			render_area.offset.x = 0;
			render_area.offset.y = 0;
			render_area.extent.width = ui ? vid.width : vid.render_width;
			render_area.extent.height = ui ? vid.height : vid.render_height;
			vkCmdSetScissor (cbx->cb, 0, 1, &render_area);

			VkViewport viewport;
			viewport.x = 0;
			viewport.y = 0;
			viewport.width = render_area.extent.width;
			viewport.height = render_area.extent.height;
			viewport.minDepth = 0.0f;
			viewport.maxDepth = 1.0f;
			vkCmdSetViewport (cbx->cb, 0, 1, &viewport);

			if (scbx_index != SCBX_OIT_RESOLVE && !(scbx_index == SCBX_FTE_PARTICLES_BLEND && R_UseOIT ()) && R_HasGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND))
			{
				R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
				GL_SetCanvas (cbx, CANVAS_NONE);
			}
		}
	}

	R_SwapDynamicBuffers ();
	/* Clear the reused slot even on frames without ECS visuals. */
	R_DisableECSVisualGPU ();
	R_ECSGPUReset ();
	/* Clear any prior radiance publication without scheduling an extra task
	 * on the normal, classic-lighting path. */
	if (r_radiance.value <= 0)
		GL_RadiancePrepareTask (NULL);
}

VkPhysicalDevice GL_RadiancePhysicalDevice (void)
{
	return vulkan_physical_device;
}

bool GL_RadianceCommandsReady (void)
{
	return radiance_commands_ready[current_cb_index];
}

/* Runs after the slot fence, view, visible entities and dynamic lights are
 * ready, before the draw workers. The independent CB can be abandoned on any
 * resource/scene failure without discarding other recorded frame work. */
void GL_RadiancePrepareTask (void *unused)
{
	(void)unused;
	const uint32_t slot = current_cb_index;
	cb_context_t *cbx = &vulkan_globals.primary_cb_contexts[PCBX_RADIANCE];
	const bool requested = r_radiance.value > 0;
	if (R_RadianceFramePrepare (slot, command_buffer_fences[slot], cbx->cb))
	{
		R_SetMeshletRadianceFrame (true);
		radiance_commands_ready[slot] = true;
		return;
	}
	if (!requested)
	{
		R_RadianceFrameDiscard (slot, cbx->cb);
		return;
	}
	VkResult err = vkResetCommandBuffer (cbx->cb, 0);
	if (err != VK_SUCCESS) Sys_Error ("vkResetCommandBuffer failed with code %i", (int)err);
	R_RadianceFrameDiscard (slot, cbx->cb);
	VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	err = vkBeginCommandBuffer (cbx->cb, &begin);
	if (err != VK_SUCCESS) Sys_Error ("vkBeginCommandBuffer failed with code %i", (int)err);
	R_BeginDebugUtilsLabel (cbx, "Primary CB");
}

/*
=================
GL_SynchronizeEndRenderingTask
=================
*/
void GL_SynchronizeEndRenderingTask (void)
{
	// Wait until the CPU has submitted the frame. The GPU may still be drawing it.
	if (prev_end_rendering_task != INVALID_TASK_HANDLE)
	{
		Task_Join (prev_end_rendering_task, TASK_TIMEOUT_INFINITE);
		prev_end_rendering_task = INVALID_TASK_HANDLE;
	}
}

/*
=================
GL_BeginRendering
=================
*/
static oit_mode_t GL_FrameOITModeForCvarValue (int r_oit_value)
{
	if (r_oit_value == 1)
		return OIT_MODE_WBOIT;
	if (r_oit_value >= 2)
		return OIT_MODE_MBOIT;
	return OIT_MODE_NONE;
}

void GL_DrawSceneUpscale (cb_context_t *cbx)
{
	if (!ui_color_buffer)
		return;

	const qboolean temporal = R_KRU_Active ();
	R_BeginDebugUtilsLabel (cbx, temporal ? "KRU Display" : "Scene Upscale");
	const VkViewport viewport = {0, 0, vid.width, vid.height, 0, 1};
	const struct
	{
		float	 output_size_rcp[2];
		uint32_t upscale_filter;
	} constants = {{1.0f / vid.width, 1.0f / vid.height}, temporal ? 2 : q_min (GL_SceneUpscaleFilter (), 1)};
	vkCmdSetViewport (cbx->cb, 0, 1, &viewport);
	R_BindGraphicsPipeline (cbx, PIPELINE_SCENE_UPSCALE);
	const VkDescriptorSet upscale_set = temporal ? R_KRU_DisplaySet ((uint32_t)r_framecount) : scene_upscale_descriptor_set;
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, cbx->current_pipeline.layout.handle, 0, 1, &upscale_set, 0, NULL);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof (constants), &constants);
	vkCmdDraw (cbx->cb, 3, 1, 0, 0);
	GL_SetCanvas (cbx, CANVAS_NONE); // The next GUI draw must restore its projection constants.
	R_EndDebugUtilsLabel (cbx);
}

qboolean GL_BeginRendering (qboolean use_tasks, task_handle_t *begin_rendering_task, int *width, int *height)
{
	if (!use_tasks)
		GL_SynchronizeEndRenderingTask ();

	const int		 requested_oit_value = (int)r_oit.value;
	const oit_mode_t requested_oit_mode = GL_FrameOITModeForCvarValue (requested_oit_value);
	const qboolean	 oit_mode_changed = (requested_oit_mode != frame_oit_mode);
	frame_oit_mode = requested_oit_mode;
	const bool hdr_requested = r_radiance.value > 0 && r_radiance_hdr.value > 0;
	if (!hdr_requested) radiance_hdr_failed = false;
	if (!(r_tent.value > 1)) tent_failed = false;
	const bool hdr_mode_changed = vulkan_globals.scene_hdr_active != (hdr_requested && vulkan_globals.scene_hdr_supported && !radiance_hdr_failed);
	const qboolean render_pass_setup_changed = R_SetupRenderPasses ();

	int render_width, render_height;
	VID_GetRenderSize (&render_width, &render_height);
	int wanted_width, wanted_height;
	VID_GetInternalSize (&wanted_width, &wanted_height);
	const qboolean render_size_changed =
		render_width != vid.render_width || render_height != vid.render_height || wanted_width != internal_width || wanted_height != internal_height;
	const bool upscale_mode_changed = kru_requested != (r_upscalefilter.value >= 2);
	if (vid.restart_next_frame || (render_resources_created &&
		(oit_mode_changed || hdr_mode_changed || render_pass_setup_changed || render_size_changed || upscale_mode_changed)))
	{
		VID_Restart (false);
		vid.restart_next_frame = false;
		frame_oit_mode = GL_FrameOITModeForCvarValue (requested_oit_value);
	}
	/* Probe spacing changes only the sparse mapping, not video resources.
	 * Its rare replacement drains in-flight readers before tasks are created. */
	(void)R_RadianceFrameApplySpacing ();

	if (!render_resources_created)
	{
		GL_CreateRenderResources ();

		if (!render_resources_created)
		{
			return false;
		}
	}

	*width = vid.width;
	*height = vid.height;

	if (use_tasks)
		*begin_rendering_task = Task_AllocateAndAssignFunc (GL_BeginRenderingTask, NULL, 0);
	else
		GL_BeginRenderingTask (NULL);

	return true;
}

/*
=================
GL_AcquireNextSwapChainImage
=================
*/
qboolean GL_AcquireNextSwapChainImage (void)
{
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

	VkResult err = fpAcquireNextImageKHR (
		vulkan_globals.device, vulkan_swapchain, UINT64_MAX, image_aquired_semaphores[current_cb_index], VK_NULL_HANDLE, &current_swapchain_buffer);
#if defined(VK_EXT_full_screen_exclusive)
	if ((err == VK_ERROR_OUT_OF_DATE_KHR) || (err == VK_ERROR_SURFACE_LOST_KHR) || (err == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT))
#else
	if ((err == VK_ERROR_OUT_OF_DATE_KHR) || (err == VK_ERROR_SURFACE_LOST_KHR))
#endif
	{
		vid.restart_next_frame = true;
		if (err == VK_ERROR_SURFACE_LOST_KHR)
			surface_lost = true;
		return false;
	}
	else if (err == VK_SUBOPTIMAL_KHR)
	{
		vid.restart_next_frame = true;
	}
	else if (err != VK_SUCCESS)
		Sys_Error ("Couldn't acquire next image with code %i", (int)err);

	num_images_acquired += 1;
	return true;
}

void ScheduleScreenshotCopy (VkCommandBuffer command_buffer, VkBuffer *buffer, vulkan_memory_t *memory)
{
	R_CreateBuffer (
		buffer, memory, glwidth * glheight * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT, NULL,
		NULL, "Screenshot");

	{
		ZEROED_STRUCT (VkImageMemoryBarrier, image_barrier);
		image_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		image_barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		image_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		image_barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		image_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		image_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		image_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		image_barrier.image = swapchain_images[current_swapchain_buffer];
		image_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_barrier.subresourceRange.baseMipLevel = 0;
		image_barrier.subresourceRange.levelCount = 1;
		image_barrier.subresourceRange.baseArrayLayer = 0;
		image_barrier.subresourceRange.layerCount = 1;

		vkCmdPipelineBarrier (
			command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &image_barrier);
	}

	ZEROED_STRUCT (VkBufferImageCopy, image_copy);
	image_copy.bufferOffset = 0;
	image_copy.bufferRowLength = glwidth;
	image_copy.bufferImageHeight = glheight;
	image_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_copy.imageSubresource.layerCount = 1;
	image_copy.imageExtent.width = glwidth;
	image_copy.imageExtent.height = glheight;
	image_copy.imageExtent.depth = 1;

	vkCmdCopyImageToBuffer (command_buffer, swapchain_images[current_swapchain_buffer], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *buffer, 1, &image_copy);

	{
		ZEROED_STRUCT (VkImageMemoryBarrier, image_barrier);
		image_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		image_barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		image_barrier.dstAccessMask = 0;
		image_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		image_barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		image_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		image_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		image_barrier.image = swapchain_images[current_swapchain_buffer];
		image_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		image_barrier.subresourceRange.baseMipLevel = 0;
		image_barrier.subresourceRange.levelCount = 1;
		image_barrier.subresourceRange.baseArrayLayer = 0;
		image_barrier.subresourceRange.layerCount = 1;

		vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &image_barrier);
	}
}

void WriteScreenshot (VkBuffer buffer, vulkan_memory_t memory)
{
	SDL_LockMutex (vulkan_globals.queue_mutex);
	vkDeviceWaitIdle (vulkan_globals.device);
	SDL_UnlockMutex (vulkan_globals.queue_mutex);
	vulkan_globals.device_idle = true;

	void *buffer_ptr;
	VkResult map_result = vkMapMemory (vulkan_globals.device, memory.handle, 0, VK_WHOLE_SIZE, 0, &buffer_ptr);
	if (map_result != VK_SUCCESS)
		Sys_Error ("vkMapMemory for screenshot failed with code %i", (int)map_result);

	ZEROED_STRUCT (VkMappedMemoryRange, range);
	range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
	range.memory = memory.handle;
	range.size = VK_WHOLE_SIZE;
	vkInvalidateMappedMemoryRanges (vulkan_globals.device, 1, &range);

	qboolean bgra = (vulkan_globals.swap_chain_format == VK_FORMAT_B8G8R8A8_UNORM) || (vulkan_globals.swap_chain_format == VK_FORMAT_B8G8R8A8_SRGB);
	/* What an HDR10 screen was sent is made a picture for an ordinary one: a file of a picture is that. */
	if (vulkan_globals.hdr_output)
		HdrOutput_ToOrdinary (buffer_ptr, glwidth * glheight, vulkan_globals.swap_chain_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32, CLAMP (40.0f, vid_hdr_white.value, 1000.0f));
	else if (bgra)
	{
		byte	 *data = (byte *)buffer_ptr;
		const int size = glwidth * glheight * 4;
		for (int i = 0; i < size; i += 4)
		{
			const byte temp = data[i];
			data[i] = data[i + 2];
			data[i + 2] = temp;
		}
	}

	// with the Steam API active, screenshots go to the Steam library instead (from Ironwail)
	if (Steam_SaveScreenshot (buffer_ptr, glwidth, glheight))
		Con_Printf ("Wrote screenshot to the Steam library\n");
	else
	{
		qboolean ok;
		if (!q_strncasecmp (screenshot_ext, "png", sizeof (screenshot_ext)))
			ok = Image_WritePNG (screenshot_imagename, buffer_ptr, glwidth, glheight, 32, true);
		else if (!q_strncasecmp (screenshot_ext, "tga", sizeof (screenshot_ext)))
			ok = Image_WriteTGA (screenshot_imagename, buffer_ptr, glwidth, glheight, 32, true);
		else if (!q_strncasecmp (screenshot_ext, "jpg", sizeof (screenshot_ext)))
			ok = Image_WriteJPG (screenshot_imagename, buffer_ptr, glwidth, glheight, 32, screenshot_quality, true);
		else
			ok = false;

		if (ok)
		{
			Con_SafePrintf ("Wrote ");
			Con_LinkPrintf (va ("%s/%s", com_gamedir, screenshot_imagename), "%s", screenshot_imagename);
			Con_SafePrintf ("\n");
		}
		else
			Con_Printf ("SCR_ScreenShot_f: Couldn't create %s\n", screenshot_imagename);
	}

	R_FreeBuffer (buffer, &memory, NULL);
}

/*
=================
GL_EndRenderingTask
=================
*/

static void GL_RecordOITResolveContext (end_rendering_parms_t *parms, VkRect2D render_area)
{
	if (!parms->use_oit)
		return;

	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_OIT_RESOLVE];
	vkCmdSetScissor (cbx->cb, 0, 1, &render_area);

	VkViewport viewport;
	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = (float)parms->render_width;
	viewport.height = (float)parms->render_height;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	vkCmdSetViewport (cbx->cb, 0, 1, &viewport);

	if (parms->use_mboit)
	{
		R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.mboit_resolve_pipeline);
		vkCmdBindDescriptorSets (
			cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.mboit_resolve_pipeline.layout.handle, 0, 1,
			&vulkan_globals.mboit_input_attachment_descriptor_set, 0, NULL);
	}
	else
	{
		R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.wboit_resolve_pipeline);
		vkCmdBindDescriptorSets (
			cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.wboit_resolve_pipeline.layout.handle, 0, 1, &wboit_resolve_descriptor_set, 0, NULL);
	}
	vkCmdDraw (cbx->cb, 3, 1, 0, 0);
}

typedef struct
{
	VkCommandBuffer commands;
	VkBuffer		buffer;
	vulkan_memory_t memory;
} frame_readback_t;

static void GL_RecordFrameReadback (void *data)
{
	frame_readback_t *readback = data;
	ScheduleScreenshotCopy (readback->commands, &readback->buffer, &readback->memory);
}

static void GL_EndRenderingTask (end_rendering_parms_t *parms)
{
	R_SubmitStagingBuffers ();
	R_FlushDynamicBuffers ();

	VkResult err;
	int		 cb_index = current_cb_index;

	VkRect2D render_area;
	render_area.offset.x = 0;
	render_area.offset.y = 0;
	render_area.extent.width = parms->render_width;
	render_area.extent.height = parms->render_height;

	const double display_wait_start = frame_timing_enabled ? Sys_DoubleTime () : 0.0;
#if defined(VK_KHR_present_wait2)
	// cap the number of frames queued for display: DXGI layered swapchains force 3+ images, so
	// under FIFO the acquire alone lets the CPU run several vblanks ahead of scan out
	const uint64_t max_frame_latency = (uint64_t)CLAMP (1, (int)vid_maxframelatency.value, 8);
	if (swapchain_present_wait && parms->swapchain && (vid_maxframelatency.value > 0) && (vid_vsync.value > 0) && (current_present_id + 1 > max_frame_latency))
	{
		ZEROED_STRUCT (VkPresentWait2InfoKHR, present_wait_2_info);
		present_wait_2_info.sType = VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR;
		present_wait_2_info.presentId = current_present_id + 1 - max_frame_latency;
		present_wait_2_info.timeout = 50ull * 1000ull * 1000ull;
		fpWaitForPresent2KHR (vulkan_globals.device, vulkan_swapchain, &present_wait_2_info);
	}
#endif

	qboolean swapchain_acquired = parms->swapchain && GL_AcquireNextSwapChainImage ();
	if (frame_timing_enabled)
		rs_gpuwaitaccum_us += (uint32_t)((Sys_DoubleTime () - display_wait_start) * 1000000.0);
	if (swapchain_acquired == true)
	{
		cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_POST_PROCESS];

		// Render post process
		GL_Viewport (cbx, 0, 0, vid.width, vid.height, 0.0f, 1.0f);
		/* For a screen sent HDR10: how many nits white is, and the most it is sent. */
		const float headroom = VID_HdrHeadroom ();
		const float white = headroom > 0 ? CLAMP (40.0f, vid_hdr_white.value, 1000.0f) : 0.0f;
		float postprocess_values[4] = {vid_gamma.value, q_min (2.0f, q_max (1.0f, vid_contrast.value)), white, white * headroom};

		R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.postprocess_pipeline);
		vkCmdBindDescriptorSets (
			cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.postprocess_pipeline.layout.handle, 0, 1, &postprocess_descriptor_set, 0, NULL);
		R_PushConstants (cbx, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof (postprocess_values), postprocess_values);
		vkCmdDraw (cbx->cb, 3, 1, 0, 0);
	}

	GL_RecordOITResolveContext (parms, render_area);

	for (int scbx_index = 0; scbx_index < SCBX_NUM; ++scbx_index)
	{
		for (int i = 0; i < SECONDARY_CB_MULTIPLICITY[scbx_index]; ++i)
		{
			cb_context_t *cbx = &vulkan_globals.secondary_cb_contexts[scbx_index][i];
			if (gpu_stage_frame_enabled && timestamp_query_pool && i == SECONDARY_CB_MULTIPLICITY[scbx_index] - 1 &&
				(scbx_index == SCBX_WORLD || scbx_index == SCBX_MODELS))
				vkCmdWriteTimestamp (cbx->cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamp_query_pool,
					cb_index * GPU_QUERY_STRIDE + (scbx_index == SCBX_WORLD ? 3 : 5));
			R_EndDebugUtilsLabel (cbx);
			err = vkEndCommandBuffer (cbx->cb);
			if (err != VK_SUCCESS)
				Sys_Error ("vkEndCommandBuffer failed with code %i", (int)err);
		}
	}

	VkCommandBuffer render_passes_cb = vulkan_globals.primary_cb_contexts[PCBX_RENDER_PASSES].cb;

	frame_readback_t readback = {.commands = render_passes_cb};
	VkCommandBuffer	 submit_cbs[PCBX_NUM];
	const uint32_t	 submit_count = R_RecordFrame (
		  parms, swapchain_acquired, current_swapchain_buffer, submit_cbs, countof (submit_cbs), take_screenshot ? GL_RecordFrameReadback : NULL, &readback);

	if (frame_timing_enabled && (timestamp_query_pool != VK_NULL_HANDLE))
	{
		vkCmdWriteTimestamp (render_passes_cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamp_query_pool, cb_index * GPU_QUERY_STRIDE + 1);
		timestamps_written[cb_index] = true;
		gpu_measure_written[cb_index] = gpu_measure_active;
		gpu_stage_written[cb_index] = gpu_stage_frame_enabled;
	}

	{
		for (int pcbx_index = 0; pcbx_index < PCBX_NUM; ++pcbx_index)
		{
			R_EndDebugUtilsLabel (&vulkan_globals.primary_cb_contexts[pcbx_index]);
			err = vkEndCommandBuffer (vulkan_globals.primary_cb_contexts[pcbx_index].cb);
			if (err != VK_SUCCESS)
				Sys_Error ("vkEndCommandBuffer failed with code %i", (int)err);
		}

		ZEROED_STRUCT (VkSubmitInfo, submit_info);
		submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submit_info.commandBufferCount = submit_count;
		submit_info.pCommandBuffers = submit_cbs;
		submit_info.waitSemaphoreCount = swapchain_acquired ? 1 : 0;
		submit_info.pWaitSemaphores = &image_aquired_semaphores[cb_index];
		submit_info.signalSemaphoreCount = swapchain_acquired ? 1 : 0;
		submit_info.pSignalSemaphores = &draw_complete_semaphores[current_swapchain_buffer];
		VkPipelineStageFlags wait_dst_stage_mask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		submit_info.pWaitDstStageMask = &wait_dst_stage_mask;

		if (!RCReceiverLive_BeforeSubmit (cb_index, command_buffer_fences[cb_index]))
			Sys_Error ("Receiver slot could not track its submitted fence");
		if (!R_ReceiverExperimentalDiagnosticsSubmitted (cb_index, command_buffer_fences[cb_index]))
			Sys_Error ("Receiver diagnostics could not track its submitted fence");
		SDL_LockMutex (vulkan_globals.queue_mutex);
		err = vkResetFences (vulkan_globals.device, 1, &command_buffer_fences[cb_index]);
		if (err != VK_SUCCESS)
			Sys_Error ("vkResetFences failed with code %i", (int)err);
		err = vkQueueSubmit (vulkan_globals.queue, 1, &submit_info, command_buffer_fences[cb_index]);
		SDL_UnlockMutex (vulkan_globals.queue_mutex);
		if (err != VK_SUCCESS)
		{
			if (radiance_commands_ready[cb_index])
				R_RadianceFrameDiscard (cb_index, vulkan_globals.primary_cb_contexts[PCBX_RADIANCE].cb);
			Sys_Error ("vkQueueSubmit failed with code %i", (int)err);
		}
		if (radiance_commands_ready[cb_index])
			R_RadianceFrameSubmitted (cb_index, vulkan_globals.primary_cb_contexts[PCBX_RADIANCE].cb);
	}

	vulkan_globals.device_idle = false;

	if (take_screenshot && (readback.buffer != VK_NULL_HANDLE))
	{
		WriteScreenshot (readback.buffer, readback.memory);
		take_screenshot = false;
	}

	if (swapchain_acquired == true)
	{
		ZEROED_STRUCT (VkPresentInfoKHR, present_info);
		present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		present_info.swapchainCount = 1;
		present_info.pSwapchains = &vulkan_swapchain, present_info.pImageIndices = &current_swapchain_buffer;
		present_info.waitSemaphoreCount = 1;
		present_info.pWaitSemaphores = &draw_complete_semaphores[current_swapchain_buffer];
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
		/* A screenshot can wait for the preceding submit and mark the device
		 * idle. Presentation queues more work and uses the wait semaphore. */
		vulkan_globals.device_idle = false;
#if defined(VK_KHR_present_wait2)
		if (swapchain_present_wait)
			current_present_id = next_present_id;
#endif
#if defined(VK_EXT_full_screen_exclusive)
		if ((err == VK_ERROR_OUT_OF_DATE_KHR) || (err == VK_ERROR_SURFACE_LOST_KHR) || (err == VK_SUBOPTIMAL_KHR) ||
			(err == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT))
#else
		if ((err == VK_ERROR_OUT_OF_DATE_KHR) || (err == VK_ERROR_SURFACE_LOST_KHR) || (err == VK_SUBOPTIMAL_KHR))
#endif
		{
			vid.restart_next_frame = true;
			if (err == VK_ERROR_SURFACE_LOST_KHR)
				surface_lost = true;
		}
		else if (err != VK_SUCCESS)
			Sys_Error ("vkQueuePresentKHR failed with code %i", (int)err);

		if (err == VK_SUCCESS || err == VK_ERROR_OUT_OF_DATE_KHR || err == VK_ERROR_SURFACE_LOST_KHR)
			num_images_acquired -= 1;
	}

	frame_submitted[cb_index] = true;
	current_cb_index = (current_cb_index + 1) % DOUBLE_BUFFERED;
}

/*
=================
GL_EndRendering
=================
*/
task_handle_t GL_EndRendering (qboolean use_tasks, qboolean swapchain)
{
	end_rendering_parms_t parms = {
		.swapchain = swapchain,
		.use_oit = R_UseOIT (),
		.use_mboit = R_UseMBOIT (),
		.render_warp = render_warp,
		.vid_palettize = vid_palettize.value != 0,
		.polyblend = gl_polyblend.value != 0,
		.menu = key_dest == key_menu,
		.menu_alpha = 1.0f - M_MenuPreviewFraction (),
		.hdr_tonemap = vulkan_globals.scene_hdr_active && R_RadianceActive () && r_radiance_highlight.value > 0 &&
			!r_fullbright_cheatsafe && !r_lightmap_cheatsafe,
		.hdr_contrast = isfinite (vid_contrast.value) ? CLAMP (1.0f, vid_contrast.value, 2.0f) : 1.0f,
		/* The glow and AgX are of light: the views that show the map plainly, with no light, have neither. */
		.tonemap = !r_fullbright_cheatsafe && !r_lightmap_cheatsafe ? (uint32_t)R_Post_Tonemap () : 0,
		.bloom = !r_fullbright_cheatsafe && !r_lightmap_cheatsafe ? R_Post_BloomAmount () : 0.0f,
		.ghost = !r_fullbright_cheatsafe && !r_lightmap_cheatsafe ? R_Post_GhostAmount () : 0.0f,
		.ghost_least = R_Post_GhostLeast (),
		.ghost_blur = R_Post_GhostBlur (),
		.ghost_panini = R_Post_GhostPanini (),
		.ghost_tan = tanf (CLAMP (1.0f, r_refdef.fov_x, 170.0f) * (float)M_PI / 360.0f),
		.exposure = R_Post_Exposure (),
		/* Light brighter than white is kept only in a picture that is floating point. */
		.headroom = vulkan_globals.scene_hdr_active ? VID_HdrHeadroom () : 0.0f,
		.dof = !r_fullbright_cheatsafe && !r_lightmap_cheatsafe && R_Post_DofActive (),
#if defined(_DEBUG)
		.ray_debug = r_raydebug.value && (bmodel_tlas != VK_NULL_HANDLE),
#endif
		.vid_width = vid.width,
		.vid_height = vid.height,
		.render_width = vid.render_width,
		.render_height = vid.render_height,
		.time = fmod (M_ForcedUnderwater () ? realtime : cl.time, 2.0 * M_PI),
		.color_clear_value = vulkan_globals.color_clear_value,
		.v_blend[0] = v_blend[0],
		.v_blend[1] = v_blend[1],
		.v_blend[2] = v_blend[2],
		.v_blend[3] = v_blend[3],
		.origin =
			{
				r_refdef.vieworg[0],
				r_refdef.vieworg[1],
				r_refdef.vieworg[2],
			},
		.forward =
			{
				-vulkan_globals.view_matrix[2],
				-vulkan_globals.view_matrix[6],
				-vulkan_globals.view_matrix[10],
			},
		.right =
			{
				vulkan_globals.view_matrix[0],
				vulkan_globals.view_matrix[4],
				vulkan_globals.view_matrix[8],
			},
		.down =
			{
				-vulkan_globals.view_matrix[1],
				-vulkan_globals.view_matrix[5],
				-vulkan_globals.view_matrix[9],
			},
	};
	task_handle_t end_rendering_task = INVALID_TASK_HANDLE;
	if (use_tasks)
		end_rendering_task = Task_AllocateAndAssignFunc ((task_func_t)GL_EndRenderingTask, &parms, sizeof (parms));
	else
		GL_EndRenderingTask (&parms);
	return end_rendering_task;
}

/*
=================
GL_WaitForDeviceIdle
=================
*/
void GL_WaitForDeviceIdle (void)
{
	assert (!Tasks_IsWorker ());
	GL_SynchronizeEndRenderingTask ();
	if (!vulkan_globals.device_idle)
	{
		R_SubmitStagingBuffers ();
		SDL_LockMutex (vulkan_globals.queue_mutex);
		vkDeviceWaitIdle (vulkan_globals.device);
		SDL_UnlockMutex (vulkan_globals.queue_mutex);
	}

	vulkan_globals.device_idle = true;
}

/*
=================
VID_SetMouseCursor
=================
*/
static SDL_Cursor *cursor_default;
static SDL_Cursor *cursor_hand;
static SDL_Cursor *cursor_ibeam;

static void VID_CreateCursors (void)
{
#ifdef USE_SDL3
	cursor_default = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_DEFAULT);
	cursor_hand = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_POINTER);
	cursor_ibeam = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_TEXT);
#else
	cursor_default = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_ARROW);
	cursor_hand = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_HAND);
	cursor_ibeam = SDL_CreateSystemCursor (SDL_SYSTEM_CURSOR_IBEAM);
#endif
}

static void VID_DestroyCursors (void)
{
#ifdef USE_SDL3
	SDL_DestroyCursor (cursor_default);
	SDL_DestroyCursor (cursor_hand);
	SDL_DestroyCursor (cursor_ibeam);
#else
	SDL_FreeCursor (cursor_default);
	SDL_FreeCursor (cursor_hand);
	SDL_FreeCursor (cursor_ibeam);
#endif
	cursor_default = NULL;
	cursor_hand = NULL;
	cursor_ibeam = NULL;
}

void VID_SetMouseCursor (mousecursor_t cursor)
{
	static mousecursor_t current_cursor = MOUSECURSOR_DEFAULT;

	if (cursor == current_cursor)
		return;
	current_cursor = cursor;

	switch (cursor)
	{
	case MOUSECURSOR_HAND:
		SDL_SetCursor (cursor_hand);
		break;

	case MOUSECURSOR_IBEAM:
		SDL_SetCursor (cursor_ibeam);
		break;

	case MOUSECURSOR_DEFAULT:
	default:
		SDL_SetCursor (cursor_default);
		break;
	}
}

/*
=================
VID_Shutdown
=================
*/
void VID_Shutdown (void)
{
	if (vid_initialized)
	{
		assert (draw_context != NULL);
		/* Meshlet/Hi-Z teardown requires an idle device, even when no meshlet
		 * world buffer was allocated. Startup can fail before staging is ready. */
		if (vulkan_globals.device != VK_NULL_HANDLE && vulkan_globals.queue_mutex != NULL)
		{
			if (vid_staging_ready)
				GL_WaitForDeviceIdle ();
			else
			{
				GL_SynchronizeEndRenderingTask ();
				SDL_LockMutex (vulkan_globals.queue_mutex);
				vkDeviceWaitIdle (vulkan_globals.device);
				SDL_UnlockMutex (vulkan_globals.queue_mutex);
				vulkan_globals.device_idle = true;
			}
		}
		R_PipelineCacheShutdown ();
		R_ShutdownMeshlets ();
		/* Destroy the swapchain and surface before SDL closes its window and
		 * display. Initialization can fail before either one exists. */
		if (vulkan_globals.device != VK_NULL_HANDLE && vulkan_swapchain != VK_NULL_HANDLE)
			GL_DestroyRenderResources ();
		if (vulkan_instance != VK_NULL_HANDLE && vulkan_surface != VK_NULL_HANDLE && fpDestroySurfaceKHR)
		{
			fpDestroySurfaceKHR (vulkan_instance, vulkan_surface, NULL);
			vulkan_surface = VK_NULL_HANDLE;
		}
		VID_DestroyCursors ();
		SDL_DestroyWindow (draw_context);
		draw_context = NULL;
		SDL_QuitSubSystem (SDL_INIT_VIDEO);
		PL_VID_Shutdown ();
	}
}

/*
===================================================================

MAIN WINDOW

===================================================================
*/

/*
================
ClearAllStates
================
*/
static void ClearAllStates (void)
{
	Key_ClearStates ();
	IN_ClearStates ();
}

//==========================================================================
//
//  COMMANDS
//
//==========================================================================

/*
=================
VID_DescribeCurrentMode_f
=================
*/
static void VID_DescribeCurrentMode_f (void)
{
	if (draw_context)
		Con_Printf (
			"%dx%dx%d %gHz %s\n", VID_GetCurrentWidth (), VID_GetCurrentHeight (), VID_GetCurrentBPP (), VID_GetCurrentRefreshRate (),
			VID_GetFullscreen () ? "fullscreen" : "windowed");
}

/*
=================
VID_DescribeModes_f -- johnfitz -- changed formatting, and added refresh rates after each mode.
=================
*/
static void VID_DescribeModes_f (void)
{
	int i;
	int lastwidth, lastheight, count;

	lastwidth = lastheight = count = 0;

	for (i = 0; i < nummodes; i++)
	{
		if (lastwidth != modelist[i].width || lastheight != modelist[i].height)
		{
			if (count > 0)
				Con_SafePrintf ("\n");
			Con_SafePrintf ("   %4i x %4i : %g", modelist[i].width, modelist[i].height, modelist[i].refreshrate);
			lastwidth = modelist[i].width;
			lastheight = modelist[i].height;
			count++;
		}
	}
	Con_Printf ("\n%i modes\n", count);
}

//==========================================================================
//
//  INIT
//
//==========================================================================

/*
=================
VID_InitModelist
=================
*/
static void VID_InitModelist (void)
{
#ifdef USE_SDL3
	SDL_DisplayID	  display = SDL_GetPrimaryDisplay ();
	int				  count = 0;
	SDL_DisplayMode **modes = (SDL_DisplayMode **)SDL_GetFullscreenDisplayModes (display, &count);
	int				  i;

	if (!modes)
	{
		nummodes = 0;
		return;
	}

	modelist = Mem_Realloc (modelist, sizeof (vmode_t) * count);
	nummodes = 0;

	for (i = 0; i < count; i++)
	{
		const SDL_DisplayMode *mode = modes[i];
		modelist[nummodes].width = mode->w;
		modelist[nummodes].height = mode->h;
		modelist[nummodes].refreshrate = mode->refresh_rate;
		nummodes++;
	}

	SDL_free (modes);
#else
	const int sdlmodes = SDL_GetNumDisplayModes (0);
	int		  i;

	modelist = Mem_Realloc (modelist, sizeof (vmode_t) * sdlmodes);
	nummodes = 0;
	for (i = 0; i < sdlmodes; i++)
	{
		SDL_DisplayMode mode;

		if (SDL_GetDisplayMode (0, i, &mode) == 0)
		{
			modelist[nummodes].width = mode.w;
			modelist[nummodes].height = mode.h;
			modelist[nummodes].refreshrate = mode.refresh_rate;
			nummodes++;
		}
	}
#endif
}

/*
=================
R_CreatePaletteOctreeBuffers
=================
*/
static void R_CreatePaletteOctreeBuffers (uint32_t *colors, int num_colors, palette_octree_node_t *nodes, int num_nodes)
{
	const int colors_size = num_colors * sizeof (uint32_t);
	const int nodes_size = num_nodes * sizeof (palette_octree_node_t);

	buffer_create_info_t buffer_create_infos[2] = {
		{&palette_colors_buffer, colors_size, 0, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, NULL, NULL, "Palette colors"},
		{&palette_octree_buffer, nodes_size, 0, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, NULL, NULL, "Palette octree"},
	};

	vulkan_memory_t memory;
	R_CreateBuffers (
		countof (buffer_create_infos), buffer_create_infos, &memory, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_misc_allocations, "Palette");

	{
		VkBuffer		staging_buffer;
		VkCommandBuffer command_buffer;
		int				staging_offset;
		uint32_t	   *staging_memory = (uint32_t *)R_StagingAllocate (colors_size, 1, &command_buffer, &staging_buffer, &staging_offset);

		VkBufferCopy region;
		region.srcOffset = staging_offset;
		region.dstOffset = 0;
		region.size = colors_size;
		vkCmdCopyBuffer (command_buffer, staging_buffer, palette_colors_buffer, 1, &region);

		R_StagingBeginCopy ();
		memcpy (staging_memory, colors, colors_size);
		R_StagingEndCopy ();

		ZEROED_STRUCT (VkBufferViewCreateInfo, buffer_view_create_info);
		buffer_view_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
		buffer_view_create_info.buffer = palette_colors_buffer;
		buffer_view_create_info.format = VK_FORMAT_R8G8B8A8_UNORM;
		buffer_view_create_info.range = VK_WHOLE_SIZE;
		VkResult err = vkCreateBufferView (vulkan_globals.device, &buffer_view_create_info, NULL, &palette_buffer_view);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBufferView failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)palette_buffer_view, VK_OBJECT_TYPE_BUFFER_VIEW, "Palette colors");
	}

	{
		VkBuffer		staging_buffer;
		VkCommandBuffer command_buffer;
		int				staging_offset;
		uint32_t	   *staging_memory = (uint32_t *)R_StagingAllocate (nodes_size, 1, &command_buffer, &staging_buffer, &staging_offset);

		VkBufferCopy region;
		region.srcOffset = staging_offset;
		region.dstOffset = 0;
		region.size = nodes_size;
		vkCmdCopyBuffer (command_buffer, staging_buffer, palette_octree_buffer, 1, &region);

		R_StagingBeginCopy ();
		memcpy (staging_memory, nodes, nodes_size);
		R_StagingEndCopy ();
	}
}

// Report completed whole-frame GPU samples. Starting/stopping synchronizes
// CPU bookkeeping only; never drain the GPU just to read the tail of a run.
static int VID_CompareGPUFrameTimes (const void *left, const void *right)
{
	const float a = *(const float *)left, b = *(const float *)right;
	return (a > b) - (a < b);
}

static void VID_GPUFrameTime_f (void)
{
	if (Cmd_Argc () != 2 || (strcmp (Cmd_Argv (1), "start") && strcmp (Cmd_Argv (1), "stop")))
	{
		Con_Printf ("usage: gpu_frame_time start|stop\n");
		return;
	}
	GL_SynchronizeEndRenderingTask ();
	if (!strcmp (Cmd_Argv (1), "start"))
	{
		gpu_measure_active = true;
		gpu_measure_samples = 0;
		gpu_measure_ms = 0;
		memset (gpu_measure_written, 0, sizeof (gpu_measure_written));
	}
	else
	{
		gpu_measure_active = false;
		if (gpu_measure_samples)
		{
			Con_Printf ("GPU frame time: %u samples, %.4f ms mean\n", gpu_measure_samples, gpu_measure_ms / gpu_measure_samples);
			const unsigned count = q_min (gpu_measure_samples, GPU_MEASURE_HISTORY_CAPACITY);
			qsort (gpu_measure_history, count, sizeof (*gpu_measure_history), VID_CompareGPUFrameTimes);
			const double median = (count & 1u) ? gpu_measure_history[count / 2] :
				((double)gpu_measure_history[count / 2 - 1] + gpu_measure_history[count / 2]) * 0.5;
			Con_Printf ("GPU frame median: %.4f ms (%u/%u samples)\n", median, count, gpu_measure_samples);
			const unsigned p95_index = (count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU frame p95: %.4f ms (%u/%u samples)\n", gpu_measure_history[p95_index], count, gpu_measure_samples);
		}
		else
			Con_Printf ("GPU frame time: no completed samples\n");
	}
}

/* Timings bracket the world and opaque-entity secondary-command groups.
 * They include all work in those groups, not just Radiance shading. The GPU
 * may overlap execution across stages, so these ranges are diagnostic rather
 * than an additive breakdown of whole-frame time. */
static void VID_GPUStageTime_f (void)
{
	if (Cmd_Argc () != 2 || (strcmp (Cmd_Argv (1), "start") && strcmp (Cmd_Argv (1), "stop")))
	{
		Con_Printf ("usage: gpu_stage_time start|stop\n");
		return;
	}
	GL_SynchronizeEndRenderingTask ();
	if (!strcmp (Cmd_Argv (1), "start"))
	{
		gpu_stage_active = true;
		gpu_stage_samples = 0;
		memset (gpu_stage_ms, 0, sizeof (gpu_stage_ms));
		memset (gpu_stage_written, 0, sizeof (gpu_stage_written));
		gpu_receiver_samples = 0;
		memset (gpu_receiver_ms, 0, sizeof (gpu_receiver_ms));
		gpu_filter_pass_samples = 0;
		memset (gpu_filter_pass_ms, 0, sizeof (gpu_filter_pass_ms));
		gpu_kru_samples = 0;
		memset (gpu_kru_ms, 0, sizeof (gpu_kru_ms));
		gpu_post_samples = 0;
		memset (gpu_post_ms, 0, sizeof (gpu_post_ms));
	}
	else
	{
		gpu_stage_active = false;
		if (!gpu_stage_samples)
		{
			Con_Printf ("GPU stage time: no completed samples\n");
			return;
		}
		const unsigned count = q_min (gpu_stage_samples, GPU_MEASURE_HISTORY_CAPACITY);
		const unsigned post_count = q_min (gpu_post_samples, GPU_MEASURE_HISTORY_CAPACITY);
		static const char *post_names[] = {"depth of field", "bloom", "screen grade"};
		for (unsigned i = 0; post_count && i < countof (post_names); ++i)
		{
			qsort (gpu_post_history[i], post_count, sizeof (gpu_post_history[i][0]), VID_CompareGPUFrameTimes);
			const unsigned p95_index = (post_count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU %s stage: %u samples, %.4f ms mean, %.4f ms p95 (%u/%u samples)\n",
				post_names[i], gpu_post_samples, gpu_post_ms[i] / gpu_post_samples, gpu_post_history[i][p95_index], post_count, gpu_post_samples);
		}
		const unsigned kru_count = q_min (gpu_kru_samples, GPU_MEASURE_HISTORY_CAPACITY);
		static const char *kru_names[] = {"KRU", "KRU resolve"};
		for (unsigned i = 0; kru_count && i < countof (kru_names); ++i)
		{
			qsort (gpu_kru_history[i], kru_count, sizeof (gpu_kru_history[i][0]), VID_CompareGPUFrameTimes);
			const unsigned p95_index = (kru_count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU %s stage: %u samples, %.4f ms mean, %.4f ms p95 (%u/%u samples)\n",
				kru_names[i], gpu_kru_samples, gpu_kru_ms[i] / gpu_kru_samples, gpu_kru_history[i][p95_index], kru_count, gpu_kru_samples);
		}
		static const char *names[] = {"world", "entities"};
		for (unsigned i = 0; i < countof (names); ++i)
		{
			qsort (gpu_stage_history[i], count, sizeof (gpu_stage_history[i][0]), VID_CompareGPUFrameTimes);
			double median = (count & 1u) ? gpu_stage_history[i][count / 2] :
				((double)gpu_stage_history[i][count / 2 - 1] + gpu_stage_history[i][count / 2]) * 0.5;
			const unsigned p95_index = (count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU %s stage: %u samples, %.4f ms mean, %.4f ms median, %.4f ms p95 (%u/%u samples)\n",
				names[i], gpu_stage_samples, gpu_stage_ms[i] / gpu_stage_samples, median,
				gpu_stage_history[i][p95_index], count, gpu_stage_samples);
		}
		const unsigned receiver_count = q_min (gpu_receiver_samples, GPU_MEASURE_HISTORY_CAPACITY);
		static const char *receiver_names[] = {"receiver_classify", "receiver_shade", "receiver_filter", "receiver_light"};
		for (unsigned i = 0; receiver_count && i < countof (receiver_names); ++i)
		{
			qsort (gpu_receiver_history[i], receiver_count, sizeof (gpu_receiver_history[i][0]), VID_CompareGPUFrameTimes);
			double median = (receiver_count & 1u) ? gpu_receiver_history[i][receiver_count / 2] :
				((double)gpu_receiver_history[i][receiver_count / 2 - 1] + gpu_receiver_history[i][receiver_count / 2]) * 0.5;
			const unsigned p95_index = (receiver_count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU %s stage: %u samples, %.4f ms mean, %.4f ms median, %.4f ms p95 (%u/%u samples)\n",
				receiver_names[i], gpu_receiver_samples, gpu_receiver_ms[i] / gpu_receiver_samples, median,
				gpu_receiver_history[i][p95_index], receiver_count, gpu_receiver_samples);
		}
		const unsigned pass_count = q_min (gpu_filter_pass_samples, GPU_MEASURE_HISTORY_CAPACITY);
		static const char *pass_names[] = {"filter_horizontal", "filter_vertical", "filter_copy"};
		for (unsigned i = 0; pass_count && i < countof (pass_names); ++i)
		{
			qsort (gpu_filter_pass_history[i], pass_count, sizeof (gpu_filter_pass_history[i][0]), VID_CompareGPUFrameTimes);
			double median = (pass_count & 1u) ? gpu_filter_pass_history[i][pass_count / 2] :
				((double)gpu_filter_pass_history[i][pass_count / 2 - 1] + gpu_filter_pass_history[i][pass_count / 2]) * 0.5;
			const unsigned p95_index = (pass_count * 95u + 99u) / 100u - 1u;
			Con_Printf ("GPU %s stage: %u samples, %.4f ms mean, %.4f ms median, %.4f ms p95 (%u/%u samples)\n",
				pass_names[i], gpu_filter_pass_samples, gpu_filter_pass_ms[i] / gpu_filter_pass_samples, median,
				gpu_filter_pass_history[i][p95_index], pass_count, gpu_filter_pass_samples);
		}
	}
}

/*
===================
VID_Init
===================
*/
void VID_Init (void)
{
	static char vid_center[] = "SDL_VIDEO_CENTERED=center";
	int			p, width, height;
	float		refreshrate;
	int			display_width, display_height;
	float		display_refreshrate;
	qboolean	fullscreen;
	const char *read_vars[] = {"vid_fullscreen",		"vid_width",	"vid_height", "vid_refreshrate", "vid_vsync",
							   "vid_desktopfullscreen", "vid_fsaamode", "vid_fsaa",	  "vid_borderless"};
#define num_readvars countof (read_vars)

	Cvar_RegisterVariable (&vid_fullscreen); // johnfitz
	Cmd_AddCommand ("gpu_frame_time", VID_GPUFrameTime_f);
	Cmd_AddCommand ("gpu_stage_time", VID_GPUStageTime_f);
	Cvar_RegisterVariable (&r_width);
	Cvar_RegisterVariable (&r_height);
	Cvar_RegisterVariable (&r_upscalefilter);
	Cvar_RegisterVariable (&r_tent);
	Cvar_RegisterVariable (&r_tent_lighting);
	Cvar_RegisterVariable (&r_radiance_hdr);
	Cvar_RegisterVariable (&vid_width);		  // johnfitz
	Cvar_RegisterVariable (&vid_height);	  // johnfitz
	Cvar_RegisterVariable (&vid_refreshrate); // johnfitz
	Cvar_RegisterVariable (&vid_vsync);		  // johnfitz
	Cvar_RegisterVariable (&vid_maxframelatency);
	Cvar_RegisterVariable (&vid_filter);
	Cvar_RegisterVariable (&vid_anisotropic);
	Cvar_RegisterVariable (&vid_fsaamode);
	Cvar_RegisterVariable (&vid_fsaa);
	Cvar_RegisterVariable (&vid_desktopfullscreen); // QuakeSpasm
	Cvar_RegisterVariable (&vid_borderless);		// QuakeSpasm
	Cvar_RegisterVariable (&vid_palettize);
	Cvar_RegisterVariable (&vid_hdr);
	Cvar_RegisterVariable (&vid_hdr_white);
	Cvar_RegisterVariable (&vid_hdr_peak);
#if defined(_DEBUG)
	Cvar_RegisterVariable (&r_raydebug);
#endif
	Cvar_SetCallback (&vid_fullscreen, VID_Changed_f);
	Cvar_SetCallback (&vid_width, VID_Changed_f);
	Cvar_SetCallback (&vid_height, VID_Changed_f);
	Cvar_SetCallback (&vid_refreshrate, VID_Changed_f);
	Cvar_SetCallback (&vid_filter, VID_FilterChanged_f);
	Cvar_SetCallback (&vid_anisotropic, VID_FilterChanged_f);
	Cvar_SetCallback (&vid_fsaamode, VID_FSAAChanged_f);
	Cvar_SetCallback (&vid_fsaa, VID_FSAAChanged_f);
	Cvar_SetCallback (&vid_vsync, VID_VsyncChanged_f);
	Cvar_SetCallback (&vid_desktopfullscreen, VID_Changed_f);
	Cvar_SetCallback (&vid_borderless, VID_Changed_f);

	Cmd_AddCommand ("vid_unlock", VID_Unlock);	   // johnfitz
	Cmd_AddCommand ("vid_restart", VID_Restart_f); // johnfitz
	Cmd_AddCommand ("vid_test", VID_Test);		   // johnfitz
	Cmd_AddCommand ("vid_describecurrentmode", VID_DescribeCurrentMode_f);
	Cmd_AddCommand ("vid_describemodes", VID_DescribeModes_f);

#ifdef _DEBUG
	Cmd_AddCommand ("create_palette_octree", CreatePaletteOctree_f);
#endif

	putenv (vid_center); /* SDL_putenv is problematic in versions <= 1.2.9 */

#ifdef USE_SDL3
	if (!SDL_InitSubSystem (SDL_INIT_VIDEO))
#else
	if (SDL_InitSubSystem (SDL_INIT_VIDEO) < 0)
#endif
		Sys_Error ("Couldn't init SDL video: %s", SDL_GetError ());

	const SDL_DisplayMode desktop = VID_GetDesktopDisplayMode ();
	display_width = desktop.w;
	display_height = desktop.h;
	display_refreshrate = desktop.refresh_rate;

	Sys_Printf ("SDL Video Driver: %s\n", SDL_GetCurrentVideoDriver ());

	VID_CreateCursors ();

	if (CFG_OpenConfig (CONFIG_NAME) == 0)
	{
		CFG_ReadCvars (read_vars, num_readvars);
		CFG_CloseConfig ();
	}
	CFG_ReadCvarOverrides (read_vars, num_readvars);
	if (COM_CheckParm (EDITOR_PLAYTEST_RENDER_OPTION) && CFG_OpenConfig (EDITOR_PLAYTEST_RENDER_CONFIG) == 0)
	{
		const char *scene_vars[] = {"vid_maxframelatency", "vid_filter", "vid_anisotropic", "vid_hdr", "vid_hdr_white",
			"vid_hdr_peak", "r_width", "r_height", "r_upscalefilter", "r_tent", "r_tent_lighting", "r_radiance_hdr"};
		CFG_ReadCvars (read_vars, num_readvars);
		CFG_ReadCvars (scene_vars, countof (scene_vars));
		CFG_CloseConfig ();
	}

	VID_InitModelist ();

	width = (int)vid_width.value;
	height = (int)vid_height.value;
	refreshrate = vid_refreshrate.value;
	fullscreen = (int)vid_fullscreen.value;
	vulkan_globals.want_full_screen_exclusive = vid_fullscreen.value >= 2;

	if (COM_CheckParm ("-current"))
	{
		width = display_width;
		height = display_height;
		refreshrate = display_refreshrate;
		fullscreen = true;
	}
	else
	{
		p = COM_CheckParm ("-width");
		if (p && p < com_argc - 1)
		{
			width = atoi (com_argv[p + 1]);

			if (!COM_CheckParm ("-height"))
				height = width * 3 / 4;
		}

		p = COM_CheckParm ("-height");
		if (p && p < com_argc - 1)
		{
			height = atoi (com_argv[p + 1]);

			if (!COM_CheckParm ("-width"))
				width = height * 4 / 3;
		}

		p = COM_CheckParm ("-refreshrate");
		if (p && p < com_argc - 1)
			refreshrate = (float)atof (com_argv[p + 1]);

		if (COM_CheckParm ("-window") || COM_CheckParm ("-w"))
			fullscreen = false;
		else if (COM_CheckParm ("-fullscreen") || COM_CheckParm ("-f"))
			fullscreen = true;
	}

	if (!VID_ValidMode (width, height, refreshrate, fullscreen))
	{
		width = (int)vid_width.value;
		height = (int)vid_height.value;
		refreshrate = vid_refreshrate.value;
		fullscreen = (int)vid_fullscreen.value;
	}

	if (!VID_ValidMode (width, height, refreshrate, fullscreen))
	{
		width = 640;
		height = 480;
		refreshrate = display_refreshrate;
		fullscreen = false;
	}

	vid_initialized = true;

	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong (*((int *)vid.colormap + 2048));

	VID_SetMode (width, height, refreshrate, fullscreen);

	// set window icon
	PL_SetWindowIcon ();

	Con_Printf ("\nVulkan Initialization\n");
	SDL_Vulkan_LoadLibrary (NULL);
	GL_InitInstance ();
	GL_InitDevice ();
	GL_InitCommandBuffers ();
	vulkan_globals.staging_buffer_size = INITIAL_STAGING_BUFFER_SIZE_KB * 1024;
	R_InitStagingBuffers ();
	vid_staging_ready = true;
	R_CreateDescriptorSetLayouts ();
	R_CreateDescriptorPool ();
	R_InitGPUBuffers ();
	R_InitMeshHeap ();
	TexMgr_InitHeap ();
	R_InitSamplers ();
	R_CreatePipelineLayouts ();
	R_CreatePaletteOctreeBuffers (palette_octree_colors, NUM_PALETTE_OCTREE_COLORS, palette_octree_nodes, NUM_PALETTE_OCTREE_NODES);
	// GL_CreateRenderResources ();

	// johnfitz -- removed code creating "glquake" subdirectory

	VID_Gamma_Init ();			 // johnfitz
	VID_Menu_RebuildModeList (); // johnfitz

	// QuakeSpasm: current vid settings should override config file settings.
	// so we have to lock the vid mode from now until after all config files are read.
	vid_locked = true;
}

/*
===================
VID_Restart
===================
*/
void VID_Restart (qboolean set_mode)
{
	if (!vid_initialized)
		return;

	GL_SynchronizeEndRenderingTask ();

	int		 width, height;
	float	 refreshrate;
	qboolean fullscreen;

	width = (int)vid_width.value;
	height = (int)vid_height.value;
	refreshrate = vid_refreshrate.value;
	fullscreen = vid_fullscreen.value ? true : false;
	vulkan_globals.want_full_screen_exclusive = vid_fullscreen.value >= 2;

	//
	// validate new mode
	//
	if (set_mode && !VID_ValidMode (width, height, refreshrate, fullscreen))
	{
		Con_Printf ("%dx%d %gHz %s is not a valid mode\n", width, height, refreshrate, fullscreen ? "fullscreen" : "windowed");
		return;
	}

	scr_initialized = false;

	GL_WaitForDeviceIdle ();
	GL_DestroyRenderResources ();

	//
	// set new mode
	//
	if (set_mode)
		VID_SetMode (width, height, refreshrate, fullscreen);

	if (surface_lost)
	{
		fpDestroySurfaceKHR (vulkan_instance, vulkan_surface, NULL);
		vulkan_surface = VK_NULL_HANDLE;
		GL_CreateSurface ();

		VkBool32	   supported = VK_FALSE;
		const VkResult result =
			fpGetPhysicalDeviceSurfaceSupportKHR (vulkan_physical_device, vulkan_globals.gfx_queue_family_index, vulkan_surface, &supported);
		if (result != VK_SUCCESS || !supported)
			Sys_Error ("Recreated Vulkan surface does not support the current presentation queue (code %i)", (int)result);
		surface_lost = false;
	}

	GL_CreateRenderResources ();

	// conwidth and conheight need to be recalculated
	vid.conwidth = (scr_conwidth.value > 0) ? (int)scr_conwidth.value : (scr_conscale.value > 0) ? (int)(vid.width / scr_conscale.value) : vid.width;
	vid.conwidth = CLAMP (320, vid.conwidth, vid.width);
	vid.conwidth &= 0xFFFFFFF8;
	vid.conheight = vid.conwidth * vid.height / vid.width;
	//
	// keep cvars in line with actual mode
	//
	if (set_mode)
		VID_SyncCvars ();

	//
	// update mouse grab
	//
	if (key_dest == key_console || key_dest == key_menu)
	{
		if (modestate == MS_WINDOWED)
			IN_Deactivate (true);
		else if (modestate == MS_FULLSCREEN && key_dest != key_menu)
			IN_HideCursor ();
	}

	R_InitSamplers ();

	SCR_UpdateRelativeScale ();
	VID_Menu_RebuildModeList ();

	scr_initialized = true;
}

/*
===================
VID_Restart_f -- johnfitz -- change video modes on the fly
===================
*/
static void VID_Restart_f (void)
{
	if (vid_locked || !vid_changed)
		return;
	VID_Restart (true);
}

/*
===================
VID_Toggle
new proc by S.A., called by alt-return key binding.
===================
*/
void VID_Toggle (void)
{
	qboolean toggleWorked;
	Uint32	 flags = 0;

	S_ClearBuffer ();

	if (!VID_GetFullscreen ())
	{
#ifdef USE_SDL3
		// Set fullscreen mode before enabling fullscreen
		if (vid_desktopfullscreen.value)
			SDL_SetWindowFullscreenMode (draw_context, NULL);
		else
			SDL_SetWindowFullscreenMode (draw_context, VID_SDL_GetDisplayMode (vid.width, vid.height, vid_refreshrate.value));
		flags = SDL_WINDOW_FULLSCREEN;
#else
		flags = vid_desktopfullscreen.value ? SDL_WINDOW_FULLSCREEN_DESKTOP : SDL_WINDOW_FULLSCREEN;
#endif
	}

#ifdef USE_SDL3
	toggleWorked = SDL_SetWindowFullscreen (draw_context, flags != 0);
#else
	toggleWorked = (SDL_SetWindowFullscreen (draw_context, flags) == 0);
#endif
	if (toggleWorked)
	{
		modestate = VID_GetFullscreen () ? MS_FULLSCREEN : MS_WINDOWED;

		VID_SyncCvars ();

		// update mouse grab
		if (key_dest == key_console || key_dest == key_menu)
		{
			if (modestate == MS_WINDOWED)
				IN_Deactivate (true);
			else if (modestate == MS_FULLSCREEN && key_dest != key_menu)
				IN_HideCursor ();
		}
	}
}

/*
================
VID_SyncCvars -- johnfitz -- set vid cvars to match current video mode
================
*/
void VID_SyncCvars (void)
{
	if (draw_context)
	{
		if (!VID_GetDesktopFullscreen ())
		{
			Cvar_SetValueQuick (&vid_width, VID_GetCurrentWindowWidth ());
			Cvar_SetValueQuick (&vid_height, VID_GetCurrentWindowHeight ());
		}
		Cvar_SetValueQuick (&vid_refreshrate, VID_GetCurrentRefreshRate ());
		Cvar_SetQuick (&vid_fullscreen, VID_GetFullscreen () ? (vulkan_globals.want_full_screen_exclusive ? "2" : "1") : "0");
		// don't sync vid_desktopfullscreen, it's a user preference that
		// should persist even if we are in windowed mode.
	}

	vid_changed = false;
}

//==========================================================================
//
//  NEW VIDEO MENU -- johnfitz
//
//==========================================================================

enum
{
	VID_OPT_FULLSCREEN,
	VID_OPT_MODE,
	VID_OPT_REFRESHRATE,
	VID_OPT_VSYNC,
	VID_OPT_RENDER_RESOLUTION,
	VID_OPT_UPSCALER,
	VID_OPT_PADDING,
	VID_OPT_TEST,
	VID_OPT_APPLY,
	VIDEO_OPTIONS_ITEMS
};

static int video_options_cursor = 0;

typedef struct
{
	int width, height;
} vid_menu_mode;

// TODO: replace these fixed-length arrays with hunk_allocated buffers
static vid_menu_mode vid_menu_modes[MAX_MODE_LIST];
static int			 vid_menu_nummodes = 0;

static float vid_menu_rates[MAX_RATES_LIST];
static int	 vid_menu_numrates = 0;

static qboolean VID_Menu_Borderless (void)
{
	return vid_fullscreen.value == 1 && vid_desktopfullscreen.value;
}

static vid_menu_mode VID_Menu_OutputMode (void)
{
	if (!vid_changed)
		return (vid_menu_mode){vid.width, vid.height};
	if (VID_Menu_Borderless ())
	{
		const SDL_DisplayMode desktop = VID_GetDesktopDisplayMode ();
		return (vid_menu_mode){desktop.w, desktop.h};
	}
	vid_menu_mode mode = {(int)vid_width.value, (int)vid_height.value};
	if (!vid_fullscreen.value)
	{
		mode.width = mode.width * vid.width / q_max (1, VID_GetCurrentWindowWidth ());
		mode.height = mode.height * vid.height / q_max (1, VID_GetCurrentWindowHeight ());
	}
	return mode;
}

static vid_menu_mode VID_Menu_RenderMode (void)
{
	const vid_menu_mode output = VID_Menu_OutputMode ();
	if (r_width.value <= 0 || r_height.value <= 0)
		return (vid_menu_mode){-1, -1};

	vid_menu_mode mode;
	mode.width = (int)CLAMP (q_min (320, output.width), r_width.value, output.width);
	mode.height = (int)CLAMP (q_min (200, output.height), r_height.value, output.height);
	if (mode.width == output.width && mode.height == output.height)
		return (vid_menu_mode){-1, -1};
	return mode;
}

static vid_menu_mode VID_Menu_KRUResolution (vid_menu_mode output)
{
	return (vid_menu_mode){
		CLAMP (q_min (320, output.width), output.width * 2 / 5, output.width),
		CLAMP (q_min (200, output.height), output.height * 2 / 5, output.height),
	};
}

static void VID_Menu_ChooseNextUpscaler (int dir)
{
	const int filter = (GL_SceneUpscaleFilter () + 3 + dir) % 3;
	bool use_kru = false;
	if (filter == 2)
	{
		const vid_menu_mode output = VID_Menu_OutputMode ();
		vid_menu_mode render = VID_Menu_RenderMode ();
		if (render.width < 0)
		{
			render = VID_Menu_KRUResolution (output);
			if (render.width < output.width || render.height < output.height)
			{
				Cvar_SetValueQuick (&r_width, (float)render.width);
				Cvar_SetValueQuick (&r_height, (float)render.height);
			}
		}
		use_kru = vulkan_globals.kru_supported && (render.width < output.width || render.height < output.height);
		if (use_kru && r_tent.value > 1.0f)
			Cvar_SetValueQuick (&r_tent, 0.0f);
	}
	Cvar_SetValueQuick (&r_upscalefilter, (float)filter);
	/* Changing MSAA already restarts video resources. Apply it after the other settings. */
	if (use_kru && vid_fsaa.value != 0.0f)
		Cvar_SetValueQuick (&vid_fsaa, 0.0f);
}

static qboolean VID_Menu_OptionSelectable (int option)
{
	if (option == VID_OPT_PADDING)
		return false;
	if (vid_fullscreen.value == 1 && vid_desktopfullscreen.value && (option == VID_OPT_MODE || option == VID_OPT_REFRESHRATE))
		return false;
	return true;
}

// common window sizes offered in addition to the display modes when windowed
static const vid_menu_mode vid_menu_windowed_modes[] = {
	{320, 240},	  {640, 480},	{800, 600},	  {1024, 768},	{1280, 720},  {1280, 800},	{1366, 768},  {1440, 900},	{1600, 900},  {1600, 1200}, {1680, 1050},
	{1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 1600}, {3840, 2160}, {5120, 1440}, {5120, 2880},
};

/*
================
VID_Menu_AddMode
================
*/
static void VID_Menu_AddMode (int w, int h)
{
	int i;

	if (vid_menu_nummodes >= MAX_MODE_LIST)
		return;

	for (i = 0; i < vid_menu_nummodes; i++)
	{
		if (vid_menu_modes[i].width == w && vid_menu_modes[i].height == h)
			return;
	}

	vid_menu_modes[vid_menu_nummodes].width = w;
	vid_menu_modes[vid_menu_nummodes].height = h;
	vid_menu_nummodes++;
}

/*
================
VID_Menu_CompareModes
================
*/
static int VID_Menu_CompareModes (const void *a, const void *b)
{
	const vid_menu_mode *ma = (const vid_menu_mode *)a;
	const vid_menu_mode *mb = (const vid_menu_mode *)b;

	if (ma->width != mb->width)
		return mb->width - ma->width;
	return mb->height - ma->height;
}

/*
================
VID_Menu_RebuildModeList

regenerates mode list based on current vid_fullscreen. fullscreen offers the
display modes, windowed additionally offers common window sizes that fit on
the desktop since windows are not limited to display modes
================
*/
static void VID_Menu_BuildModeList (qboolean render_resolution)
{
	int i;

	vid_menu_nummodes = 0;
	if (render_resolution)
	{
		const vid_menu_mode output = VID_Menu_OutputMode ();
		const int			max_width = output.width;
		const int			max_height = output.height;
		VID_Menu_AddMode (-1, -1); // Native occupies the highest-resolution position in the cycle.
		const vid_menu_mode kru = VID_Menu_KRUResolution (output);
		VID_Menu_AddMode (kru.width, kru.height);
		if (max_width / 2 >= 320 && max_height / 2 >= 200)
		{
			VID_Menu_AddMode (max_width / 2, max_height / 2);
			VID_Menu_AddMode (max_width * 3 / 4, max_height * 3 / 4);
		}
		for (i = 0; i < (int)countof (vid_menu_windowed_modes); ++i)
			if (vid_menu_windowed_modes[i].width <= max_width && vid_menu_windowed_modes[i].height <= max_height)
				VID_Menu_AddMode (vid_menu_windowed_modes[i].width, vid_menu_windowed_modes[i].height);
		for (i = 0; i < nummodes; ++i)
			if (modelist[i].width <= max_width && modelist[i].height <= max_height)
				VID_Menu_AddMode (modelist[i].width, modelist[i].height);
		const vid_menu_mode current = VID_Menu_RenderMode ();
		VID_Menu_AddMode (current.width, current.height);
		// The output size is represented only by Native, never by a duplicate numeric entry.
		int count = 1;
		for (i = 1; i < vid_menu_nummodes; ++i)
			if (vid_menu_modes[i].width <= max_width && vid_menu_modes[i].height <= max_height &&
				(vid_menu_modes[i].width < max_width || vid_menu_modes[i].height < max_height))
				vid_menu_modes[count++] = vid_menu_modes[i];
		vid_menu_nummodes = count;
		qsort (vid_menu_modes + 1, vid_menu_nummodes - 1, sizeof (vid_menu_modes[0]), VID_Menu_CompareModes);
		return;
	}

	for (i = 0; i < nummodes; i++)
		VID_Menu_AddMode (modelist[i].width, modelist[i].height);

	if (!vid_fullscreen.value)
	{
		const SDL_DisplayMode desktop = VID_GetDesktopDisplayMode ();
		for (i = 0; i < (int)countof (vid_menu_windowed_modes); i++)
		{
			if (vid_menu_windowed_modes[i].width <= desktop.w && vid_menu_windowed_modes[i].height <= desktop.h)
				VID_Menu_AddMode (vid_menu_windowed_modes[i].width, vid_menu_windowed_modes[i].height);
		}
	}

	qsort (vid_menu_modes, vid_menu_nummodes, sizeof (vid_menu_modes[0]), VID_Menu_CompareModes);
}

static void VID_Menu_RebuildModeList (void)
{
	VID_Menu_BuildModeList (false);
}

/*
================
VID_Menu_RebuildRateList

regenerates rate list based on current vid_width, vid_height
================
*/
static void VID_Menu_RebuildRateList (void)
{
	int	  i, j;
	float r;

	vid_menu_numrates = 0;

	for (i = 0; i < nummodes; i++)
	{
		// rate list is limited to rates available with current width/height
		if (modelist[i].width != vid_width.value || modelist[i].height != vid_height.value)
			continue;

		r = modelist[i].refreshrate;

		for (j = 0; j < vid_menu_numrates; j++)
		{
			if (vid_menu_rates[j] == r)
				break;
		}

		if (j == vid_menu_numrates)
		{
			vid_menu_rates[j] = r;
			vid_menu_numrates++;
		}
	}

	// if there are no valid fullscreen refreshrates for this width/height, just pick one
	if (vid_menu_numrates == 0)
	{
		Cvar_SetValue ("vid_refreshrate", modelist[0].refreshrate);
		return;
	}

	// if vid_refreshrate is not in the new list, change vid_refreshrate
	for (i = 0; i < vid_menu_numrates; i++)
		if (vid_menu_rates[i] == vid_refreshrate.value)
			break;

	if (i == vid_menu_numrates)
		Cvar_SetValue ("vid_refreshrate", vid_menu_rates[0]);
}

/*
================
VID_Menu_ChooseNextMode

chooses next resolution in order, then updates vid_width and
vid_height cvars, then updates refreshrate lists
================
*/
static void VID_Menu_ChooseNextMode (int dir, qboolean render_resolution)
{
	int i;
	VID_Menu_BuildModeList (render_resolution);
	cvar_t			   *width = render_resolution ? &r_width : &vid_width;
	cvar_t			   *height = render_resolution ? &r_height : &vid_height;
	const vid_menu_mode current = render_resolution ? VID_Menu_RenderMode () : (vid_menu_mode){(int)width->value, (int)height->value};

	if (vid_menu_nummodes)
	{
		for (i = 0; i < vid_menu_nummodes; i++)
		{
			if (vid_menu_modes[i].width == current.width && vid_menu_modes[i].height == current.height)
				break;
		}

		if (i == vid_menu_nummodes) // can't find it in list, so it must be a custom windowed res
		{
			i = 0;
		}
		else
		{
			i += dir;
			if (i >= vid_menu_nummodes)
				i = 0;
			else if (i < 0)
				i = vid_menu_nummodes - 1;
		}

		Cvar_SetValueQuick (width, (float)vid_menu_modes[i].width);
		Cvar_SetValueQuick (height, (float)vid_menu_modes[i].height);
		if (!render_resolution)
			VID_Menu_RebuildRateList ();
	}
}

/*
================
VID_Menu_ChooseNextRate

chooses next refresh rate in order, then updates vid_refreshrate cvar
================
*/
static void VID_Menu_ChooseNextRate (int dir)
{
	int i;

	for (i = 0; i < vid_menu_numrates; i++)
	{
		if (vid_menu_rates[i] == vid_refreshrate.value)
			break;
	}

	if (i == vid_menu_numrates) // can't find it in list
	{
		i = 0;
	}
	else
	{
		i += dir;
		if (i >= vid_menu_numrates)
			i = 0;
		else if (i < 0)
			i = vid_menu_numrates - 1;
	}

	Cvar_SetValue ("vid_refreshrate", vid_menu_rates[i]);
}

/*
================
VID_Menu_ChooseNextFullScreenMode
================
*/
static void VID_Menu_ChooseNextFullScreenMode (int dir)
{
	int i, best, bestdist, dist;

	if (vulkan_globals.full_screen_exclusive)
		Cvar_SetValueQuick (&vid_fullscreen, (float)(((int)vid_fullscreen.value + 3 + dir) % 3));
	else
		Cvar_SetValueQuick (&vid_fullscreen, (float)(((int)vid_fullscreen.value + 2 + dir) % 2));

	VID_Menu_RebuildModeList ();
	if (VID_Menu_Borderless ())
		return;

	// if the current width/height is not in the new list, snap to the closest mode
	for (i = 0; i < vid_menu_nummodes; i++)
	{
		if (vid_menu_modes[i].width == vid_width.value && vid_menu_modes[i].height == vid_height.value)
			break;
	}

	if (i == vid_menu_nummodes && vid_menu_nummodes > 0)
	{
		best = 0;
		bestdist = INT_MAX;
		for (i = 0; i < vid_menu_nummodes; i++)
		{
			dist = abs (vid_menu_modes[i].width - (int)vid_width.value) + abs (vid_menu_modes[i].height - (int)vid_height.value);
			if (dist < bestdist)
			{
				bestdist = dist;
				best = i;
			}
		}
		Cvar_SetValueQuick (&vid_width, (float)vid_menu_modes[best].width);
		Cvar_SetValueQuick (&vid_height, (float)vid_menu_modes[best].height);
		VID_Menu_RebuildRateList ();
	}
}

/*
================
VID_Menu_ChooseNextVSyncMode
================
*/
static void VID_Menu_ChooseNextVSyncMode (int dir)
{
	Cvar_SetValueQuick (&vid_vsync, (float)(((int)vid_vsync.value + 3 + dir) % 3));
}

/*
================
M_Video_Key
================
*/
void M_Video_Key (int key)
{
	switch (key)
	{
	case K_MOUSE2:
	case K_ESCAPE:
	case K_BBUTTON:
		VID_SyncCvars (); // sync cvars before leaving menu. FIXME: there are other ways to leave menu
		S_LocalSound ("misc/menu1.wav");
		M_Menu_Options_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		do
		{
			if (--video_options_cursor < 0)
				video_options_cursor = VIDEO_OPTIONS_ITEMS - 1;
		} while (!VID_Menu_OptionSelectable (video_options_cursor));
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		do
		{
			if (++video_options_cursor >= VIDEO_OPTIONS_ITEMS)
				video_options_cursor = 0;
		} while (!VID_Menu_OptionSelectable (video_options_cursor));
		break;

	case K_LEFTARROW:
		S_LocalSound ("misc/menu3.wav");
		switch (video_options_cursor)
		{
		case VID_OPT_MODE:
			VID_Menu_ChooseNextMode (1, false);
			break;
		case VID_OPT_RENDER_RESOLUTION:
			VID_Menu_ChooseNextMode (1, true);
			break;
		case VID_OPT_UPSCALER:
			VID_Menu_ChooseNextUpscaler (-1);
			break;
		case VID_OPT_REFRESHRATE:
			VID_Menu_ChooseNextRate (1);
			break;
		case VID_OPT_FULLSCREEN:
			VID_Menu_ChooseNextFullScreenMode (-1);
			break;
		case VID_OPT_VSYNC:
			VID_Menu_ChooseNextVSyncMode (-1);
			break;
		default:
			break;
		}
		break;

	case K_RIGHTARROW:
		S_LocalSound ("misc/menu3.wav");
		switch (video_options_cursor)
		{
		case VID_OPT_MODE:
			VID_Menu_ChooseNextMode (-1, false);
			break;
		case VID_OPT_RENDER_RESOLUTION:
			VID_Menu_ChooseNextMode (-1, true);
			break;
		case VID_OPT_UPSCALER:
			VID_Menu_ChooseNextUpscaler (1);
			break;
		case VID_OPT_REFRESHRATE:
			VID_Menu_ChooseNextRate (-1);
			break;
		case VID_OPT_FULLSCREEN:
			VID_Menu_ChooseNextFullScreenMode (1);
			break;
		case VID_OPT_VSYNC:
			VID_Menu_ChooseNextVSyncMode (1);
			break;
		default:
			break;
		}
		break;

	case K_MOUSE1:
	case K_ENTER:
	case K_KP_ENTER:
	case K_ABUTTON:
		m_entersound = true;
		switch (video_options_cursor)
		{
		case VID_OPT_MODE:
			VID_Menu_ChooseNextMode (-1, false);
			break;
		case VID_OPT_RENDER_RESOLUTION:
			VID_Menu_ChooseNextMode (-1, true);
			break;
		case VID_OPT_UPSCALER:
			VID_Menu_ChooseNextUpscaler (1);
			break;
		case VID_OPT_REFRESHRATE:
			VID_Menu_ChooseNextRate (-1);
			break;
		case VID_OPT_FULLSCREEN:
			VID_Menu_ChooseNextFullScreenMode (1);
			break;
		case VID_OPT_VSYNC:
			VID_Menu_ChooseNextVSyncMode (1);
			break;
		case VID_OPT_TEST:
			Cbuf_AddText ("vid_test\n");
			break;
		case VID_OPT_APPLY:
			Cbuf_AddText ("vid_restart\n");
			break;
		default:
			break;
		}
		break;

	default:
		break;
	}
}

/*
================
M_Video_Draw
================
*/
void M_Video_Draw (cb_context_t *cbx)
{
	qpic_t *p;
	int		y = 4;

	// plaque
	p = Draw_CachePic ("gfx/qplaque.lmp");
	M_DrawTransPic (cbx, 16, y, p);

	// p = Draw_CachePic ("gfx/vidmodes.lmp");
	p = Draw_CachePic ("gfx/p_option.lmp");
	M_DrawPic (cbx, (320 - p->width) / 2, y, p);

	y += 36;

	// options
	for (int i = 0; i < VIDEO_OPTIONS_ITEMS; i++)
	{
		const qboolean selectable = VID_Menu_OptionSelectable (i);
		const qboolean dimmed = i != VID_OPT_PADDING && !selectable;
		if (dimmed)
			GL_SetCanvasColor (1, 1, 1, 0.375f);

		switch (i)
		{
		case VID_OPT_MODE:
			M_Print (cbx, MENU_LABEL_X, y, "Video mode");
			if (VID_Menu_Borderless ())
			{
				const vid_menu_mode mode = VID_Menu_OutputMode ();
				M_Print (cbx, MENU_VALUE_X, y, va ("%ix%i", mode.width, mode.height));
			}
			else
				M_Print (cbx, MENU_VALUE_X, y, va ("%ix%i", (int)vid_width.value, (int)vid_height.value));
			break;
		case VID_OPT_RENDER_RESOLUTION:
		{
			const vid_menu_mode mode = VID_Menu_RenderMode ();
			M_Print (cbx, MENU_LABEL_X, y, "Render resolution");
			M_Print (cbx, MENU_VALUE_X, y, mode.width < 0 ? "Native" : va ("%ix%i", mode.width, mode.height));
			break;
		}
		case VID_OPT_UPSCALER:
		{
			static const char *filters[] = {"Classic", "Smooth", "KRU temporal"};
			M_Print (cbx, MENU_LABEL_X, y, "Upscaler");
			M_Print (cbx, MENU_VALUE_X, y, filters[GL_SceneUpscaleFilter ()]);
			break;
		}
		case VID_OPT_REFRESHRATE:
			M_Print (cbx, MENU_LABEL_X, y, "Refresh rate");
			M_Print (cbx, MENU_VALUE_X, y, va ("%g", vid_refreshrate.value));
			break;
		case VID_OPT_FULLSCREEN:
			M_Print (cbx, MENU_LABEL_X, y, "Fullscreen");
			M_Print (cbx, MENU_VALUE_X, y, ((int)vid_fullscreen.value == 0) ? "off" : (((int)vid_fullscreen.value == 1) ? "borderless" : "exclusive"));
			break;
		case VID_OPT_VSYNC:
			M_Print (cbx, MENU_LABEL_X, y, "Vertical sync");
			M_Print (cbx, MENU_VALUE_X, y, ((int)vid_vsync.value == 0) ? "off" : (((int)vid_vsync.value == 1) ? "on" : "triple buffer"));
			break;
		case VID_OPT_TEST:
			M_Print (cbx, MENU_LABEL_X, y, "Test changes");
			break;
		case VID_OPT_APPLY:
			M_Print (cbx, MENU_LABEL_X, y, "Apply changes");
			break;
		}

		if (dimmed)
			GL_SetCanvasColor (1, 1, 1, 1);

		if (selectable)
			M_Mouse_UpdateCursor (&video_options_cursor, 12, 400, y, 8, i);
		if (video_options_cursor == i)
			Draw_Character (cbx, MENU_CURSOR_X, y, 12 + ((int)(realtime * 4) & 1));

		y += 8;
	}

	if (GL_SceneUpscaleFilter () == 2)
	{
		const char *status = NULL;
		if (VID_Menu_RenderMode ().width < 0)
			status = "Upscaler inactive at native resolution";
		else if (!vulkan_globals.kru_supported || (render_resources_created && kru_requested && !R_KRU_Active ()))
			status = "KRU unavailable. Using Smooth.";
		if (status)
			M_Print (cbx, 160 - 4 * (int)strlen (status), y + 8, status);
	}
}

/*
================
M_Menu_Video_f
================
*/
void M_Menu_Video_f (void)
{
	M_MenuChanged ();
	IN_DeactivateForMenu ();
	key_dest = key_menu;
	m_state = m_video;
	m_entersound = true;

	// set all the cvars to match the current mode when entering the menu
	VID_SyncCvars ();
	if (!VID_Menu_OptionSelectable (video_options_cursor))
		video_options_cursor = VID_OPT_FULLSCREEN;

	// set up mode and rate lists based on current cvars
	VID_Menu_RebuildModeList ();
	VID_Menu_RebuildRateList ();
}

/*
==============================================================================

SCREEN SHOTS

==============================================================================
*/

static void SCR_ScreenShot_Usage (void)
{
	Con_Printf ("usage: screenshot <format> <quality>\n");
	Con_Printf ("   format must be \"png\" or \"tga\" or \"jpg\"\n");
	Con_Printf ("   quality must be 1-100\n");
	return;
}
/*
==================
SCR_GetScreenshotMapTitle
==================
*/

static void SCR_GetScreenshotMapTitle (char *buf, size_t maxchars)
{
	char   clean[countof (cl.levelname)] = {0};
	size_t i, j;

	for (i = j = 0; i + 1 < countof (cl.levelname) && cl.levelname[i]; i++)
	{
		char c = cl.levelname[i] & 0x7f;
		switch (c)
		{
		case '/':
		case '|':
		case ':':
		case ' ':
		case '\n':
		case '*':
		case '<':
		case '>':
		case '-':
		case '?':
		case '!':
		case '"':
		case '\t':
		case '\\':
			c = '_';
			break;
		default:
			break;
		}
		// remove leading spaces, replace consecutive spaces with a single one
		if (c != ' ' || (j > 0 && clean[j - 1] != c))
			clean[j++] = c;
	}
	clean[j++] = '\0';

	q_strlcpy (buf, clean, maxchars);
}

/*
==================
SCR_ScreenShot_f -- johnfitz
==================
*/
void SCR_ScreenShot_f (void)
{
	/* The previous end-render task consumes this request and its filename.
	 * Finish it before replacing either from the main thread. */
	GL_SynchronizeEndRenderingTask ();
	if (!vulkan_globals.hdr_output && (vulkan_globals.swap_chain_format != VK_FORMAT_B8G8R8A8_UNORM) && (vulkan_globals.swap_chain_format != VK_FORMAT_B8G8R8A8_SRGB) &&
		(vulkan_globals.swap_chain_format != VK_FORMAT_R8G8B8A8_UNORM) && (vulkan_globals.swap_chain_format != VK_FORMAT_R8G8B8A8_SRGB))
	{
		Con_Printf ("SCR_ScreenShot_f: Unsupported surface format\n");
		return;
	}

	memcpy (screenshot_ext, "png", sizeof (screenshot_ext));

	if (Cmd_Argc () >= 2)
	{
		const char *requested_ext = Cmd_Argv (1);

		if (!q_strcasecmp ("png", requested_ext) || !q_strcasecmp ("tga", requested_ext) || !q_strcasecmp ("jpg", requested_ext))
			memcpy (screenshot_ext, requested_ext, sizeof (screenshot_ext));
		else
		{
			SCR_ScreenShot_Usage ();
			return;
		}
	}

	// read quality as the 3rd param (only used for JPG)
	screenshot_quality = 90;
	if (Cmd_Argc () >= 3)
		screenshot_quality = atoi (Cmd_Argv (2));
	if (screenshot_quality < 1 || screenshot_quality > 100)
	{
		SCR_ScreenShot_Usage ();
		return;
	}

	if (!vulkan_globals.hdr_output && (vulkan_globals.swap_chain_format != VK_FORMAT_B8G8R8A8_UNORM) && (vulkan_globals.swap_chain_format != VK_FORMAT_B8G8R8A8_SRGB) &&
		(vulkan_globals.swap_chain_format != VK_FORMAT_R8G8B8A8_UNORM) && (vulkan_globals.swap_chain_format != VK_FORMAT_R8G8B8A8_SRGB))
	{
		Con_Printf ("SCR_ScreenShot_f: Unsupported surface format\n");
		return;
	}

	// find a file name to save it to
	int i;

	// retreive the current date
	time_t now;
	time (&now);
	struct tm *lt = localtime (&now);

	// extract map title:
	char map_title[128];
	SCR_GetScreenshotMapTitle (map_title, sizeof (map_title));

	// not all maps have a valid map title:
	const bool have_map_title = (strlen (map_title) > 0);

	for (i = 0; i < 100; i++)
	{
		q_snprintf (
			screenshot_imagename, sizeof (screenshot_imagename), "%s-%s%s-%04d%02d%02d-%02d%02d%02d-%02i.%s", SCREENSHOT_PREFIX,
			(have_map_title ? va ("%s-", map_title) : ""), cl.mapname, lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min, lt->tm_sec, i,
			screenshot_ext); // "vkQuake%04scbx_index.tga"

		char checkname[MAX_OSPATH];
		q_snprintf (checkname, sizeof (checkname), "%s/%s", com_gamedir, screenshot_imagename);
		if (Sys_FileType (checkname) == FS_ENT_NONE)
			break; // file doesn't exist
	}
	if (i == 100)
	{
		Con_Printf ("SCR_ScreenShot_f: Couldn't find an unused filename\n");
		return;
	}

	take_screenshot = true;
}

void VID_FocusGained (void)
{
	has_focus = true;
	if (vulkan_globals.want_full_screen_exclusive)
	{
		vid.restart_next_frame = true;
	}
}

void VID_FocusLost (void)
{
	has_focus = false;
	if (vulkan_globals.want_full_screen_exclusive)
	{
		vid.restart_next_frame = true;
	}
}
