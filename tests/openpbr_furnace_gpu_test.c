/* White-furnace check of Shaders/openpbr.glsl on a Vulkan device. */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OK(x) assert ((x) == VK_SUCCESS)
/* lobes, then what crosses the surface, then light past the terminator, then
 * the painted model: PIC_W by PIC_H pixels */
enum { CASES = 17, VIEWS = 3, PIC_W = 128, PIC_H = 96, BYTES = (3 * CASES * VIEWS + PIC_W * PIC_H) * 16 };
static void check (bool condition, const char *what, int material, int view, bool *passed)
{
	if (condition) return;
	printf ("FAIL: material %d view %d: %s\n", material, view, what);
	*passed = false;
}
int main (int argc, char **argv)
{
	assert (argc == 2 || (argc == 3 && strcmp (argv[2], "--gated") == 0));
	if (argc == 3 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	FILE *f = fopen (argv[1], "rb");
	assert (f);
	fseek (f, 0, SEEK_END);
	long n = ftell (f);
	rewind (f);
	unsigned *spv = malloc (n);
	assert (fread (spv, 1, n, f) == (size_t)n);
	fclose (f);
	VkInstance ins;
	OK (vkCreateInstance (&(VkInstanceCreateInfo){.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &(VkApplicationInfo){.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1}}, NULL, &ins));
	uint32_t count = 0;
	OK (vkEnumeratePhysicalDevices (ins, &count, NULL));
	assert (count > 0);
	VkPhysicalDevice *devices = calloc (count, sizeof (*devices));
	OK (vkEnumeratePhysicalDevices (ins, &count, devices));
	VkPhysicalDevice phys = devices[0];
	free (devices);
	uint32_t nq = 0;
	vkGetPhysicalDeviceQueueFamilyProperties (phys, &nq, NULL);
	VkQueueFamilyProperties *q = calloc (nq, sizeof (*q));
	vkGetPhysicalDeviceQueueFamilyProperties (phys, &nq, q);
	uint32_t qi = 0;
	while (qi < nq && !(q[qi].queueFlags & VK_QUEUE_COMPUTE_BIT)) qi++;
	assert (qi < nq);
	free (q);
	float pri = 1;
	VkDevice dev;
	OK (vkCreateDevice (phys, &(VkDeviceCreateInfo){.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
		.pQueueCreateInfos = &(VkDeviceQueueCreateInfo){.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qi,
			.queueCount = 1, .pQueuePriorities = &pri}}, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue (dev, qi, 0, &queue);
	VkBuffer buf;
	OK (vkCreateBuffer (dev, &(VkBufferCreateInfo){.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = BYTES,
		.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE}, NULL, &buf));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements (dev, buf, &req);
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties (phys, &mp);
	const VkFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t mi = 0;
	while (mi < mp.memoryTypeCount && (!(req.memoryTypeBits & (1u << mi)) || (mp.memoryTypes[mi].propertyFlags & host) != host)) mi++;
	assert (mi < mp.memoryTypeCount);
	VkDeviceMemory mem;
	OK (vkAllocateMemory (dev, &(VkMemoryAllocateInfo){.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mi}, NULL, &mem));
	OK (vkBindBufferMemory (dev, buf, mem, 0));
	VkDescriptorSetLayout layout;
	OK (vkCreateDescriptorSetLayout (dev, &(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
		.pBindings = &(VkDescriptorSetLayoutBinding){.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}}, NULL, &layout));
	VkDescriptorPool pool;
	OK (vkCreateDescriptorPool (dev, &(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
		.pPoolSizes = &(VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}, NULL, &pool));
	VkDescriptorSet set;
	OK (vkAllocateDescriptorSets (dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
		.descriptorSetCount = 1, .pSetLayouts = &layout}, &set));
	vkUpdateDescriptorSets (dev, 1, &(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
		.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &(VkDescriptorBufferInfo){buf, 0, BYTES}}, 0, NULL);
	VkShaderModule mod;
	OK (vkCreateShaderModule (dev, &(VkShaderModuleCreateInfo){.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = spv}, NULL, &mod));
	free (spv);
	VkPipelineLayout pl;
	OK (vkCreatePipelineLayout (dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &layout}, NULL, &pl));
	VkPipeline pipe;
	OK (vkCreateComputePipelines (dev, VK_NULL_HANDLE, 1, &(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod, .pName = "main"},
		.layout = pl}, NULL, &pipe));
	VkCommandPool cp;
	OK (vkCreateCommandPool (dev, &(VkCommandPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qi}, NULL, &cp));
	VkCommandBuffer cmd;
	OK (vkAllocateCommandBuffers (dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1}, &cmd));
	OK (vkBeginCommandBuffer (cmd, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
	vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
	vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
	vkCmdDispatch (cmd, 1, 1, 1);
	vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
		&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT},
		0, NULL, 0, NULL);
	OK (vkEndCommandBuffer (cmd));
	OK (vkQueueSubmit (queue, 1, &(VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd}, VK_NULL_HANDLE));
	OK (vkQueueWaitIdle (queue));
	float (*v)[4];
	OK (vkMapMemory (dev, mem, 0, BYTES, 0, (void **)&v));
	static const char *const names[CASES] = {"lambert", "plastic", "metal", "rough diffuse", "coated plastic", "fuzz", "dielectric specular",
		"thin-film metal", "anisotropic specular", "all layers", "half transmissive", "transmissive", "transmissive metal", "sheet, all across", "sheet, all back",
		"subsurface skin", "subsurface white"};
	bool passed = true;
	puts ("material              cos  diffuse specular    total | ambient diffuse specular");
	for (int c = 0; c < CASES; ++c)
		for (int view = 0; view < VIEWS; ++view)
		{
			const float *r = v[c * VIEWS + view];
			const float diffuse = r[0], specular = r[1], total = diffuse + specular, ambient = r[2] + r[3];
			printf ("%-20s %4.2f  %7.4f  %7.4f  %7.4f |         %7.4f  %7.4f\n", names[c], view == 0 ? 1.0 : view == 1 ? 0.6 : 0.25, diffuse, specular, total, r[2], r[3]);
			check (isfinite (total) && isfinite (ambient) && diffuse >= 0 && specular >= 0, "finite and non-negative", c, view, &passed);
			/* No material may reflect more than it receives. */
			check (total <= 1.03f, "conserves energy", c, view, &passed);
			/* White materials lose nothing: the layers hand all light down or back. */
			/* Without a specular lobe only rounding is left of it. */
			if (c == 0) check (fabsf (total - 1) < 0.005f && specular < 1e-9f, "Lambert albedo is one", c, view, &passed);
			if (c == 1 || c == 2 || c == 3) check (total > 0.93f, "white furnace", c, view, &passed);
			if (c == 4) check (total > 0.88f, "coated white furnace", c, view, &passed);
			/* The ambient closed forms must describe the same lobes. */
			if (c == 5 || c == 6 || c == 8) check (diffuse < 1e-4f && fabsf (specular - r[3]) < 0.02f + 0.12f * r[3], "specular albedo matches its fit", c, view, &passed);
			if (c != 7) check (fabsf (total - ambient) < 0.03f + 0.08f * ambient, "ambient response matches the integral", c, view, &passed);
			/* Transmission takes its share from the diffuse lobe and nothing else:
			 * what is reflected and what crosses add up to the opaque material. Of
			 * the share, what crosses is half unless the material says otherwise,
			 * and the rest is reflected still: a sheet lit from in front is not black. */
			const float *through = v[(CASES + c) * VIEWS + view], *plastic = v[1 * VIEWS + view], *metal = v[2 * VIEWS + view];
			if (c != 15 && c != 16) check (through[0] == through[1] && through[1] == through[2] && through[0] >= 0, "white transmission is grey", c, view, &passed);
			if (c < 10 || c == 12 || c == 14) check (through[1] == 0, "opaque materials let nothing through", c, view, &passed);
			if (c == 10 || c == 11 || c == 13 || c == 14)
			{
				const float share = c == 10 ? 0.5f : 1.0f, crossing = share * (c == 13 ? 1.0f : c == 14 ? 0.0f : 0.5f);
				check (fabsf (diffuse - (1 - crossing) * plastic[0]) < 0.005f && fabsf (specular - plastic[1]) < 1e-4f, "transmission leaves the specular lobe alone", c, view, &passed);
				check (fabsf (total + through[1] - (plastic[0] + plastic[1])) < 0.02f, "reflected and transmitted light add up", c, view, &passed);
				check (through[1] >= 0.8f * crossing, "most of what is to cross does", c, view, &passed);
				if (c == 11) check (diffuse > 0.4f * plastic[0], "a sheet that is lit from in front gives half of it back", c, view, &passed);
			}
			if (c == 12) check (fabsf (total - (metal[0] + metal[1])) < 1e-4f, "a transmissive metal is the metal", c, view, &passed);
			if (c == 15 || c == 16)
			{
				/* A subsurface surface lets half of what it scatters out the far
				 * side, in its radius's colour, and the front gives that share
				 * up: the two add back up to the material's albedo. */
				const float albedo = c == 16 ? 1.0f : 0.4f;
				check (through[1] > 0.02f && through[1] <= 1.0f, "a subsurface surface lets some light through", c, view, &passed);
				check (fabsf (total + through[1] - albedo) < 0.02f, "the light it scatters adds up to the opaque material", c, view, &passed);
			}
			if (c == 15) check (through[0] > through[1] && through[1] > through[2], "the longest-travelling colour comes out most", c, view, &passed);
			/* Light just past the terminator: only a surface that scatters below
			 * itself returns any, and it is what makes the edge soft. */
			const float *past = v[(2 * CASES + c) * VIEWS + view];
			check (past[0] >= 0.0f && past[0] <= 1.0f, "past the terminator is bounded", c, view, &passed);
			if (c == 15 || c == 16) check (past[0] > 0.02f, "a subsurface surface is lit past the terminator", c, view, &passed);
			else check (past[0] < 1e-5f, "a surface that does not scatter is dark past the terminator", c, view, &passed);
		}
	/* The painted model, for a person to look at: the name of a PPM file. */
	if (getenv ("OPENPBR_PICTURE"))
	{
		FILE *f = fopen (getenv ("OPENPBR_PICTURE"), "wb");
		if (f)
		{
			const float(*pic)[4] = &v[3 * CASES * VIEWS];
			fprintf (f, "P6\n%d %d\n255\n", PIC_W, PIC_H);
			for (int i = 0; i < PIC_W * PIC_H; ++i)
				for (int k = 0; k < 3; ++k)
				{
					float value = pic[i][k];
					value = value < 0 ? 0 : value > 1 ? 1 : value;
					fputc ((int)(value * 255 + 0.5f), f);
				}
			fclose (f);
		}
	}
	vkUnmapMemory (dev, mem);
	vkDestroyCommandPool (dev, cp, NULL);
	vkDestroyPipeline (dev, pipe, NULL);
	vkDestroyPipelineLayout (dev, pl, NULL);
	vkDestroyShaderModule (dev, mod, NULL);
	vkDestroyDescriptorPool (dev, pool, NULL);
	vkDestroyDescriptorSetLayout (dev, layout, NULL);
	vkDestroyBuffer (dev, buf, NULL);
	vkFreeMemory (dev, mem, NULL);
	vkDestroyDevice (dev, NULL);
	vkDestroyInstance (ins, NULL);
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
