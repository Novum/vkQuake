/* What the tests that go through a volume on a Vulkan device share: a
 * device, buffers the host can read, and textures of three dimensions. */
#ifndef QUIVER_VOLUME_GPU_TEST_H
#define QUIVER_VOLUME_GPU_TEST_H
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OK(x) assert ((x) == VK_SUCCESS)

static VkDevice			dev;
static VkPhysicalDevice phys;
static VkQueue			queue;
static VkCommandPool	pool;
static VkSampler		sampler; /* between texels, and round again at the edges */

static uint32_t memory_of (uint32_t bits, VkFlags wanted)
{
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties (phys, &mp);
	for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
		if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
	assert (!"no memory of the kind wanted");
	return 0;
}

static VkBuffer buffer_of (VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceMemory *memory)
{
	VkBuffer buffer;
	OK (vkCreateBuffer (dev, &(VkBufferCreateInfo){.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE},
		NULL, &buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements (dev, buffer, &req);
	OK (vkAllocateMemory (
		dev,
		&(VkMemoryAllocateInfo){.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
			.memoryTypeIndex = memory_of (req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)},
		NULL, memory));
	OK (vkBindBufferMemory (dev, buffer, *memory, 0));
	return buffer;
}

static void run (VkCommandBuffer cmd)
{
	OK (vkEndCommandBuffer (cmd));
	OK (vkQueueSubmit (queue, 1, &(VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd}, VK_NULL_HANDLE));
	OK (vkQueueWaitIdle (queue));
	vkFreeCommandBuffers (dev, pool, 1, &cmd);
}

static VkCommandBuffer begin (void)
{
	VkCommandBuffer cmd;
	OK (vkAllocateCommandBuffers (
		dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1},
		&cmd));
	OK (vkBeginCommandBuffer (cmd, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
	return cmd;
}

/* A texture of three dimensions with these bytes in it. */
__attribute__ ((unused)) static VkImageView texture_of (int x, int y, int z, VkFormat format, const uint8_t *bytes, size_t size)
{
	VkImage image;
	OK (vkCreateImage (
		dev,
		&(VkImageCreateInfo){.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D, .format = format, .extent = {(uint32_t)x, (uint32_t)y, (uint32_t)z},
			.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
			.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT},
		NULL, &image));
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements (dev, image, &req);
	VkDeviceMemory memory;
	OK (vkAllocateMemory (
		dev, &(VkMemoryAllocateInfo){.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = memory_of (req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)},
		NULL, &memory));
	OK (vkBindImageMemory (dev, image, memory, 0));
	VkDeviceMemory staging_memory;
	VkBuffer	   staging = buffer_of (size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging_memory);
	void		  *mapped;
	OK (vkMapMemory (dev, staging_memory, 0, size, 0, &mapped));
	memcpy (mapped, bytes, size);
	vkUnmapMemory (dev, staging_memory);
	VkCommandBuffer		 cmd = begin ();
	VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	vkCmdCopyBufferToImage (
		cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
		&(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {(uint32_t)x, (uint32_t)y, (uint32_t)z}});
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	run (cmd);
	VkImageView view;
	OK (vkCreateImageView (
		dev,
		&(VkImageViewCreateInfo){.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = format,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
		NULL, &view));
	return view;
}

/* A device to work on, and a sampler. */
static void setup (void)
{
	VkInstance ins;
	OK (vkCreateInstance (
		&(VkInstanceCreateInfo){.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
			.pApplicationInfo = &(VkApplicationInfo){.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1}},
		NULL, &ins));
	uint32_t count = 0;
	OK (vkEnumeratePhysicalDevices (ins, &count, NULL));
	assert (count > 0);
	VkPhysicalDevice *devices = calloc (count, sizeof (*devices));
	OK (vkEnumeratePhysicalDevices (ins, &count, devices));
	phys = devices[0];
	free (devices);
	uint32_t nq = 0;
	vkGetPhysicalDeviceQueueFamilyProperties (phys, &nq, NULL);
	VkQueueFamilyProperties *q = calloc (nq, sizeof (*q));
	vkGetPhysicalDeviceQueueFamilyProperties (phys, &nq, q);
	uint32_t qi = 0;
	while (qi < nq && !(q[qi].queueFlags & VK_QUEUE_COMPUTE_BIT))
		qi++;
	assert (qi < nq);
	free (q);
	float pri = 1;
	OK (vkCreateDevice (
		phys,
		&(VkDeviceCreateInfo){.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
			.pQueueCreateInfos = &(VkDeviceQueueCreateInfo){.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qi, .queueCount = 1, .pQueuePriorities = &pri}},
		NULL, &dev));
	vkGetDeviceQueue (dev, qi, 0, &queue);
	OK (vkCreateCommandPool (dev, &(VkCommandPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qi}, NULL, &pool));

	OK (vkCreateSampler (
		dev,
		&(VkSamplerCreateInfo){.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
			.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT, .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT, .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT},
		NULL, &sampler));

}

/* A picture of half floats, four to a point, with so many sizes of itself; a view of some of them; and its being made ready for use. */
__attribute__ ((unused)) static VkImage image_of (int width, int height, int levels, VkImageUsageFlags usage)
{
	VkImage image;
	OK (vkCreateImage (
		dev,
		&(VkImageCreateInfo){.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
			.extent = {(uint32_t)width, (uint32_t)height, 1}, .mipLevels = (uint32_t)levels, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
			.tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage},
		NULL, &image));
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements (dev, image, &req);
	VkDeviceMemory memory;
	OK (vkAllocateMemory (
		dev, &(VkMemoryAllocateInfo){.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = memory_of (req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)},
		NULL, &memory));
	OK (vkBindImageMemory (dev, image, memory, 0));
	return image;
}

__attribute__ ((unused)) static VkImageView view_of (VkImage image, int first, int count)
{
	VkImageView view;
	OK (vkCreateImageView (
		dev,
		&(VkImageViewCreateInfo){.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)first, (uint32_t)count, 0, 1}},
		NULL, &view));
	return view;
}

__attribute__ ((unused)) static void layout_to (VkCommandBuffer cmd, VkImage image, int levels, VkImageLayout from, VkImageLayout to)
{
	vkCmdPipelineBarrier (
		cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1,
		&(VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)levels, 0, 1}});
}

/* Half floats, for a picture. */
__attribute__ ((unused)) static uint16_t half_of (float value)
{
	union
	{
		float	 f;
		uint32_t u;
	} bits = {value};
	const uint32_t sign = (bits.u >> 16) & 0x8000u;
	const int	   exponent = (int)((bits.u >> 23) & 0xff) - 127 + 15;
	const uint32_t mantissa = bits.u & 0x7fffffu;
	if (exponent <= 0) return (uint16_t)sign;
	if (exponent >= 31) return (uint16_t)(sign | 0x7c00u);
	return (uint16_t)(sign | ((uint32_t)exponent << 10) | (mantissa >> 13));
}

/* A compiled shader read from a file. */
__attribute__ ((unused)) static VkShaderModule shader_of (const char *path)
{
	FILE *f = fopen (path, "rb");
	assert (f);
	fseek (f, 0, SEEK_END);
	const long n = ftell (f);
	rewind (f);
	unsigned *spv = malloc ((size_t)n);
	assert (fread (spv, 1, (size_t)n, f) == (size_t)n);
	fclose (f);
	VkShaderModule module;
	OK (vkCreateShaderModule (dev, &(VkShaderModuleCreateInfo){.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)n, .pCode = spv}, NULL, &module));
	free (spv);
	return module;
}

/* A picture of floats, four to a point, written as a screen would show it. */
__attribute__ ((unused)) static void write_picture (const char *directory, const char *name, const float (*points)[4], int wide, int high)
{
	char path[1024];
	snprintf (path, sizeof (path), "%s/%s.ppm", directory, name);
	FILE *out = fopen (path, "wb");
	assert (out);
	fprintf (out, "P6\n%d %d\n255\n", wide, high);
	for (int i = 0; i < wide * high; ++i)
		for (int k = 0; k < 3; ++k)
			fputc ((int)(powf (points[i][k] > 1 ? 1 : points[i][k] < 0 ? 0 : points[i][k], 1 / 2.2f) * 255 + 0.5f), out);
	fclose (out);
}
#endif
