/* A lens flare drawn on a Vulkan device: the squares Quake/flare_layout.c
 * lays out, each drawn with Shaders/flare.inc. With QUIVER_VOLUME_PICTURES
 * set to a directory the pictures are written there, to be looked at. */
#include "volume_gpu_test.h"
#include "flare_layout.h"

enum
{
	WIDE = 640,
	HIGH = 360,
	MOST = 8 * FLARE_PARTS
};

typedef struct
{
	float box[4], tint[4], kind[4];
} part_t;

static float brightness (const float (*points)[4], float x, float y)
{
	const int px = (int)((x * 0.5f + 0.5f) * WIDE), py = (int)((y * 0.5f + 0.5f) * HIGH);
	const float *p = points[(py < 0 ? 0 : py >= HIGH ? HIGH - 1 : py) * WIDE + (px < 0 ? 0 : px >= WIDE ? WIDE - 1 : px)];
	return (p[0] + p[1] + p[2]) / 3;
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
	const VkDeviceSize picture_size = (VkDeviceSize)WIDE * HIGH * 16, parts_size = sizeof (part_t) * MOST;
	VkDeviceMemory	   picture_memory, parts_memory;
	VkBuffer		   picture = buffer_of (picture_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &picture_memory);
	VkBuffer		   parts_buffer = buffer_of (parts_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &parts_memory);
	VkDescriptorSetLayout layouts[2];
	for (int i = 0; i < 2; ++i)
		OK (vkCreateDescriptorSetLayout (
			dev,
			&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
				.pBindings = &(VkDescriptorSetLayoutBinding){.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}},
			NULL, &layouts[i]));
	VkDescriptorPool sets_pool;
	OK (vkCreateDescriptorPool (
		dev,
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1,
			.pPoolSizes = &(VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}},
		NULL, &sets_pool));
	VkDescriptorSet sets[2];
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 2, .pSetLayouts = layouts}, sets));
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[0], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){picture, 0, picture_size}},
		0, NULL);
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[1], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){parts_buffer, 0, parts_size}},
		0, NULL);
	const VkShaderModule module = shader_of (argv[1]);
	VkPipelineLayout	 layout;
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = layouts, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, 12}},
		NULL, &layout));
	VkPipeline pipeline;
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}, .layout = layout},
		NULL, &pipeline));

	/* 0: the sun, up and to one side. 1: an explosion low on the left, a rocket and two torches. 2: no light at all. */
	static const flare_source_t scenes[3][4] = {{{{0.45f, -0.5f}, 2.0f, {1.0f, 0.86f, 0.68f}, 0.2f}},
		{{{-0.55f, 0.3f}, 1.3f, {1.0f, 0.72f, 0.42f}, 0.7f}, {{0.3f, -0.1f}, 0.6f, {1.0f, 0.72f, 0.42f}, 0.4f}, {{0.75f, -0.35f}, 0.3f, {1.0f, 0.62f, 0.25f}, 0.1f},
			{{-0.1f, -0.4f}, 0.22f, {1.0f, 0.62f, 0.25f}, 0.9f}},
		{{{0, 0}, 0, {1, 1, 1}, 0}}};
	static const int counts[3] = {1, 4, 1};
	const char		*where = getenv ("QUIVER_VOLUME_PICTURES");
	bool			 passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
	/* The squeeze of the lens, for the pictures to be looked at: 2 for flares twice as wide as they are high. */
	const float squeeze = getenv ("QUIVER_FLARE_SQUEEZE") ? (float)atof (getenv ("QUIVER_FLARE_SQUEEZE")) : 1.0f;
	for (int scene = 0; scene < 3; ++scene)
	{
		static flare_vertex_t vertices[MOST * 6];
		uint32_t			  made = 0;
		for (int i = 0; i < counts[scene]; ++i)
			made += Flare_Layout (&scenes[scene][i], (float)WIDE / HIGH, 1.0f, squeeze, vertices + made);
		const int count = (int)(made / 6);
		part_t	 *parts;
		OK (vkMapMemory (dev, parts_memory, 0, parts_size, 0, (void **)&parts));
		for (int i = 0; i < count; ++i)
		{
			const flare_vertex_t *low = &vertices[i * 6], *high = &vertices[i * 6 + 2];
			parts[i].box[0] = (low->position[0] + high->position[0]) * 0.5f;
			parts[i].box[1] = (low->position[1] + high->position[1]) * 0.5f;
			parts[i].box[2] = (high->position[0] - low->position[0]) * 0.5f;
			parts[i].box[3] = (high->position[1] - low->position[1]) * 0.5f;
			for (int k = 0; k < 3; ++k)
				parts[i].tint[k] = (float)low->color[k] / 255.0f * (float)low->color[3] / 255.0f * 4.0f;
			parts[i].kind[0] = low->position[2];
		}
		vkUnmapMemory (dev, parts_memory);
		const struct
		{
			int32_t size[2], count;
		} push = {{WIDE, HIGH}, count};
		VkCommandBuffer cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 2, sets, 0, NULL);
		vkCmdPushConstants (cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, &push);
		vkCmdDispatch (cmd, WIDE / 8, HIGH / 8, 1);
		vkCmdPipelineBarrier (
			cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
			&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
		run (cmd);
		float (*points)[4];
		OK (vkMapMemory (dev, picture_memory, 0, picture_size, 0, (void **)&points));
		bool   sound = true;
		double all = 0;
		for (int i = 0; i < WIDE * HIGH; ++i)
		{
			if (!isfinite (points[i][0] + points[i][1] + points[i][2]) || points[i][0] < 0 || points[i][1] < 0 || points[i][2] < 0) sound = false;
			all += (points[i][0] + points[i][1] + points[i][2]) / 3;
		}
		all /= WIDE * HIGH;
		const float (*seen)[4] = (const float (*)[4])points;
		printf ("picture %d: %d parts, as bright as %.4f on the whole\n", scene, count, all);
		CHECK (sound, "every point is a colour");
		if (scene == 0)
		{
			const float x = scenes[0][0].at[0], y = scenes[0][0].at[1];
			/* It is brightest at the light, and falls off away from it. */
			CHECK (brightness (seen, x, y) > 1.0f && brightness (seen, x, y) > 4 * brightness (seen, x + 0.2f, y + 0.25f), "the light is the brightest of it");
			/* The line goes right across the picture at the light's height, and is thin. */
			CHECK (brightness (seen, -0.6f, y) > 3 * brightness (seen, -0.6f, y + 0.2f) && brightness (seen, -0.6f, y) > 3 * brightness (seen, -0.6f, y - 0.2f), "there is a line across the picture through the light");
			CHECK (seen[(int)((y * 0.5f + 0.5f) * HIGH) * WIDE + (int)(0.2f * WIDE)][2] > 1.5f * seen[(int)((y * 0.5f + 0.5f) * HIGH) * WIDE + (int)(0.2f * WIDE)][0], "and it is blue");
			/* The iris is thrown to the other side of the middle. */
			CHECK (brightness (seen, x * -0.95f, y * -0.95f) > 2 * brightness (seen, x * -0.95f + 0.12f, y * -0.95f + 0.2f), "the iris is thrown across the middle of the picture");
			CHECK (count == FLARE_PARTS, "a strong light makes every part");
			/* The row of blocks is opposite the light: there, there is light at some places across the
			 * picture and next to none at others, and away from the row there is none of it. */
			int lit = 0, dark = 0;
			for (float along = -0.95f; along < 0.95f; along += 0.01f)
			{
				const float here = brightness (seen, along, -y), off = brightness (seen, along, -y + 0.3f);
				if (here > off + 0.08f) ++lit;
				else if (here < off + 0.02f)
					++dark;
			}
			CHECK (lit > 8 && dark > 8, "there is a row of blocks of light across the picture");
		}
		if (scene == 2) CHECK (count == 0 && all < 0.05, "no light, no flare");
		if (where)
		{
			char name[32];
			snprintf (name, sizeof (name), "flare%d", scene);
			write_picture (where, name, seen, WIDE, HIGH);
		}
		vkUnmapMemory (dev, picture_memory);
	}
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
