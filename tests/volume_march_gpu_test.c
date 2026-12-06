/* Smoke looked through on a Vulkan device: Shaders/volume.inc against a
 * volume the solver made. With QUIVER_VOLUME_PICTURES set to a directory the
 * pictures are written there, to be looked at. */
#include "volume_gpu_test.h"
#include "volume_sim.h"

enum
{
	WIDE = 640,
	HIGH = 360,
	CELLS_X = 128,
	CELLS_Y = 128,
	CELLS_Z = 64,
	CURLS = 64,
	LIGHTS = 12
};
#define CELL 8.0f

/* As the shader has it. */
typedef struct
{
	float unproject[16], eye_time[4], cells[4], blocks[4], low[4], high[4], stuff[4], glow[4], detail[4], lighting[4], fog[4], grain[4];
	struct
	{
		float at_radius[4], color[4], toward[4];
	} lights[LIGHTS];
} uniforms_t;

static bool on_a_floor (void *user, const float p[3])
{
	(void)user;
	return p[2] < 0;
}

static void cross (const float a[3], const float b[3], float out[3])
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

typedef struct
{
	double hidden, light; /* how much of what is behind it is hidden, on the whole, and how bright it is */
	float  most, middle;  /* the most hidden anywhere, and at the middle of the picture */
	float  brightest;	  /* the brightest point of it */
	bool   sound;		  /* no number that is not one */
} seen_t;

int main (int argc, char **argv)
{
	assert (argc == 2 || (argc == 3 && strcmp (argv[2], "--gated") == 0));
	if (argc == 3 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	/* An explosion two thirds of a second old over a floor, fire still in the middle of its smoke, and the smoke of a
	 * rocket that has just gone by. */
	volume_settings_t settings;
	memset (&settings, 0, sizeof (settings));
	settings.cell = CELL;
	settings.most = 512;
	settings.rise = 150;
	settings.fade = 5;
	settings.cool = 1.0f;
	settings.hottest = 2.0f;
	settings.drag = 1.5f;
	settings.swirl = 2.5f;
	settings.rounds = 16;
	settings.thin = 0.004f;
	settings.keep = 0.75f;
	settings.fastest = 220;
	settings.solid = on_a_floor;
	volume_t   *volume = Volume_Create (&settings);
	const float burst_at[3] = {0, 0, 28}, up[3] = {0, 0, 30};
	const char *age = getenv ("QUIVER_VOLUME_AGE");
	const int	steps = age ? atoi (age) : 20;
	Volume_Emit (volume, burst_at, 34, 0.7f, 9.0f, up, 110);
	for (int i = 0; i < 4; ++i)
	{
		static const float off[4][3] = {{0.7f, 0.2f, 0.3f}, {-0.5f, 0.6f, 0.4f}, {-0.3f, -0.8f, 0.2f}, {0.4f, -0.4f, 0.6f}};
		const float lump[3] = {burst_at[0] + off[i][0] * 18, burst_at[1] + off[i][1] * 18, burst_at[2] + off[i][2] * 18};
		const float going[3] = {off[i][0] * 120, off[i][1] * 120, off[i][2] * 120 + 40};
		Volume_Emit (volume, lump, 18, 0.5f, 6.0f, going, 70);
	}
	Volume_Emit (volume, burst_at, 56, 0.2f, 0.5f, up, 60);
	for (int step = 0; step < steps; ++step)
	{
		if (step >= steps - 20 && step < steps - 4)
			for (int i = 0; i < 3; ++i)
			{
				/* A rocket at a thousand units a second: a puff every twelve. */
				const float along = ((float)(step - (steps - 20)) * 3 + (float)i) / 48.0f;
				const float at[3] = {-180 + 360 * along, 150 - 60 * along, 70}, back[3] = {-25, 4, 0};
				Volume_Emit (volume, at, 7, 5 * 0.625f, 0.6f, back, 6);
			}
		Volume_Step (volume, 1.0f / 30);
	}

	/* Its cells and blocks as the renderer lays them into textures: the world over the texture again and again. */
	static uint8_t cells[CELLS_X * CELLS_Y * CELLS_Z * 4], blocks[(CELLS_X / 8) * (CELLS_Y / 8) * (CELLS_Z / 8) * 4], curls[CURLS * CURLS * CURLS];
	const int	   many[3] = {CELLS_X / 8, CELLS_Y / 8, CELLS_Z / 8};
	float		   low[3] = {1e9f, 1e9f, 1e9f}, high[3] = {-1e9f, -1e9f, -1e9f};
	uint32_t	   shown = 0;
	for (uint32_t i = 0; i < Volume_BlockCount (volume); ++i)
	{
		int32_t		 at[3];
		const float *thick, *warm;
		if (!Volume_Block (volume, i, at, &thick, &warm)) continue;
		bool within = true;
		for (int axis = 0; axis < 3; ++axis)
			if (at[axis] < -(many[axis] / 2 - 1) || at[axis] > many[axis] / 2 - 1) within = false;
		assert (within);
		const int slot[3] = {((at[0] % many[0]) + many[0]) % many[0], ((at[1] % many[1]) + many[1]) % many[1], ((at[2] % many[2]) + many[2]) % many[2]};
		for (int c = 0; c < VOLUME_CELLS; ++c)
		{
			const int x = slot[0] * 8 + (c & 7), y = slot[1] * 8 + ((c >> 3) & 7), z = slot[2] * 8 + (c >> 6);
			uint8_t	 *out = cells + ((size_t)x + ((size_t)y + (size_t)z * CELLS_Y) * CELLS_X) * 4;
			const float t = thick[c] * 0.5f, w = warm[c] * 0.25f;
			out[0] = out[1] = (uint8_t)((t > 1 ? 1 : t) * 255.0f + 0.5f);
			out[2] = (uint8_t)((w > 1 ? 1 : w) * 255.0f + 0.5f);
		}
		blocks[(slot[0] + (slot[1] + slot[2] * many[1]) * many[0]) * 4 + 3] = 255;
		for (int axis = 0; axis < 3; ++axis)
		{
			if ((float)at[axis] * 64 < low[axis]) low[axis] = (float)at[axis] * 64;
			if ((float)(at[axis] + 1) * 64 > high[axis]) high[axis] = (float)(at[axis] + 1) * 64;
		}
		++shown;
	}
	assert (shown >= 1);
	/* The light of the map is the same everywhere: a quarter of full. */
	for (int i = 0; i < many[0] * many[1] * many[2]; ++i)
		blocks[i * 4] = blocks[i * 4 + 1] = blocks[i * 4 + 2] = 32;
	Volume_Curls (curls, CURLS);

	setup ();
	const VkImageView views[3] = {texture_of (CELLS_X, CELLS_Y, CELLS_Z, VK_FORMAT_R8G8B8A8_UNORM, cells, sizeof (cells)),
		texture_of (many[0], many[1], many[2], VK_FORMAT_R8G8B8A8_UNORM, blocks, sizeof (blocks)), texture_of (CURLS, CURLS, CURLS, VK_FORMAT_R8_UNORM, curls, sizeof (curls))};
	const VkDeviceSize picture_size = (VkDeviceSize)WIDE * HIGH * 16;
	VkDeviceMemory	   picture_memory, uniform_memory;
	VkBuffer		   picture = buffer_of (picture_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &picture_memory);
	VkBuffer		   uniform = buffer_of (sizeof (uniforms_t), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &uniform_memory);

	VkDescriptorSetLayout layouts[5];
	for (int i = 0; i < 5; ++i)
		OK (vkCreateDescriptorSetLayout (
			dev,
			&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
				.pBindings = &(VkDescriptorSetLayoutBinding){.binding = 0,
					.descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
					.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}},
			NULL, &layouts[i]));
	VkDescriptorPool sets_pool;
	OK (vkCreateDescriptorPool (
		dev,
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 5, .poolSizeCount = 3,
			.pPoolSizes = (VkDescriptorPoolSize[]){{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}}},
		NULL, &sets_pool));
	VkDescriptorSet sets[5];
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 5, .pSetLayouts = layouts}, sets));
	for (int i = 0; i < 3; ++i)
		vkUpdateDescriptorSets (
			dev, 1,
			&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){sampler, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
			0, NULL);
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[3], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){picture, 0, picture_size}},
		0, NULL);
	vkUpdateDescriptorSets (
		dev, 1,
		&(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[4], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			.pBufferInfo = &(VkDescriptorBufferInfo){uniform, 0, sizeof (uniforms_t)}},
		0, NULL);
	const VkShaderModule module = shader_of (argv[1]);
	VkPipelineLayout layout;
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 5, .pSetLayouts = layouts, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, 16}},
		NULL, &layout));
	VkPipeline pipeline;
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}, .layout = layout},
		NULL, &pipeline));

	/* The eye, and what takes a point of the picture and a depth to a place: at depth 1 a unit off, further as depth goes to 0. */
	const float eye[3] = {-250, -150, 110}, target[3] = {0, 20, 60}, world_up[3] = {0, 0, 1};
	float		forward[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]}, right[3], above[3];
	const float length = sqrtf (forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
	for (int k = 0; k < 3; ++k)
		forward[k] /= length;
	cross (forward, world_up, right);
	const float right_length = sqrtf (right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
	for (int k = 0; k < 3; ++k)
		right[k] /= right_length;
	cross (right, forward, above);
	const float across = 0.75f, along_y = across * HIGH / WIDE;
	uniforms_t	u;
	memset (&u, 0, sizeof (u));
	for (int k = 0; k < 3; ++k)
	{
		u.unproject[0 + k] = right[k] * across;
		u.unproject[4 + k] = -above[k] * along_y; /* the top of the picture is its first row */
		u.unproject[8 + k] = eye[k];
		u.unproject[12 + k] = forward[k];
		u.eye_time[k] = eye[k];
		u.low[k] = low[k];
		u.high[k] = high[k];
	}
	u.unproject[11] = 1;
	u.cells[0] = 1.0f / (CELL * CELLS_X);
	u.cells[1] = 1.0f / (CELL * CELLS_Y);
	u.cells[2] = 1.0f / (CELL * CELLS_Z);
	u.cells[3] = CELL;
	u.blocks[0] = 1.0f / (CELL * CELLS_X);
	u.blocks[1] = 1.0f / (CELL * CELLS_Y);
	u.blocks[2] = 1.0f / (CELL * CELLS_Z);
	u.blocks[3] = CELL * 8;
	u.low[3] = 1;
	u.high[3] = CELL * 0.75f;
	u.stuff[0] = 0.52f;
	u.stuff[1] = 0.51f;
	u.stuff[2] = 0.50f;
	u.stuff[3] = 0.08f;
	u.glow[0] = 1.0f;
	u.glow[1] = 0.55f;
	u.glow[2] = 0.16f;
	u.glow[3] = 0.9f;
	u.grain[1] = 0.05f; /* fire, as the game has it */
	u.grain[2] = 1.0f;
	u.detail[0] = 1.0f / 72;
	u.detail[1] = getenv ("QUIVER_VOLUME_CURLS") ? (float)atof (getenv ("QUIVER_VOLUME_CURLS")) : 0.5f;
	u.detail[2] = 10;
	u.detail[3] = 2.7f;
	u.lighting[0] = 0.015f;
	u.lighting[1] = 1;
	u.lighting[2] = 0.35f;

	const char *where = getenv ("QUIVER_VOLUME_PICTURES");
	seen_t		results[4];
	for (int picture_index = 0; picture_index < 4; ++picture_index)
	{
		/* 0: the light of the map alone. 1: and a lamp over it. 2: and a torch from beside the eye. 3: as 1, with something in front of all of it. */
		float far = 1e9f;
		u.lighting[3] = 0;
		if (picture_index == 1 || picture_index == 3)
		{
			u.lights[0].at_radius[0] = 60;
			u.lights[0].at_radius[1] = -40;
			u.lights[0].at_radius[2] = 150;
			u.lights[0].at_radius[3] = 350;
			u.lights[0].color[0] = 1.0f;
			u.lights[0].color[1] = 0.8f;
			u.lights[0].color[2] = 0.55f;
			u.lights[0].color[3] = 1;
			u.lights[0].toward[3] = -1;
			u.lighting[3] = 1;
		}
		if (picture_index == 2)
		{
			for (int k = 0; k < 3; ++k)
			{
				u.lights[0].at_radius[k] = eye[k] + right[k] * 12;
				u.lights[0].toward[k] = forward[k];
				u.lights[0].color[k] = 1.6f;
			}
			u.lights[0].at_radius[3] = 700;
			u.lights[0].color[3] = 1;
			u.lights[0].toward[3] = 0.94f;
			u.lighting[3] = 1;
		}
		if (picture_index == 3) far = 40;
		void *mapped;
		OK (vkMapMemory (dev, uniform_memory, 0, sizeof (u), 0, &mapped));
		memcpy (mapped, &u, sizeof (u));
		vkUnmapMemory (dev, uniform_memory);
		const struct
		{
			int32_t size[2];
			float	far, floor_z;
		} push = {{WIDE, HIGH}, far, 0};
		VkCommandBuffer cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 5, sets, 0, NULL);
		vkCmdPushConstants (cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (push), &push);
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
			if (point[3] > 0.2f) seen->light += (point[0] + point[1] + point[2]) / 3;
			if (point[3] > seen->most) seen->most = point[3];
			if (point[3] > 0.2f && point[1] > seen->brightest) seen->brightest = point[1];
		}
		seen->middle = points[(HIGH / 2 + 20) * WIDE + WIDE / 2][3];
		seen->hidden /= WIDE * HIGH;
		seen->light /= WIDE * HIGH;
		if (where)
		{
			char name[32];
			snprintf (name, sizeof (name), "smoke%d", picture_index);
			write_picture (where, name, (const float (*)[4])points, WIDE, HIGH);
		}
		vkUnmapMemory (dev, picture_memory);
		printf ("picture %d: hides %.3f of it on the whole, %.2f at most and %.2f at the middle, as bright as %.4f\n", picture_index, seen->hidden, seen->most, seen->middle, seen->light);
	}
	bool passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
	CHECK (results[0].sound && results[1].sound && results[2].sound && results[3].sound, "every point is a colour and a share");
	/* The explosion is thick at its middle, and most of the picture is clear of it. */
	CHECK (results[0].most > 0.7f, "what there is of it hides what is behind it");
	/* Two thirds of a second on the explosion is still fire in its middle, and fire gives light of its own: with
	 * nothing but the dim light of the map on it, some of it is far brighter than that light could make smoke. */
	CHECK (results[0].brightest > 0.5f, "the fire in it gives light of its own");
	CHECK (results[0].hidden > 0.01 && results[0].hidden < 0.5, "and where there is none nothing is hidden");
	/* Lights make it brighter and hide no more or less. */
	CHECK (results[1].light > results[0].light * 1.5 && fabs (results[1].hidden - results[0].hidden) < 1e-4, "a lamp lights it");
	CHECK (results[2].light > results[0].light * 1.2 && fabs (results[2].hidden - results[0].hidden) < 1e-4, "a torch lights it");
	/* What is in front of it hides it. */
	CHECK (results[3].hidden == 0 && results[3].most == 0, "nothing of it is seen through what is nearer");
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
