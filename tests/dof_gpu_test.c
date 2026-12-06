/* Depth of field through an old lens, on a Vulkan device: a picture with
 * how far each point is in its fourth part goes through Shaders/post_dof.comp
 * as the game runs it. With QUIVER_VOLUME_PICTURES set to a directory the
 * pictures are written there, to be looked at. */
#include "volume_gpu_test.h"

enum
{
	WIDE = 640,
	HIGH = 360
};
#define SHORT_OF_THE_BOX 62.0f /* the box is 70 off */

typedef struct
{
	float	scene_texel[2], aspect, lens, focal, most, swirl, rim, along, fixed_at, range;
	int32_t step, rings;
} dof_constants_t;

static uint32_t seed = 0x1234567u;
static float	chance (void)
{
	seed = seed * 1664525u + 1013904223u;
	return (float)(seed >> 8) / 16777216.0f;
}

/* A half float, made a number again. */
static float half (uint16_t bits)
{
	const int exponent = (bits >> 10) & 31, mantissa = bits & 1023;
	return exponent ? ldexpf ((float)(mantissa + 1024), exponent - 25) : ldexpf ((float)mantissa, -24);
}

static float shown (const float (*points)[4], int x, int y, int channel)
{
	return powf (points[y * WIDE + x][channel], 1 / 2.2f);
}

int main (int argc, char **argv)
{
	assert (argc == 3 || (argc == 4 && strcmp (argv[3], "--gated") == 0));
	if (argc == 4 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	setup ();
	/* Leaves a long way off with light coming through them in points; a box on a post 70 units off, with
	 * boards to it; and the corner of something 20 units off, at the bottom left. */
	static float   colour[WIDE * HIGH][3], far[WIDE * HIGH];
	static uint16_t scene[WIDE * HIGH * 4];
	for (int y = 0; y < HIGH; ++y)
		for (int x = 0; x < WIDE; ++x)
		{
			float *c = colour[y * WIDE + x];
			const float leaves = 0.5f + 0.5f * sinf ((float)x * 0.21f + sinf ((float)y * 0.13f) * 3) * sinf ((float)y * 0.17f + (float)x * 0.05f);
			c[0] = 0.05f + 0.10f * leaves;
			c[1] = 0.12f + 0.25f * leaves;
			c[2] = 0.04f + 0.06f * leaves;
			far[y * WIDE + x] = 3000;
		}
	for (int i = 0; i < 110; ++i)
	{
		const int	x = (int)(chance () * (WIDE - 4)) + 2, y = (int)(chance () * (HIGH - 4)) + 2;
		const float bright = 1.6f + chance () * 2.2f, warm = chance ();
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				float *c = colour[(y + dy) * WIDE + x + dx];
				c[0] = bright * (0.8f + 0.2f * warm);
				c[1] = bright;
				c[2] = bright * (1.0f - 0.3f * warm);
			}
	}
	for (int y = 60; y < HIGH; ++y)
		for (int x = 270; x < 370; ++x)
		{
			if (y > 250 && (x < 305 || x > 335)) continue; /* the post is narrower than the box */
			float *c = colour[y * WIDE + x];
			const float board = ((x / 12) & 1) ? 0.42f : 0.5f, grain = 0.04f * sinf ((float)y * 1.7f + (float)x * 0.3f);
			c[0] = board + grain;
			c[1] = board * 0.92f + grain;
			c[2] = board * 0.8f + grain;
			if ((x - 320) * (x - 320) + (y - 140) * (y - 140) < 100) c[0] = c[1] = c[2] = 0.03f;
			far[y * WIDE + x] = 70;
		}
	for (int y = 250; y < HIGH; ++y)
		for (int x = 0; x < 130 - (HIGH - y) / 2; ++x)
		{
			float *c = colour[y * WIDE + x];
			c[0] = ((x / 6 + y / 6) & 1) ? 0.6f : 0.25f;
			c[1] = 0.3f;
			c[2] = 0.25f;
			far[y * WIDE + x] = 20;
		}
	for (int i = 0; i < WIDE * HIGH; ++i)
	{
		for (int k = 0; k < 3; ++k)
			scene[i * 4 + k] = half_of (colour[i][k]);
		scene[i * 4 + 3] = half_of (far[i]);
	}
	VkImage		   scene_image = image_of (WIDE, HIGH, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	VkDeviceMemory staging_memory;
	VkBuffer	   staging = buffer_of (sizeof (scene), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging_memory);
	void		  *mapped;
	OK (vkMapMemory (dev, staging_memory, 0, sizeof (scene), 0, &mapped));
	memcpy (mapped, scene, sizeof (scene));
	vkUnmapMemory (dev, staging_memory);
	VkImage soft_image = image_of (WIDE / 2, HIGH / 2, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
	VkImage small_image = image_of (WIDE / 2, HIGH / 2, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
	VkImage lens_image = image_of (1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	VkCommandBuffer cmd = begin ();
	layout_to (cmd, scene_image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdCopyBufferToImage (
		cmd, staging, scene_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {WIDE, HIGH, 1}});
	layout_to (cmd, scene_image, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	layout_to (cmd, soft_image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
	layout_to (cmd, small_image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
	layout_to (cmd, lens_image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
	/* The lens begins set to a long way off. */
	vkCmdClearColorImage (cmd, lens_image, VK_IMAGE_LAYOUT_GENERAL, &(VkClearColorValue){{4000, 0, 0, 0}}, 1, &(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
	run (cmd);
	const VkImageView scene_view = view_of (scene_image, 0, 1), soft_view = view_of (soft_image, 0, 1), lens_view = view_of (lens_image, 0, 1), small_view = view_of (small_image, 0, 1);
	VkSampler		  clamp;
	OK (vkCreateSampler (
		dev,
		&(VkSamplerCreateInfo){.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
			.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE},
		NULL, &clamp));
	VkDescriptorSetLayout step_layout, show_layout;
	OK (vkCreateDescriptorSetLayout (
		dev,
		&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3,
			.pBindings = (VkDescriptorSetLayoutBinding[]){{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
				{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}, {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}}},
		NULL, &step_layout));
	OK (vkCreateDescriptorSetLayout (
		dev,
		&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3,
			.pBindings = (VkDescriptorSetLayoutBinding[]){{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
				{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}, {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}}},
		NULL, &show_layout));
	VkDescriptorPool sets_pool;
	OK (vkCreateDescriptorPool (
		dev,
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 4, .poolSizeCount = 3,
			.pPoolSizes = (VkDescriptorPoolSize[]){{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}},
		NULL, &sets_pool));
	VkDescriptorSet sets[4]; /* the lens, the picture out of focus, the showing, the picture at half its size */
	const VkDescriptorSetLayout layouts[4] = {step_layout, step_layout, show_layout, step_layout};
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 4, .pSetLayouts = layouts}, sets));
	const VkDeviceSize picture_size = (VkDeviceSize)WIDE * HIGH * 16;
	VkDeviceMemory	   picture_memory;
	VkBuffer		   picture = buffer_of (picture_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &picture_memory);
	for (int i = 0; i < 4; ++i)
		if (i != 2)
		vkUpdateDescriptorSets (
			dev, 3,
			(VkWriteDescriptorSet[]){
				/* The last step reads the picture at half its size; the others the picture. */
				{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					.pImageInfo = &(VkDescriptorImageInfo){clamp, i == 1 ? small_view : scene_view, i == 1 ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
				{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
					.pImageInfo = &(VkDescriptorImageInfo){VK_NULL_HANDLE, i == 1 ? soft_view : i == 3 ? small_view : lens_view, VK_IMAGE_LAYOUT_GENERAL}},
				{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					.pImageInfo = &(VkDescriptorImageInfo){clamp, lens_view, VK_IMAGE_LAYOUT_GENERAL}}},
			0, NULL);
	vkUpdateDescriptorSets (
		dev, 3,
		(VkWriteDescriptorSet[]){
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){clamp, scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){clamp, soft_view, VK_IMAGE_LAYOUT_GENERAL}},
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				.pBufferInfo = &(VkDescriptorBufferInfo){picture, 0, picture_size}}},
		0, NULL);
	VkPipelineLayout step_pipeline_layout, show_pipeline_layout;
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &step_layout, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (dof_constants_t)}},
		NULL, &step_pipeline_layout));
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &show_layout, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, 12}},
		NULL, &show_pipeline_layout));
	VkPipeline step_pipeline, show_pipeline;
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader_of (argv[1]), .pName = "main"},
			.layout = step_pipeline_layout},
		NULL, &step_pipeline));
	OK (vkCreateComputePipelines (
		dev, VK_NULL_HANDLE, 1,
		&(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
			.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader_of (argv[2]), .pName = "main"},
			.layout = show_pipeline_layout},
		NULL, &show_pipeline));

	/* A Helios 44-2: 58 millimetres at f/2 on film 24 millimetres high, a unit an inch; and two and a half times as much
	 * out of focus as that lens would have it, as the game has it. */
	const float focal = 58.0f / 25.4f, film = 24.0f / 25.4f, stop = 2.0f;
	const char *where = getenv ("QUIVER_VOLUME_PICTURES");
	enum { VIEWS = 6 };
	static float kept[VIEWS][WIDE * HIGH][4];
	VkDeviceMemory lens_read_memory;
	VkBuffer	   lens_read = buffer_of (8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &lens_read_memory);
	float		   lens_after_one = 0;
	const VkMemoryBarrier between = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
	for (int view = 0; view < VIEWS; ++view)
	{
		/* 0: the picture as it is. 1: through the lens, which finds the box in the middle of the picture for itself. 2: through a lens whose discs are round
		 * everywhere. 3: through the lens again, with what is nearer than it is set to left sharp. 4: through a lens kept at a distance a little short
		 * of the box, with depth enough about that distance to have the box in it. 5: the same lens with no depth about its distance. */
		const int far_only = view == 3 ? 16 : 0;
		if (view)
		{
			/* A frame is a tenth of a second, and the lens goes as fast as the game has it. */
			dof_constants_t constants = {{1.0f / WIDE, 1.0f / HIGH}, (float)WIDE / HIGH, 2.5f * focal * focal / (stop * film) * (HIGH / 2), focal, 0.03f * (HIGH / 2) * 2, view != 2 ? 1.0f : 0.0f,
				view != 2 ? 2.5f : 0.0f, 1 - expf (-0.7f), 0, view == 4 ? 0.15f : 0.0f, 0, 7};
			if (view >= 4)
			{
				constants.along = 1;
				constants.fixed_at = SHORT_OF_THE_BOX;
			}
			cmd = begin ();
			vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline);
			/* The lens is given two seconds of frames to find what is in the middle. */
			for (int frame = 0; frame < (view == 1 ? 20 : view >= 4 ? 1 : 0); ++frame)
			{
				vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline_layout, 0, 1, &sets[0], 0, NULL);
				vkCmdPushConstants (cmd, step_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
				vkCmdDispatch (cmd, 1, 1, 1);
				vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between, 0, NULL, 0, NULL);
				/* Where the lens is set to after the first tenth of a second, to be looked at. */
				if (frame == 0 && view == 1)
				{
					run (cmd);
					cmd = begin ();
					vkCmdCopyImageToBuffer (
						cmd, lens_image, VK_IMAGE_LAYOUT_GENERAL, lens_read, 1, &(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {1, 1, 1}});
					run (cmd);
					uint16_t *texel;
					OK (vkMapMemory (dev, lens_read_memory, 0, 8, 0, (void **)&texel));
					lens_after_one = half (texel[0]) + half (texel[1]);
					vkUnmapMemory (dev, lens_read_memory);
					cmd = begin ();
					vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline);
				}
			}
			constants.step = 1 | far_only;
			vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline_layout, 0, 1, &sets[3], 0, NULL);
			vkCmdPushConstants (cmd, step_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
			vkCmdDispatch (cmd, (WIDE / 2 + 7) / 8, (HIGH / 2 + 7) / 8, 1);
			vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between, 0, NULL, 0, NULL);
			constants.step = 2 | far_only;
			vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline_layout, 0, 1, &sets[1], 0, NULL);
			vkCmdPushConstants (cmd, step_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
			vkCmdDispatch (cmd, (WIDE / 2 + 7) / 8, (HIGH / 2 + 7) / 8, 1);
			vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between, 0, NULL, 0, NULL);
			run (cmd);
		}
		const struct
		{
			int32_t size[2], laid;
		} push = {{WIDE, HIGH}, view};
		cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, show_pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, show_pipeline_layout, 0, 1, &sets[2], 0, NULL);
		vkCmdPushConstants (cmd, show_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, &push);
		vkCmdDispatch (cmd, WIDE / 8, HIGH / 8, 1);
		vkCmdPipelineBarrier (
			cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
			&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
		run (cmd);
		float (*points)[4];
		OK (vkMapMemory (dev, picture_memory, 0, picture_size, 0, (void **)&points));
		memcpy (kept[view], points, sizeof (kept[view]));
		if (where)
		{
			char name[32];
			snprintf (name, sizeof (name), "dof%d", view);
			write_picture (where, name, (const float (*)[4])points, WIDE, HIGH);
		}
		vkUnmapMemory (dev, picture_memory);
	}
	bool passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
	const float (*plain)[4] = (const float (*)[4])kept[0], (*lens)[4] = (const float (*)[4])kept[1];
	bool sound = true;
	for (int i = 0; i < WIDE * HIGH; ++i)
		for (int view = 0; view < VIEWS; ++view)
			if (!isfinite (kept[view][i][0] + kept[view][i][1] + kept[view][i][2] + kept[view][i][3]) || kept[view][i][0] < 0) sound = false;
	CHECK (sound, "every point is a colour");
	/* The lens has found the box: its boards are as they were, and nothing of the picture out of focus is laid on its middle. */
	double boards = 0;
	for (int x = 285; x < 355; ++x)
		boards += fabs (shown (lens, x, 200, 0) - shown (plain, x, 200, 0));
	CHECK (boards / 70 < 0.01 && lens[200 * WIDE + 320][3] < 0.05f, "what the lens is set to is sharp");
	/* What is far off and what is near are out of focus: all of the soft picture is laid there. */
	CHECK (lens[40 * WIDE + 100][3] > 0.95f && lens[330 * WIDE + 30][3] > 0.95f, "what is far off and what is near is out of focus");
	/* The lens goes to what it is to be set to as its glass moves: by one over the distance. It began set to 4000
	 * and the box is 70 off; a tenth of a second on it is half way between one over each of them, which is 137,
	 * and nowhere near half way between the distances themselves or between their logarithms, 2000 and 520. */
	const float half_way = 1.0f / (1.0f / 4000 + (1.0f / 70 - 1.0f / 4000) * (1 - expf (-0.7f)));
	CHECK (fabsf (lens_after_one - half_way) < 0.03f * half_way, "the lens goes to a distance as its glass moves");
	printf ("a tenth of a second on, the lens is set to %.0f\n", lens_after_one);
	/* With what is nearer left sharp, the corner of the near thing is as it was and has nothing laid on it, the box
	 * is still sharp, and what is far off is as far out of focus as before. */
	const float (*far_only)[4] = (const float (*)[4])kept[3];
	double corner = 0;
	for (int x = 10; x < 60; ++x)
		corner += fabs (shown (far_only, x, 330, 0) - shown (plain, x, 330, 0));
	CHECK (corner / 50 < 0.01 && far_only[330 * WIDE + 30][3] < 0.05f, "what is nearer than the lens is set to can be left sharp");
	CHECK (far_only[40 * WIDE + 100][3] > 0.95f && far_only[200 * WIDE + 320][3] < 0.05f, "and what is further is out of focus all the same");
	/* A lens has depth about the distance it is set to. Kept a little short of the box, it has the box sharp when the
	 * box is within that depth, and out of focus when it has none; and what is far off is as far out of focus either way. */
	const float (*deep)[4] = (const float (*)[4])kept[4], (*shallow)[4] = (const float (*)[4])kept[5];
	CHECK (deep[200 * WIDE + 320][3] < 0.05f && shallow[200 * WIDE + 320][3] > 0.2f, "what is a little further than the lens is set to is within its depth");
	CHECK (deep[40 * WIDE + 100][3] > 0.95f && shallow[40 * WIDE + 100][3] > 0.95f, "and what is far off is not");
	/* The lens gets where it is going however little of the way it goes in a frame: three thousand frames, each half
	 * a part in a hundred of the way, from the box out to 300. Kept to three figures it would stop a tenth short. */
	{
		dof_constants_t constants = {{1.0f / WIDE, 1.0f / HIGH}, (float)WIDE / HIGH, 1, focal, 1, 0, 0, 0.005f, 300, 0, 0, 7};
		cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline_layout, 0, 1, &sets[0], 0, NULL);
		vkCmdPushConstants (cmd, step_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
		for (int frame = 0; frame < 3000; ++frame)
		{
			vkCmdDispatch (cmd, 1, 1, 1);
			vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between, 0, NULL, 0, NULL);
		}
		vkCmdCopyImageToBuffer (cmd, lens_image, VK_IMAGE_LAYOUT_GENERAL, lens_read, 1, &(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {1, 1, 1}});
		run (cmd);
		uint16_t *texel;
		OK (vkMapMemory (dev, lens_read_memory, 0, 8, 0, (void **)&texel));
		const float arrived = half (texel[0]) + half (texel[1]);
		vkUnmapMemory (dev, lens_read_memory);
		CHECK (fabsf (arrived - 300) < 0.3f, "the lens gets where it is going a little at a time");
		printf ("three thousand small steps from %.0f toward 300 leave the lens at %.2f\n", (double)SHORT_OF_THE_BOX, arrived);
	}
	/* The points of light are spread into discs: many times as much of the far leaves is lit as was. */
	int lit_plain = 0, lit_lens = 0;
	for (int y = 4; y < 56; ++y)
		for (int x = 4; x < WIDE - 4; ++x)
		{
			if (shown (plain, x, y, 1) > 0.6f) ++lit_plain;
			if (shown (lens, x, y, 1) > 0.6f) ++lit_lens;
		}
	CHECK (lit_plain > 20 && lit_lens > 5 * lit_plain, "the points of light far off are spread into discs");
	printf ("the box's boards differ by %.4f; %d points of the far leaves were lit and %d are\n", boards / 70, lit_plain, lit_lens);
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
