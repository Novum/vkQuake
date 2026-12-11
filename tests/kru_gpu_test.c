/* Deterministic fixtures for the production upscaling shaders. */
#include <vulkan/vulkan.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The shared fixture setup needs two extra device features for these shaders. */
static VkResult create_atomic_device (VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
	const VkAllocationCallbacks *allocator, VkDevice *device)
{
	const char *extension = VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME;
	uint32_t count = 0;
	VkResult result = vkEnumerateDeviceExtensionProperties (physical, NULL, &count, NULL);
	if (result != VK_SUCCESS)
		return result;
	VkExtensionProperties *extensions = calloc (count, sizeof (*extensions));
	if (count && !extensions)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	result = vkEnumerateDeviceExtensionProperties (physical, NULL, &count, extensions);
	bool available = false;
	for (uint32_t i = 0; result == VK_SUCCESS && i < count; ++i)
		available |= strcmp (extensions[i].extensionName, extension) == 0;
	free (extensions);
	if (result != VK_SUCCESS)
		return result;
	VkPhysicalDeviceShaderAtomicInt64Features atomic = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES};
	VkPhysicalDeviceFeatures2 features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &atomic};
	if (available)
		vkGetPhysicalDeviceFeatures2 (physical, &features);
	if (!available || !features.features.shaderInt64 || !atomic.shaderBufferInt64Atomics ||
		!features.features.shaderStorageImageExtendedFormats)
	{
		puts ("SKIP: Vulkan device lacks KRU storage image or buffer int64 atomic support");
		exit (77);
	}
	const VkPhysicalDeviceFeatures enabled = {.shaderInt64 = VK_TRUE, .shaderStorageImageExtendedFormats = VK_TRUE};
	atomic.shaderSharedInt64Atomics = VK_FALSE;
	VkDeviceCreateInfo request = *info;
	request.pNext = &atomic;
	request.pEnabledFeatures = &enabled;
	request.enabledExtensionCount = 1;
	request.ppEnabledExtensionNames = &extension;
	return vkCreateDevice (physical, &request, allocator, device);
}

#define vkCreateDevice create_atomic_device
#include "volume_gpu_test.h"
#undef vkCreateDevice

typedef struct
{
	VkImage image;
	VkImageView view;
	VkDeviceMemory memory;
	VkExtent3D extent;
} test_image_t;

static const VkImageSubresourceRange one_color_level = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

static test_image_t make_image (uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage)
{
	test_image_t image = {.extent = {width, height, 1}};
	const VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = image.extent,
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	OK (vkCreateImage (dev, &info, NULL, &image.image));
	VkMemoryRequirements requirements;
	vkGetImageMemoryRequirements (dev, image.image, &requirements);
	const VkMemoryAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = requirements.size,
		.memoryTypeIndex = memory_of (requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
	OK (vkAllocateMemory (dev, &allocation, NULL, &image.memory));
	OK (vkBindImageMemory (dev, image.image, image.memory, 0));
	const VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = image.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
		.subresourceRange = one_color_level};
	OK (vkCreateImageView (dev, &view, NULL, &image.view));
	VkCommandBuffer command = begin ();
	const VkImageMemoryBarrier ready = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
		.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image.image, .subresourceRange = one_color_level};
	vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, NULL, 0, NULL, 1, &ready);
	run (command);
	return image;
}

static void sync_commands (VkCommandBuffer command, VkPipelineStageFlags src_stage,
	VkPipelineStageFlags dst_stage, VkAccessFlags src_access, VkAccessFlags dst_access)
{
	const VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = src_access, .dstAccessMask = dst_access};
	vkCmdPipelineBarrier (command, src_stage, dst_stage, 0, 1, &barrier, 0, NULL, 0, NULL);
}

static void upload_image (const test_image_t *image, const void *data, size_t size)
{
	VkDeviceMemory memory;
	VkBuffer staging = buffer_of (size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &memory);
	void *mapped;
	OK (vkMapMemory (dev, memory, 0, size, 0, &mapped));
	memcpy (mapped, data, size);
	vkUnmapMemory (dev, memory);
	VkCommandBuffer command = begin ();
	const VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		.imageExtent = image->extent};
	sync_commands (command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
	vkCmdCopyBufferToImage (command, staging, image->image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
	sync_commands (command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
	run (command);
	vkDestroyBuffer (dev, staging, NULL);
	vkFreeMemory (dev, memory, NULL);
}

static void read_image (const test_image_t *image, void *data, size_t size)
{
	VkDeviceMemory memory;
	VkBuffer staging = buffer_of (size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &memory);
	VkCommandBuffer command = begin ();
	const VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		.imageExtent = image->extent};
	sync_commands (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
	vkCmdCopyImageToBuffer (command, image->image, VK_IMAGE_LAYOUT_GENERAL, staging, 1, &copy);
	sync_commands (command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
	run (command);
	void *mapped;
	OK (vkMapMemory (dev, memory, 0, size, 0, &mapped));
	memcpy (data, mapped, size);
	vkUnmapMemory (dev, memory);
	vkDestroyBuffer (dev, staging, NULL);
	vkFreeMemory (dev, memory, NULL);
}

static void free_image (test_image_t *image)
{
	vkDestroyImageView (dev, image->view, NULL);
	vkDestroyImage (dev, image->image, NULL);
	vkFreeMemory (dev, image->memory, NULL);
}

static VkSampler sampler_clamp (VkFilter filter)
{
	const VkSamplerCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = filter, .minFilter = filter, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkSampler result;
	OK (vkCreateSampler (dev, &info, NULL, &result));
	return result;
}

static VkPipeline test_pipeline (VkPipelineLayout layout, const char *path)
{
	VkShaderModule module = shader_of (path);
	const VkComputePipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
		.layout = layout};
	VkPipeline pipeline;
	OK (vkCreateComputePipelines (dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
	vkDestroyShaderModule (dev, module, NULL);
	return pipeline;
}

static float read_half (uint16_t bits)
{
	const int exponent = (bits >> 10) & 31, mantissa = bits & 1023;
	const float value = exponent == 31 ? (mantissa ? NAN : INFINITY) :
		exponent ? ldexpf ((float)(mantissa + 1024), exponent - 25) : ldexpf ((float)mantissa, -24);
	return (bits & 0x8000) ? -value : value;
}

typedef struct
{
	int32_t render_size[2], output_size[2];
	float jitter[2];
	uint32_t use_history, flags;
	float depth_params[2], unused[2];
} kru_push_t;
_Static_assert (sizeof (kru_push_t) == 48, "KRU push constants");

enum
{
	INPUT_COLOR, INPUT_DEPTH, INPUT_MOTION, OLD_COLOR, OLD_STATS, OLD_GEOMETRY,
	WINNERS, NEXT_COLOR, NEXT_STATS, NEXT_GEOMETRY, BINDINGS
};
enum { WIDTH = 8, HEIGHT = 6, OUT_WIDTH = 16, OUT_HEIGHT = 12 };
enum { KRU_LINEAR_COLOR = 1, KRU_LINEAR_DEPTH = 2 };

typedef struct
{
	test_image_t image[BINDINGS];
	VkDescriptorSetLayout set_layout;
	VkDescriptorPool descriptors;
	VkDescriptorSet set;
	VkPipelineLayout layout;
	VkPipeline splat, resolve;
	VkSampler nearest, linear;
	VkBuffer winners;
	VkDeviceMemory winners_memory;
	VkDeviceSize winners_size;
	kru_push_t parameters;
} fixture_t;

static void write_descriptors (const fixture_t *f)
{
	VkDescriptorImageInfo images[BINDINGS] = {0};
	VkWriteDescriptorSet writes[BINDINGS];
	const VkDescriptorBufferInfo winners = {f->winners, 0, f->winners_size};
	for (uint32_t i = 0; i < BINDINGS; ++i)
	{
		writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			.dstSet = f->set, .dstBinding = i, .descriptorCount = 1};
		if (i == WINNERS)
		{
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[i].pBufferInfo = &winners;
		}
		else
		{
			const VkSampler filter = i == INPUT_COLOR || i == OLD_COLOR || i == OLD_STATS ? f->linear : f->nearest;
			images[i] = (VkDescriptorImageInfo){i < WINNERS ? filter : VK_NULL_HANDLE,
				f->image[i].view, VK_IMAGE_LAYOUT_GENERAL};
			writes[i].descriptorType = i < WINNERS ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[i].pImageInfo = &images[i];
		}
	}
	vkUpdateDescriptorSets (dev, BINDINGS, writes, 0, NULL);
}

static fixture_t make_fixture (int output_width, int output_height, const char *splat, const char *resolve)
{
	fixture_t f = {.parameters = {
		.render_size = {WIDTH, HEIGHT}, .output_size = {output_width, output_height},
		.flags = KRU_LINEAR_COLOR | KRU_LINEAR_DEPTH, .depth_params = {4, 65536}}};
	const VkFormat formats[BINDINGS] = {
		[INPUT_COLOR] = VK_FORMAT_R32G32B32A32_SFLOAT, [INPUT_DEPTH] = VK_FORMAT_R32_SFLOAT,
		[INPUT_MOTION] = VK_FORMAT_R32G32_SFLOAT, [OLD_COLOR] = VK_FORMAT_R16G16B16A16_SFLOAT,
		[OLD_STATS] = VK_FORMAT_R16G16B16A16_SFLOAT, [OLD_GEOMETRY] = VK_FORMAT_R32G32B32A32_SFLOAT,
		[NEXT_COLOR] = VK_FORMAT_R16G16B16A16_SFLOAT, [NEXT_STATS] = VK_FORMAT_R16G16B16A16_SFLOAT,
		[NEXT_GEOMETRY] = VK_FORMAT_R32G32B32A32_SFLOAT};
	VkDescriptorSetLayoutBinding bindings[BINDINGS];
	for (uint32_t i = 0; i < BINDINGS; ++i)
	{
		const VkDescriptorType type = i < WINNERS ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER :
			i == WINNERS ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		bindings[i] = (VkDescriptorSetLayoutBinding){i, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
		if (i == WINNERS)
			continue;
		VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		if (i >= OLD_COLOR)
			usage |= VK_IMAGE_USAGE_STORAGE_BIT;
		f.image[i] = make_image (i < OLD_COLOR ? WIDTH : output_width, i < OLD_COLOR ? HEIGHT : output_height, formats[i], usage);
	}
	f.winners_size = (VkDeviceSize)output_width * output_height * sizeof (uint64_t);
	f.winners = buffer_of (f.winners_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &f.winners_memory);
	f.nearest = sampler_clamp (VK_FILTER_NEAREST);
	f.linear = sampler_clamp (VK_FILTER_LINEAR);
	const VkDescriptorSetLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = BINDINGS, .pBindings = bindings};
	OK (vkCreateDescriptorSetLayout (dev, &layout, NULL, &f.set_layout));
	const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6},
		{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3}};
	const VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1, .poolSizeCount = 3, .pPoolSizes = sizes};
	OK (vkCreateDescriptorPool (dev, &pool_info, NULL, &f.descriptors));
	const VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = f.descriptors, .descriptorSetCount = 1, .pSetLayouts = &f.set_layout};
	OK (vkAllocateDescriptorSets (dev, &set_info, &f.set));
	const VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (kru_push_t)};
	const VkPipelineLayoutCreateInfo pipeline_layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1, .pSetLayouts = &f.set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
	OK (vkCreatePipelineLayout (dev, &pipeline_layout, NULL, &f.layout));
	f.splat = test_pipeline (f.layout, splat);
	f.resolve = test_pipeline (f.layout, resolve);
	write_descriptors (&f);
	return f;
}

static void free_fixture (fixture_t *f)
{
	vkDestroyPipeline (dev, f->splat, NULL);
	vkDestroyPipeline (dev, f->resolve, NULL);
	vkDestroyPipelineLayout (dev, f->layout, NULL);
	vkDestroyDescriptorPool (dev, f->descriptors, NULL);
	vkDestroyDescriptorSetLayout (dev, f->set_layout, NULL);
	vkDestroySampler (dev, f->linear, NULL);
	vkDestroySampler (dev, f->nearest, NULL);
	vkDestroyBuffer (dev, f->winners, NULL);
	vkFreeMemory (dev, f->winners_memory, NULL);
	for (uint32_t i = 0; i < BINDINGS; ++i)
		if (i != WINNERS)
			free_image (&f->image[i]);
}

static void run_frame (const fixture_t *f, bool resolve)
{
	VkCommandBuffer command = begin ();
	vkCmdFillBuffer (command, f->winners, 0, f->winners_size, UINT32_MAX);
	sync_commands (command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
	vkCmdBindDescriptorSets (command, VK_PIPELINE_BIND_POINT_COMPUTE, f->layout, 0, 1, &f->set, 0, NULL);
	vkCmdPushConstants (command, f->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (f->parameters), &f->parameters);
	const uint32_t gx = (uint32_t)(f->parameters.output_size[0] + 7) / 8;
	const uint32_t gy = (uint32_t)(f->parameters.output_size[1] + 7) / 8;
	if (f->parameters.use_history)
	{
		vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, f->splat);
		vkCmdDispatch (command, gx, gy, 1);
		sync_commands (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
	}
	if (resolve)
	{
		vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, f->resolve);
		vkCmdDispatch (command, gx, gy, 1);
	}
	sync_commands (command, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
		VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT);
	run (command);
}

static void advance_history (fixture_t *f)
{
	for (uint32_t i = 0; i < 3; ++i)
	{
		const test_image_t previous = f->image[OLD_COLOR + i];
		f->image[OLD_COLOR + i] = f->image[NEXT_COLOR + i];
		f->image[NEXT_COLOR + i] = previous;
	}
	f->parameters.use_history = 1;
	write_descriptors (f);
}

typedef struct
{
	float color[WIDTH * HEIGHT][4], depth[WIDTH * HEIGHT], motion[WIDTH * HEIGHT][2];
} frame_t;
typedef struct
{
	uint16_t color[OUT_WIDTH * OUT_HEIGHT][4], stats[OUT_WIDTH * OUT_HEIGHT][4];
	float geometry[OUT_WIDTH * OUT_HEIGHT][4];
} history_t;

static void upload_frame (const fixture_t *f, const frame_t *scene)
{
	upload_image (&f->image[INPUT_COLOR], scene->color, sizeof (scene->color));
	upload_image (&f->image[INPUT_DEPTH], scene->depth, sizeof (scene->depth));
	upload_image (&f->image[INPUT_MOTION], scene->motion, sizeof (scene->motion));
}

static void upload_history (const fixture_t *f, const history_t *history)
{
	const size_t count = (size_t)f->parameters.output_size[0] * f->parameters.output_size[1];
	upload_image (&f->image[OLD_COLOR], history->color, count * sizeof (history->color[0]));
	upload_image (&f->image[OLD_STATS], history->stats, count * sizeof (history->stats[0]));
	upload_image (&f->image[OLD_GEOMETRY], history->geometry, count * sizeof (history->geometry[0]));
}

static void read_history (const fixture_t *f, history_t *history)
{
	const size_t count = (size_t)f->parameters.output_size[0] * f->parameters.output_size[1];
	read_image (&f->image[NEXT_COLOR], history->color, count * sizeof (history->color[0]));
	read_image (&f->image[NEXT_STATS], history->stats, count * sizeof (history->stats[0]));
	read_image (&f->image[NEXT_GEOMETRY], history->geometry, count * sizeof (history->geometry[0]));
}

static frame_t constant_frame (float red, float green, float blue, float depth)
{
	frame_t frame = {0};
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		frame.color[at][0] = red;
		frame.color[at][1] = green;
		frame.color[at][2] = blue;
		frame.color[at][3] = 1;
		frame.depth[at] = depth;
	}
	return frame;
}

static void check_close (float actual, double expected, double tolerance, const char *label)
{
	if (!isfinite (actual) || fabs (actual - expected) > tolerance)
	{
		fprintf (stderr, "%s: got %.8g, expected %.8g within %.4g\n", label, actual, expected, tolerance);
		exit (1);
	}
}

static void check_color (const history_t *history, int index, const double expected[3], double limit, const char *test)
{
	for (int channel = 0; channel < 3; ++channel)
		check_close (read_half (history->color[index][channel]), expected[channel], limit, test);
}

static void check_identity (fixture_t *f)
{
	history_t history = {0};
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		history.color[at][0] = half_of (7.0f);
		history.stats[at][0] = half_of (7.0f);
		history.geometry[at][0] = 1;
		history.geometry[at][3] = 1;
	}
	upload_history (f, &history);
	const frame_t color = constant_frame (0.25f, 0.5f, 1.25f, 16.0f);
	upload_frame (f, &color);
	run_frame (f, true);
	read_history (f, &history);
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		check_color (&history, at, (const double[]){0.25, 0.5, 1.25}, 0.001, "linear identity after history reset");
		check_close (history.geometry[at][0], 16, 0.001, "reset linear depth");
		check_close (history.geometry[at][3], 1, 0.001, "reset persistence");
	}
	frame_t encoded = color;
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
		encoded.depth[at] = 0.25f; /* near=4 / reversed Z */
	f->parameters.flags = 0;
	upload_frame (f, &encoded);
	run_frame (f, true);
	read_history (f, &history);
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		check_color (&history, at, (const double[]){pow (0.25, 2.2), pow (0.5, 2.2), pow (1.25, 2.2)}, 0.001,
			"gamma decoding after history reset");
		check_close (history.geometry[at][0], 16, 0.001, "reversed Z decoding");
	}
	puts ("PASS: identity, explicit history reset, gamma decode and reversed Z");
}

static void check_motion (fixture_t *f)
{
	frame_t frame = constant_frame (0.25f, 0.5f, 0.75f, 16);
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		frame.motion[at][0] = 1.25f;
		frame.motion[at][1] = -0.75f;
	}
	/* Adjacent output pixels over this foreground point inherit its motion. */
	frame.depth[2 * WIDTH + 3] = 8;
	frame.motion[2 * WIDTH + 3][0] = -0.375f;
	frame.motion[2 * WIDTH + 3][1] = 0.5f;
	upload_frame (f, &frame);
	f->parameters.use_history = 0;
	run_frame (f, true);
	history_t history;
	read_history (f, &history);
	const float *back = history.geometry[1 * OUT_WIDTH + 1];
	check_close (back[0], 16, 0.001, "background depth");
	check_close (back[1], -2.5, 0.001, "output X motion, reversed for forward splat");
	check_close (back[2], 1.5, 0.001, "output Y motion, reversed for forward splat");
	const float *near = history.geometry[4 * OUT_WIDTH + 8]; /* Render (4,2), one texel to the right of front. */
	check_close (near[0], 8, 0.001, "nearest-depth motion dilation");
	check_close (near[1], 0.75, 0.001, "dilated foreground X motion");
	check_close (near[2], -1.0, 0.001, "dilated foreground Y motion");
	puts ("PASS: motion sign, render-to-output units and nearest-depth dilation");
}

static uint64_t winner_key (float depth, uint32_t source)
{
	uint32_t bits;
	memcpy (&bits, &depth, sizeof (bits));
	return (uint64_t)bits << 32 | source;
}

static void set_geometry (history_t *h, int x, int y, float depth, float motion_x, float motion_y, float persistence)
{
	float *geometry = h->geometry[y * OUT_WIDTH + x];
	geometry[0] = depth;
	geometry[1] = motion_x;
	geometry[2] = motion_y;
	geometry[3] = persistence;
}

static void check_splat (fixture_t *f)
{
	history_t old = {0};
	/* Three arrive at (4,2); two share the near depth, so lowest index wins. */
	set_geometry (&old, 1, 2, 8, 3, 0, 1);
	set_geometry (&old, 6, 2, 4, -2, 0, 1);
	set_geometry (&old, 3, 1, 4, 1, 1, 1);
	set_geometry (&old, 4, 2, 1, 0, 0, 0.125f); /* expired */
	set_geometry (&old, 9, 4, 2, -101, 0, 1); /* off-screen */
	set_geometry (&old, 5, 6, NAN, 0, 0, 1);
	set_geometry (&old, 7, 5, 3, 0.74f, -0.75f, 1); /* floor (8.24, 4.75) */
	upload_history (f, &old);
	f->parameters.use_history = 1;
	run_frame (f, false);
	const uint64_t *data;
	OK (vkMapMemory (dev, f->winners_memory, 0, f->winners_size, 0, (void **)&data));
	for (uint32_t i = 0; i < OUT_WIDTH * OUT_HEIGHT; ++i)
	{
		uint64_t expected = UINT64_MAX;
		if (i == 2 * OUT_WIDTH + 4)
			expected = winner_key (4, OUT_WIDTH + 3);
		else if (i == 4 * OUT_WIDTH + 8)
			expected = winner_key (3, 5 * OUT_WIDTH + 7);
		assert (data[i] == expected);
	}
	vkUnmapMemory (dev, f->winners_memory);
	puts ("PASS: splat collisions choose nearest, then first index; reject expired/off-screen/invalid");
}

static void check_disocclusion (fixture_t *f)
{
	const frame_t current = constant_frame (0.25f, 0.5f, 0.75f, 32);
	history_t old = {0}, next;
	for (int at = 0; at < OUT_WIDTH * OUT_HEIGHT; ++at)
	{
		old.color[at][0] = half_of (1.5f);
		old.color[at][1] = half_of (0.25f);
		old.color[at][2] = half_of (0.125f);
		old.stats[at][0] = half_of (4);
		old.stats[at][3] = half_of (0.5f);
		old.geometry[at][0] = 4;
		old.geometry[at][1] = OUT_WIDTH;
		old.geometry[at][3] = 1;
	}
	/* Old foreground warped off screen. Its nearer depth must reject the backward sample. */
	upload_history (f, &old);
	upload_frame (f, &current);
	f->parameters.use_history = 1;
	run_frame (f, true);
	read_history (f, &next);
	for (int at = 0; at < OUT_WIDTH * OUT_HEIGHT; ++at)
	{
		check_color (&next, at, (const double[]){0.25, 0.5, 0.75}, 0.001, "revealed surface rejects foreground history");
		check_close (next.geometry[at][0], 32, 0.001, "revealed surface depth");
		check_close (next.geometry[at][3], 1, 0.001, "revealed surface starts fresh");
	}
	const int source_x = 2, source_y = 2, target_x = 4;
	set_geometry (&old, source_x, source_y, 8, target_x - source_x, 0, 1);
	upload_history (f, &old);
	run_frame (f, true);
	read_history (f, &next);
	const float *preserved = next.geometry[source_y * OUT_WIDTH + target_x];
	check_close (preserved[0], 8, 0.001, "surviving nearer splat depth");
	check_close (preserved[1], target_x - source_x, 0.001, "surviving splat keeps forward motion");
	check_close (preserved[3], 0.6, 0.001, "surviving splat decays persistence");
	puts ("PASS: disocclusion rejects departing history and decays a surviving foreground splat");
}

static int clamp_pixel (int coordinate, int length)
{
	if (coordinate < 0)
		return 0;
	return coordinate < length ? coordinate : length - 1;
}

static double fetch_color (const frame_t *frame, int x, int y, int channel)
{
	return frame->color[clamp_pixel (y, HEIGHT) * WIDTH + clamp_pixel (x, WIDTH)][channel];
}

/* Spatial KRU reference for a fresh history. Use explicit scalar bilinear corner weights
 * and a 3x3 Gaussian in output-pixel units, independent of GLSL sampler optimizations. */
static void reference_reset (const frame_t *frame, int x, int y, const kru_push_t *parameters, double expected[3])
{
	const double out_x = x + 0.5, out_y = y + 0.5;
	const double sx = (double)parameters->output_size[0] / WIDTH, sy = (double)parameters->output_size[1] / HEIGHT;
	const float *jitter = parameters->jitter;
	const double render_x = out_x / sx + jitter[0], render_y = out_y / sy + jitter[1];
	const int center_x = clamp_pixel ((int)floor (render_x), WIDTH);
	const int center_y = clamp_pixel ((int)floor (render_y), HEIGHT);
	const int left = (int)floor (render_x - 0.5), top = (int)floor (render_y - 0.5);
	const double u = render_x - 0.5 - left, v = render_y - 0.5 - top;
	double total = 0.1;
	for (int c = 0; c < 3; ++c)
		expected[c] = 0.1 * ((1 - u) * (1 - v) * fetch_color (frame, left, top, c) +
			u * (1 - v) * fetch_color (frame, left + 1, top, c) +
			(1 - u) * v * fetch_color (frame, left, top + 1, c) +
			u * v * fetch_color (frame, left + 1, top + 1, c));
	for (int delta_y = -1; delta_y <= 1; ++delta_y)
		for (int delta_x = -1; delta_x <= 1; ++delta_x)
		{
			const int source_x = clamp_pixel (center_x + delta_x, WIDTH);
			const int source_y = clamp_pixel (center_y + delta_y, HEIGHT);
			const double dx = sx * (source_x + 0.5 - jitter[0]) - out_x;
			const double dy = sy * (source_y + 0.5 - jitter[1]) - out_y;
			const double weight = exp (-(dx * dx + dy * dy) / (2 * 0.4 * 0.4));
			total += weight;
			for (int c = 0; c < 3; ++c)
				expected[c] += weight * fetch_color (frame, source_x, source_y, c);
		}
	for (int c = 0; c < 3; ++c)
		expected[c] /= total;
}

static double analytic_color (double x, double y)
{
	return 0.5 + 0.25 * sin (x * 1.2 + y * 0.7);
}

static void check_jitter (fixture_t *f)
{
	static const float phases[4][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {-0.25f, 0.25f}, {0.25f, 0.25f}};
	frame_t scene = constant_frame (0, 0, 0, 32);
	history_t next;
	double spatial_error = 0, temporal_error = 0;
	for (int frame = 0; frame < 20; ++frame)
	{
		const float *jitter = phases[frame % 4];
		memcpy (f->parameters.jitter, jitter, sizeof (f->parameters.jitter));
		for (int y = 0; y < HEIGHT; ++y)
			for (int x = 0; x < WIDTH; ++x)
			{
				const float sample = (float)analytic_color (x + 0.5 - jitter[0], y + 0.5 - jitter[1]);
				for (int c = 0; c < 3; ++c)
					scene.color[y * WIDTH + x][c] = sample;
			}
		upload_frame (f, &scene);
		f->parameters.use_history = frame > 0;
		run_frame (f, true);
		read_history (f, &next);
		for (int y = 0; y < OUT_HEIGHT; ++y)
			for (int x = 0; x < OUT_WIDTH; ++x)
			{
				const int at = y * OUT_WIDTH + x;
				double expected[3];
				reference_reset (&scene, x, y, &f->parameters, expected);
				if (!frame)
					check_color (&next, at, expected, 0.0015, "jitter phase and spatial reconstruction against CPU reference");
				if (frame >= 16 && x >= 3 && x < OUT_WIDTH - 3 && y >= 3 && y < OUT_HEIGHT - 3)
				{
					const double exact = analytic_color ((x + 0.5) / 2, (y + 0.5) / 2);
					spatial_error += fabs (expected[0] - exact);
					const float observed = read_half (next.color[at][0]);
					assert (isfinite (observed));
					temporal_error += fabs (observed - exact);
				}
			}
		advance_history (f);
	}
	printf ("Jitter: spatial L1 %.6g, accumulated L1 %.6g\n", spatial_error, temporal_error);
	assert (temporal_error < spatial_error);
	puts ("PASS: jitter sign, scalar spatial reference and temporal convergence");
}



static void check_fractional (fixture_t *f)
{
	f->parameters.jitter[0] = -0.32f;
	f->parameters.jitter[1] = 0.47f;
	frame_t scene = constant_frame (0, 0, 0, 32);
	for (int y = 0; y < HEIGHT; ++y)
		for (int x = 0; x < WIDTH; ++x)
		{
			const float value = (float)analytic_color (x + 0.5 - f->parameters.jitter[0], y + 0.5 - f->parameters.jitter[1]);
			scene.color[y * WIDTH + x][0] = value;
			scene.color[y * WIDTH + x][1] = value * value;
			scene.color[y * WIDTH + x][2] = 1 - value;
		}
	upload_frame (f, &scene);
	run_frame (f, true);
	history_t next;
	read_history (f, &next);
	const int width = f->parameters.output_size[0], height = f->parameters.output_size[1];
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			double expected[3];
			reference_reset (&scene, x, y, &f->parameters, expected);
			check_color (&next, y * width + x, expected, 0.0015, "fractional upscale against scalar reference");
		}
	puts ("PASS: fractional scale, edge reconstruction and partial workgroups");
}

typedef struct
{
	float current_to_previous[16], jitter[2];
	int32_t render_size[2], viewport[4];
	uint32_t previous_valid;
} motion_push_t;
_Static_assert (sizeof (motion_push_t) == 100, "KRU camera motion push constants");

typedef struct
{
	motion_push_t camera;
	uint32_t object_count, first_dynamic_token;
} object_motion_push_t;
_Static_assert (sizeof (object_motion_push_t) == 108, "KRU object motion push constants");


static void check_clamped_tile (const char *splat, const char *resolve)
{
	enum { TEST_WIDTH = WIDTH * 18, TEST_HEIGHT = HEIGHT * 2 };
	fixture_t f = make_fixture (TEST_WIDTH, TEST_HEIGHT, splat, resolve);
	f.parameters.jitter[0] = -0.5f;
	frame_t scene = constant_frame (0.25f, 0.5f, 0.75f, 32);
	for (int y = 0; y < HEIGHT; ++y)
		scene.depth[y * WIDTH + 1] = 4;

	upload_frame (&f, &scene);
	run_frame (&f, true);
	float geometry[TEST_WIDTH * TEST_HEIGHT][4];
	read_image (&f.image[NEXT_GEOMETRY], geometry, sizeof (geometry));

	/* Every lane in the leftmost tile maps past the edge. The clamped
	 * center still uses column 1 for nearest-depth dilation. */
	for (int x = 0; x < 8; ++x)
		check_close (geometry[2 * TEST_WIDTH + x][0], 4, 0.0, "clamped workgroup halo");
	free_fixture (&f);
	puts ("PASS: a tile beyond the render edge keeps the clamped center's halo");
}

typedef struct
{
	float current_to_previous[16];
	uint32_t key[4];
} object_motion_t;
_Static_assert (sizeof (object_motion_t) == 80, "KRU object motion storage record");

static void run_motion (VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet set,
	const object_motion_push_t *parameters, const test_image_t *motion, uint16_t coordinates[WIDTH * HEIGHT][2])
{
	VkCommandBuffer command = begin ();
	vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
	vkCmdBindDescriptorSets (command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
	vkCmdPushConstants (command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (*parameters), parameters);
	vkCmdDispatch (command, (WIDTH + 7) / 8, (HEIGHT + 7) / 8, 1);
	run (command);
	read_image (motion, coordinates, WIDTH * HEIGHT * sizeof (coordinates[0]));
}

static void check_camera_motion (const char *path, const char *objects_path)
{
	test_image_t depth = make_image (WIDTH, HEIGHT, VK_FORMAT_R32_SFLOAT,
		VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	test_image_t motion = make_image (WIDTH, HEIGHT, VK_FORMAT_R16G16_SFLOAT,
		VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	test_image_t receiver_id = make_image (WIDTH, HEIGHT, VK_FORMAT_R32G32_UINT,
		VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	test_image_t receiver_depth = make_image (WIDTH, HEIGHT, VK_FORMAT_R32_SFLOAT,
		VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	object_motion_t objects[3] = {0};
	VkDeviceMemory objects_memory;
	const VkBuffer objects_buffer = buffer_of (sizeof (objects), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &objects_memory);
	float reversed_z[WIDTH * HEIGHT];
	for (int i = 0; i < WIDTH * HEIGHT; ++i)
		reversed_z[i] = 0.5f;
	reversed_z[3 * WIDTH + 4] = 0; /* sky: translation cannot move a direction */
	upload_image (&depth, reversed_z, sizeof (reversed_z));

	const VkDescriptorSetLayoutBinding bindings[] = {
		{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
		{2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
		{3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
		{4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
	const VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = 5, .pBindings = bindings};
	VkDescriptorSetLayout set_layout;
	OK (vkCreateDescriptorSetLayout (dev, &layout_info, NULL, &set_layout));
	const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3},
		{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
	const VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1, .poolSizeCount = 3, .pPoolSizes = sizes};
	VkDescriptorPool descriptor_pool;
	OK (vkCreateDescriptorPool (dev, &pool_info, NULL, &descriptor_pool));
	const VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = descriptor_pool, .descriptorSetCount = 1, .pSetLayouts = &set_layout};
	VkDescriptorSet set;
	OK (vkAllocateDescriptorSets (dev, &allocate, &set));
	VkSampler nearest = sampler_clamp (VK_FILTER_NEAREST);
	const VkDescriptorImageInfo descriptors[] = {{nearest, depth.view, VK_IMAGE_LAYOUT_GENERAL},
		{VK_NULL_HANDLE, motion.view, VK_IMAGE_LAYOUT_GENERAL}, {nearest, receiver_id.view, VK_IMAGE_LAYOUT_GENERAL},
		{nearest, receiver_depth.view, VK_IMAGE_LAYOUT_GENERAL}};
	const VkDescriptorBufferInfo object_info = {objects_buffer, 0, sizeof (objects)};
	const VkWriteDescriptorSet writes[] = {
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &descriptors[0]},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &descriptors[1]},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 2,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &descriptors[2]},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 3,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &descriptors[3]},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 4,
			.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &object_info}};
	vkUpdateDescriptorSets (dev, 5, writes, 0, NULL);

	const VkPushConstantRange push_range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (object_motion_push_t)};
	const VkPipelineLayoutCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1, .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push_range};
	VkPipelineLayout layout;
	OK (vkCreatePipelineLayout (dev, &pipeline_info, NULL, &layout));
	VkPipeline pipeline = test_pipeline (layout, path);
	VkPipeline object_pipeline = test_pipeline (layout, objects_path);
	object_motion_push_t parameters = {
		.camera = {.jitter = {0.25f, -0.125f}, .render_size = {WIDTH, HEIGHT},
			.viewport = {1, 1, WIDTH - 2, HEIGHT - 2}, .previous_valid = 1},
		.object_count = 3, .first_dynamic_token = 128};
	motion_push_t *camera = &parameters.camera;
	for (int i = 0; i < 4; ++i)
		camera->current_to_previous[i * 5] = 1.0f;
	/* The current clip position includes jitter. Undo it, then translate
	 * by (3,-2) viewport pixels per unit of reversed depth. */
	camera->current_to_previous[12] = -2.0f * camera->jitter[0] / camera->viewport[2];
	camera->current_to_previous[13] = -2.0f * camera->jitter[1] / camera->viewport[3];
	camera->current_to_previous[8] = 6.0f / camera->viewport[2];
	camera->current_to_previous[9] = -4.0f / camera->viewport[3];
	uint16_t coordinates[WIDTH * HEIGHT][2];
	run_motion (pipeline, layout, set, &parameters, &motion, coordinates);
	for (int y = 0; y < HEIGHT; ++y)
		for (int x = 0; x < WIDTH; ++x)
		{
			const bool viewport = x >= 1 && y >= 1 && x < WIDTH - 1 && y < HEIGHT - 1;
			const int at = y * WIDTH + x;
			const float factor = reversed_z[at];
			check_close (read_half (coordinates[at][0]), viewport ? 3 * factor : 65504, 0.001, "camera motion X");
			check_close (read_half (coordinates[at][1]), viewport ? -2 * factor : 65504, 0.001, "camera motion Y");
		}
	puts ("PASS: camera matrix viewport offset, jitter cancellation, depth translation and sky");

	uint32_t ids[WIDTH * HEIGHT][2];
	float captured_depth[WIDTH * HEIGHT];
	memcpy (captured_depth, reversed_z, sizeof (captured_depth));
	for (int at = 0; at < WIDTH * HEIGHT; ++at)
	{
		ids[at][0] = 1;
		ids[at][1] = 2;
	}
	const int rigid = 2 * WIDTH + 2, wrong_depth = 2 * WIDTH + 3, unsupported = 2 * WIDTH + 4, missing = 2 * WIDTH + 5;
	ids[rigid][0] = ids[wrong_depth][0] = 135;
	captured_depth[wrong_depth] = 0.25f; /* a nearer surface has replaced this receiver */
	ids[unsupported][0] = 141;
	ids[missing][0] = 0;
	ids[3 * WIDTH + 4][0] = 0; /* the sky needs no receiver token */
	objects[0].key[0] = 129;
	objects[1].key[0] = 135;
	objects[2].key[0] = 150;
	memcpy (objects[1].current_to_previous, camera->current_to_previous, sizeof (camera->current_to_previous));
	void *mapped;
	OK (vkMapMemory (dev, objects_memory, 0, sizeof (objects), 0, &mapped));
	memcpy (mapped, objects, sizeof (objects));
	vkUnmapMemory (dev, objects_memory);
	upload_image (&receiver_id, ids, sizeof (ids));
	upload_image (&receiver_depth, captured_depth, sizeof (captured_depth));
	camera->previous_valid = 2;
	run_motion (object_pipeline, layout, set, &parameters, &motion, coordinates);
	for (int y = 0; y < HEIGHT; ++y)
		for (int x = 0; x < WIDTH; ++x)
		{
			const int at = y * WIDTH + x;
			const bool inside = x >= 1 && y >= 1 && x < WIDTH - 1 && y < HEIGHT - 1;
			const bool reject = !inside || at == wrong_depth || at == unsupported || at == missing;
			const double expected_x = reject ? 65504 : at == rigid ? 1.5 : 0.0;
			const double expected_y = reject ? 65504 : at == rigid ? -1.0 : 0.0;
			check_close (read_half (coordinates[at][0]), expected_x, 0.001, "guarded object and stationary motion X");
			check_close (read_half (coordinates[at][1]), expected_y, 0.001, "guarded object and stationary motion Y");
		}
	puts ("PASS: rigid token motion, nearer unmatched depth, unsupported and missing tokens, stationary world");

	vkDestroyPipeline (dev, object_pipeline, NULL);
	vkDestroyPipeline (dev, pipeline, NULL);
	vkDestroyPipelineLayout (dev, layout, NULL);
	vkDestroyDescriptorPool (dev, descriptor_pool, NULL);
	vkDestroyDescriptorSetLayout (dev, set_layout, NULL);
	vkDestroySampler (dev, nearest, NULL);
	vkDestroyBuffer (dev, objects_buffer, NULL);
	vkFreeMemory (dev, objects_memory, NULL);
	free_image (&receiver_depth);
	free_image (&receiver_id);
	free_image (&motion);
	free_image (&depth);
}

int main (int argc, char **argv)
{
	assert (argc == 5 || (argc == 6 && strcmp (argv[5], "--gated") == 0));
	if (argc == 6 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	setup ();
	check_camera_motion (argv[3], argv[4]);
	fixture_t one_to_one = make_fixture (WIDTH, HEIGHT, argv[1], argv[2]);
	check_identity (&one_to_one);
	free_fixture (&one_to_one);
	fixture_t upscale = make_fixture (OUT_WIDTH, OUT_HEIGHT, argv[1], argv[2]);
	check_motion (&upscale);
	check_splat (&upscale);
	check_disocclusion (&upscale);
	check_jitter (&upscale);
	free_fixture (&upscale);
	fixture_t fractional = make_fixture (13, 9, argv[1], argv[2]);
	check_fractional (&fractional);
	free_fixture (&fractional);
	check_clamped_tile (argv[1], argv[2]);
	vkDestroySampler (dev, sampler, NULL);
	vkDestroyCommandPool (dev, pool, NULL);
	vkDestroyDevice (dev, NULL);
	return 0;
}
