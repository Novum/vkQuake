/* What hangs in the air, on the graphics card. See r_volume.h. */
#include "quakedef.h"
#include "r_volume.h"
#include "radiance_matrix.h"

#define BLOCK		  VOLUME_BLOCK
#define CELLS		  VOLUME_CELLS
#define CURLS		  64 /* the texture of curls is this many texels a side */
#define VOLUME_LIGHTS 12 /* as the shader has it */
#define SHADING		  4	 /* how many of the lights are shaded by what is in their way */
#define REFRESHED	  48 /* how many corners have their light asked for again at each showing */

typedef struct
{
	int32_t	 at[3];
	uint32_t seen; /* the showing it was last in */
	byte	*last; /* how thick each of its cells was last shown, or NULL for a slot with nothing in it */
} slot_t;

struct r_volume_s
{
	int			 cells[3], blocks[3];
	float		 cell;
	qboolean	 whole;
	qboolean	 made, failed;
	VkImage		 cell_image, block_image;
	vulkan_memory_t cell_memory, block_memory;
	VkImageView	 cell_view, block_view;
	VkDescriptorSet cell_set, block_set;
	slot_t		*slots;
	uint32_t	*used; /* the slots with something in them */
	uint32_t	 used_count;
	byte		*coarse;		  /* a block's light at its least corner, and whether there is anything in it */
	int32_t (*corner_at)[3];	  /* which corner each texel's light is of */
	byte		*corner_known;
	uint32_t	 refresh;
	uint32_t	 showing;
	float		 low[3], high[3]; /* the corners of all that is shown */
	double		 shown_at;
	float		 seconds;
};

static VkImage		   curl_image;
static vulkan_memory_t curl_memory;
static VkImageView	   curl_view;
static VkDescriptorSet curl_set;

static qboolean R_Volume_MakeImage (VkImage *image, vulkan_memory_t *memory, VkImageView *view, VkDescriptorSet *set, const int size[3], VkFormat format, const char *name)
{
	const VkImageCreateInfo image_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_3D,
		.format = format,
		.extent = {(uint32_t)size[0], (uint32_t)size[1], (uint32_t)size[2]},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vkCreateImage (vulkan_globals.device, &image_info, NULL, image) != VK_SUCCESS) return false;
	GL_SetObjectName ((uint64_t)*image, VK_OBJECT_TYPE_IMAGE, name);
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, *image, &requirements);
	const int memory_type = GL_TryMemoryTypeFromProperties (requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	if (memory_type < 0) return false;
	const VkMemoryAllocateInfo allocation = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements.size,
		.memoryTypeIndex = (uint32_t)memory_type,
	};
	if (R_TryAllocateVulkanMemory (memory, &allocation, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations) != VK_SUCCESS) return false;
	if (vkBindImageMemory (vulkan_globals.device, *image, memory->handle, 0) != VK_SUCCESS) return false;
	const VkImageViewCreateInfo view_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = *image,
		.viewType = VK_IMAGE_VIEW_TYPE_3D,
		.format = format,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	if (vkCreateImageView (vulkan_globals.device, &view_info, NULL, view) != VK_SUCCESS) return false;
	if (R_TryAllocateDescriptorSet (&vulkan_globals.single_texture_set_layout, set) != VK_SUCCESS) return false;
	/* The world is laid over the texture again and again: it comes round. */
	const VkDescriptorImageInfo info = {vulkan_globals.linear_sampler, *view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet	write = {
		 .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		 .dstSet = *set,
		 .dstBinding = 0,
		 .descriptorCount = 1,
		 .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		 .pImageInfo = &info,
	 };
	vkUpdateDescriptorSets (vulkan_globals.device, 1, &write, 0, NULL);
	return true;
}

static void R_Volume_Barrier (VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to)
{
	const VkImageMemoryBarrier barrier = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = from == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT : from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_SHADER_READ_BIT,
		.dstAccessMask = to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT,
		.oldLayout = from,
		.newLayout = to,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	const VkPipelineStageFlags before = from == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_PIPELINE_STAGE_TRANSFER_BIT
										: from == VK_IMAGE_LAYOUT_UNDEFINED			 ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
																					 : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	const VkPipelineStageFlags after = to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	vkCmdPipelineBarrier (cb, before, after, 0, 0, NULL, 0, NULL, 1, &barrier);
}

/* A texture is made with nothing in it. */
static void R_Volume_Blank (VkImage image)
{
	VkCommandBuffer cb;
	R_StagingAllocate (4, 4, &cb, NULL, NULL);
	const VkClearColorValue		  nothing = {{0, 0, 0, 0}};
	const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	R_Volume_Barrier (cb, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdClearColorImage (cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &nothing, 1, &all);
	R_Volume_Barrier (cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	R_StagingBeginCopy ();
	R_StagingEndCopy ();
}

/* Curls for what hangs in the air to be thin along: noise that comes round
 * on itself, coarse and fine together. */
static qboolean R_Volume_MakeCurls (void)
{
	if (curl_set) return true;
	const int size[3] = {CURLS, CURLS, CURLS};
	if (!R_Volume_MakeImage (&curl_image, &curl_memory, &curl_view, &curl_set, size, VK_FORMAT_R8_UNORM, "volume curls"))
	{
		curl_set = VK_NULL_HANDLE;
		return false;
	}
	VkBuffer		buffer;
	VkCommandBuffer cb;
	int				offset;
	byte		   *texels = R_StagingAllocate (CURLS * CURLS * CURLS, 4, &cb, &buffer, &offset);
	const VkBufferImageCopy region = {
		.bufferOffset = (VkDeviceSize)offset,
		.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		.imageExtent = {CURLS, CURLS, CURLS},
	};
	R_Volume_Barrier (cb, curl_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdCopyBufferToImage (cb, buffer, curl_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
	R_Volume_Barrier (cb, curl_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	R_StagingBeginCopy ();
	Volume_Curls (texels, CURLS);
	R_StagingEndCopy ();
	return true;
}

r_volume_t *R_Volume_Create (const int cells[3], float cell, qboolean whole)
{
	for (int axis = 0; axis < 3; ++axis)
		if (cells[axis] < BLOCK * 2 || cells[axis] % BLOCK || cells[axis] > 1024) return NULL;
	if (!(cell > 0)) return NULL;
	r_volume_t *shown = (r_volume_t *)Mem_Alloc (sizeof (*shown));
	for (int axis = 0; axis < 3; ++axis)
	{
		shown->cells[axis] = cells[axis];
		shown->blocks[axis] = cells[axis] / BLOCK;
	}
	shown->cell = cell;
	shown->whole = whole;
	const size_t slots = (size_t)shown->blocks[0] * shown->blocks[1] * shown->blocks[2];
	shown->slots = (slot_t *)Mem_Alloc (slots * sizeof (*shown->slots));
	shown->used = (uint32_t *)Mem_Alloc (slots * sizeof (*shown->used));
	shown->coarse = (byte *)Mem_Alloc (slots * 4);
	shown->corner_at = (int32_t (*)[3])Mem_Alloc (slots * sizeof (*shown->corner_at));
	shown->corner_known = (byte *)Mem_Alloc (slots);
	return shown;
}

/* Its textures, made when there is first something to put in them. */
static qboolean R_Volume_Make (r_volume_t *shown)
{
	if (shown->made) return true;
	if (shown->failed) return false;
	if (!R_Volume_MakeCurls () ||
		!R_Volume_MakeImage (&shown->cell_image, &shown->cell_memory, &shown->cell_view, &shown->cell_set, shown->cells, VK_FORMAT_R8G8B8A8_UNORM, "volume cells") ||
		!R_Volume_MakeImage (&shown->block_image, &shown->block_memory, &shown->block_view, &shown->block_set, shown->blocks, VK_FORMAT_R8G8B8A8_UNORM, "volume blocks"))
	{
		Con_Warning ("No textures could be made for what hangs in the air\n");
		shown->failed = true;
		return false;
	}
	R_Volume_Blank (shown->cell_image);
	R_Volume_Blank (shown->block_image);
	shown->made = true;
	return true;
}

static uint32_t R_Volume_Slot (const r_volume_t *shown, const int32_t at[3])
{
	uint32_t where[3];
	for (int axis = 0; axis < 3; ++axis)
		where[axis] = (uint32_t)(((at[axis] % shown->blocks[axis]) + shown->blocks[axis]) % shown->blocks[axis]);
	return where[0] + (where[1] + where[2] * (uint32_t)shown->blocks[1]) * (uint32_t)shown->blocks[0];
}

void R_Volume_Clear (r_volume_t *shown)
{
	if (!shown) return;
	for (uint32_t i = 0; i < shown->used_count; ++i)
	{
		slot_t *slot = &shown->slots[shown->used[i]];
		Mem_Free (slot->last);
		slot->last = NULL;
	}
	const size_t slots = (size_t)shown->blocks[0] * shown->blocks[1] * shown->blocks[2];
	memset (shown->coarse, 0, slots * 4);
	memset (shown->corner_known, 0, slots);
	if (shown->made && shown->used_count)
	{
		R_Volume_Blank (shown->cell_image);
		R_Volume_Blank (shown->block_image);
	}
	shown->used_count = 0;
}

qboolean R_Volume_Textures (const r_volume_t *shown, VkDescriptorSet *cells, VkDescriptorSet *curls, float *along)
{
	if (!shown || !shown->made || !shown->used_count || !curl_set) return false;
	*cells = shown->cell_set;
	*curls = curl_set;
	*along = shown->seconds > 0 ? (float)CLAMP (0.0, (realtime - shown->shown_at) / shown->seconds, 1.0) : 1.0f;
	return true;
}

uint32_t R_Volume_Shown (const r_volume_t *shown)
{
	return shown && shown->made ? shown->used_count : 0;
}

typedef struct
{
	uint32_t	 slot;
	const float *thick, *warm; /* NULL for a slot whose block is gone */
} upload_t;

void R_Volume_Show (r_volume_t *shown, const volume_t *volume, const float eye[3], float seconds, r_volume_light_t light)
{
	static upload_t			*uploads;
	static VkBufferImageCopy *regions;
	static uint32_t			 room;
	if (!shown || !volume) return;
	const uint32_t count = Volume_BlockCount (volume);
	if (!count && !shown->used_count) return;
	if (!R_Volume_Make (shown)) return;
	if (room < count + shown->used_count + 1)
	{
		room = (count + shown->used_count + 1) * 2;
		uploads = (upload_t *)Mem_Realloc (uploads, room * sizeof (*uploads));
		regions = (VkBufferImageCopy *)Mem_Realloc (regions, room * sizeof (*regions));
	}
	++shown->showing;
	const float block = shown->cell * BLOCK;
	int32_t		middle[3];
	for (int axis = 0; axis < 3; ++axis)
		middle[axis] = (int32_t)floorf (eye[axis] / block);
	uint32_t wanted = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		int32_t		 at[3];
		const float *thick, *warm;
		if (!Volume_Block (volume, i, at, &thick, &warm)) continue;
		qboolean within = true;
		if (!shown->whole)
			for (int axis = 0; axis < 3; ++axis)
			{
				/* One block short of half the texture each way: the last is kept empty, so that what is at one edge does not show at the other. */
				const int32_t reach = shown->blocks[axis] / 2 - 1;
				if (at[axis] - middle[axis] < -reach || at[axis] - middle[axis] > reach) within = false;
			}
		if (!within) continue;
		const uint32_t index = R_Volume_Slot (shown, at);
		slot_t		  *slot = &shown->slots[index];
		if (!slot->last)
		{
			/* Nothing is shown of a block with nothing in it. */
			qboolean any = false;
			for (int c = 0; c < CELLS && !any; ++c)
				any = thick[c] * 127.5f >= 0.5f;
			if (!any) continue;
			slot->last = (byte *)Mem_Alloc (CELLS);
			shown->used[shown->used_count++] = index;
		}
		else if (slot->at[0] != at[0] || slot->at[1] != at[1] || slot->at[2] != at[2])
			memset (slot->last, 0, CELLS); /* what was there is out of reach: this is another block */
		memcpy (slot->at, at, sizeof (slot->at));
		slot->seen = shown->showing;
		uploads[wanted].slot = index;
		uploads[wanted].thick = thick;
		uploads[wanted++].warm = warm;
	}
	/* Blocks that are gone thin to nothing, and are then let go. */
	for (uint32_t i = 0; i < shown->used_count;)
	{
		const uint32_t index = shown->used[i];
		slot_t		  *slot = &shown->slots[index];
		if (slot->seen == shown->showing)
		{
			++i;
			continue;
		}
		qboolean any = false;
		for (int c = 0; c < CELLS && !any; ++c)
			any = slot->last[c] != 0;
		uploads[wanted].slot = index;
		uploads[wanted].thick = NULL;
		uploads[wanted++].warm = NULL;
		if (any)
		{
			++i;
			continue;
		}
		slot->seen = 0; /* its last upload is of nothing, and frees it */
		shown->used[i] = shown->used[--shown->used_count];
	}
	/* Where there is something, and the light at the corners of it. */
	const size_t slots = (size_t)shown->blocks[0] * shown->blocks[1] * shown->blocks[2];
	for (size_t i = 0; i < slots; ++i)
		shown->coarse[i * 4 + 3] = 0;
	float low[3] = {1e9f, 1e9f, 1e9f}, high[3] = {-1e9f, -1e9f, -1e9f};
	for (uint32_t i = 0; i < shown->used_count; ++i)
	{
		const slot_t *slot = &shown->slots[shown->used[i]];
		shown->coarse[shown->used[i] * 4 + 3] = 255;
		for (int axis = 0; axis < 3; ++axis)
		{
			low[axis] = q_min (low[axis], (float)slot->at[axis] * block);
			high[axis] = q_max (high[axis], (float)(slot->at[axis] + 1) * block);
		}
		if (!light) continue;
		for (int corner = 0; corner < 8; ++corner)
		{
			const int32_t  at[3] = {slot->at[0] + (corner & 1), slot->at[1] + ((corner >> 1) & 1), slot->at[2] + (corner >> 2)};
			const uint32_t texel = R_Volume_Slot (shown, at);
			/* Now and then it is asked for again: the map's lights flicker and are switched. */
			const qboolean again = shown->refresh < REFRESHED && ((texel + shown->showing) & 31) == 0;
			if (shown->corner_known[texel] && !again && shown->corner_at[texel][0] == at[0] && shown->corner_at[texel][1] == at[1] && shown->corner_at[texel][2] == at[2])
				continue;
			if (again) ++shown->refresh;
			const float where[3] = {(float)at[0] * block, (float)at[1] * block, (float)at[2] * block};
			float		lit[3];
			light (where, lit);
			for (int k = 0; k < 3; ++k)
				shown->coarse[texel * 4 + k] = (byte)(CLAMP (0.0f, lit[k] * 0.5f, 1.0f) * 255.0f + 0.5f);
			memcpy (shown->corner_at[texel], at, sizeof (at));
			shown->corner_known[texel] = 1;
		}
	}
	shown->refresh = 0;
	memcpy (shown->low, low, sizeof (low));
	memcpy (shown->high, high, sizeof (high));

	const int		size = (int)(wanted * CELLS * 4 + slots * 4);
	VkBuffer		buffer;
	VkCommandBuffer cb;
	int				offset;
	byte		   *texels = R_StagingAllocate (size, 4, &cb, &buffer, &offset);
	for (uint32_t i = 0; i < wanted; ++i)
	{
		const slot_t	 *slot = &shown->slots[uploads[i].slot];
		const uint32_t	  x = uploads[i].slot % (uint32_t)shown->blocks[0], y = uploads[i].slot / (uint32_t)shown->blocks[0] % (uint32_t)shown->blocks[1],
						  z = uploads[i].slot / (uint32_t)(shown->blocks[0] * shown->blocks[1]);
		VkBufferImageCopy region;
		(void)slot;
		memset (&region, 0, sizeof (region));
		region.bufferOffset = (VkDeviceSize)offset + (VkDeviceSize)i * CELLS * 4;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1;
		region.imageOffset.x = (int32_t)(x * BLOCK);
		region.imageOffset.y = (int32_t)(y * BLOCK);
		region.imageOffset.z = (int32_t)(z * BLOCK);
		region.imageExtent.width = region.imageExtent.height = region.imageExtent.depth = BLOCK;
		regions[i] = region;
	}
	VkBufferImageCopy all;
	memset (&all, 0, sizeof (all));
	all.bufferOffset = (VkDeviceSize)offset + (VkDeviceSize)wanted * CELLS * 4;
	all.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	all.imageSubresource.layerCount = 1;
	all.imageExtent.width = (uint32_t)shown->blocks[0];
	all.imageExtent.height = (uint32_t)shown->blocks[1];
	all.imageExtent.depth = (uint32_t)shown->blocks[2];
	if (wanted)
	{
		R_Volume_Barrier (cb, shown->cell_image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		vkCmdCopyBufferToImage (cb, buffer, shown->cell_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, wanted, regions);
		R_Volume_Barrier (cb, shown->cell_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}
	R_Volume_Barrier (cb, shown->block_image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdCopyBufferToImage (cb, buffer, shown->block_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &all);
	R_Volume_Barrier (cb, shown->block_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	R_StagingBeginCopy ();
	for (uint32_t i = 0; i < wanted; ++i)
	{
		slot_t *slot = &shown->slots[uploads[i].slot];
		byte   *out = texels + (size_t)i * CELLS * 4;
		for (int c = 0; c < CELLS; ++c)
		{
			/* As thick as 2 fills a byte, and as warm as 4. */
			const byte now = uploads[i].thick ? (byte)(CLAMP (0.0f, uploads[i].thick[c] * 0.5f, 1.0f) * 255.0f + 0.5f) : 0;
			out[c * 4 + 0] = slot->last ? slot->last[c] : 0;
			out[c * 4 + 1] = now;
			out[c * 4 + 2] = uploads[i].warm ? (byte)(CLAMP (0.0f, uploads[i].warm[c] * 0.25f, 1.0f) * 255.0f + 0.5f) : 0;
			out[c * 4 + 3] = 0;
			if (slot->last) slot->last[c] = now;
		}
		if (!slot->seen && slot->last)
		{
			Mem_Free (slot->last);
			slot->last = NULL;
		}
	}
	memcpy (texels + (size_t)wanted * CELLS * 4, shown->coarse, slots * 4);
	R_StagingEndCopy ();
	shown->shown_at = realtime;
	shown->seconds = seconds;
}

/* As the shader has it. */
typedef struct
{
	float unproject[16];
	float eye_time[4];
	float cells[4];
	float blocks[4];
	float low[4];
	float high[4];
	float stuff[4];
	float glow[4];
	float detail[4];
	float lighting[4];
	float fog[4];
	float grain[4];
	struct
	{
		float at_radius[4], color[4], toward[4];
	} lights[VOLUME_LIGHTS];
} volume_uniforms_t;

void R_Volume_Draw (cb_context_t *cbx, r_volume_t *shown, const r_volume_look_t *look)
{
	if (!shown || !shown->made || !shown->used_count) return;
	const vulkan_pipeline_t pipeline = vulkan_globals.volume_pipelines[cbx->pipeline_variant];
	if (!pipeline.handle) return;
	float unproject[16];
	if (!Radiance_InvertMatrix (vulkan_globals.view_projection_matrix, unproject)) return;

	VkBuffer		   buffer;
	uint32_t		   offset;
	VkDescriptorSet	   uniform_set;
	volume_uniforms_t *u = (volume_uniforms_t *)R_UniformAllocate (sizeof (*u), &buffer, &offset, &uniform_set);
	memset (u, 0, sizeof (*u));
	memcpy (u->unproject, unproject, sizeof (unproject));
	VectorCopy (r_refdef.vieworg, u->eye_time);
	u->eye_time[3] = (float)fmod (realtime, 4096.0);
	const float block = shown->cell * BLOCK;
	for (int axis = 0; axis < 3; ++axis)
	{
		u->cells[axis] = 1.0f / (shown->cell * (float)shown->cells[axis]);
		u->blocks[axis] = 1.0f / (block * (float)shown->blocks[axis]);
		u->low[axis] = shown->low[axis];
		u->high[axis] = shown->high[axis];
		u->stuff[axis] = look->stuff[axis];
		u->glow[axis] = look->glow[axis];
	}
	u->cells[3] = shown->cell;
	u->blocks[3] = block;
	u->low[3] = shown->seconds > 0 ? (float)CLAMP (0.0, (realtime - shown->shown_at) / shown->seconds, 1.0) : 1.0f;
	u->high[3] = shown->cell * q_max (look->stride, 0.25f);
	u->stuff[3] = look->stops;
	u->glow[3] = look->glows_at;
	u->detail[0] = 1.0f / q_max (look->curl, 1.0f);
	u->detail[1] = CLAMP (0.0f, look->eaten, 0.95f);
	u->detail[2] = look->drift;
	u->detail[3] = q_max (look->finer, 1.0f);
	u->lighting[0] = look->least;
	u->lighting[1] = look->shade;
	u->lighting[2] = CLAMP (-0.9f, look->onward, 0.9f);
	Fog_GetColor (u->fog);
	u->fog[3] = Fog_GetDensity () / 64.0f;
	u->grain[0] = CLAMP (0.0f, look->grain, 1.0f);
	u->grain[1] = q_max (look->fire_stops, 0.0f);
	u->grain[2] = q_max (look->fire_bright, 0.0f);

	/* The lights the game has made that reach it, the strongest first. */
	int	  lights = 0;
	float strength[VOLUME_LIGHTS];
	for (int i = 0; i < MAX_DLIGHTS; ++i)
	{
		const dlight_t *dl = &cl_dlights[i];
		if (dl->die < cl.time || !(dl->radius > 0)) continue;
		qboolean reaches = true;
		for (int axis = 0; axis < 3; ++axis)
			if (dl->origin[axis] + dl->radius < shown->low[axis] || dl->origin[axis] - dl->radius > shown->high[axis]) reaches = false;
		if (!reaches) continue;
		const float scale = dl->kex_intensity > 0.0f ? dl->kex_intensity * 0.5f * (256.0f / dl->radius) : 1.0f;
		const float strong = dl->radius * scale * (dl->color[0] + dl->color[1] + dl->color[2]);
		int			place = lights;
		while (place > 0 && strength[place - 1] < strong)
			--place;
		if (place >= VOLUME_LIGHTS) continue;
		const int moved = q_min (lights, VOLUME_LIGHTS - 1) - place;
		if (moved > 0)
		{
			memmove (&strength[place + 1], &strength[place], (size_t)moved * sizeof (strength[0]));
			memmove (&u->lights[place + 1], &u->lights[place], (size_t)moved * sizeof (u->lights[0]));
		}
		strength[place] = strong;
		VectorCopy (dl->origin, u->lights[place].at_radius);
		u->lights[place].at_radius[3] = dl->radius;
		VectorScale (dl->color, scale, u->lights[place].color);
		VectorCopy (dl->cone_dir, u->lights[place].toward);
		u->lights[place].toward[3] = dl->cone_cos > -1.0f ? dl->cone_cos : -1.0f;
		if (lights < VOLUME_LIGHTS) ++lights;
	}
	for (int i = 0; i < lights; ++i)
		u->lights[i].color[3] = i < SHADING ? 1.0f : 0.0f;
	u->lighting[3] = (float)lights;

	R_BeginDebugUtilsLabel (cbx, "Volume");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	const VkDescriptorSet sets[4] = {shown->cell_set, shown->block_set, curl_set, vulkan_globals.particle_depth_descriptor_set};
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 0, 4, sets, 0, NULL);
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 4, 1, &uniform_set, 1, &offset);
	vulkan_globals.vk_cmd_draw (cbx->cb, 3, 1, 0, 0);
	R_EndDebugUtilsLabel (cbx);
}
