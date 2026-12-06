/* What is done to the picture after it is drawn and before it is brought
 * within what a screen can show: what is not at the distance the lens is
 * set to is put out of focus, and the glow about what is bright is made.
 * The steps are compute passes run just before the screen effects, which
 * lay on what they make and then bring the light of the picture into a
 * screen's range (Shaders/agx.glsl). They need a picture that can hold
 * more than a screen can show: the floating point scene Radiance draws to. */
#include "quakedef.h"

/* How much glow there is about what is bright, as a share of its light: 0 for none. */
cvar_t r_bloom = {"r_bloom", "0.15", CVAR_ARCHIVE};
/* How bright a thing is, as a screen is sent it, before it glows. */
cvar_t r_bloom_threshold = {"r_bloom_threshold", "0.85", CVAR_ARCHIVE};
/* How the light of the picture is brought within a screen's range: 0 as it always was, 1 AgX, 2 AgX with more contrast and colour. */
cvar_t r_tonemap = {"r_tonemap", "1", CVAR_ARCHIVE};
/* What the light of the picture is multiplied by before that: 2 is a stop brighter. */
cvar_t r_tonemap_exposure = {"r_tonemap_exposure", "1", CVAR_ARCHIVE};
/* Colour strength about the picture's brightness after it is made into what a
 * screen shows: 1 as it is, 0 grey, above 1 more colourful. */
cvar_t r_saturation = {"r_saturation", "0.8", CVAR_ARCHIVE};

/* Depth of field, as through a Helios 44-2: what is not at the distance the lens is set to is out of focus. 0 for all of it sharp. */
cvar_t r_dof = {"r_dof", "1", CVAR_ARCHIVE};
/* The lens: its focal length in millimetres and its stop. The smaller the stop the more is out of focus. */
cvar_t r_dof_focal = {"r_dof_focal", "58", CVAR_ARCHIVE};
cvar_t r_dof_fstop = {"r_dof_fstop", "2", CVAR_ARCHIVE};
/* How many times as far out of focus things are as that lens would have them: at the distances of a game the lens itself does little. */
cvar_t r_dof_blur = {"r_dof_blur", "2.5", CVAR_ARCHIVE};
/* The widest a point may be spread, as a radius and a share of the picture's height. */
cvar_t r_dof_most = {"r_dof_most", "0.04", CVAR_ARCHIVE};
/* How much the discs are cut and squeezed away from the middle of the picture, which is what makes the background seem to turn: 0 for round everywhere. */
cvar_t r_dof_swirl = {"r_dof_swirl", "1", CVAR_ARCHIVE};
/* How much brighter a disc's edge is than its middle. */
cvar_t r_dof_rim = {"r_dof_rim", "2.5", CVAR_ARCHIVE};
/* The distance the lens is kept at, in units; 0 for whatever is in the middle of the picture. */
cvar_t r_dof_focus = {"r_dof_focus", "0", CVAR_ARCHIVE};
/* How fast the lens goes to what is in the middle of the picture: in a second it is left with one part in e to this power of the way to go. */
cvar_t r_dof_focus_speed = {"r_dof_focus_speed", "7", CVAR_ARCHIVE};
/* What is this little further or nearer than the lens is set to is sharp, as a share of that distance, near enough: a thing looked at has thickness. */
cvar_t r_dof_range = {"r_dof_range", "0.15", CVAR_ARCHIVE};
/* Whether what is nearer than the lens is set to is out of focus as well as what is further: 0 for only what is further. */
cvar_t r_dof_near = {"r_dof_near", "0", CVAR_ARCHIVE};
/* How many rings of places about each point are looked at: more is smoother and slower. */
cvar_t r_dof_rings = {"r_dof_rings", "8", CVAR_ARCHIVE};

#define BLOOM_LEVELS 6 /* the most sizes the glow is made at, each half the last */
#define DOF_LINES	 400 /* the picture out of focus is made no higher than this */

static struct
{
	qboolean		made;
	int				levels, width, height; /* of the largest level: half the picture */
	VkImage			image;
	vulkan_memory_t memory;
	VkImageView		all, level[BLOOM_LEVELS];
	VkDescriptorSet from_scene, to_level[BLOOM_LEVELS];
	VkSampler		sampler; /* between texels, and no further than the edge */
	/* Depth of field: the picture at a smaller size as light, the picture out of focus at that size, and one texel for the distance the lens is set to. */
	qboolean		dof_made;
	int				dof_width, dof_height, dof_divisor;
	VkImage			small_image, soft_image, lens_image;
	vulkan_memory_t small_memory, soft_memory, lens_memory;
	VkImageView		small_view, soft_view, lens_view;
	VkDescriptorSet lens_set, small_set, soft_set;
	double			dof_then;
	/* The tent: the picture at the size it is wanted, made of the larger one each frame. */
	VkImage			tent_image, tent_from;
	vulkan_memory_t tent_memory;
	VkImageView		tent_view;
	VkDescriptorSet tent_set;
	int				tent_width, tent_height;
} post;

/* An image of half floats that compute passes write and read. */
static qboolean R_Post_MakeImage (VkImage *image, vulkan_memory_t *memory, VkImageView *view, int width, int height, VkImageUsageFlags more, const char *name)
{
	const VkImageCreateInfo image_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R16G16B16A16_SFLOAT,
		.extent = {(uint32_t)width, (uint32_t)height, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | more,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vkCreateImage (vulkan_globals.device, &image_info, NULL, image) != VK_SUCCESS)
	{
		*image = VK_NULL_HANDLE;
		return false;
	}
	GL_SetObjectName ((uint64_t)*image, VK_OBJECT_TYPE_IMAGE, name);
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, *image, &requirements);
	const int				   memory_type = GL_TryMemoryTypeFromProperties (requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	const VkMemoryAllocateInfo allocation = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements.size,
		.memoryTypeIndex = (uint32_t)q_max (memory_type, 0),
	};
	if (memory_type < 0 || R_TryAllocateVulkanMemory (memory, &allocation, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations) != VK_SUCCESS ||
		vkBindImageMemory (vulkan_globals.device, *image, memory->handle, 0) != VK_SUCCESS)
		return false;
	const VkImageViewCreateInfo view_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = *image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = VK_FORMAT_R16G16B16A16_SFLOAT,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	if (vkCreateImageView (vulkan_globals.device, &view_info, NULL, view) != VK_SUCCESS)
	{
		*view = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

static void R_Post_LetGoImage (VkImage *image, vulkan_memory_t *memory, VkImageView *view)
{
	if (*view) vkDestroyImageView (vulkan_globals.device, *view, NULL);
	*view = VK_NULL_HANDLE;
	if (*image) vkDestroyImage (vulkan_globals.device, *image, NULL);
	*image = VK_NULL_HANDLE;
	if (memory->handle) R_FreeVulkanMemory (memory, &num_vulkan_misc_allocations);
}

static void R_Post_DestroyDof (void)
{
	VkDescriptorSet *sets[3] = {&post.lens_set, &post.small_set, &post.soft_set};
	for (int i = 0; i < 3; ++i)
	{
		if (*sets[i]) R_FreeDescriptorSet (*sets[i], &vulkan_globals.post_dof_set_layout);
		*sets[i] = VK_NULL_HANDLE;
	}
	R_Post_LetGoImage (&post.small_image, &post.small_memory, &post.small_view);
	R_Post_LetGoImage (&post.soft_image, &post.soft_memory, &post.soft_view);
	R_Post_LetGoImage (&post.lens_image, &post.lens_memory, &post.lens_view);
	post.dof_made = false;
}

/* The images depth of field needs, for a picture of a size. Without them all of the picture is sharp. */
static void R_Post_CreateDof (VkImageView scene, int width, int height)
{
	/* The picture out of focus is soft: it is made at half the picture's size or less, and no higher than so many lines,
	 * so that a point spread as wide as may be is still reached by the places looked at about it. */
	post.dof_divisor = q_max (2, (height + DOF_LINES - 1) / DOF_LINES);
	post.dof_width = (width + post.dof_divisor - 1) / post.dof_divisor;
	post.dof_height = (height + post.dof_divisor - 1) / post.dof_divisor;
	if (!R_Post_MakeImage (&post.small_image, &post.small_memory, &post.small_view, post.dof_width, post.dof_height, 0, "dof small") ||
		!R_Post_MakeImage (&post.soft_image, &post.soft_memory, &post.soft_view, post.dof_width, post.dof_height, 0, "dof soft") ||
		!R_Post_MakeImage (&post.lens_image, &post.lens_memory, &post.lens_view, 1, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT, "dof lens"))
		goto fail;
	/* What each step reads and writes: the lens reads the picture and writes its texel; the small picture is made of the
	 * picture; and the picture out of focus is made of the small one, with the lens to read. */
	const struct
	{
		VkDescriptorSet *set;
		VkImageView		 read, written;
		VkImageLayout	 read_as;
	} steps[3] = {{&post.lens_set, scene, post.lens_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{&post.small_set, scene, post.small_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{&post.soft_set, post.small_view, post.soft_view, VK_IMAGE_LAYOUT_GENERAL}};
	for (int i = 0; i < 3; ++i)
	{
		if (R_TryAllocateDescriptorSet (&vulkan_globals.post_dof_set_layout, steps[i].set) != VK_SUCCESS)
		{
			*steps[i].set = VK_NULL_HANDLE;
			goto fail;
		}
		const VkDescriptorImageInfo read = {post.sampler, steps[i].read, steps[i].read_as}, written = {VK_NULL_HANDLE, steps[i].written, VK_IMAGE_LAYOUT_GENERAL};
		const VkDescriptorImageInfo lens = {post.sampler, post.lens_view, VK_IMAGE_LAYOUT_GENERAL};
		const VkWriteDescriptorSet	writes[3] = {
			 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *steps[i].set, .dstBinding = 0, .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &read},
			 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *steps[i].set, .dstBinding = 1, .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &written},
			 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *steps[i].set, .dstBinding = 2, .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &lens},
		 };
		vkUpdateDescriptorSets (vulkan_globals.device, 3, writes, 0, NULL);
	}
	/* The lens begins set to a room's length away, and is kept from one frame to the next. */
	VkCommandBuffer cb;
	R_StagingAllocate (4, 4, &cb, NULL, NULL);
	VkImageMemoryBarrier barrier = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = post.lens_image,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	const VkClearColorValue		  room = {{384, 0, 0, 0}}; /* the distance is the first two parts added */
	const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	vkCmdClearColorImage (cb, post.lens_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &room, 1, &all);
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	R_StagingBeginCopy ();
	R_StagingEndCopy ();
	post.dof_made = true;
	return;
fail:
	Con_DPrintf ("No images could be made for depth of field\n");
	R_Post_DestroyDof ();
}

void R_Post_Destroy (void)
{
	R_Post_DestroyDof ();
	if (post.tent_set) R_FreeDescriptorSet (post.tent_set, &vulkan_globals.post_bloom_set_layout);
	post.tent_set = VK_NULL_HANDLE;
	post.tent_from = VK_NULL_HANDLE;
	R_Post_LetGoImage (&post.tent_image, &post.tent_memory, &post.tent_view);
	if (post.from_scene) R_FreeDescriptorSet (post.from_scene, &vulkan_globals.post_bloom_set_layout);
	post.from_scene = VK_NULL_HANDLE;
	for (int i = 0; i < BLOOM_LEVELS; ++i)
	{
		if (post.to_level[i]) R_FreeDescriptorSet (post.to_level[i], &vulkan_globals.post_bloom_set_layout);
		post.to_level[i] = VK_NULL_HANDLE;
		if (post.level[i]) vkDestroyImageView (vulkan_globals.device, post.level[i], NULL);
		post.level[i] = VK_NULL_HANDLE;
	}
	if (post.all) vkDestroyImageView (vulkan_globals.device, post.all, NULL);
	post.all = VK_NULL_HANDLE;
	if (post.image) vkDestroyImage (vulkan_globals.device, post.image, NULL);
	post.image = VK_NULL_HANDLE;
	if (post.memory.handle) R_FreeVulkanMemory (&post.memory, &num_vulkan_misc_allocations);
	post.made = false;
}

/* The images the steps need, for a picture of a size: made with the picture's own, while nothing is being
 * drawn. Without them there is no glow, and the picture is as good as it was. */
void R_Post_Create (VkImageView scene, int width, int height)
{
	R_Post_Destroy ();
	if (!vulkan_globals.scene_hdr_active || !scene || width < 64 || height < 64) return;
	if (!post.sampler)
	{
		const VkSamplerCreateInfo sampler_info = {
			.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
			.magFilter = VK_FILTER_LINEAR,
			.minFilter = VK_FILTER_LINEAR,
			.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
			.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.maxLod = VK_LOD_CLAMP_NONE,
		};
		if (vkCreateSampler (vulkan_globals.device, &sampler_info, NULL, &post.sampler) != VK_SUCCESS)
		{
			post.sampler = VK_NULL_HANDLE;
			return;
		}
	}
	post.width = (width + 1) / 2;
	post.height = (height + 1) / 2;
	post.levels = 1;
	while (post.levels < BLOOM_LEVELS && (post.width >> post.levels) >= 8 && (post.height >> post.levels) >= 8)
		++post.levels;
	const VkImageCreateInfo image_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R16G16B16A16_SFLOAT,
		.extent = {(uint32_t)post.width, (uint32_t)post.height, 1},
		.mipLevels = (uint32_t)post.levels,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vkCreateImage (vulkan_globals.device, &image_info, NULL, &post.image) != VK_SUCCESS)
	{
		post.image = VK_NULL_HANDLE;
		return;
	}
	GL_SetObjectName ((uint64_t)post.image, VK_OBJECT_TYPE_IMAGE, "bloom");
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, post.image, &requirements);
	const int				   memory_type = GL_TryMemoryTypeFromProperties (requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	const VkMemoryAllocateInfo allocation = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements.size,
		.memoryTypeIndex = (uint32_t)q_max (memory_type, 0),
	};
	if (memory_type < 0 || R_TryAllocateVulkanMemory (&post.memory, &allocation, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations) != VK_SUCCESS ||
		vkBindImageMemory (vulkan_globals.device, post.image, post.memory.handle, 0) != VK_SUCCESS)
		goto fail;
	VkImageViewCreateInfo view_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = post.image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = VK_FORMAT_R16G16B16A16_SFLOAT,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)post.levels, 0, 1},
	};
	if (vkCreateImageView (vulkan_globals.device, &view_info, NULL, &post.all) != VK_SUCCESS) goto fail;
	view_info.subresourceRange.levelCount = 1;
	for (int i = 0; i < post.levels; ++i)
	{
		view_info.subresourceRange.baseMipLevel = (uint32_t)i;
		if (vkCreateImageView (vulkan_globals.device, &view_info, NULL, &post.level[i]) != VK_SUCCESS) goto fail;
	}
	/* Each step reads one thing and writes one level: the first reads the picture, the rest the glow itself. */
	for (int i = -1; i < post.levels; ++i)
	{
		VkDescriptorSet *set = i < 0 ? &post.from_scene : &post.to_level[i];
		if (R_TryAllocateDescriptorSet (&vulkan_globals.post_bloom_set_layout, set) != VK_SUCCESS)
		{
			*set = VK_NULL_HANDLE;
			goto fail;
		}
		const VkDescriptorImageInfo read = {post.sampler, i < 0 ? scene : post.all, i < 0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL};
		const VkDescriptorImageInfo written = {VK_NULL_HANDLE, post.level[q_max (i, 0)], VK_IMAGE_LAYOUT_GENERAL};
		const VkWriteDescriptorSet	writes[2] = {
			 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *set, .dstBinding = 0, .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &read},
			 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *set, .dstBinding = 1, .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &written},
		 };
		vkUpdateDescriptorSets (vulkan_globals.device, 2, writes, 0, NULL);
	}
	post.made = true;
	R_Post_CreateDof (scene, width, height);
	return;
fail:
	Con_DPrintf ("No images could be made for the glow\n");
	R_Post_Destroy ();
}

/* The tent. Unlike the glow it is made for any picture, whatever its numbers are kept as, and the picture cannot be
 * shown without it: if it cannot be made, the picture is not drawn larger. */
qboolean R_Post_CreateTent (VkImageView picture, VkImage picture_image, int width, int height)
{
	if (!picture || width < 1 || height < 1 || !R_Post_MakeImage (&post.tent_image, &post.tent_memory, &post.tent_view, width, height, 0, "tent")) goto fail;
	if (R_TryAllocateDescriptorSet (&vulkan_globals.post_bloom_set_layout, &post.tent_set) != VK_SUCCESS)
	{
		post.tent_set = VK_NULL_HANDLE;
		goto fail;
	}
	/* Each of the larger picture's pixels is read as it is: nothing is taken from between them. */
	const VkDescriptorImageInfo read = {vulkan_globals.gui_linear_sampler, picture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	const VkDescriptorImageInfo written = {VK_NULL_HANDLE, post.tent_view, VK_IMAGE_LAYOUT_GENERAL};
	const VkWriteDescriptorSet	writes[2] = {
		 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = post.tent_set, .dstBinding = 0, .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &read},
		 {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = post.tent_set, .dstBinding = 1, .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &written},
	 };
	vkUpdateDescriptorSets (vulkan_globals.device, 2, writes, 0, NULL);
	post.tent_from = picture_image;
	post.tent_width = width;
	post.tent_height = height;
	return true;
fail:
	if (post.tent_set) R_FreeDescriptorSet (post.tent_set, &vulkan_globals.post_bloom_set_layout);
	post.tent_set = VK_NULL_HANDLE;
	post.tent_from = VK_NULL_HANDLE;
	R_Post_LetGoImage (&post.tent_image, &post.tent_memory, &post.tent_view);
	return false;
}

VkImageView R_Post_TentView (void)
{
	return post.tent_from ? post.tent_view : VK_NULL_HANDLE;
}

/* The larger picture is done, with all that is done to it, and is as it was left when it was last drawn on. It is
 * read, the smaller is made of it, and it is left as it was found for what comes after. */
void R_Post_RecordTent (cb_context_t *cbx)
{
	if (!post.tent_from || !vulkan_globals.post_tent_pipeline.handle) return;
	R_BeginDebugUtilsLabel (cbx, "Tent");
	VkImageMemoryBarrier barriers[2] = {
		{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		 .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		 .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		 .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		 .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .image = post.tent_from,
		 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
		/* What the smaller picture had is of no use; the frame before may be reading it still. */
		{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		 .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
		 .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
		 .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		 .newLayout = VK_IMAGE_LAYOUT_GENERAL,
		 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .image = post.tent_image,
		 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
	};
	vkCmdPipelineBarrier (
		cbx->cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 2, barriers);
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_tent_pipeline);
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_tent_pipeline.layout.handle, 0, 1, &post.tent_set, 0, NULL);
	vkCmdDispatch (cbx->cb, (uint32_t)(post.tent_width + 7) / 8, (uint32_t)(post.tent_height + 7) / 8, 1);
	barriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	barriers[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier (
		cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 2,
		barriers);
	GL_SetCanvas (cbx, CANVAS_NONE); /* as the screen effects do: push constants are set again by what draws next */
	R_EndDebugUtilsLabel (cbx);
}

/* The picture out of focus, for the screen effects to lay over the picture, if there is one. */
qboolean R_Post_DofTexture (VkImageView *view, VkSampler *sampler)
{
	if (!post.dof_made) return false;
	*view = post.soft_view;
	*sampler = post.sampler;
	return true;
}

qboolean R_Post_DofActive (void)
{
	return post.dof_made && r_dof.value > 0 && vulkan_globals.post_dof_pipeline.handle && vulkan_globals.scene_hdr_active;
}

/* How far each point of the picture is from the eye goes into the picture's fourth part, which nothing else uses.
 * Drawn last of all in the scene, where the depth of what has been drawn can be read. */
void R_Post_DrawDepth (cb_context_t *cbx)
{
	if (!R_Post_DofActive () || r_fullbright_cheatsafe || r_lightmap_cheatsafe) return;
	const vulkan_pipeline_t pipeline = vulkan_globals.dof_depth_pipelines[cbx->pipeline_variant];
	if (!pipeline.handle || !vulkan_globals.particle_depth_descriptor_set) return;
	R_BeginDebugUtilsLabel (cbx, "Distance for the lens");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	const float constants[4] = {vulkan_globals.projection_matrix[14], 0, 0, 0};
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof (constants), constants);
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 0, 1, &vulkan_globals.particle_depth_descriptor_set, 0, NULL);
	vulkan_globals.vk_cmd_draw (cbx->cb, 3, 1, 0, 0);
	R_EndDebugUtilsLabel (cbx);
}

typedef struct
{
	float	scene_texel[2], aspect, lens, focal, most, swirl, rim, along, fixed_at, range;
	int32_t step, rings;
} dof_constants_t;

/* The picture out of focus is made of this frame's picture: the picture has been drawn and can be read. */
void R_Post_RecordDof (cb_context_t *cbx, int scene_width, int scene_height)
{
	if (!post.dof_made || !vulkan_globals.post_dof_pipeline.handle) return;
	R_BeginDebugUtilsLabel (cbx, "Depth of field");
	/* The two pictures are made anew each frame; the lens's texel is kept. */
	VkImageMemoryBarrier begin[2];
	for (int i = 0; i < 2; ++i)
		begin[i] = (VkImageMemoryBarrier){
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
			.newLayout = VK_IMAGE_LAYOUT_GENERAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = i ? post.soft_image : post.small_image,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
		};
	vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 2, begin);
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_dof_pipeline);
	/* A unit is an inch, near enough, and film is 24 millimetres high. */
	const float focal = CLAMP (10.0f, r_dof_focal.value, 400.0f) / 25.4f, stop = CLAMP (0.7f, r_dof_fstop.value, 32.0f), film = 24.0f / 25.4f;
	const double now = realtime;
	dof_constants_t constants = {
		{(float)post.dof_divisor * 0.5f / (float)q_max (scene_width, 1), (float)post.dof_divisor * 0.5f / (float)q_max (scene_height, 1)},
		(float)scene_width / (float)q_max (scene_height, 1),
		CLAMP (0.0f, r_dof_blur.value, 64.0f) * focal * focal / (stop * film) * (float)post.dof_height,
		focal,
		CLAMP (0.002f, r_dof_most.value, 0.1f) * (float)post.dof_height,
		CLAMP (0.0f, r_dof_swirl.value, 1.5f),
		CLAMP (0.0f, r_dof_rim.value, 8.0f),
		/* The lens goes the same share of the way in the same time, at whatever rate frames are drawn. */
		1.0f - expf (-(float)CLAMP (0.0, now - post.dof_then, 0.25) * CLAMP (0.1f, r_dof_focus_speed.value, 1000.0f)),
		r_dof_focus.value > 0 ? r_dof_focus.value : 0.0f,
		CLAMP (0.0f, r_dof_range.value, 0.9f),
		0,
		(int32_t)CLAMP (2.0f, r_dof_rings.value, 16.0f),
	};
	post.dof_then = now;
	const VkMemoryBarrier barrier = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
	};
	const VkDescriptorSet sets[3] = {post.lens_set, post.small_set, post.soft_set};
	for (int step = 0; step < 3; ++step)
	{
		constants.step = step | (r_dof_near.value > 0 ? 0 : 16);
		vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_dof_pipeline.layout.handle, 0, 1, &sets[step], 0, NULL);
		R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
		if (step == 0) vkCmdDispatch (cbx->cb, 1, 1, 1);
		else
			vkCmdDispatch (cbx->cb, (uint32_t)(post.dof_width + 7) / 8, (uint32_t)(post.dof_height + 7) / 8, 1);
		vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
	}
	R_EndDebugUtilsLabel (cbx);
}

/* The glow, for the screen effects to read, if there is one. */
qboolean R_Post_BloomTexture (VkImageView *view, VkSampler *sampler)
{
	if (!post.made) return false;
	*view = post.all;
	*sampler = post.sampler;
	return true;
}

/* How much glow is added to the picture this frame: none unless it can be made. */
float R_Post_BloomAmount (void)
{
	if (!post.made || !vulkan_globals.post_bloom_pipeline.handle || !(r_bloom.value > 0) || !isfinite (r_bloom.value)) return 0;
	/* Each size adds to the sum, 0.65 of what the size above it does: so much of the sum, so that the setting means
	 * the same however many sizes a picture has room for. */
	float sum = 0, each = 1;
	for (int i = 0; i < post.levels; ++i, each *= 0.65f)
		sum += each;
	return q_min (r_bloom.value, 8.0f) / sum;
}

/* How much of the picture's bright part the lens throws back across it: see Shaders/lens_ghost.glsl. It is one of
 * the lens's flares, and goes with them. */
float R_Post_GhostAmount (void)
{
	extern cvar_t r_lensflare, r_lensflare_amount, r_lensflare_ghost;
	if (!post.made || !vulkan_globals.post_bloom_pipeline.handle || !(r_lensflare.value > 0) || !(r_lensflare_amount.value > 0) || !(r_lensflare_ghost.value > 0)) return 0;
	const float amount = r_lensflare_ghost.value * r_lensflare_amount.value;
	return isfinite (amount) ? q_min (amount, 16.0f) : 0;
}

/* Only what is as bright as r_lensflare_ghost_threshold is thrown back. The image it is taken from has already had
 * taken from it what the glow leaves out: this is the rest of the way, as light. */
float R_Post_GhostLeast (void)
{
	extern cvar_t r_lensflare_ghost_threshold;
	const float	  glow = isfinite (r_bloom_threshold.value) ? CLAMP (0.0f, r_bloom_threshold.value, 16.0f) : 0.85f;
	const float	  ghost = isfinite (r_lensflare_ghost_threshold.value) ? CLAMP (0.0f, r_lensflare_ghost_threshold.value, 16.0f) : 1.0f;
	return q_max (powf (ghost, 2.2f) - powf (glow, 2.2f), 0.0f);
}

/* How soft what is thrown back is: 0 as sharp as the picture, each 1 more half as fine. */
float R_Post_GhostBlur (void)
{
	extern cvar_t r_lensflare_ghost_blur;
	return isfinite (r_lensflare_ghost_blur.value) ? CLAMP (0.0f, r_lensflare_ghost_blur.value, 12.0f) : 0.0f;
}

/* How far what is thrown back is bent as a Panini picture is: 0 not at all, 1 fully. */
float R_Post_GhostPanini (void)
{
	extern cvar_t r_lensflare_ghost_panini;
	return isfinite (r_lensflare_ghost_panini.value) ? CLAMP (0.0f, r_lensflare_ghost_panini.value, 4.0f) : 0.0f;
}

/* How the light of the picture is brought within a screen's range: 0 as it always was, 1 AgX, 2 AgX with more contrast and colour. */
int R_Post_Tonemap (void)
{
	if (!vulkan_globals.scene_hdr_active) return 0;
	return r_tonemap.value >= 2 ? 2 : r_tonemap.value >= 1 ? 1 : 0;
}

float R_Post_Exposure (void)
{
	return isfinite (r_tonemap_exposure.value) ? CLAMP (0.01f, r_tonemap_exposure.value, 64.0f) : 1.0f;
}

typedef struct
{
	float source_texel[2], source_level;
	int	  step;
	float threshold, knee;
} bloom_constants_t;

static void R_Post_Step (cb_context_t *cbx, VkDescriptorSet set, int step, int source_level, int source_width, int source_height, int target_level)
{
	const bloom_constants_t constants = {
		{1.0f / (float)q_max (source_width, 1), 1.0f / (float)q_max (source_height, 1)},
		(float)source_level,
		step,
		isfinite (r_bloom_threshold.value) ? CLAMP (0.0f, r_bloom_threshold.value, 16.0f) : 0.85f,
		0.5f,
	};
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_bloom_pipeline.layout.handle, 0, 1, &set, 0, NULL);
	R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
	const int width = q_max (post.width >> target_level, 1), height = q_max (post.height >> target_level, 1);
	vkCmdDispatch (cbx->cb, (uint32_t)(width + 7) / 8, (uint32_t)(height + 7) / 8, 1);
	/* The next step reads what this one wrote. */
	const VkMemoryBarrier barrier = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
	};
	vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
}

/* The glow of this frame's picture is made: the picture has been drawn and can be read. */
void R_Post_RecordBloom (cb_context_t *cbx, int scene_width, int scene_height)
{
	if (!post.made || !vulkan_globals.post_bloom_pipeline.handle) return;
	R_BeginDebugUtilsLabel (cbx, "Bloom");
	/* All of it is made anew each frame: what it had is of no use. */
	const VkImageMemoryBarrier begin = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = 0,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_GENERAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = post.image,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)post.levels, 0, 1},
	};
	vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &begin);
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.post_bloom_pipeline);
	/* The bright part of the picture, at half its size; then each size half the last; then back up, each spread over the one above. */
	R_Post_Step (cbx, post.from_scene, 0, 0, scene_width, scene_height, 0);
	for (int i = 1; i < post.levels; ++i)
		R_Post_Step (cbx, post.to_level[i], 1, i - 1, post.width >> (i - 1), post.height >> (i - 1), i);
	for (int i = post.levels - 2; i >= 0; --i)
		R_Post_Step (cbx, post.to_level[i], 2, i + 1, post.width >> (i + 1), post.height >> (i + 1), i);
	R_EndDebugUtilsLabel (cbx);
}

void R_Post_Init (void)
{
	Cvar_RegisterVariable (&r_bloom);
	Cvar_RegisterVariable (&r_bloom_threshold);
	Cvar_RegisterVariable (&r_tonemap);
	Cvar_RegisterVariable (&r_tonemap_exposure);
	Cvar_RegisterVariable (&r_saturation);
	Cvar_RegisterVariable (&r_dof);
	Cvar_RegisterVariable (&r_dof_focal);
	Cvar_RegisterVariable (&r_dof_fstop);
	Cvar_RegisterVariable (&r_dof_blur);
	Cvar_RegisterVariable (&r_dof_most);
	Cvar_RegisterVariable (&r_dof_swirl);
	Cvar_RegisterVariable (&r_dof_rim);
	Cvar_RegisterVariable (&r_dof_focus);
	Cvar_RegisterVariable (&r_dof_focus_speed);
	Cvar_RegisterVariable (&r_dof_range);
	Cvar_RegisterVariable (&r_dof_rings);
	Cvar_RegisterVariable (&r_dof_near);
}
