/* Per-frame Vulkan snapshots for the radiance lighting descriptor set (set 2).
 * The caller must wait for a frame slot's GPU fence before replacing it and
 * must synchronize GPU/device work before destroying the whole object. */
#ifndef QUIVER_RADIANCE_GPU_INPUTS_H
#define QUIVER_RADIANCE_GPU_INPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#include "radiance_lights.h"

#define RADIANCE_INPUT_MAX_FRAMES 2u
/* Upper bound on per-frame dirty atlas regions. If more regions change than
 * this, the update falls back to a full-atlas upload. */
#define RADIANCE_MAX_DIRTY_RECTS 64u

typedef struct
{
	uint32_t page, layer, x, y, width, height;
} radiance_dirty_rect_t;

typedef struct
{
	const radiance_light_t *lights;
	size_t light_count;
	const radiance_material_t *materials;
	size_t material_count;
	radiance_lighting_parameters_t parameters;
	const uint32_t *grid_offsets, *grid_indices;
	size_t grid_offset_count, grid_index_count;
	/* Nonzero uniquely identifies immutable grid arrays for the lifetime of
	 * the input object; zero requires copying them on every update. */
	uint64_t grid_revision;
	/* Actual sRGB RGBA texels, tightly packed as array layers. The caller
	 * produces these from the map/model textures and fullbright masks. */
	const uint8_t *atlas_rgba;
	uint32_t atlas_width, atlas_height, atlas_layers;
	/* Layers used in each atlas page. Unused pages are 0 and receive a 1x1
	 * dummy image so the descriptor array stays fully bound. */
	uint32_t atlas_page_layers[RC_ATLAS_PAGES];
	/* True when atlas_rgba holds BC3 blocks (4x4) rather than RGBA8 texels. */
	bool atlas_compressed;
	/* Bindless material textures: one image view per material id, already
	 * streamed by the texture manager. NULL entries sample a dummy. */
	const VkImageView *bindless_albedo, *bindless_emission;
	size_t bindless_count;
	/* Nonzero identifies immutable texels for this input object's lifetime;
	 * callers increment it whenever pixels change. Zero requests bytewise
	 * comparison for callers that cannot guarantee this contract. */
	uint64_t atlas_revision;
} radiance_input_snapshot_t;

typedef struct
{
	VkBuffer buffer;
	VkDeviceMemory memory;
	VkDeviceSize size, allocation_size;
	void *mapped;
} radiance_input_buffer_t;

typedef struct
{
	VkDescriptorSet descriptor;
	radiance_input_buffer_t buffers[5]; /* lights, params, materials, offsets, indices */
	radiance_input_buffer_t staging;
	VkImage atlas[RC_ATLAS_PAGES];
	VkDeviceMemory atlas_memory[RC_ATLAS_PAGES];
	VkDeviceSize atlas_allocation_size[RC_ATLAS_PAGES];
	VkImageView atlas_view[RC_ATLAS_PAGES];
	uint32_t page_layers[RC_ATLAS_PAGES];
	uint32_t width, height, layers;
	bool compressed;
	VkImageView bindless_albedo[RC_BINDLESS_MATERIALS];
	VkImageView bindless_emission[RC_BINDLESS_MATERIALS];
	size_t bindless_count;
	uint64_t atlas_revision; /* identity of texels currently in staging */
	uint64_t grid_revision; /* identity of the coherent per-slot grid buffers */
	size_t grid_offset_count, grid_index_count;
	bool valid, atlas_uploaded, atlas_dirty, atlas_recorded;
	/* Regions of the staging buffer / atlas image that changed since the last
	 * upload. Recorded by RadianceInputs_Update and consumed by
	 * RadianceInputs_RecordUpload. Zero count means a full-atlas upload. */
	radiance_dirty_rect_t dirty_rects[RADIANCE_MAX_DIRTY_RECTS];
	uint32_t dirty_rect_count;
} radiance_input_frame_t;

typedef struct
{
	VkPhysicalDevice physical_device;
	VkDevice device;
	VkPhysicalDeviceMemoryProperties memory_properties;
	VkPhysicalDeviceLimits limits;
	VkDescriptorSetLayout layout;
	VkDescriptorPool pool;
	VkSampler sampler;
	uint32_t frames;
	/* Bindless material path: descriptor indexing is available and the two
	 * sampler arrays are part of the set layout. Dummies stand in for
	 * materials whose texture is not resident. */
	bool bindless;
	VkImage dummy_image[2];
	VkDeviceMemory dummy_memory[2];
	VkImageView dummy_view[2];
	radiance_input_frame_t frame[RADIANCE_INPUT_MAX_FRAMES];
} radiance_gpu_inputs_t;

bool RadianceInputs_Create (radiance_gpu_inputs_t *inputs, VkPhysicalDevice physical_device, VkDevice device,
	const VkPhysicalDeviceMemoryProperties *memory_properties, const VkPhysicalDeviceLimits *limits, uint32_t frames);
void RadianceInputs_Destroy (radiance_gpu_inputs_t *inputs);

/* Material and light-grid buffers are copied into coherent per-frame memory.
 * Atlas pixels are refreshed when their revision, bytes or dimensions change. Failure
 * invalidates this slot and allows the caller to use the classic renderer. */
bool RadianceInputs_Update (radiance_gpu_inputs_t *inputs, uint32_t frame, const radiance_input_snapshot_t *snapshot);
/* Record on the graphics/compute queue before the first shader read. After a
 * successful queue submission call MarkSubmitted; if the command buffer is
 * discarded or submission fails call DiscardRecorded. The slot cannot be
 * updated or recorded again until one of these resolves a pending upload. */
bool RadianceInputs_RecordUpload (radiance_gpu_inputs_t *inputs, uint32_t frame, VkCommandBuffer commands);
void RadianceInputs_MarkSubmitted (radiance_gpu_inputs_t *inputs, uint32_t frame);
void RadianceInputs_DiscardRecorded (radiance_gpu_inputs_t *inputs, uint32_t frame);
VkDescriptorSet RadianceInputs_Descriptor (const radiance_gpu_inputs_t *inputs, uint32_t frame);
/* Host-visible + device-local allocations owned by this object. */
uint64_t RadianceInputs_AllocationBytes (const radiance_gpu_inputs_t *inputs);

#endif
