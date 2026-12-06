/* Vulkan upload resources for runtime radiance lights and material inputs. */
#include "radiance_gpu_inputs.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(radiance_lighting_parameters_t)==240 &&
	offsetof(radiance_lighting_parameters_t,receiver_filter)==128 &&
	offsetof(radiance_lighting_parameters_t,shadow_parameters)==144 &&
	offsetof(radiance_lighting_parameters_t,split_parameters)==224,
	"lighting parameters must match the std140 shader block");

static bool RadianceInputs_MemoryType (const radiance_gpu_inputs_t *inputs, uint32_t allowed,
	VkMemoryPropertyFlags required, uint32_t *index)
{
	for (uint32_t i = 0; i < inputs->memory_properties.memoryTypeCount; ++i)
		if ((allowed & (1u << i)) &&
			(inputs->memory_properties.memoryTypes[i].propertyFlags & required) == required)
		{ *index = i; return true; }
	return false;
}

static void RadianceInputs_FreeBuffer (radiance_gpu_inputs_t *inputs, radiance_input_buffer_t *buffer)
{
	if (buffer->mapped) vkUnmapMemory (inputs->device, buffer->memory);
	if (buffer->buffer) vkDestroyBuffer (inputs->device, buffer->buffer, NULL);
	if (buffer->memory) vkFreeMemory (inputs->device, buffer->memory, NULL);
	memset (buffer, 0, sizeof (*buffer));
}

static bool RadianceInputs_EnsureBuffer (radiance_gpu_inputs_t *inputs, radiance_input_buffer_t *buffer,
	VkDeviceSize requested, VkBufferUsageFlags usage, VkDeviceSize maximum)
{
	const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	VkMemoryRequirements requirements;
	uint32_t memory_type;
	if (requested < 16) requested = 16;
	if (requested > maximum) return false;
	if (buffer->buffer && buffer->size >= requested) return true;
	RadianceInputs_FreeBuffer (inputs, buffer);
	VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = requested, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	if (vkCreateBuffer (inputs->device, &info, NULL, &buffer->buffer) != VK_SUCCESS) return false;
	vkGetBufferMemoryRequirements (inputs->device, buffer->buffer, &requirements);
	if (!RadianceInputs_MemoryType (inputs, requirements.memoryTypeBits, host, &memory_type)) goto fail;
	VkMemoryAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements.size, .memoryTypeIndex = memory_type};
	if (vkAllocateMemory (inputs->device, &allocation, NULL, &buffer->memory) != VK_SUCCESS) goto fail;
	if (vkBindBufferMemory (inputs->device, buffer->buffer, buffer->memory, 0) != VK_SUCCESS) goto fail;
	if (vkMapMemory (inputs->device, buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->mapped) != VK_SUCCESS) goto fail;
	buffer->size = requested;
	buffer->allocation_size = requirements.size;
	return true;
fail:
	RadianceInputs_FreeBuffer (inputs, buffer);
	return false;
}

static size_t RadianceInputs_LayerBytes (uint32_t width, uint32_t height, bool compressed)
{
	if (compressed) return (size_t)((width + 3u) / 4u) * ((height + 3u) / 4u) * 16u;
	return (size_t)width * height * 4;
}

static void RadianceInputs_FreeAtlas (radiance_gpu_inputs_t *inputs, radiance_input_frame_t *frame)
{
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
	{
		if (frame->atlas_view[p]) vkDestroyImageView (inputs->device, frame->atlas_view[p], NULL);
		if (frame->atlas[p]) vkDestroyImage (inputs->device, frame->atlas[p], NULL);
		if (frame->atlas_memory[p]) vkFreeMemory (inputs->device, frame->atlas_memory[p], NULL);
		frame->atlas[p] = VK_NULL_HANDLE;
		frame->atlas_memory[p] = VK_NULL_HANDLE;
		frame->atlas_view[p] = VK_NULL_HANDLE;
		frame->atlas_allocation_size[p] = 0;
		frame->page_layers[p] = 0;
	}
	frame->width = frame->height = frame->layers = 0;
	frame->compressed = false;
	frame->atlas_uploaded = frame->atlas_dirty = frame->atlas_recorded = false;
}

/* Creates one 2D array image per page. A page with no layers receives a 1x1
 * dummy image so the fixed descriptor array is always fully bound. */
static bool RadianceInputs_CreateAtlas (radiance_gpu_inputs_t *inputs, radiance_input_frame_t *frame,
	uint32_t width, uint32_t height, const uint32_t page_layers[RC_ATLAS_PAGES], uint32_t total_layers, bool compressed)
{
	VkFormatProperties format_properties;
	const VkFormat format = compressed ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
	vkGetPhysicalDeviceFormatProperties (inputs->physical_device, format, &format_properties);
	const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
	if ((format_properties.optimalTilingFeatures & features) != features) return false;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
	{
		VkMemoryRequirements requirements;
		uint32_t memory_type;
		/* Unused pages become a single transparent block. */
		const bool used = page_layers[p] != 0;
		const uint32_t page_width = used ? width : 4;
		const uint32_t page_height = used ? height : 4;
		const uint32_t page_count = used ? page_layers[p] : 1;
		VkImageCreateInfo image = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
			.format = format, .extent = {page_width, page_height, 1}, .mipLevels = 1, .arrayLayers = page_count,
			.samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
			.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			.sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
		if (vkCreateImage (inputs->device, &image, NULL, &frame->atlas[p]) != VK_SUCCESS) goto fail;
		vkGetImageMemoryRequirements (inputs->device, frame->atlas[p], &requirements);
		if (!RadianceInputs_MemoryType (inputs, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &memory_type) &&
			!RadianceInputs_MemoryType (inputs, requirements.memoryTypeBits, 0, &memory_type)) goto fail;
		VkMemoryAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
			.allocationSize = requirements.size, .memoryTypeIndex = memory_type};
		if (vkAllocateMemory (inputs->device, &allocation, NULL, &frame->atlas_memory[p]) != VK_SUCCESS) goto fail;
		if (vkBindImageMemory (inputs->device, frame->atlas[p], frame->atlas_memory[p], 0) != VK_SUCCESS) goto fail;
		VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
			.image = frame->atlas[p], .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = format,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, page_count}};
		if (vkCreateImageView (inputs->device, &view, NULL, &frame->atlas_view[p]) != VK_SUCCESS) goto fail;
		frame->atlas_allocation_size[p] = requirements.size;
		frame->page_layers[p] = page_layers[p];
	}
	frame->width = width; frame->height = height; frame->layers = total_layers;
	frame->compressed = compressed;
	frame->atlas_dirty = true;
	return true;
fail:
	RadianceInputs_FreeAtlas (inputs, frame);
	return false;
}

void RadianceInputs_Destroy (radiance_gpu_inputs_t *inputs)
{
	if (!inputs || !inputs->device) return;
	if (inputs->pool) vkDestroyDescriptorPool (inputs->device, inputs->pool, NULL);
	if (inputs->layout) vkDestroyDescriptorSetLayout (inputs->device, inputs->layout, NULL);
	if (inputs->sampler) vkDestroySampler (inputs->device, inputs->sampler, NULL);
	for (uint32_t i = 0; i < RADIANCE_INPUT_MAX_FRAMES; ++i)
	{
		for (uint32_t j = 0; j < 5; ++j) RadianceInputs_FreeBuffer (inputs, &inputs->frame[i].buffers[j]);
		RadianceInputs_FreeBuffer (inputs, &inputs->frame[i].staging);
		RadianceInputs_FreeAtlas (inputs, &inputs->frame[i]);
	}
	memset (inputs, 0, sizeof (*inputs));
}

static bool RadianceInputs_QueryBindless (VkPhysicalDevice physical)
{
	VkPhysicalDeviceDescriptorIndexingFeatures indexing = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
	VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &indexing};
	vkGetPhysicalDeviceFeatures2 (physical, &features);
	VkPhysicalDeviceDescriptorIndexingProperties properties = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
	VkPhysicalDeviceProperties2 device = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &properties};
	vkGetPhysicalDeviceProperties2 (physical, &device);
	return indexing.shaderSampledImageArrayNonUniformIndexing &&
		indexing.descriptorBindingSampledImageUpdateAfterBind &&
		indexing.descriptorBindingPartiallyBound &&
		properties.maxPerStageDescriptorUpdateAfterBindSamplers >= 2u * RC_BINDLESS_MATERIALS + RC_ATLAS_PAGES &&
		properties.maxDescriptorSetUpdateAfterBindSamplers >= 2u * RC_BINDLESS_MATERIALS + RC_ATLAS_PAGES;
}

bool RadianceInputs_Create (radiance_gpu_inputs_t *inputs, VkPhysicalDevice physical_device, VkDevice device,
	const VkPhysicalDeviceMemoryProperties *memory_properties, const VkPhysicalDeviceLimits *limits, uint32_t frames)
{
	if (!inputs || !physical_device || !device || !memory_properties || !limits || !frames || frames > RADIANCE_INPUT_MAX_FRAMES ||
		limits->maxPerStageDescriptorStorageBuffers < 4 || limits->maxDescriptorSetStorageBuffers < 4 ||
		limits->maxPerStageDescriptorSamplers < RC_ATLAS_PAGES ||
		limits->maxPerStageDescriptorSampledImages < RC_ATLAS_PAGES ||
		limits->maxUniformBufferRange < sizeof (radiance_lighting_parameters_t)) return false;
	/* The radiance material fetch is bindless: it needs descriptor indexing and
	 * one sampler slot per material id. Without it Radiance stays classic. */
	if (!RadianceInputs_QueryBindless (physical_device)) return false;
	memset (inputs, 0, sizeof (*inputs));
	inputs->physical_device = physical_device; inputs->device = device;
	inputs->memory_properties = *memory_properties; inputs->limits = *limits; inputs->frames = frames;
	inputs->bindless = true;
	const VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	VkDescriptorSetLayoutBinding bindings[8] = {0};
	uint32_t binding_count = 0;
	for (uint32_t i = 0; i < 6; ++i)
	{
		bindings[binding_count++] = (VkDescriptorSetLayoutBinding){.binding = i,
			.descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER :
				(i == 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			.descriptorCount = i == 3 ? RC_ATLAS_PAGES : 1, .stageFlags = stages};
	}
	bindings[binding_count++] = (VkDescriptorSetLayoutBinding){.binding = 8,
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = RC_BINDLESS_MATERIALS,
		.stageFlags = stages};
	bindings[binding_count++] = (VkDescriptorSetLayoutBinding){.binding = 9,
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = RC_BINDLESS_MATERIALS,
		.stageFlags = stages};
	VkDescriptorBindingFlags binding_flags[10] = {0};
	binding_flags[8] = binding_flags[9] =
		VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
	VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
		.bindingCount = 10, .pBindingFlags = binding_flags};
	VkDescriptorSetLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
		.bindingCount = binding_count, .pBindings = bindings, .pNext = &flags};
	if (vkCreateDescriptorSetLayout (device, &layout, NULL, &inputs->layout) != VK_SUCCESS) goto fail;
	VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frames * 4},
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, frames},
		{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, frames * (RC_ATLAS_PAGES + 2u * RC_BINDLESS_MATERIALS)}};
	VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
		.maxSets = frames, .poolSizeCount = 3, .pPoolSizes = sizes};
	if (vkCreateDescriptorPool (device, &pool, NULL, &inputs->pool) != VK_SUCCESS) goto fail;
	VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT, .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
	if (vkCreateSampler (device, &sampler, NULL, &inputs->sampler) != VK_SUCCESS) goto fail;
	for (uint32_t i = 0; i < frames; ++i)
	{
		VkDescriptorSetAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
			.descriptorPool = inputs->pool, .descriptorSetCount = 1, .pSetLayouts = &inputs->layout};
		if (vkAllocateDescriptorSets (device, &allocation, &inputs->frame[i].descriptor) != VK_SUCCESS) goto fail;
	}
	return true;
fail:
	RadianceInputs_Destroy (inputs);
	return false;
}

static bool RadianceInputs_ValidateSnapshot (const radiance_gpu_inputs_t *inputs, const radiance_input_snapshot_t *s,
	VkDeviceSize *atlas_bytes)
{
	if (!s || (!s->lights && s->light_count) || (!s->materials && s->material_count) ||
		(!s->grid_offsets && s->grid_offset_count) || (!s->grid_indices && s->grid_index_count) || !s->atlas_rgba ||
		s->light_count > UINT32_MAX || s->material_count > UINT32_MAX || s->grid_index_count > UINT32_MAX ||
		s->parameters.counts[0] != s->light_count || s->parameters.counts[1] != s->material_count ||
		s->parameters.counts[2] != s->atlas_layers || (s->parameters.counts[3] & ~511u) /* bit 256: r_radiance 2 */ ||
		!s->atlas_width || !s->atlas_height || !s->atlas_layers || s->atlas_width > inputs->limits.maxImageDimension2D ||
		s->atlas_height > inputs->limits.maxImageDimension2D ||
		(s->atlas_compressed && ((s->atlas_width & 3u) || (s->atlas_height & 3u)))) return false;
	/* Every page is independent and must respect the device's array limit;
	 * the total across pages may exceed it. The caller-provided total must
	 * equal the sum of the pages. */
	uint64_t total_layers = 0;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
	{
		if (s->atlas_page_layers[p] > inputs->limits.maxImageArrayLayers) return false;
		total_layers += s->atlas_page_layers[p];
	}
	if (!total_layers || total_layers != s->atlas_layers) return false;
	if (s->bindless_count > RC_BINDLESS_MATERIALS ||
		(s->bindless_count && (!s->bindless_albedo || !s->bindless_emission))) return false;
	for (size_t i = 0; i < s->bindless_count; ++i)
		if (!s->bindless_albedo[i] || !s->bindless_emission[i]) return false;
	if ((s->parameters.counts[3] & 4u) && (!isfinite(s->parameters.grid_origin[3]) || s->parameters.grid_origin[3] < 0 ||
		!isfinite(s->parameters.grid_inv_cell_size[3]) || s->parameters.grid_inv_cell_size[3] < 0)) return false;
	if ((s->parameters.counts[3] & 8u) && (!isfinite (s->parameters.bounce_parameters[0]) ||
		s->parameters.bounce_parameters[0] < 0)) return false;
	if (!isfinite (s->parameters.bounce_parameters[1]) || s->parameters.bounce_parameters[1] < 0 ||
		s->parameters.bounce_parameters[1] > 1) return false;
	for (unsigned i = 0; i < 4; ++i)
		if (!isfinite (s->parameters.gi_camera_fade[i])) return false;
	if (s->parameters.gi_camera_fade[3] < 0) return false;
	if (!isfinite (s->parameters.receiver_filter[0]) || s->parameters.receiver_filter[0] < 0 ||
		s->parameters.receiver_filter[0] > 2) return false;
	if (!isfinite (s->parameters.receiver_filter[3]) || s->parameters.receiver_filter[3] < 0 ||
		s->parameters.receiver_filter[3] > 128) return false;
	const float *shadows = s->parameters.shadow_parameters;
	if (!isfinite (shadows[0]) || (shadows[0] != 0.0f && shadows[0] != 1.0f) ||
		!isfinite (shadows[1]) || shadows[1] < 0 || shadows[1] > 64 ||
		!isfinite (shadows[2]) || shadows[2] < 0 || shadows[2] > 15.0f * 0.01745329251994329577f ||
		!isfinite (shadows[3]) || shadows[3] < 0 || shadows[3] > 2) return false;
	if (s->atlas_compressed)
	{
		const uint64_t block = (uint64_t)(s->atlas_width / 4u) * (s->atlas_height / 4u) * 16u;
		if (block > UINT64_MAX / s->atlas_layers || block * s->atlas_layers > SIZE_MAX) return false;
		*atlas_bytes = block * s->atlas_layers;
	}
	else
	{
		uint64_t pixels = (uint64_t)s->atlas_width * s->atlas_height;
		if (pixels > UINT64_MAX / s->atlas_layers || pixels * s->atlas_layers > SIZE_MAX / 4) return false;
		*atlas_bytes = pixels * s->atlas_layers * 4;
	}
	if (s->light_count > SIZE_MAX / sizeof (*s->lights) || s->material_count > SIZE_MAX / sizeof (*s->materials) ||
		s->grid_offset_count > SIZE_MAX / sizeof (uint32_t) || s->grid_index_count > SIZE_MAX / sizeof (uint32_t)) return false;
	if ((s->parameters.counts[3] & 1u) != 0)
	{
		uint64_t cells = 1;
		for (int a = 0; a < 3; ++a)
		{
			uint32_t dim = s->parameters.grid_dimensions[a];
			if (!dim || cells > UINT32_MAX / dim || !isfinite (s->parameters.grid_origin[a]) ||
				!isfinite (s->parameters.grid_inv_cell_size[a]) || s->parameters.grid_inv_cell_size[a] <= 0) return false;
			cells *= dim;
		}
		if (s->grid_offset_count != cells + 1 || s->parameters.grid_dimensions[3] != s->grid_index_count ||
			!s->grid_offsets || s->grid_offsets[0] != 0 || s->grid_offsets[cells] != s->grid_index_count) return false;
		for (size_t i = 0; i < cells; ++i) if (s->grid_offsets[i] > s->grid_offsets[i + 1]) return false;
		for (size_t i = 0; i < s->grid_index_count; ++i) if ((s->grid_indices[i] & ~0x80000000u) >= s->light_count) return false; /* RADIANCE_GRID_HIDDEN */
	}
	return true;
}

bool RadianceInputs_Update (radiance_gpu_inputs_t *inputs, uint32_t frame_index, const radiance_input_snapshot_t *snapshot)
{
	if (!inputs || !inputs->device || frame_index >= inputs->frames) return false;
	radiance_input_frame_t *frame = &inputs->frame[frame_index];
	if (frame->atlas_recorded) return false;
	frame->valid = false;
	VkDeviceSize atlas_bytes;
	if (!RadianceInputs_ValidateSnapshot (inputs, snapshot, &atlas_bytes)) return false;
	const void *sources[5] = {snapshot->lights, &snapshot->parameters, snapshot->materials,
		snapshot->grid_offsets, snapshot->grid_indices};
	VkDeviceSize sizes[5] = {snapshot->light_count * sizeof (*snapshot->lights), sizeof (snapshot->parameters),
		snapshot->material_count * sizeof (*snapshot->materials), snapshot->grid_offset_count * sizeof (uint32_t),
		snapshot->grid_index_count * sizeof (uint32_t)};
	bool same_grid = snapshot->grid_revision && frame->grid_revision == snapshot->grid_revision &&
		frame->grid_offset_count == snapshot->grid_offset_count && frame->grid_index_count == snapshot->grid_index_count &&
		frame->buffers[3].buffer && frame->buffers[3].mapped && frame->buffers[3].size >= sizes[3] &&
		frame->buffers[4].buffer && frame->buffers[4].mapped && frame->buffers[4].size >= sizes[4];
	/* A failed allocation must never leave the old identity associated with
	 * partially replaced buffers. */
	if (!same_grid) frame->grid_revision = 0;
	for (uint32_t i = 0; i < 5; ++i)
	{
		if (same_grid && i >= 3) continue;
		VkBufferUsageFlags usage = i == 1 ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		VkDeviceSize max = i == 1 ? inputs->limits.maxUniformBufferRange : inputs->limits.maxStorageBufferRange;
		if (!RadianceInputs_EnsureBuffer (inputs, &frame->buffers[i], sizes[i], usage, max)) return false;
		if (sizes[i]) memcpy (frame->buffers[i].mapped, sources[i], (size_t)sizes[i]);
		else memset (frame->buffers[i].mapped, 0, 16);
	}
	frame->grid_revision = snapshot->grid_revision;
	frame->grid_offset_count = snapshot->grid_offset_count;
	frame->grid_index_count = snapshot->grid_index_count;
	bool same_size = frame->atlas[0] && frame->width == snapshot->atlas_width &&
		frame->height == snapshot->atlas_height && frame->layers == snapshot->atlas_layers &&
		frame->compressed == snapshot->atlas_compressed;
	for (uint32_t p = 0; same_size && p < RC_ATLAS_PAGES; ++p)
		if (frame->page_layers[p] != snapshot->atlas_page_layers[p]) same_size = false;
	/* Byte offset of each page in the concatenated staging buffer. */
	uint64_t page_offset_bytes[RC_ATLAS_PAGES];
	{
		uint64_t offset = 0;
		const uint64_t layer_bytes = RadianceInputs_LayerBytes (snapshot->atlas_width, snapshot->atlas_height, snapshot->atlas_compressed);
		for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
		{
			page_offset_bytes[p] = offset;
			offset += layer_bytes * snapshot->atlas_page_layers[p];
		}
	}
	/* Vulkan host-visible staging memory can be write-combined. Reading the
	 * entire atlas from it every frame is prohibitively slow on discrete GPUs.
	 * A nonzero revision is a caller-provided guarantee about immutable bytes;
	 * unversioned callers retain the previous exact bytewise behavior. */
	bool revision_match = snapshot->atlas_revision && frame->atlas_revision == snapshot->atlas_revision;
	/* A nonzero revision is authoritative. Unversioned callers need an exact
	 * byte comparison, as before. A changed atlas whose material rects cannot
	 * explain the change falls back to a full upload. */
	bool changed;
	if (snapshot->atlas_revision) changed = !revision_match;
	else if (same_size && frame->staging.mapped && frame->staging.size >= atlas_bytes)
		changed = memcmp (frame->staging.mapped, snapshot->atlas_rgba, (size_t)atlas_bytes) != 0;
	else changed = true;
	frame->dirty_rect_count = 0;
	/* True only when every material rect was scanned without hitting the
	 * dirty-rect cap, so "no dirty rects" reliably means "nothing changed". */
	bool compared = false;
	if (!snapshot->atlas_compressed && changed && same_size && frame->staging.mapped && frame->staging.size >= atlas_bytes)
	{
		/* Compare only the material rects that changed, rather than the whole
		 * atlas. This keeps the common case (one animated texture changes) cheap
		 * even when the atlas is large. */
		const uint8_t *old_base = (const uint8_t *)frame->staging.mapped;
		const uint8_t *new_base = snapshot->atlas_rgba;
		const size_t layer_bytes = (size_t)snapshot->atlas_width * snapshot->atlas_height * 4;
		for (size_t i = 0; i < snapshot->material_count && frame->dirty_rect_count < RADIANCE_MAX_DIRTY_RECTS; ++i)
		{
			const radiance_material_t *material = &snapshot->materials[i];
			const uint32_t packed[2] = {material->layers_flags[0], material->layers_flags[1]};
			const uint32_t *rects[2] = {material->albedo_rect, material->emission_rect};
			for (int kind = 0; kind < 2 && frame->dirty_rect_count < RADIANCE_MAX_DIRTY_RECTS; ++kind)
			{
				const uint32_t page = Radiance_AtlasPage (packed[kind]);
				const uint32_t local = Radiance_AtlasLayer (packed[kind]);
				const uint32_t x = rects[kind][0], y = rects[kind][1];
				const uint32_t w = rects[kind][2], h = rects[kind][3];
				if (!w || !h || page >= RC_ATLAS_PAGES || local >= snapshot->atlas_page_layers[page] ||
					x + w > snapshot->atlas_width || y + h > snapshot->atlas_height)
					continue;
				const uint8_t *old_rect = old_base + page_offset_bytes[page] + (size_t)local * layer_bytes +
					((size_t)y * snapshot->atlas_width + x) * 4;
				const uint8_t *new_rect = new_base + page_offset_bytes[page] + (size_t)local * layer_bytes +
					((size_t)y * snapshot->atlas_width + x) * 4;
				const size_t row_bytes = (size_t)w * 4;
				bool differs = false;
				for (uint32_t row = 0; row < h && !differs; ++row)
				{
					if (memcmp (old_rect + (size_t)row * snapshot->atlas_width * 4,
							new_rect + (size_t)row * snapshot->atlas_width * 4, row_bytes) != 0)
						differs = true;
				}
				if (differs)
				{
					frame->dirty_rects[frame->dirty_rect_count++] =
						(radiance_dirty_rect_t){page, local, x, y, w, h};
				}
			}
		}
		compared = frame->dirty_rect_count < RADIANCE_MAX_DIRTY_RECTS;
	}
	if (!RadianceInputs_EnsureBuffer (inputs, &frame->staging, atlas_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, SIZE_MAX)) return false;
	if (!same_size)
	{
		RadianceInputs_FreeAtlas (inputs, frame);
		if (!RadianceInputs_CreateAtlas (inputs, frame, snapshot->atlas_width, snapshot->atlas_height,
			snapshot->atlas_page_layers, snapshot->atlas_layers, snapshot->atlas_compressed)) return false;
	}
	if (!changed)
	{
		/* Nothing new to compare against; keep any pending upload. A pending
		 * partial list is discarded so RecordUpload falls back to a full copy. */
		frame->dirty_rect_count = 0;
	}
	else if (compared && frame->dirty_rect_count > 0)
	{
		/* Copy only the dirty material rects to staging. */
		const uint8_t *new_base = snapshot->atlas_rgba;
		uint8_t *staging_base = (uint8_t *)frame->staging.mapped;
		const size_t layer_bytes = (size_t)snapshot->atlas_width * snapshot->atlas_height * 4;
		for (uint32_t r = 0; r < frame->dirty_rect_count; ++r)
		{
			const radiance_dirty_rect_t *rect = &frame->dirty_rects[r];
			const uint8_t *src = new_base + page_offset_bytes[rect->page] + (size_t)rect->layer * layer_bytes +
				((size_t)rect->y * snapshot->atlas_width + rect->x) * 4;
			uint8_t *dest = staging_base + page_offset_bytes[rect->page] + (size_t)rect->layer * layer_bytes +
				((size_t)rect->y * snapshot->atlas_width + rect->x) * 4;
			const size_t row_bytes = (size_t)rect->width * 4;
			for (uint32_t row = 0; row < rect->height; ++row)
				memcpy (dest + (size_t)row * snapshot->atlas_width * 4,
					src + (size_t)row * snapshot->atlas_width * 4, row_bytes);
		}
		frame->atlas_dirty = true;
	}
	else
	{
		/* Full-atlas fallback: first upload, atlas dimensions changed, or too
		 * many regions changed at once to track individually. */
		if (snapshot->atlas_rgba && frame->staging.mapped)
			memcpy (frame->staging.mapped, snapshot->atlas_rgba, (size_t)atlas_bytes);
		frame->atlas_dirty = true;
		frame->dirty_rect_count = 0;
	}
	frame->atlas_revision = snapshot->atlas_revision;
	frame->bindless_count = snapshot->bindless_count;
	for (size_t i = 0; i < frame->bindless_count; ++i)
	{
		frame->bindless_albedo[i] = snapshot->bindless_albedo[i];
		frame->bindless_emission[i] = snapshot->bindless_emission[i];
	}
	VkDescriptorBufferInfo buffers[5];
	for (uint32_t i = 0; i < 5; ++i) buffers[i] = (VkDescriptorBufferInfo){frame->buffers[i].buffer, 0, frame->buffers[i].size};
	VkDescriptorImageInfo images[RC_ATLAS_PAGES];
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
		images[p] = (VkDescriptorImageInfo){inputs->sampler, frame->atlas_view[p], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkWriteDescriptorSet writes[8] = {0};
	uint32_t write_count = 0;
	for (uint32_t i = 0; i < 6; ++i)
	{
		VkWriteDescriptorSet *write = &writes[write_count++];
		write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write->dstSet = frame->descriptor; write->dstBinding = i;
		write->descriptorCount = i == 3 ? RC_ATLAS_PAGES : 1;
		write->descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER :
			(i == 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
		if (i == 3) write->pImageInfo = images;
		else write->pBufferInfo = &buffers[i < 3 ? i : i - 1];
	}
	VkDescriptorImageInfo *bindless_albedo = NULL, *bindless_emission = NULL;
	if (frame->bindless_count)
	{
		bindless_albedo = malloc (frame->bindless_count * sizeof (*bindless_albedo));
		bindless_emission = malloc (frame->bindless_count * sizeof (*bindless_emission));
		if (!bindless_albedo || !bindless_emission) { free (bindless_albedo); free (bindless_emission); return false; }
		for (size_t i = 0; i < frame->bindless_count; ++i)
		{
			bindless_albedo[i] = (VkDescriptorImageInfo){inputs->sampler, frame->bindless_albedo[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			bindless_emission[i] = (VkDescriptorImageInfo){inputs->sampler, frame->bindless_emission[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		}
		for (uint32_t b = 8; b <= 9; ++b)
		{
			VkWriteDescriptorSet *write = &writes[write_count++];
			write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write->dstSet = frame->descriptor; write->dstBinding = b;
			write->descriptorCount = (uint32_t)frame->bindless_count;
			write->descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			write->pImageInfo = b == 8 ? bindless_albedo : bindless_emission;
		}
	}
	vkUpdateDescriptorSets (inputs->device, write_count, writes, 0, NULL);
	free (bindless_albedo); free (bindless_emission);
	frame->valid = true;
	return true;
}

bool RadianceInputs_RecordUpload (radiance_gpu_inputs_t *inputs, uint32_t frame_index, VkCommandBuffer commands)
{
	if (!inputs || frame_index >= inputs->frames || !commands || !inputs->frame[frame_index].valid ||
		inputs->frame[frame_index].atlas_recorded) return false;
	radiance_input_frame_t *frame = &inputs->frame[frame_index];
	VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT};
	vkCmdPipelineBarrier (commands, VK_PIPELINE_STAGE_HOST_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &host, 0, NULL, 0, NULL);
	if (frame->atlas_dirty)
	{
		/* Transition every page (including dummy unused pages) so the whole
		 * descriptor array is in SHADER_READ_ONLY at the end of the copy. */
		VkImageMemoryBarrier transitions[RC_ATLAS_PAGES];
		for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
		{
			const uint32_t page_layers = frame->page_layers[p] ? frame->page_layers[p] : 1u;
			transitions[p] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				.srcAccessMask = frame->atlas_uploaded ? VK_ACCESS_SHADER_READ_BIT : 0,
				.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
				.oldLayout = frame->atlas_uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
				.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = frame->atlas[p],
				.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, page_layers}};
		}
		vkCmdPipelineBarrier (commands, frame->atlas_uploaded ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, RC_ATLAS_PAGES, transitions);
		/* Page offsets in the concatenated staging buffer. */
		uint64_t page_offset_bytes[RC_ATLAS_PAGES];
		{
			uint64_t offset = 0;
			const uint64_t layer_bytes = RadianceInputs_LayerBytes (frame->width, frame->height, frame->compressed);
			for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
			{
				page_offset_bytes[p] = offset;
				offset += layer_bytes * frame->page_layers[p];
			}
		}
		if (frame->dirty_rect_count > 0)
		{
			const size_t layer_bytes = (size_t)frame->width * frame->height * 4;
			for (uint32_t r = 0; r < frame->dirty_rect_count; ++r)
			{
				const radiance_dirty_rect_t *rect = &frame->dirty_rects[r];
				VkBufferImageCopy copy = {
					.bufferOffset = page_offset_bytes[rect->page] + (size_t)rect->layer * layer_bytes +
						((size_t)rect->y * frame->width + rect->x) * 4,
					.bufferRowLength = frame->width, /* staging rows are full page width */
					.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, rect->layer, 1},
					.imageOffset = {(int32_t)rect->x, (int32_t)rect->y, 0},
					.imageExtent = {rect->width, rect->height, 1}
				};
				/* One image per call: a batch may not mix images. */
				vkCmdCopyBufferToImage (commands, frame->staging.buffer, frame->atlas[rect->page],
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			}
		}
		else
		{
			for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
			{
				if (!frame->page_layers[p]) continue;
				VkBufferImageCopy copy = {.bufferOffset = page_offset_bytes[p],
					.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, frame->page_layers[p]},
					.imageExtent = {frame->width, frame->height, 1}};
				vkCmdCopyBufferToImage (commands, frame->staging.buffer, frame->atlas[p],
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			}
		}
		for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
		{
			transitions[p].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			transitions[p].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			transitions[p].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			transitions[p].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}
		vkCmdPipelineBarrier (commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 0, NULL, 0, NULL, RC_ATLAS_PAGES, transitions);
		frame->atlas_recorded = true;
	}
	return frame->atlas_uploaded || frame->atlas_recorded;
}

void RadianceInputs_MarkSubmitted (radiance_gpu_inputs_t *inputs, uint32_t frame)
{
	if (!inputs || frame >= inputs->frames || !inputs->frame[frame].atlas_recorded) return;
	inputs->frame[frame].atlas_uploaded = true;
	inputs->frame[frame].atlas_dirty = false;
	inputs->frame[frame].atlas_recorded = false;
	inputs->frame[frame].dirty_rect_count = 0;
}

void RadianceInputs_DiscardRecorded (radiance_gpu_inputs_t *inputs, uint32_t frame)
{
	if (!inputs || frame >= inputs->frames) return;
	inputs->frame[frame].atlas_recorded = false;
	inputs->frame[frame].dirty_rect_count = 0;
}

VkDescriptorSet RadianceInputs_Descriptor (const radiance_gpu_inputs_t *inputs, uint32_t frame)
{
	return inputs && frame < inputs->frames && inputs->frame[frame].valid ? inputs->frame[frame].descriptor : VK_NULL_HANDLE;
}

uint64_t RadianceInputs_AllocationBytes (const radiance_gpu_inputs_t *inputs)
{
	uint64_t bytes = 0;
	if (!inputs) return 0;
	for (uint32_t i = 0; i < inputs->frames; ++i)
	{
		for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) bytes += inputs->frame[i].atlas_allocation_size[p];
		bytes += inputs->frame[i].staging.allocation_size;
		for (uint32_t j = 0; j < 5; ++j) bytes += inputs->frame[i].buffers[j].allocation_size;
	}
	return bytes;
}
