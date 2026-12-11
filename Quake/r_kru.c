#include "quakedef.h"
#include "r_kru.h"
#include "radiance_receiver_frame.h"
#include "../Shaders/shaders.h"

enum {KRU_COLOR, KRU_STATS, KRU_GEOMETRY, KRU_HISTORY_IMAGES};

typedef struct
{
	VkImage image;
	VkImageView view;
	vulkan_memory_t memory;
} kru_image_t;

typedef struct
{
	int32_t render_size[2], output_size[2];
	float jitter[2];
	uint32_t use_history, flags;
	float near_plane, far_plane;
	float unused[2];
} kru_constants_t;

typedef struct
{
	float current_to_previous[16];
	float jitter[2];
	int32_t render_size[2], viewport[4];
	uint32_t previous_valid;
} kru_motion_constants_t;

typedef struct
{
	kru_motion_constants_t camera;
	uint32_t object_count, first_dynamic_token;
} kru_object_constants_t;

_Static_assert (sizeof (kru_constants_t) == 48 && sizeof (kru_motion_constants_t) == 100 &&
	sizeof (kru_object_constants_t) == 108, "KRU push constant layouts");

static struct
{
	qboolean active, initialized, history_valid;
	uint32_t history_frame;
	int render_width, render_height, width, height;
	VkImage depth;
	VkImageView depth_view;
	VkSampler nearest, linear;
	kru_image_t motion, history[2][KRU_HISTORY_IMAGES];
	VkBuffer winners;
	vulkan_memory_t winners_memory;
	vulkan_desc_set_layout_t motion_set_layout, resolve_set_layout;
	VkPipelineLayout motion_layout, resolve_layout;
	VkPipeline motion_pipeline, splat_pipeline, resolve_pipeline;
	VkDescriptorSet motion_set, resolve_set[2], display_set[2];
	vulkan_desc_set_layout_t object_set_layout;
	VkPipelineLayout object_layout;
	VkPipeline object_pipeline;
	struct
	{
		VkBuffer buffer;
		vulkan_memory_t memory;
		kru_object_motion_t *mapped;
		VkDescriptorSet set;
	} objects[DOUBLE_BUFFERED];
} kru;

qboolean R_KRU_Active (void)
{
	return kru.active;
}

VkDescriptorSet R_KRU_DisplaySet (uint32_t frame)
{
	return kru.display_set[frame % 2];
}

static void R_KRU_DestroyImage (kru_image_t *image)
{
	if (image->view) vkDestroyImageView (vulkan_globals.device, image->view, NULL);
	if (image->image) vkDestroyImage (vulkan_globals.device, image->image, NULL);
	if (image->memory.handle) R_FreeVulkanMemory (&image->memory, &num_vulkan_misc_allocations);
}

static void R_KRU_DestroyObjectMotion (void)
{
	VkDevice device = vulkan_globals.device;
	if (kru.object_pipeline) vkDestroyPipeline (device, kru.object_pipeline, NULL);
	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		if (kru.objects[i].mapped) vkUnmapMemory (device, kru.objects[i].memory.handle);
		if (kru.objects[i].set) R_FreeDescriptorSet (kru.objects[i].set, &kru.object_set_layout);
		if (kru.objects[i].buffer) vkDestroyBuffer (device, kru.objects[i].buffer, NULL);
		if (kru.objects[i].memory.handle) R_FreeVulkanMemory (&kru.objects[i].memory, &num_vulkan_misc_allocations);
	}
	if (kru.object_layout) vkDestroyPipelineLayout (device, kru.object_layout, NULL);
	if (kru.object_set_layout.handle) vkDestroyDescriptorSetLayout (device, kru.object_set_layout.handle, NULL);
	kru.object_layout = VK_NULL_HANDLE;
	kru.object_pipeline = VK_NULL_HANDLE;
	memset (&kru.object_set_layout, 0, sizeof (kru.object_set_layout));
	memset (kru.objects, 0, sizeof (kru.objects));
}

void R_KRU_Destroy (void)
{
	VkDevice device = vulkan_globals.device;
	R_KRU_DestroyObjectMotion ();
	if (kru.motion_set) R_FreeDescriptorSet (kru.motion_set, &kru.motion_set_layout);
	for (int bank = 0; bank < 2; ++bank)
	{
		if (kru.resolve_set[bank]) R_FreeDescriptorSet (kru.resolve_set[bank], &kru.resolve_set_layout);
		if (kru.display_set[bank]) R_FreeDescriptorSet (kru.display_set[bank], &vulkan_globals.single_texture_set_layout);
		for (int i = 0; i < KRU_HISTORY_IMAGES; ++i) R_KRU_DestroyImage (&kru.history[bank][i]);
	}
	if (kru.motion_pipeline) vkDestroyPipeline (device, kru.motion_pipeline, NULL);
	if (kru.splat_pipeline) vkDestroyPipeline (device, kru.splat_pipeline, NULL);
	if (kru.resolve_pipeline) vkDestroyPipeline (device, kru.resolve_pipeline, NULL);
	if (kru.motion_layout) vkDestroyPipelineLayout (device, kru.motion_layout, NULL);
	if (kru.resolve_layout) vkDestroyPipelineLayout (device, kru.resolve_layout, NULL);
	if (kru.motion_set_layout.handle) vkDestroyDescriptorSetLayout (device, kru.motion_set_layout.handle, NULL);
	if (kru.resolve_set_layout.handle) vkDestroyDescriptorSetLayout (device, kru.resolve_set_layout.handle, NULL);
	if (kru.nearest) vkDestroySampler (device, kru.nearest, NULL);
	if (kru.linear) vkDestroySampler (device, kru.linear, NULL);
	if (kru.winners) vkDestroyBuffer (device, kru.winners, NULL);
	if (kru.winners_memory.handle) R_FreeVulkanMemory (&kru.winners_memory, &num_vulkan_misc_allocations);
	R_KRU_DestroyImage (&kru.motion);
	memset (&kru, 0, sizeof (kru));
	R_KRU_InvalidateCamera ();
}

static qboolean R_KRU_Allocate (vulkan_memory_t *memory, const VkMemoryRequirements *requirements)
{
	const int type = GL_TryMemoryTypeFromProperties (requirements->memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	const VkMemoryAllocateInfo alloc = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements->size,
		.memoryTypeIndex = (uint32_t)q_max (0, type),
	};
	return type >= 0 && R_TryAllocateVulkanMemory (memory, &alloc, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_misc_allocations) == VK_SUCCESS;
}

static qboolean R_KRU_CreateImage (kru_image_t *image, VkFormat format, int width, int height, const char *name)
{
	VkDevice device = vulkan_globals.device;
	const VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = format, .extent = {(uint32_t)width, (uint32_t)height, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	};
	if (vkCreateImage (device, &info, NULL, &image->image) != VK_SUCCESS) return false;
	GL_SetObjectName ((uint64_t)image->image, VK_OBJECT_TYPE_IMAGE, name);
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (device, image->image, &requirements);
	if (!R_KRU_Allocate (&image->memory, &requirements) || vkBindImageMemory (device, image->image, image->memory.handle, 0) != VK_SUCCESS)
		return false;
	const VkImageViewCreateInfo view = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image->image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	return vkCreateImageView (device, &view, NULL, &image->view) == VK_SUCCESS;
}

static qboolean R_KRU_CreateLayout (vulkan_desc_set_layout_t *set, VkPipelineLayout *layout, uint32_t size, const VkDescriptorType *types, uint32_t count)
{
	VkDescriptorSetLayoutBinding bindings[10];
	assert (count <= countof (bindings));
	for (uint32_t i = 0; i < count; ++i)
	{
		bindings[i] = (VkDescriptorSetLayoutBinding){i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
		set->num_combined_image_samplers += types[i] == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		set->num_storage_images += types[i] == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		set->num_storage_buffers += types[i] == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	}
	const VkDescriptorSetLayoutCreateInfo sets = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = count, .pBindings = bindings,
	};
	const VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, size};
	const VkPipelineLayoutCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set->handle,
		.pushConstantRangeCount = 1, .pPushConstantRanges = &push,
	};
	return vkCreateDescriptorSetLayout (vulkan_globals.device, &sets, NULL, &set->handle) == VK_SUCCESS &&
		vkCreatePipelineLayout (vulkan_globals.device, &info, NULL, layout) == VK_SUCCESS;
}

static qboolean R_KRU_CreatePipeline (VkPipeline *pipeline, VkPipelineLayout layout, const unsigned char *code, size_t size, const char *name)
{
	VkDevice device = vulkan_globals.device;
	/* bintoc emits a byte array. Vulkan requires aligned SPIR-V words. */
	uint32_t *words = Mem_Alloc (size);
	memcpy (words, code, size);
	const VkShaderModuleCreateInfo shader_info = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .pCode = words, .codeSize = size,
	};
	VkShaderModule module = VK_NULL_HANDLE;
	VkResult result = vkCreateShaderModule (device, &shader_info, NULL, &module);
	Mem_Free (words);
	if (result != VK_SUCCESS) return false;
	const VkComputePipelineCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
		.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
	};
	result = vkCreateComputePipelines (device, R_PipelineCache (), 1, &info, NULL, pipeline);
	vkDestroyShaderModule (device, module, NULL);
	if (result != VK_SUCCESS) return false;
	GL_SetObjectName ((uint64_t)*pipeline, VK_OBJECT_TYPE_PIPELINE, name);
	return true;
}

static qboolean R_KRU_UpdateSets (VkImageView scene, VkImageView depth_view)
{
	const VkDescriptorType sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	const VkDescriptorType storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	const VkDescriptorImageInfo depth = {kru.nearest, depth_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
	const VkDescriptorImageInfo motion = {VK_NULL_HANDLE, kru.motion.view, VK_IMAGE_LAYOUT_GENERAL};
	if (R_TryAllocateDescriptorSet (&kru.motion_set_layout, &kru.motion_set) != VK_SUCCESS) return false;
	const VkWriteDescriptorSet motion_writes[] = {
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = kru.motion_set, .dstBinding = 0,
		 .descriptorCount = 1, .descriptorType = sampled, .pImageInfo = &depth},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = kru.motion_set, .dstBinding = 1,
		 .descriptorCount = 1, .descriptorType = storage, .pImageInfo = &motion},
	};
	vkUpdateDescriptorSets (vulkan_globals.device, countof (motion_writes), motion_writes, 0, NULL);

	for (int bank = 0; bank < 2; ++bank)
	{
		if (R_TryAllocateDescriptorSet (&kru.resolve_set_layout, &kru.resolve_set[bank]) != VK_SUCCESS ||
			R_TryAllocateDescriptorSet (&vulkan_globals.single_texture_set_layout, &kru.display_set[bank]) != VK_SUCCESS)
			return false;
		const kru_image_t *before = kru.history[bank ^ 1], *after = kru.history[bank];
		const VkDescriptorImageInfo images[11] = {
			{kru.linear, scene, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			depth,
			{kru.nearest, kru.motion.view, VK_IMAGE_LAYOUT_GENERAL},
			{kru.linear, before[KRU_COLOR].view, VK_IMAGE_LAYOUT_GENERAL},
			{kru.linear, before[KRU_STATS].view, VK_IMAGE_LAYOUT_GENERAL},
			{kru.nearest, before[KRU_GEOMETRY].view, VK_IMAGE_LAYOUT_GENERAL},
			{0},
			{VK_NULL_HANDLE, after[KRU_COLOR].view, VK_IMAGE_LAYOUT_GENERAL},
			{VK_NULL_HANDLE, after[KRU_STATS].view, VK_IMAGE_LAYOUT_GENERAL},
			{VK_NULL_HANDLE, after[KRU_GEOMETRY].view, VK_IMAGE_LAYOUT_GENERAL},
			{kru.nearest, after[KRU_COLOR].view, VK_IMAGE_LAYOUT_GENERAL},
		};
		const VkDescriptorBufferInfo winners = {kru.winners, 0, VK_WHOLE_SIZE};
		VkWriteDescriptorSet writes[11];
		for (uint32_t i = 0; i < 10; ++i)
		{
			writes[i] = (VkWriteDescriptorSet){
				.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = kru.resolve_set[bank], .dstBinding = i, .descriptorCount = 1,
				.descriptorType = i < 6 ? sampled : i == 6 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : storage,
				.pImageInfo = i == 6 ? NULL : &images[i], .pBufferInfo = i == 6 ? &winners : NULL,
			};
		}
		writes[10] = (VkWriteDescriptorSet){
			.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = kru.display_set[bank], .dstBinding = 0, .descriptorCount = 1,
			.descriptorType = sampled, .pImageInfo = &images[10],
		};
		vkUpdateDescriptorSets (vulkan_globals.device, countof (writes), writes, 0, NULL);
	}
	return true;
}

static const VkDeviceSize kru_object_buffer_size = R_KRU_MAX_OBJECT_MOTIONS * sizeof (kru_object_motion_t);

static qboolean R_KRU_CreateObjectMotion (void)
{
	const VkDescriptorType types[] = {
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	};
	if (!R_KRU_CreateLayout (&kru.object_set_layout, &kru.object_layout, sizeof (kru_object_constants_t), types, countof (types)) ||
		!R_KRU_CreatePipeline (&kru.object_pipeline, kru.object_layout, kru_motion_objects_comp_spv, kru_motion_objects_comp_spv_size, "KRU object motion"))
		return false;

	VkDevice device = vulkan_globals.device;
	const VkBufferCreateInfo buffer = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = kru_object_buffer_size, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
	};
	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		if (vkCreateBuffer (device, &buffer, NULL, &kru.objects[i].buffer) != VK_SUCCESS) return false;
		GL_SetObjectName ((uint64_t)kru.objects[i].buffer, VK_OBJECT_TYPE_BUFFER, "KRU rigid motion transforms");
		VkMemoryRequirements requirements;
		vkGetBufferMemoryRequirements (device, kru.objects[i].buffer, &requirements);
		const int type = GL_TryMemoryTypeFromProperties (requirements.memoryTypeBits,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		const VkMemoryAllocateInfo alloc = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = (uint32_t)q_max (0, type),
		};
		void *mapped = NULL;
		if (type < 0 ||
			R_TryAllocateVulkanMemory (&kru.objects[i].memory, &alloc, VULKAN_MEMORY_TYPE_HOST, &num_vulkan_misc_allocations) != VK_SUCCESS ||
			vkBindBufferMemory (device, kru.objects[i].buffer, kru.objects[i].memory.handle, 0) != VK_SUCCESS ||
			vkMapMemory (device, kru.objects[i].memory.handle, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
			return false;
		kru.objects[i].mapped = mapped;
		if (R_TryAllocateDescriptorSet (&kru.object_set_layout, &kru.objects[i].set) != VK_SUCCESS) return false;
	}
	return true;
}

qboolean R_KRU_Create (VkImageView scene, VkImage depth, VkImageView depth_view, int render_width, int render_height, int width, int height)
{
	const VkDescriptorType motion_types[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
	const VkDescriptorType resolve_types[] = {
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
	};
	VkDevice device = vulkan_globals.device;
	const VkBufferCreateInfo buffer = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)width * height * sizeof (uint64_t),
		.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	};
	if (buffer.size > vulkan_globals.device_properties.limits.maxStorageBufferRange ||
		vkCreateBuffer (device, &buffer, NULL, &kru.winners) != VK_SUCCESS)
		goto fail;
	GL_SetObjectName ((uint64_t)kru.winners, VK_OBJECT_TYPE_BUFFER, "KRU forward splat winners");
	VkMemoryRequirements requirements;
	vkGetBufferMemoryRequirements (device, kru.winners, &requirements);
	if (!R_KRU_Allocate (&kru.winners_memory, &requirements) || vkBindBufferMemory (device, kru.winners, kru.winners_memory.handle, 0) != VK_SUCCESS)
		goto fail;

	VkSamplerCreateInfo sampler = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	};
	if (vkCreateSampler (device, &sampler, NULL, &kru.nearest) != VK_SUCCESS) goto fail;
	sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
	if (vkCreateSampler (device, &sampler, NULL, &kru.linear) != VK_SUCCESS) goto fail;

	if (!R_KRU_CreateImage (&kru.motion, VK_FORMAT_R16G16_SFLOAT, render_width, render_height, "KRU motion vectors")) goto fail;
	for (int bank = 0; bank < 2; ++bank)
	{
		if (!R_KRU_CreateImage (&kru.history[bank][KRU_COLOR], VK_FORMAT_R16G16B16A16_SFLOAT, width, height, "KRU color history") ||
			!R_KRU_CreateImage (&kru.history[bank][KRU_STATS], VK_FORMAT_R16G16B16A16_SFLOAT, width, height, "KRU statistics history") ||
			!R_KRU_CreateImage (&kru.history[bank][KRU_GEOMETRY], VK_FORMAT_R32G32B32A32_SFLOAT, width, height, "KRU geometry history"))
			goto fail;
	}

	if (!R_KRU_CreateLayout (&kru.motion_set_layout, &kru.motion_layout, sizeof (kru_motion_constants_t), motion_types, countof (motion_types)) ||
		!R_KRU_CreateLayout (&kru.resolve_set_layout, &kru.resolve_layout, sizeof (kru_constants_t), resolve_types, countof (resolve_types)) ||
		!R_KRU_UpdateSets (scene, depth_view) ||
		!R_KRU_CreatePipeline (&kru.motion_pipeline, kru.motion_layout, kru_motion_comp_spv, kru_motion_comp_spv_size, "KRU motion") ||
		!R_KRU_CreatePipeline (&kru.splat_pipeline, kru.resolve_layout, kru_splat_comp_spv, kru_splat_comp_spv_size, "KRU forward splat") ||
		!R_KRU_CreatePipeline (&kru.resolve_pipeline, kru.resolve_layout, kru_resolve_comp_spv, kru_resolve_comp_spv_size, "KRU resolve"))
		goto fail;

	if (!R_KRU_CreateObjectMotion ())
	{
		R_KRU_DestroyObjectMotion ();
		Con_DPrintf ("KRU object motion unavailable; using camera motion\n");
	}
	kru.depth = depth;
	kru.depth_view = depth_view;
	kru.render_width = render_width;
	kru.render_height = render_height;
	kru.width = width;
	kru.height = height;
	kru.active = true;
	return true;
fail:
	R_KRU_Destroy ();
	return false;
}

static void R_KRU_InitializeLayouts (VkCommandBuffer cb)
{
	VkImageMemoryBarrier barriers[1 + 2 * KRU_HISTORY_IMAGES];
	barriers[0] = (VkImageMemoryBarrier){
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = kru.motion.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	for (int bank = 0; bank < 2; ++bank)
		for (int i = 0; i < KRU_HISTORY_IMAGES; ++i)
		{
			VkImageMemoryBarrier *barrier = &barriers[1 + bank * KRU_HISTORY_IMAGES + i];
			*barrier = barriers[0];
			barrier->image = kru.history[bank][i].image;
		}
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		0, 0, NULL, 0, NULL, countof (barriers), barriers);
	kru.initialized = true;
}

static void R_KRU_RecordMotion (VkCommandBuffer cb, uint32_t frame, const kru_motion_constants_t *motion)
{
	const rc_receiver_targets_t *targets = kru.object_pipeline && motion->previous_valid ? RCReceiverFrame_ActiveTargets (frame) : NULL;
	if (targets && targets->width == (uint32_t)kru.render_width && targets->height == (uint32_t)kru.render_height)
	{
		/* BeginRendering has waited for the frame slot's fence. The receiver
		 * views and the coherent transform buffer stay live through submit. */
		const uint32_t slot = GL_RenderFrameSlot ();
		const VkDescriptorSet set = kru.objects[slot].set;
		kru_object_constants_t objects = {.camera = *motion};
		objects.object_count = R_KRU_CopyObjectMotions (frame, kru.objects[slot].mapped,
			R_KRU_MAX_OBJECT_MOTIONS, &objects.first_dynamic_token);
		const VkDescriptorImageInfo images[] = {
			{kru.nearest, kru.depth_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
			{VK_NULL_HANDLE, kru.motion.view, VK_IMAGE_LAYOUT_GENERAL},
			{kru.nearest, targets->images[RC_RECEIVER_ID].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			{kru.nearest, targets->images[RC_RECEIVER_DEPTH].view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
		};
		const VkDescriptorBufferInfo buffer = {kru.objects[slot].buffer, 0, kru_object_buffer_size};
		VkWriteDescriptorSet writes[5];
		for (uint32_t i = 0; i < countof (images); ++i)
			writes[i] = (VkWriteDescriptorSet){
				.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
				.descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &images[i],
			};
		writes[4] = (VkWriteDescriptorSet){
			.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 4, .descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer,
		};
		vkUpdateDescriptorSets (vulkan_globals.device, countof (writes), writes, 0, NULL);
		vkCmdBindPipeline (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.object_pipeline);
		vkCmdBindDescriptorSets (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.object_layout, 0, 1, &set, 0, NULL);
		vkCmdPushConstants (cb, kru.object_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (objects), &objects);
	}
	else
	{
		vkCmdBindPipeline (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.motion_pipeline);
		vkCmdBindDescriptorSets (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.motion_layout, 0, 1, &kru.motion_set, 0, NULL);
		vkCmdPushConstants (cb, kru.motion_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*motion), motion);
	}
	vkCmdDispatch (cb, (kru.render_width + 7) / 8, (kru.render_height + 7) / 8, 1);
}

void R_KRU_Record (cb_context_t *cbx, VkImage scene, uint32_t frame, qboolean allow_history)
{
	extern cvar_t gl_farclip;
	const kru_camera_t *camera = R_KRU_GetCamera (frame);
	const qboolean use_history = allow_history && camera && camera->previous_valid && kru.history_valid && kru.history_frame == frame - 1u;
	const uint32_t bank = frame % 2;
	VkCommandBuffer cb = cbx->cb;
	uint32_t first_query;
	const VkQueryPool queries = GL_GPUKRUQueries (&first_query);
	if (queries) vkCmdWriteTimestamp (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, first_query);
	R_BeginDebugUtilsLabel (cbx, "KRU Temporal Upscale");
	if (!kru.initialized) R_KRU_InitializeLayouts (cb);

	/* The compute stages share images across queued frames, and the display draw samples the most recent color. */
	const VkMemoryBarrier reuse = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
	};
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &reuse, 0, NULL, 0, NULL);
	const VkImageMemoryBarrier input[] = {
		{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		 .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		 .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .image = scene, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
		{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
		 .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		 .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		 .image = kru.depth, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1}},
	};
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, countof (input), input);

	kru_motion_constants_t motion = {.render_size = {kru.render_width, kru.render_height}};
	kru_constants_t constants = {
		.render_size = {kru.render_width, kru.render_height}, .output_size = {kru.width, kru.height},
		.use_history = use_history, .near_plane = 4.0f, .far_plane = q_max (gl_farclip.value, 256.0f),
	};
	if (camera)
	{
		memcpy (motion.viewport, camera->viewport, sizeof (motion.viewport));
		memcpy (motion.jitter, camera->jitter, sizeof (motion.jitter));
		memcpy (constants.jitter, camera->jitter, sizeof (constants.jitter));
		constants.near_plane = camera->near_plane;
	}
	if (use_history)
	{
		motion.previous_valid = camera->stationary ? 2 : 1;
		float inverse[16];
		memcpy (inverse, camera->inverse_view_projection, sizeof (inverse));
		memcpy (motion.current_to_previous, camera->previous_view_projection, sizeof (motion.current_to_previous));
		MatrixMultiply (motion.current_to_previous, inverse);
	}
	R_KRU_RecordMotion (cb, frame, &motion);

	const VkMemoryBarrier shader_writes = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
	};
	if (use_history)
	{
		vkCmdFillBuffer (cb, kru.winners, 0, VK_WHOLE_SIZE, UINT32_MAX);
		const VkMemoryBarrier cleared = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		};
		vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &cleared, 0, NULL, 0, NULL);
		vkCmdBindPipeline (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.splat_pipeline);
		vkCmdBindDescriptorSets (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.resolve_layout, 0, 1, &kru.resolve_set[bank], 0, NULL);
		vkCmdPushConstants (cb, kru.resolve_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
		vkCmdDispatch (cb, (kru.width + 7) / 8, (kru.height + 7) / 8, 1);
	}
	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &shader_writes, 0, NULL, 0, NULL);
	if (queries) vkCmdWriteTimestamp (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, first_query + 1);
	vkCmdBindPipeline (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.resolve_pipeline);
	vkCmdBindDescriptorSets (cb, VK_PIPELINE_BIND_POINT_COMPUTE, kru.resolve_layout, 0, 1, &kru.resolve_set[bank], 0, NULL);
	vkCmdPushConstants (cb, kru.resolve_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
	vkCmdDispatch (cb, (kru.width + 7) / 8, (kru.height + 7) / 8, 1);
	if (queries) vkCmdWriteTimestamp (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, first_query + 2);

	vkCmdPipelineBarrier (cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &shader_writes, 0, NULL, 0, NULL);
	kru.history_frame = frame;
	kru.history_valid = allow_history && camera;
	R_EndDebugUtilsLabel (cbx);
}
