#include "radiance_split.h"
#include "../Shaders/shaders.h"
#include <math.h>
#include <string.h>

/* Stages; must match the shaders. */
enum { RC_SPLIT_INSERT_PIXELS, RC_SPLIT_COMPACT, RC_SPLIT_LOOKUP_PIXELS, RC_SPLIT_INSERT_PARENTS, RC_SPLIT_LINK_PARENTS, RC_SPLIT_OFFSETS,
	RC_SPLIT_NEIGHBOURS, RC_SPLIT_SELECT_PIXELS };
enum { RC_SPLIT_MERGE, RC_SPLIT_IRRADIANCE, RC_SPLIT_SHADE };
enum { RC_SPLIT_KEYS, RC_SPLIT_SLOT_PROBES, RC_SPLIT_PROBE_DATA, RC_SPLIT_CURSORS, RC_SPLIT_COUNTERS,
	RC_SPLIT_DEPOSITS, RC_SPLIT_MERGED, RC_SPLIT_IRRADIANCE_DATA, RC_SPLIT_PIXELS, RC_SPLIT_VIEW,
	RC_SPLIT_PREVIOUS_KEYS, RC_SPLIT_PREVIOUS_SLOT_PROBES, RC_SPLIT_PREVIOUS_IRRADIANCE, RC_SPLIT_NEIGHBOUR_TABLE,
	RC_SPLIT_PREVIOUS_MERGED, RC_SPLIT_BUFFERS };
/* Push constant flags; must match radiance_split_resources.glsl. */
#define RC_SPLIT_FLAG_SAMPLED_LIGHTS 1u
#define RC_SPLIT_FLAG_BOUNCE 2u
#define RC_SPLIT_VIEW_FLOATS 32

/* Dispatch commands follow the diagnostic counters in the counters buffer.
 * The indices here match the compact stage in radiance_split_build.comp. */
#define RC_SPLIT_COUNTER_WORDS 16u
enum
{
	RC_SPLIT_DISPATCH_PROBES = 0,
	RC_SPLIT_DISPATCH_MERGE = RC_SPLIT_DISPATCH_PROBES + RC_SPLIT_CASCADES,
	RC_SPLIT_DISPATCH_NEIGHBOURS = RC_SPLIT_DISPATCH_MERGE + RC_SPLIT_CASCADES,
	RC_SPLIT_DISPATCH_IRRADIANCE,
	RC_SPLIT_DISPATCH_COUNT
};

#define RC_SPLIT_TIMING_RING 8u

typedef struct
{
	uint32_t stage, cascade, flags, ray_cap;
	float camera_spacing[4], lengths[4];
	uint32_t extent[4];
} rc_split_push_t;
_Static_assert (sizeof (rc_split_push_t) == 64, "split push constants must match GLSL");

static struct
{
	VkDevice device;
	VkDescriptorSetLayout layout;
	VkDescriptorPool pool;
	VkDescriptorSet set;
	VkBuffer buffers[RC_SPLIT_BUFFERS];
	VkDeviceMemory memory[RC_SPLIT_BUFFERS];
	VkDeviceSize sizes[RC_SPLIT_BUFFERS];
	bool failed;
	/* GPU timing: RC_SPLIT_TIMING_RING sets of RC_SPLIT_TIMESTAMPS, read back
	 * without waiting once the ring wraps. */
	VkQueryPool queries;
	uint32_t query_set;
	bool query_written[RC_SPLIT_TIMING_RING];
	double period_ms;
	double sum[RC_SPLIT_TIMESTAMPS - 1];
	uint32_t samples;
	/* The last recorded frame's table parameters; its cascade 0 table and
	 * irradiance were copied into the PREVIOUS buffers. */
	/* Host-visible copies of the counters, one per timing set. */
	VkBuffer readback;
	VkDeviceMemory readback_memory;
	uint32_t *readback_data;
	bool previous_valid;
	/* Deposits are zeroed once; afterwards the merge pass clears each record
	 * it reads, which covers every record the trace pass can touch. */
	bool deposits_zero;
	float previous_camera_spacing[4], previous_lod_cells;
} rc_split;
static float rc_split_timings[RC_SPLIT_TIMESTAMPS - 1];
static uint32_t rc_split_counts[6];

static const rc_split_pipelines_t *rc_split_frame_pipelines;
static rc_split_params_t rc_split_frame_params;
static bool rc_split_recorded;
static uint32_t rc_split_recorded_frame;

void RCSplit_Shutdown (void)
{
	rc_split_recorded = false;
	rc_split_recorded_frame = 0;
	if (!rc_split.device) { memset (&rc_split, 0, sizeof (rc_split)); return; }
	for (unsigned i = 0; i < RC_SPLIT_BUFFERS; ++i)
	{
		if (rc_split.buffers[i]) vkDestroyBuffer (rc_split.device, rc_split.buffers[i], NULL);
		if (rc_split.memory[i]) vkFreeMemory (rc_split.device, rc_split.memory[i], NULL);
	}
	if (rc_split.queries) vkDestroyQueryPool (rc_split.device, rc_split.queries, NULL);
	if (rc_split.readback) vkDestroyBuffer (rc_split.device, rc_split.readback, NULL);
	if (rc_split.readback_memory) vkFreeMemory (rc_split.device, rc_split.readback_memory, NULL);
	if (rc_split.pool) vkDestroyDescriptorPool (rc_split.device, rc_split.pool, NULL);
	if (rc_split.layout) vkDestroyDescriptorSetLayout (rc_split.device, rc_split.layout, NULL);
	memset (&rc_split, 0, sizeof (rc_split));
	rc_split_frame_pipelines = NULL;
}

static bool RCSplit_Buffer (VkPhysicalDevice physical, unsigned index, VkDeviceSize size)
{
	VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
		.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	if (index == RC_SPLIT_COUNTERS)
		info.usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
	if (vkCreateBuffer (rc_split.device, &info, NULL, &rc_split.buffers[index]) != VK_SUCCESS) return false;
	VkMemoryRequirements requirements;
	vkGetBufferMemoryRequirements (rc_split.device, rc_split.buffers[index], &requirements);
	VkPhysicalDeviceMemoryProperties properties;
	vkGetPhysicalDeviceMemoryProperties (physical, &properties);
	uint32_t type = UINT32_MAX;
	for (uint32_t i = 0; i < properties.memoryTypeCount && type == UINT32_MAX; ++i)
		if ((requirements.memoryTypeBits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
			type = i;
	if (type == UINT32_MAX) return false;
	VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = type};
	if (vkAllocateMemory (rc_split.device, &alloc, NULL, &rc_split.memory[index]) != VK_SUCCESS ||
		vkBindBufferMemory (rc_split.device, rc_split.buffers[index], rc_split.memory[index], 0) != VK_SUCCESS) return false;
	rc_split.sizes[index] = size;
	return true;
}

/* Shared probe buffers and their set, created on first use per device. */
static bool RCSplit_Shared (VkPhysicalDevice physical, VkDevice device)
{
	if (rc_split.device == device && rc_split.set) return true;
	if (rc_split.device == device && rc_split.failed) return false;
	if (rc_split.device) RCSplit_Shutdown ();
	rc_split.device = device;
	VkDescriptorSetLayoutBinding bindings[RC_SPLIT_BUFFERS];
	for (uint32_t i = 0; i < RC_SPLIT_BUFFERS; ++i)
		bindings[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
	VkDescriptorSetLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = RC_SPLIT_BUFFERS, .pBindings = bindings};
	VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, RC_SPLIT_BUFFERS};
	VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size};
	const VkDeviceSize sizes[RC_SPLIT_BUFFERS] = {
		[RC_SPLIT_KEYS] = (VkDeviceSize)RC_SPLIT_CASCADES * RC_SPLIT_SLOTS * 4,
		[RC_SPLIT_SLOT_PROBES] = (VkDeviceSize)RC_SPLIT_CASCADES * RC_SPLIT_SLOTS * 4,
		[RC_SPLIT_PROBE_DATA] = (VkDeviceSize)RC_SPLIT_PROBES * 16,
		[RC_SPLIT_CURSORS] = (VkDeviceSize)RC_SPLIT_PROBES * 4,
		[RC_SPLIT_COUNTERS] = RC_SPLIT_COUNTER_WORDS * sizeof (uint32_t) + RC_SPLIT_DISPATCH_COUNT * sizeof (VkDispatchIndirectCommand),
		[RC_SPLIT_DEPOSITS] = (VkDeviceSize)RC_SPLIT_RECORDS * 16,
		[RC_SPLIT_MERGED] = (VkDeviceSize)RC_SPLIT_RECORDS * 4,
		[RC_SPLIT_IRRADIANCE_DATA] = (VkDeviceSize)RC_SPLIT_PROBES0 * RC_SPLIT_IRRADIANCE_TEXELS * 4,
		[RC_SPLIT_PIXELS] = (VkDeviceSize)RC_SPLIT_MAX_PIXELS * 4,
		[RC_SPLIT_VIEW] = RC_SPLIT_VIEW_FLOATS * 4,
		[RC_SPLIT_PREVIOUS_KEYS] = (VkDeviceSize)RC_SPLIT_SLOTS * 4,
		[RC_SPLIT_PREVIOUS_SLOT_PROBES] = (VkDeviceSize)RC_SPLIT_SLOTS * 4,
		[RC_SPLIT_PREVIOUS_IRRADIANCE] = (VkDeviceSize)RC_SPLIT_PROBES0 * RC_SPLIT_IRRADIANCE_TEXELS * 4,
		[RC_SPLIT_NEIGHBOUR_TABLE] = (VkDeviceSize)RC_SPLIT_PROBES0 * 27u * 4,
		/* Cascade 0's records come first in the merged buffer. */
		[RC_SPLIT_PREVIOUS_MERGED] = (VkDeviceSize)RC_SPLIT_PROBES0 * 32u * 4};
	if (vkCreateDescriptorSetLayout (device, &layout, NULL, &rc_split.layout) != VK_SUCCESS ||
		vkCreateDescriptorPool (device, &pool, NULL, &rc_split.pool) != VK_SUCCESS) goto fail;
	VkDescriptorSetAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = rc_split.pool, .descriptorSetCount = 1, .pSetLayouts = &rc_split.layout};
	if (vkAllocateDescriptorSets (device, &alloc, &rc_split.set) != VK_SUCCESS) goto fail;
	VkDescriptorBufferInfo infos[RC_SPLIT_BUFFERS];
	VkWriteDescriptorSet writes[RC_SPLIT_BUFFERS];
	for (unsigned i = 0; i < RC_SPLIT_BUFFERS; ++i)
	{
		if (!RCSplit_Buffer (physical, i, sizes[i])) goto fail;
		infos[i] = (VkDescriptorBufferInfo){rc_split.buffers[i], 0, VK_WHOLE_SIZE};
		writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rc_split.set, .dstBinding = i,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &infos[i]};
	}
	vkUpdateDescriptorSets (device, RC_SPLIT_BUFFERS, writes, 0, NULL);
	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties (physical, &properties);
	VkQueryPoolCreateInfo queries = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
		.queryCount = RC_SPLIT_TIMING_RING * RC_SPLIT_TIMESTAMPS};
	if (properties.limits.timestampComputeAndGraphics && properties.limits.timestampPeriod > 0 &&
		vkCreateQueryPool (device, &queries, NULL, &rc_split.queries) == VK_SUCCESS)
		rc_split.period_ms = properties.limits.timestampPeriod / 1000000.0;
	else rc_split.queries = VK_NULL_HANDLE;
	if (rc_split.queries)
	{
		VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = RC_SPLIT_TIMING_RING * 64,
			.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
		VkMemoryRequirements requirements = {0};
		VkPhysicalDeviceMemoryProperties memory;
		vkGetPhysicalDeviceMemoryProperties (physical, &memory);
		uint32_t type = UINT32_MAX;
		const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		if (vkCreateBuffer (device, &info, NULL, &rc_split.readback) == VK_SUCCESS)
		{
			vkGetBufferMemoryRequirements (device, rc_split.readback, &requirements);
			for (uint32_t i = 0; i < memory.memoryTypeCount && type == UINT32_MAX; ++i)
				if ((requirements.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) type = i;
		}
		VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = type};
		void *mapped = NULL;
		if (type == UINT32_MAX || vkAllocateMemory (device, &alloc, NULL, &rc_split.readback_memory) != VK_SUCCESS ||
			vkBindBufferMemory (device, rc_split.readback, rc_split.readback_memory, 0) != VK_SUCCESS ||
			vkMapMemory (device, rc_split.readback_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
		{
			if (rc_split.readback) vkDestroyBuffer (device, rc_split.readback, NULL);
			if (rc_split.readback_memory) vkFreeMemory (device, rc_split.readback_memory, NULL);
			rc_split.readback = VK_NULL_HANDLE; rc_split.readback_memory = VK_NULL_HANDLE;
		}
		else rc_split.readback_data = mapped;
	}
	return true;
fail:
	RCSplit_Shutdown ();
	rc_split.device = device; rc_split.failed = true;
	return false;
}

void RCSplit_DestroyPipelines (rc_split_pipelines_t *p)
{
	if (!p || !p->device) return;
	if (p->build) vkDestroyPipeline (p->device, p->build, NULL);
	if (p->trace) vkDestroyPipeline (p->device, p->trace, NULL);
	if (p->resolve) vkDestroyPipeline (p->device, p->resolve, NULL);
	if (p->layout) vkDestroyPipelineLayout (p->device, p->layout, NULL);
	if (rc_split_frame_pipelines == p) rc_split_frame_pipelines = NULL;
	memset (p, 0, sizeof (*p));
}

static bool RCSplit_Pipeline (VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
	const unsigned char *code, size_t size, VkPipeline *out)
{
	VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = (const uint32_t *)code};
	VkShaderModule module;
	if (vkCreateShaderModule (device, &module_info, NULL, &module) != VK_SUCCESS) return false;
	VkComputePipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
		.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}};
	VkResult result = vkCreateComputePipelines (device, cache, 1, &info, NULL, out);
	vkDestroyShaderModule (device, module, NULL);
	return result == VK_SUCCESS && *out;
}

bool RCSplit_CreatePipelines (rc_split_pipelines_t *out, VkPhysicalDevice physical, VkDevice device, VkPipelineCache cache,
	VkDescriptorSetLayout direct, VkDescriptorSetLayout radiance, bool hardware)
{
	if (!out || !physical || !device || !direct || !radiance || !RCSplit_Shared (physical, device))
	{
		Con_Warning ("Split pipelines: preconditions failed (out=%d physical=%d device=%d direct=%d radiance=%d)\n",
			out != NULL, physical != VK_NULL_HANDLE, device != VK_NULL_HANDLE, direct != VK_NULL_HANDLE, radiance != VK_NULL_HANDLE);
		return false;
	}
	rc_split_pipelines_t pending = {.device = device, .physical = physical, .hardware = hardware};
	VkDescriptorSetLayout sets[3] = {rc_split.layout, direct, radiance};
	VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (rc_split_push_t)};
	VkPipelineLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 3, .pSetLayouts = sets,
		.pushConstantRangeCount = 1, .pPushConstantRanges = &range};
	if (vkCreatePipelineLayout (device, &layout, NULL, &pending.layout) != VK_SUCCESS ||
		!RCSplit_Pipeline (device, cache, pending.layout, radiance_split_build_comp_spv, radiance_split_build_comp_spv_size, &pending.build) ||
		!RCSplit_Pipeline (device, cache, pending.layout, hardware ? radiance_split_trace_rt_comp_spv : radiance_split_trace_sw_comp_spv,
			hardware ? radiance_split_trace_rt_comp_spv_size : radiance_split_trace_sw_comp_spv_size, &pending.trace) ||
		!RCSplit_Pipeline (device, cache, pending.layout, radiance_split_resolve_comp_spv, radiance_split_resolve_comp_spv_size, &pending.resolve))
	{
		Con_Warning ("Split pipelines: creation failed (build=%d trace=%d resolve=%d hardware=%d)\n",
			pending.build != VK_NULL_HANDLE, pending.trace != VK_NULL_HANDLE, pending.resolve != VK_NULL_HANDLE, hardware);
		RCSplit_DestroyPipelines (&pending);
		return false;
	}
	RCSplit_DestroyPipelines (out);
	*out = pending;
	return true;
}

void RCSplit_ForgetHistory (void)
{
	rc_split.previous_valid = false;
}

void RCSplit_SetParams (const rc_split_params_t *params)
{
	if (params) rc_split_frame_params = *params; else rc_split_frame_params.enabled = false;
}
void RCSplit_SetPipelines (const struct rc_split_pipelines_s *pipelines)
{
	rc_split_frame_pipelines = pipelines && pipelines->layout ? pipelines : NULL;
}

bool RCSplit_Recorded (void) { return rc_split_recorded; }
/* Whether the split pass recorded in this frame or the last two: the engine
 * hands indirect light back to the probe field when it stops. */
bool RCSplit_RecordedRecent (void)
{
	return rc_split_recorded && (uint32_t)(rc_split_frame_params.frame - rc_split_recorded_frame) <= 2u;
}

static void RCSplit_Barrier (VkCommandBuffer command, VkPipelineStageFlags from, VkAccessFlags from_access)
{
	VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = from_access,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
	vkCmdPipelineBarrier (command, from, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
}

/* Per-pixel stages: 64-wide rows, one group row per pixel row. */
static void RCSplit_DispatchPixels (VkCommandBuffer command, const rc_split_pipelines_t *p, rc_split_push_t *push,
	uint32_t stage, uint32_t width, uint32_t height)
{
	push->stage = stage; push->cascade = 0;
	vkCmdPushConstants (command, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*push), push);
	vkCmdDispatch (command, (width + 63u) / 64u, height, 1);
	RCSplit_Barrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
}

/* The lookup, selection, and trace use the same 8x8 tile of ray-stride squares. */
static void RCSplit_DispatchRays (VkCommandBuffer command, const rc_split_pipelines_t *p, rc_split_push_t *push, uint32_t stage)
{
	push->stage = stage; push->cascade = 0;
	vkCmdPushConstants (command, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*push), push);
	const uint32_t stride = push->extent[2];
	vkCmdDispatch (command, (push->extent[0] - 1u) / stride / 8u + 1u, (push->extent[1] - 1u) / stride / 8u + 1u, 1);
	RCSplit_Barrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
}

static void RCSplit_Compact (VkCommandBuffer command, const rc_split_pipelines_t *p, rc_split_push_t *push, uint32_t cascade)
{
	push->stage = RC_SPLIT_COMPACT; push->cascade = cascade;
	vkCmdPushConstants (command, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*push), push);
	vkCmdDispatch (command, RC_SPLIT_SLOTS / 64u, 1, 1);
	const VkMemoryBarrier compacted = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &compacted, 0, NULL, 0, NULL);
}

static void RCSplit_DispatchProbes (VkCommandBuffer command, const rc_split_pipelines_t *p, rc_split_push_t *push,
	uint32_t stage, uint32_t cascade, uint32_t dispatch)
{
	push->stage = stage; push->cascade = cascade;
	vkCmdPushConstants (command, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*push), push);
	const VkDeviceSize offset = RC_SPLIT_COUNTER_WORDS * sizeof (uint32_t) + dispatch * sizeof (VkDispatchIndirectCommand);
	vkCmdDispatchIndirect (command, rc_split.buffers[RC_SPLIT_COUNTERS], offset);
	RCSplit_Barrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
}

/* Gauss-Jordan inverse of a column-major 4x4 matrix. */
static bool RCSplit_Invert (const float in[16], float out[16])
{
	double m[4][8];
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c) { m[r][c] = in[c * 4 + r]; m[r][c + 4] = r == c; }
	for (int c = 0; c < 4; ++c)
	{
		int pivot = c;
		for (int r = c + 1; r < 4; ++r) if (fabs (m[r][c]) > fabs (m[pivot][c])) pivot = r;
		if (fabs (m[pivot][c]) < 1e-12) return false;
		for (int k = 0; k < 8; ++k) { double t = m[c][k]; m[c][k] = m[pivot][k]; m[pivot][k] = t; }
		double scale = 1.0 / m[c][c];
		for (int k = 0; k < 8; ++k) m[c][k] *= scale;
		for (int r = 0; r < 4; ++r)
			if (r != c) { double f = m[r][c]; for (int k = 0; k < 8; ++k) m[r][k] -= f * m[c][k]; }
	}
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c) out[c * 4 + r] = (float)m[r][c + 4];
	return true;
}

/* Collects the oldest timing set, then resets it for this frame. */
static void RCSplit_TimingBegin (VkCommandBuffer command)
{
	if (!rc_split.queries) return;
	uint32_t set = rc_split.query_set, first = set * RC_SPLIT_TIMESTAMPS;
	if (rc_split.query_written[set])
	{
		uint64_t t[RC_SPLIT_TIMESTAMPS];
		if (vkGetQueryPoolResults (rc_split.device, rc_split.queries, first, RC_SPLIT_TIMESTAMPS, sizeof (t), t, sizeof (t[0]),
				VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
		{
			for (unsigned i = 0; i + 1 < RC_SPLIT_TIMESTAMPS; ++i) rc_split.sum[i] += (double)(t[i + 1] - t[i]) * rc_split.period_ms;
			/* The set's counters were copied in the same frame, RC_SPLIT_TIMING_RING
			 * frames ago, which has completed. */
			if (rc_split.readback_data) memcpy (rc_split_counts, rc_split.readback_data + set * 16u, sizeof (rc_split_counts));
			if (++rc_split.samples == 32u)
			{
				for (unsigned i = 0; i + 1 < RC_SPLIT_TIMESTAMPS; ++i) { rc_split_timings[i] = (float)(rc_split.sum[i] / 32.0); rc_split.sum[i] = 0.0; }
				rc_split.samples = 0;
			}
		}
	}
	vkCmdResetQueryPool (command, rc_split.queries, first, RC_SPLIT_TIMESTAMPS);
	rc_split.query_written[set] = true;
}
static void RCSplit_Timestamp (VkCommandBuffer command, uint32_t index)
{
	if (rc_split.queries)
		vkCmdWriteTimestamp (command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, rc_split.queries, rc_split.query_set * RC_SPLIT_TIMESTAMPS + index);
}
void RCSplit_Timings (float out[RC_SPLIT_TIMESTAMPS - 1])
{
	memcpy (out, rc_split_timings, sizeof (rc_split_timings));
}
void RCSplit_Counts (uint32_t out[6])
{
	memcpy (out, rc_split_counts, sizeof (rc_split_counts));
}

bool RCSplit_Record (VkCommandBuffer command, VkDescriptorSet direct_set, VkDescriptorSet radiance_set, uint32_t width, uint32_t height,
	const float inverse_view_projection[16], const int32_t viewport[4], float divisor)
{
	rc_split_recorded = false;
	const rc_split_pipelines_t *p = rc_split_frame_pipelines;
	const rc_split_params_t *q = &rc_split_frame_params;
	float view[RC_SPLIT_VIEW_FLOATS] = {0};
	if (!inverse_view_projection || !viewport || !RCSplit_Invert (inverse_view_projection, view)) return false;
	for (int i = 0; i < 4; ++i) view[16 + i] = (float)viewport[i];
	view[20] = divisor;
	if (rc_split.previous_valid)
	{
		memcpy (&view[24], rc_split.previous_camera_spacing, sizeof (rc_split.previous_camera_spacing));
		view[28] = rc_split.previous_lod_cells;
		view[29] = isfinite (q->history) ? fminf (fmaxf (q->history, 0.0f), 0.98f) : 0.0f;
	}
	const bool shared = p && (rc_split.device == p->device && rc_split.set);
	if (!p || !q->enabled || !command || !direct_set || !radiance_set || !width || !height || (uint64_t)width * height > RC_SPLIT_MAX_PIXELS ||
		!(q->spacing > 0) || !(q->t0 > 0) || !(q->length_scale > 1) || !(q->lod_cells >= 1) || !shared)
	{
		static bool told;
		if (!told && q->enabled)
		{
			told = true;
			Con_Warning ("Split record skipped: pipelines=%d command=%d direct=%d radiance=%d size=%ux%u spacing=%g t0=%g scale=%g lod=%g shared=%d\n",
				p != NULL, command != VK_NULL_HANDLE, direct_set != VK_NULL_HANDLE, radiance_set != VK_NULL_HANDLE,
				width, height, q->spacing, q->t0, q->length_scale, q->lod_cells, shared);
		}
		return false;
	}
	/* Each receiver pixel inserts at most one cascade 0 key. */
	const uint32_t pixels = width * height;
	const uint32_t probe_bound = pixels < RC_SPLIT_PROBES0 ? pixels : RC_SPLIT_PROBES0;
	/* Previous frames' split passes and this frame's direct pass come first. */
	VkMemoryBarrier entry = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &entry, 0, NULL, 0, NULL);
	RCSplit_TimingBegin (command);
	RCSplit_Timestamp (command, 0);
	static const unsigned cleared[] = {RC_SPLIT_KEYS, RC_SPLIT_CURSORS, RC_SPLIT_COUNTERS, RC_SPLIT_DEPOSITS};
	for (unsigned i = 0; i < sizeof (cleared) / sizeof (cleared[0]); ++i)
		if (cleared[i] != RC_SPLIT_DEPOSITS || !rc_split.deposits_zero)
			vkCmdFillBuffer (command, rc_split.buffers[cleared[i]], 0, VK_WHOLE_SIZE, 0);
	rc_split.deposits_zero = true;
	vkCmdUpdateBuffer (command, rc_split.buffers[RC_SPLIT_VIEW], 0, sizeof (view), view);
	/* An empty cascade's dispatch stays zero from the clear. */
	const VkMemoryBarrier initialized = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
		0, 1, &initialized, 0, NULL, 0, NULL);
	rc_split_push_t push = {.camera_spacing = {q->camera[0], q->camera[1], q->camera[2], q->spacing},
		.lengths = {q->t0, q->length_scale, q->lod_cells, q->ray_offset}, .extent = {width, height, q->stride ? q->stride : 1u, q->frame},
		.ray_cap = q->ray_cap, .flags = (q->sampled_lights ? RC_SPLIT_FLAG_SAMPLED_LIGHTS : 0u) | (q->bounce ? RC_SPLIT_FLAG_BOUNCE : 0u)};
	VkDescriptorSet sets[3] = {rc_split.set, direct_set, radiance_set};
	/* Probes and ray ranges (paper Algorithms 1 and 3). */
	vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, p->build);
	vkCmdBindDescriptorSets (command, VK_PIPELINE_BIND_POINT_COMPUTE, p->layout, 0, 3, sets, 0, NULL);
	RCSplit_DispatchPixels (command, p, &push, RC_SPLIT_INSERT_PIXELS, width, height);
	RCSplit_Compact (command, p, &push, 0);
	RCSplit_DispatchRays (command, p, &push, RC_SPLIT_LOOKUP_PIXELS);
	RCSplit_DispatchRays (command, p, &push, RC_SPLIT_SELECT_PIXELS);
	RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_NEIGHBOURS, 0, RC_SPLIT_DISPATCH_NEIGHBOURS);
	for (uint32_t cascade = 1; cascade < RC_SPLIT_CASCADES; ++cascade)
	{
		RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_INSERT_PARENTS, cascade, RC_SPLIT_DISPATCH_PROBES + cascade - 1);
		RCSplit_Compact (command, p, &push, cascade);
		RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_LINK_PARENTS, cascade, RC_SPLIT_DISPATCH_PROBES + cascade - 1);
	}
	for (uint32_t cascade = RC_SPLIT_CASCADES; cascade-- > 0;)
		RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_OFFSETS, cascade, RC_SPLIT_DISPATCH_PROBES + cascade);
	RCSplit_Timestamp (command, 1);
	/* Rays from receivers, split across cascades. */
	vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, p->trace);
	RCSplit_DispatchRays (command, p, &push, 0);
	RCSplit_Timestamp (command, 2);
	/* Merge top-down, convolve cascade 0, shade receivers. */
	vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, p->resolve);
	for (uint32_t cascade = RC_SPLIT_CASCADES; cascade-- > 0;)
		RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_MERGE, cascade, RC_SPLIT_DISPATCH_MERGE + cascade);
	RCSplit_Timestamp (command, 3);
	RCSplit_DispatchProbes (command, p, &push, RC_SPLIT_IRRADIANCE, 0, RC_SPLIT_DISPATCH_IRRADIANCE);
	RCSplit_Timestamp (command, 4);
	RCSplit_DispatchPixels (command, p, &push, RC_SPLIT_SHADE, width, height);
	RCSplit_Timestamp (command, 5);
	/* Keep this frame's cascade 0 table and irradiance for the next frame's
	 * bounces, and its merged radiance for the next frame's history
	 * (RC_SplitHistory). The copied tables can only name indices below the
	 * bound, even if the next frame uses a larger render size. */
	VkMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, NULL, 0, NULL);
	const struct { unsigned source, destination; VkDeviceSize size; } copies[] = {
		{RC_SPLIT_KEYS, RC_SPLIT_PREVIOUS_KEYS, rc_split.sizes[RC_SPLIT_PREVIOUS_KEYS]},
		{RC_SPLIT_SLOT_PROBES, RC_SPLIT_PREVIOUS_SLOT_PROBES, rc_split.sizes[RC_SPLIT_PREVIOUS_SLOT_PROBES]},
		{RC_SPLIT_IRRADIANCE_DATA, RC_SPLIT_PREVIOUS_IRRADIANCE, (VkDeviceSize)probe_bound * RC_SPLIT_IRRADIANCE_TEXELS * sizeof (uint32_t)},
		{RC_SPLIT_MERGED, RC_SPLIT_PREVIOUS_MERGED, (VkDeviceSize)probe_bound * 32u * sizeof (uint32_t)},
	};
	for (unsigned i = 0; i < sizeof (copies) / sizeof (copies[0]); ++i)
	{
		const VkBufferCopy region = {0, 0, copies[i].size};
		vkCmdCopyBuffer (command, rc_split.buffers[copies[i].source], rc_split.buffers[copies[i].destination], 1, &region);
	}
	if (rc_split.readback_data)
	{
		VkBufferCopy region = {0, (VkDeviceSize)rc_split.query_set * 64, 64};
		vkCmdCopyBuffer (command, rc_split.buffers[RC_SPLIT_COUNTERS], rc_split.readback, 1, &region);
	}
	VkMemoryBarrier after_copy = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 1, &after_copy, 0, NULL, 0, NULL);
	rc_split.previous_valid = true;
	memcpy (rc_split.previous_camera_spacing, push.camera_spacing, sizeof (push.camera_spacing));
	rc_split.previous_lod_cells = q->lod_cells;
	rc_split.query_set = (rc_split.query_set + 1u) % RC_SPLIT_TIMING_RING;
	rc_split_recorded = true;
	rc_split_recorded_frame = q->frame;
	return true;
}
