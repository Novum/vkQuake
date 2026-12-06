/* Clouds looked up through on a Vulkan device: Shaders/volume_cloud.inc
 * against a sky the solver made. With QUIVER_VOLUME_PICTURES set to a
 * directory the pictures are written there, to be looked at. */
#include "volume_gpu_test.h"
#include "volume_clouds.h"

enum
{
	WIDE = 640,
	HIGH = 360,
	CURLS = 64
};

/* As the shader has it. */
typedef struct
{
	float cells[4], slab[4], drift[4], sun[4], bright[4], dark[4], detail[4], behind[4];
} uniforms_t;

typedef struct
{
	double hidden, light;
	float  most;
	bool   sound;
} seen_t;

int main (int argc, char **argv)
{
	assert (argc == 2 || (argc == 3 && strcmp (argv[2], "--gated") == 0));
	if (argc == 3 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	/* A sky that has been at it a while. */
	const char *age = getenv ("QUIVER_VOLUME_AGE"), *cover = getenv ("QUIVER_VOLUME_COVER");
	const int	steps = age ? atoi (age) : 20;
	clouds_t   *sky = Clouds_Create (cover ? (float)atof (cover) : 0.45f);
	assert (sky);
	const float began = Clouds_Covered (sky);
	for (int step = 0; step < steps; ++step)
		Clouds_Step (sky, 0.5f);
	const float	   covered = Clouds_Covered (sky);
	const volume_t *volume = Clouds_Volume (sky);
	static uint8_t cells[CLOUDS_ACROSS * CLOUDS_ACROSS * CLOUDS_HIGH * 4], curls[CURLS * CURLS * CURLS];
	for (uint32_t i = 0; i < Volume_BlockCount (volume); ++i)
	{
		int32_t		 at[3];
		const float *thick;
		if (!Volume_Block (volume, i, at, &thick, NULL)) continue;
		for (int c = 0; c < VOLUME_CELLS; ++c)
		{
			const int	x = at[0] * 8 + (c & 7), y = at[1] * 8 + ((c >> 3) & 7), z = at[2] * 8 + (c >> 6);
			uint8_t	   *out = cells + ((size_t)x + ((size_t)y + (size_t)z * CLOUDS_ACROSS) * CLOUDS_ACROSS) * 4;
			const float t = thick[c] * 0.5f;
			out[0] = out[1] = (uint8_t)((t > 1 ? 1 : t) * 255.0f + 0.5f);
		}
	}
	Volume_Curls (curls, CURLS);

	setup ();
	const VkImageView views[2] = {texture_of (CLOUDS_ACROSS, CLOUDS_ACROSS, CLOUDS_HIGH, VK_FORMAT_R8G8B8A8_UNORM, cells, sizeof (cells)),
		texture_of (CURLS, CURLS, CURLS, VK_FORMAT_R8_UNORM, curls, sizeof (curls))};
	const VkDeviceSize picture_size = (VkDeviceSize)WIDE * HIGH * 16;
	VkDeviceMemory	   picture_memory, uniform_memory;
	VkBuffer		   picture = buffer_of (picture_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &picture_memory);
	VkBuffer		   uniform = buffer_of (sizeof (uniforms_t), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &uniform_memory);
	VkDescriptorSetLayout layouts[4];
	for (int i = 0; i < 4; ++i)
		OK (vkCreateDescriptorSetLayout (
			dev,
			&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
				.pBindings = &(VkDescriptorSetLayoutBinding){.binding = 0,
					.descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
					.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}},
			NULL, &layouts[i]));
	VkDescriptorPool sets_pool;
	OK (vkCreateDescriptorPool (
		dev,
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 4, .poolSizeCount = 3,
			.pPoolSizes = (VkDescriptorPoolSize[]){{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}}},
		NULL, &sets_pool));
	VkDescriptorSet sets[4];
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 4, .pSetLayouts = layouts}, sets));
	for (int i = 0; i < 2; ++i)
		vkUpdateDescriptorSets (
			dev, 1,
			&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){sampler, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
			0, NULL);
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){picture, 0, picture_size}},
		0, NULL);
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[3], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){uniform, 0, sizeof (uniforms_t)}},
		0, NULL);
	const VkShaderModule module = shader_of (argv[1]);
	VkPipelineLayout	 layout;
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 4, .pSetLayouts = layouts, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, 56}},
		NULL, &layout));
	VkPipeline pipeline;
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}, .layout = layout},
		NULL, &pipeline));

	/* As the game sets it up. */
	uniforms_t u;
	memset (&u, 0, sizeof (u));
	u.cells[0] = u.cells[1] = 1.0f / CLOUDS_ACROSS;
	u.cells[2] = 1.0f / CLOUDS_HIGH;
	u.cells[3] = 1;
	u.slab[0] = 20;
	u.slab[1] = CLOUDS_HIGH;
	u.slab[2] = 40;
	u.drift[2] = 0.05f;
	u.drift[3] = 260;
	const float sun[3] = {0.45f, 0.3f, 0.84f};
	memcpy (u.sun, sun, sizeof (sun));
	u.sun[3] = 1.0f;
	const float flat[3] = {0.38f, 0.24f, 0.36f}; /* the purple of the first map's sky */
	for (int k = 0; k < 3; ++k)
	{
		u.bright[k] = flat[k] * 1.9f + 0.1f;
		u.dark[k] = flat[k] * 0.4f;
	}
	u.bright[3] = 0.16f;
	u.dark[3] = getenv ("QUIVER_VOLUME_CURLS") ? (float)atof (getenv ("QUIVER_VOLUME_CURLS")) : 0.45f;
	u.detail[0] = 1.0f / 24;
	u.detail[1] = 3.1f;
	u.detail[2] = 0.04f;
	u.detail[3] = 0.2f;
	u.behind[0] = 0.21f * 0.6f; /* the far layer of that sky, and darker */
	u.behind[1] = 0.13f * 0.6f;
	u.behind[2] = 0.22f * 0.6f;
	void *mapped;
	OK (vkMapMemory (dev, uniform_memory, 0, sizeof (u), 0, &mapped));
	memcpy (mapped, &u, sizeof (u));
	vkUnmapMemory (dev, uniform_memory);

	const char *where = getenv ("QUIVER_VOLUME_PICTURES");
	seen_t		results[3];
	for (int picture_index = 0; picture_index < 3; ++picture_index)
	{
		/* 0: looking out over the horizon. 1: straight up. 2: down at the ground. */
		const float pitch = picture_index == 0 ? 0.42f : picture_index == 1 ? 1.5f : -0.6f, yaw = 0.6f;
		const float forward[3] = {cosf (pitch) * cosf (yaw), cosf (pitch) * sinf (yaw), sinf (pitch)}, right[3] = {sinf (yaw), -cosf (yaw), 0};
		const float above[3] = {-sinf (pitch) * cosf (yaw), -sinf (pitch) * sinf (yaw), cosf (pitch)};
		const float across = 1.0f, along = across * HIGH / WIDE;
		struct
		{
			float	right[4], above[4], forward[4];
			int32_t size[2];
		} push;
		memset (&push, 0, sizeof (push));
		for (int k = 0; k < 3; ++k)
		{
			push.right[k] = right[k] * across;
			push.above[k] = above[k] * along;
			push.forward[k] = forward[k];
		}
		push.size[0] = WIDE;
		push.size[1] = HIGH;
		VkCommandBuffer cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 4, sets, 0, NULL);
		vkCmdPushConstants (cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 56, &push);
		vkCmdDispatch (cmd, WIDE / 8, HIGH / 8, 1);
		vkCmdPipelineBarrier (
			cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
			&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
		run (cmd);
		float (*points)[4];
		OK (vkMapMemory (dev, picture_memory, 0, picture_size, 0, (void **)&points));
		seen_t *seen = &results[picture_index];
		memset (seen, 0, sizeof (*seen));
		seen->sound = true;
		for (int i = 0; i < WIDE * HIGH; ++i)
		{
			const float *point = points[i];
			if (!isfinite (point[0] + point[1] + point[2] + point[3]) || point[3] < 0 || point[3] > 1.0001f || point[0] < 0 || point[1] < 0 || point[2] < 0) seen->sound = false;
			seen->hidden += point[3];
			seen->light += (point[0] + point[1] + point[2]) / 3;
			if (point[3] > seen->most) seen->most = point[3];
		}
		seen->hidden /= WIDE * HIGH;
		seen->light /= WIDE * HIGH;
		if (where)
		{
			char name[32];
			snprintf (name, sizeof (name), "clouds%d", picture_index);
			write_picture (where, name, (const float (*)[4])points, WIDE, HIGH);
		}
		vkUnmapMemory (dev, picture_memory);
		printf ("picture %d: clouds hide %.3f of it on the whole and %.2f at most, as bright as %.4f\n", picture_index, seen->hidden, seen->most, seen->light);
	}
	printf ("the sky began with %.2f of it under cloud and has %.2f after %d steps\n", began, covered, steps);
	bool passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
	CHECK (results[0].sound && results[1].sound && results[2].sound, "every point is a colour and a share");
	/* Some of the sky is under cloud and some is not, overhead and out toward the horizon. */
	CHECK (results[1].hidden > 0.1 && results[1].hidden < 0.9 && results[1].most > 0.8f, "overhead there is cloud and there is sky");
	CHECK (results[0].hidden > 0.05 && results[0].hidden < 0.9, "and out over the horizon");
	/* There are none below the horizon. */
	CHECK (results[2].hidden == 0, "none of it is under the eye");
	/* The weather keeps about as much of the sky under cloud as it began with. */
	CHECK (began > 0.15f && began < 0.8f && covered > 0.15f && covered < 0.8f, "the sky stays partly under cloud");
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
