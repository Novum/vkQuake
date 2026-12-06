/* A picture brought down to the screen through the 2x2 tent, on a Vulkan device: the shader the game does it with
 * (Shaders/tent_resolve.glsl), against the tent weighed over each small square by many small steps in C. With
 * QUIVER_VOLUME_PICTURES set to a directory the picture is written there, to be looked at. */
#include "volume_gpu_test.h"

enum
{
	WIDE = 512,
	HIGH = 144,
	PANEL = 128,
	SQUARE = 16
};

/* What one pixel of the larger picture has in a square of chance: as the shader has it. */
static float chance (int x, int y, int what, float scale)
{
	const int low = (int)(4 * scale + 0.5f), high = (int)(12 * scale + 0.5f);
	if (x < low || y < low || x >= high || y >= high) return 0;
	uint32_t h = ((uint32_t)x * 73856093u) ^ ((uint32_t)y * 19349663u) ^ ((uint32_t)what * 83492791u);
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	return (float)(h & 255u) / 255.0f;
}

/* The share pixel `from` of the larger picture has in screen pixel `to`, along one side: the tent about the screen
 * pixel's middle, weighed over the small pixel by steps. Nothing here is the shader's way of finding it. */
static double share (int from, int to, double scale)
{
	enum
	{
		STEPS = 4000
	};
	double sum = 0;
	for (int i = 0; i < STEPS; ++i)
	{
		const double x = (from + (i + 0.5) / STEPS) / scale - (to + 0.5);
		if (fabs (x) < 1) sum += 1 - fabs (x);
	}
	return sum / STEPS / scale;
}

int main (int argc, char **argv)
{
	assert (argc == 2 || (argc == 3 && strcmp (argv[2], "--gated") == 0));
	if (argc == 3 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	setup ();
	const VkDeviceSize size = (VkDeviceSize)WIDE * HIGH * 16;
	VkDeviceMemory	   memory;
	VkBuffer		   buffer = buffer_of (size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &memory);
	VkDescriptorSetLayout layout;
	OK (vkCreateDescriptorSetLayout (
		dev,
		&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
			.pBindings = &(VkDescriptorSetLayoutBinding){0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}},
		NULL, &layout));
	VkDescriptorPool sets;
	OK (vkCreateDescriptorPool (
		dev,
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
			.pPoolSizes = &(VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}},
		NULL, &sets));
	VkDescriptorSet set;
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets, .descriptorSetCount = 1, .pSetLayouts = &layout}, &set));
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &(VkDescriptorBufferInfo){buffer, 0, size}},
		0, NULL);
	VkPipelineLayout pipeline_layout;
	OK (vkCreatePipelineLayout (dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &layout}, NULL, &pipeline_layout));
	VkPipeline pipeline;
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader_of (argv[1]), .pName = "main"},
			.layout = pipeline_layout},
		NULL, &pipeline));
	VkCommandBuffer cmd = begin ();
	vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
	vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
	vkCmdDispatch (cmd, WIDE / 8, HIGH / 8, 1);
	vkCmdPipelineBarrier (
		cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
		&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
	run (cmd);
	const float (*r)[4];
	OK (vkMapMemory (dev, memory, 0, size, 0, (void **)&r));
	const char *where = getenv ("QUIVER_VOLUME_PICTURES");
	if (where && where[0]) write_picture (where, "tent", r, WIDE, HIGH);

	bool passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
#define AT(x, y) r[(y) * WIDE + (x)]

	/* The squares of chance: every pixel of the screen is the tent weighed over the larger picture, and all the
	 * light the larger picture has is in the screen's pixels, no more and no less, whether the sizes line up or not. */
	static const float scales[4] = {1.0f, 1.5f, 2.0f, 3.0f};
	for (int square = 0; square < 4; ++square)
	{
		const float	 scale = scales[square];
		const int	 side = (int)(SQUARE * scale + 0.5f);
		static float larger[48][48];
		static double shares[SQUARE][48];
		double		 had = 0, has = 0, worst = 0;
		for (int y = 0; y < side; ++y)
			for (int x = 0; x < side; ++x)
				had += larger[y][x] = chance (x, y, square + 1, scale);
		for (int to = 0; to < SQUARE; ++to)
			for (int from = 0; from < side; ++from)
				shares[to][from] = share (from, to, scale);
		bool sound = true;
		for (int y = 0; y < SQUARE; ++y)
			for (int x = 0; x < SQUARE; ++x)
			{
				double expected = 0;
				for (int j = 0; j < side; ++j)
					if (shares[y][j] > 0)
						for (int i = 0; i < side; ++i)
							expected += shares[y][j] * shares[x][i] * larger[j][i];
				const float got = AT (square * SQUARE + x, PANEL + y)[0];
				if (!isfinite (got)) sound = false;
				worst = fmax (worst, fabs (got - expected));
				has += got;
			}
		had /= (double)scale * scale;
		printf ("%gx: furthest from the tent weighed by steps %.2g; light %.4f of %.4f\n", scale, worst, has, had);
		CHECK (sound && had > 4, "a square of chance has light in it, and what comes of it is numbers");
		CHECK (worst < 3e-4, "each pixel is the tent weighed over the larger picture");
		CHECK (fabs (has - had) < 1e-4 * had, "no light is made or lost");
	}

	/* The wheel. What is flat is as it was: the middle of the disc, and the dark of a corner. */
	static const float disc[3] = {0.92f, 0.1f, 0.12f}, dark[3] = {0.02f, 0.022f, 0.03f};
	bool flat = true;
	for (int panel = 0; panel < 4; ++panel)
		for (int c = 0; c < 3; ++c)
		{
			if (fabsf (AT (panel * PANEL + 110, 112)[c] - disc[c]) > 1e-5f) flat = false;
			if (fabsf (AT (panel * PANEL + 4, 124)[c] - dark[c]) > 1e-5f) flat = false;
		}
	CHECK (flat, "what is all one colour is that colour still");
	/* Twice the size and four pixels made one, and twice the size through the tent, are the same light. Through
	 * the tent the thin ends of the spokes are fainter at their brightest, and each lights more pixels: a spoke
	 * under a pixel wide is a pixel wide through a square, and comes and goes as it crosses from one to the next. */
	double box_light = 0, tent_light = 0;
	float  box_peak = 0, tent_peak = 0;
	int	   box_lit = 0, tent_lit = 0;
	for (int y = 0; y < PANEL; ++y)
		for (int x = 0; x < PANEL; ++x)
		{
			const float *box = AT (PANEL + x, y), *tent = AT (2 * PANEL + x, y);
			box_light += box[1];
			tent_light += tent[1];
			const float away = hypotf (x + 0.5f - 64, y + 0.5f - 60);
			if (away < 36 || away > 58) continue;
			box_peak = fmaxf (box_peak, box[1]);
			tent_peak = fmaxf (tent_peak, tent[1]);
			box_lit += box[1] > 0.03f;
			tent_lit += tent[1] > 0.03f;
		}
	printf ("the wheel: light %.3f through squares and %.3f through the tent; thin ends brightest %.3f and %.3f, pixels lit %d and %d\n", box_light, tent_light, box_peak, tent_peak, box_lit, tent_lit);
	CHECK (fabs (box_light - tent_light) < 1e-3 * box_light, "the tent has the light the squares have");
	CHECK (tent_peak < 0.85f * box_peak && tent_lit > box_lit, "a thin spoke is fainter and wider through the tent");
	vkUnmapMemory (dev, memory);
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
