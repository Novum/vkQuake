/* The glow about what is bright and AgX, on a Vulkan device: a picture with
 * more light in it than a screen can show goes through Shaders/post_bloom.comp
 * as the game runs it and is then shown. With QUIVER_VOLUME_PICTURES set to a
 * directory the pictures are written there, to be looked at. */
#include "volume_gpu_test.h"

enum
{
	WIDE = 640,
	HIGH = 360,
	LEVELS = 6
};

typedef struct
{
	float source_texel[2], source_level;
	int	  step;
	float threshold, knee;
} bloom_constants_t;

static float shown_at (const float (*points)[4], int x, int y, int channel)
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
	/* A dark room, as a screen is sent it and brighter: a lamp's face, a small very bright light, a bar of
	 * strong red, a grey card, and down the left side a strip of greys from black to four times white. */
	static uint16_t scene[WIDE * HIGH * 4];
	for (int y = 0; y < HIGH; ++y)
		for (int x = 0; x < WIDE; ++x)
		{
			float c[3] = {0.05f + 0.04f * (float)y / HIGH, 0.05f + 0.03f * (float)y / HIGH, 0.06f};
			if (x < 40) c[0] = c[1] = c[2] = 4.0f * (float)y / (HIGH - 1);
			if (x >= 200 && x < 300 && y >= 80 && y < 130) c[0] = 3.0f, c[1] = 2.6f, c[2] = 1.8f;
			if ((x - 480) * (x - 480) + (y - 100) * (y - 100) < 16) c[0] = c[1] = c[2] = 8.0f;
			if (x >= 380 && x < 600 && y >= 240 && y < 260) c[0] = 4.0f, c[1] = 0.2f, c[2] = 0.2f;
			if (x >= 100 && x < 180 && y >= 220 && y < 300) c[0] = c[1] = c[2] = 0.5f;
			for (int k = 0; k < 3; ++k)
				scene[(y * WIDE + x) * 4 + k] = half_of (c[k]);
			scene[(y * WIDE + x) * 4 + 3] = half_of (1);
		}
	VkImage		   scene_image = image_of (WIDE, HIGH, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	VkDeviceMemory staging_memory;
	VkBuffer	   staging = buffer_of (sizeof (scene), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging_memory);
	void		  *mapped;
	OK (vkMapMemory (dev, staging_memory, 0, sizeof (scene), 0, &mapped));
	memcpy (mapped, scene, sizeof (scene));
	vkUnmapMemory (dev, staging_memory);
	const int bloom_wide = WIDE / 2, bloom_high = HIGH / 2;
	VkImage	  bloom_image = image_of (bloom_wide, bloom_high, LEVELS, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
	VkCommandBuffer cmd = begin ();
	layout_to (cmd, scene_image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdCopyBufferToImage (
		cmd, staging, scene_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {WIDE, HIGH, 1}});
	layout_to (cmd, scene_image, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	layout_to (cmd, bloom_image, LEVELS, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
	run (cmd);
	const VkImageView scene_view = view_of (scene_image, 0, 1), bloom_all = view_of (bloom_image, 0, LEVELS);
	VkImageView		  bloom_level[LEVELS];
	for (int i = 0; i < LEVELS; ++i)
		bloom_level[i] = view_of (bloom_image, i, 1);
	VkSampler clamp;
	OK (vkCreateSampler (
		dev,
		&(VkSamplerCreateInfo){.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
			.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = VK_LOD_CLAMP_NONE},
		NULL, &clamp));

	/* The glow's steps, as the game has them: something to read and a level to write. */
	VkDescriptorSetLayout step_layout, show_layout;
	OK (vkCreateDescriptorSetLayout (
		dev,
		&(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
			.pBindings = (VkDescriptorSetLayoutBinding[]){{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
				{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}}},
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
		&(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = LEVELS + 2, .poolSizeCount = 3,
			.pPoolSizes = (VkDescriptorPoolSize[]){{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, LEVELS + 3}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LEVELS + 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}},
		NULL, &sets_pool));
	VkDescriptorSet steps[LEVELS + 1], show;
	for (int i = 0; i <= LEVELS; ++i)
	{
		OK (vkAllocateDescriptorSets (
			dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 1, .pSetLayouts = &step_layout},
			&steps[i]));
		/* The first reads the picture and writes the largest level; the rest read the glow and write a level each. */
		vkUpdateDescriptorSets (
			dev, 2,
			(VkWriteDescriptorSet[]){
				{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = steps[i], .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					.pImageInfo = &(VkDescriptorImageInfo){clamp, i ? bloom_all : scene_view, i ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
				{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = steps[i], .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
					.pImageInfo = &(VkDescriptorImageInfo){VK_NULL_HANDLE, bloom_level[i ? i - 1 : 0], VK_IMAGE_LAYOUT_GENERAL}}},
			0, NULL);
	}
	const VkDeviceSize picture_size = (VkDeviceSize)WIDE * HIGH * 16;
	VkDeviceMemory	   picture_memory;
	VkBuffer		   picture = buffer_of (picture_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &picture_memory);
	OK (vkAllocateDescriptorSets (
		dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = sets_pool, .descriptorSetCount = 1, .pSetLayouts = &show_layout}, &show));
	vkUpdateDescriptorSets (
		dev, 3,
		(VkWriteDescriptorSet[]){
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = show, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){clamp, scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = show, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				.pImageInfo = &(VkDescriptorImageInfo){clamp, bloom_all, VK_IMAGE_LAYOUT_GENERAL}},
			{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = show, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				.pBufferInfo = &(VkDescriptorBufferInfo){picture, 0, picture_size}}},
		0, NULL);
	VkPipelineLayout step_pipeline_layout, show_pipeline_layout;
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &step_layout, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (bloom_constants_t)}},
		NULL, &step_pipeline_layout));
	OK (vkCreatePipelineLayout (
		dev,
		&(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &show_layout, .pushConstantRangeCount = 1,
			.pPushConstantRanges = &(VkPushConstantRange){VK_SHADER_STAGE_COMPUTE_BIT, 0, 36}},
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

	/* The glow: the bright part at half size, each size half the last, and back up. */
	cmd = begin ();
	vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline);
	const VkMemoryBarrier between = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
	for (int pass = 0; pass < 2 * LEVELS - 1; ++pass)
	{
		const int step = pass == 0 ? 0 : pass < LEVELS ? 1 : 2, target = pass < LEVELS ? pass : 2 * LEVELS - 2 - pass;
		const int source = step == 0 ? 0 : step == 1 ? target - 1 : target + 1;
		const bloom_constants_t constants = {{1.0f / (float)(step == 0 ? WIDE : bloom_wide >> source), 1.0f / (float)(step == 0 ? HIGH : bloom_high >> source)}, (float)source, step, 0.85f, 0.5f};
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step_pipeline_layout, 0, 1, &steps[step == 0 ? 0 : target + 1], 0, NULL);
		vkCmdPushConstants (cmd, step_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (constants), &constants);
		vkCmdDispatch (cmd, (uint32_t)((bloom_wide >> target) + 7) / 8, (uint32_t)((bloom_high >> target) + 7) / 8, 1);
		vkCmdPipelineBarrier (cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between, 0, NULL, 0, NULL);
	}
	run (cmd);

	const char *where = getenv ("QUIVER_VOLUME_PICTURES");
	static float kept[7][WIDE * HIGH][4];
	for (int shown = 0; shown < 7; ++shown)
	{
		/* 0: cut off at what a screen has, no glow. 1: the same with the glow. 2: AgX with the glow. 3: AgX with more contrast and colour.
		 * 4: as 2, and the lens throws the bright part of the picture back across it. 5: as 4, thrown back soft. 6: as 4, bent as a Panini picture is. */
		const struct
		{
			int32_t size[2];
			float	bloom, exposure;
			int32_t tonemap;
			float	ghost, ghost_least, ghost_blur, ghost_panini;
		} push = {{WIDE, HIGH}, shown ? 0.15f / 2.64f : 0.0f, 1.0f, shown < 2 ? 0 : shown >= 4 ? 1 : shown - 1, /* as the game has it: six sizes, each 0.65 of the last */
				  shown >= 4 ? 0.3f : 0.0f, 1.0f - powf (0.85f, 2.2f),													/* and only what is brighter than white is thrown back */
				  shown == 5 ? 2.0f : 0.0f, shown == 6 ? 1.0f : 0.0f};
		cmd = begin ();
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, show_pipeline);
		vkCmdBindDescriptorSets (cmd, VK_PIPELINE_BIND_POINT_COMPUTE, show_pipeline_layout, 0, 1, &show, 0, NULL);
		vkCmdPushConstants (cmd, show_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (push), &push);
		vkCmdDispatch (cmd, WIDE / 8, HIGH / 8, 1);
		vkCmdPipelineBarrier (
			cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
			&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
		run (cmd);
		float (*points)[4];
		OK (vkMapMemory (dev, picture_memory, 0, picture_size, 0, (void **)&points));
		memcpy (kept[shown], points, sizeof (kept[shown]));
		if (where)
		{
			char name[32];
			snprintf (name, sizeof (name), "post%d", shown);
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
	const float (*plain)[4] = (const float (*)[4])kept[0], (*glowing)[4] = (const float (*)[4])kept[1], (*agx)[4] = (const float (*)[4])kept[2], (*punchy)[4] = (const float (*)[4])kept[3];
	for (int i = 0; i < WIDE * HIGH; ++i)
		for (int shown = 0; shown < 7; ++shown)
			if (!isfinite (kept[shown][i][0] + kept[shown][i][1] + kept[shown][i][2]) || kept[shown][i][0] < 0 || kept[shown][i][0] > 1.0001f)
			{
				CHECK (false, "every point is a colour a screen can show");
				i = WIDE * HIGH;
				break;
			}
	/* The glow is about what is bright: next to the lamp's face it is lighter than without, and it falls off away
	 * from it; far from anything bright there is none to speak of; and what is merely lit does not glow. */
	const float beside = shown_at (glowing, 310, 105, 0) - shown_at (plain, 310, 105, 0), further = shown_at (glowing, 345, 105, 0) - shown_at (plain, 345, 105, 0);
	CHECK (beside > 0.05f && further > 0.005f && further < beside, "there is a glow about the lamp's face, less the further from it");
	CHECK (shown_at (glowing, 620, 340, 0) - shown_at (plain, 620, 340, 0) < 0.25f * beside, "and far from anything bright next to none");
	CHECK (shown_at (glowing, 190, 260, 0) - shown_at (plain, 190, 260, 0) < 0.03f, "a grey card does not glow");
	/* Cut off, the greys are all white from a quarter of the way down the strip. AgX keeps them apart: each is
	 * lighter than the one above it right to the bottom, and none is quite white. */
	CHECK (shown_at (plain, 20, 120, 0) > 0.999f && shown_at (plain, 20, 350, 0) > 0.999f, "cut off, everything brighter than white is white");
	bool rising = true;
	for (int y = 8; y < HIGH - 8; y += 8)
		if (shown_at (agx, 20, y + 8, 1) < shown_at (agx, 20, y, 1) - 0.002f) rising = false;
	CHECK (rising && shown_at (agx, 20, 350, 1) > shown_at (agx, 20, 120, 1) + 0.05f && shown_at (agx, 20, 350, 1) < 0.999f, "AgX keeps the brightest greys apart");
	/* What is of middling brightness is about where it was. */
	CHECK (fabsf (shown_at (agx, 140, 260, 1) - 0.5f) < 0.08f, "AgX leaves a middling grey where it was");
	/* Strong red, cut off, is the screen's own red. AgX lets it go toward white. */
	CHECK (shown_at (plain, 500, 250, 1) < 0.3f && shown_at (agx, 500, 250, 1) > shown_at (plain, 500, 250, 1) + 0.15f, "AgX lets a bright colour go pale");
	/* With more contrast and colour the same red has more colour, and a dark grey is darker. */
	CHECK (shown_at (punchy, 500, 250, 0) - shown_at (punchy, 500, 250, 1) > shown_at (agx, 500, 250, 0) - shown_at (agx, 500, 250, 1), "the punchy look has more colour");
	CHECK (shown_at (punchy, 20, 16, 1) < shown_at (agx, 20, 16, 1), "and more contrast");
	/* The lens throws the bright part of the picture back through the middle of the frame. The lamp's face is up
	 * and to the left of the middle: there is its shape down and to the right, as far the other side, in its own
	 * colour, and with its own edges. Where the place opposite is dark nothing is added; and a grey card, which
	 * is lit and no more, is not thrown back at all. */
	const float (*thrown)[4] = (const float (*)[4])kept[4];
	const int	lamp_x = WIDE - 1 - 250, lamp_y = HIGH - 1 - 89; /* opposite a place on the lamp's face, clear of the red bar */
	const float back = shown_at (thrown, lamp_x, lamp_y, 0) - shown_at (agx, lamp_x, lamp_y, 0);
	CHECK (back > 0.08f, "the lamp's face is thrown back opposite it");
	CHECK (shown_at (thrown, lamp_x, lamp_y, 0) > shown_at (thrown, lamp_x, lamp_y, 2) + 0.01f, "in its own colour: more red than blue");
	CHECK (shown_at (thrown, lamp_x - 80, lamp_y, 0) - shown_at (agx, lamp_x - 80, lamp_y, 0) < 0.25f * back &&
			   shown_at (thrown, lamp_x, lamp_y + 45, 0) - shown_at (agx, lamp_x, lamp_y + 45, 0) < 0.25f * back,
		   "with its own edges: beside it and below it there is next to nothing");
	CHECK (fabsf (shown_at (thrown, 350, 40, 1) - shown_at (agx, 350, 40, 1)) < 0.01f, "where the place opposite is dark nothing is added");
	CHECK (fabsf (shown_at (thrown, WIDE - 1 - 140, HIGH - 1 - 260, 1) - shown_at (agx, WIDE - 1 - 140, HIGH - 1 - 260, 1)) < 0.01f, "a grey card is not thrown back");
	printf ("opposite the lamp the lens throws back %.3f\n", back);
	/* Thrown back soft, it is still there, and it has run over its own edge: a little way beside it there is light
	 * where there was none. */
	const float (*soft)[4] = (const float (*)[4])kept[5], (*bent)[4] = (const float (*)[4])kept[6];
	const int	edge_x = WIDE - 1 - 200 + 4; /* four points past the side of the lamp's face as it is thrown back */
	CHECK (shown_at (soft, lamp_x, lamp_y, 0) - shown_at (agx, lamp_x, lamp_y, 0) > 0.05f, "thrown back soft, the lamp's face is still there");
	CHECK (shown_at (soft, edge_x, lamp_y, 0) - shown_at (agx, edge_x, lamp_y, 0) > shown_at (thrown, edge_x, lamp_y, 0) - shown_at (agx, edge_x, lamp_y, 0) + 0.01f,
		   "and has run over its own edge");
	/* Bent as a Panini picture is, with the sides of the frame where they were, what is thrown back is larger about
	 * the middle of the frame: the lamp's face reaches a place beside and below where it ended. */
	CHECK (shown_at (thrown, 452, 285, 0) - shown_at (agx, 452, 285, 0) < 0.02f && shown_at (bent, 452, 285, 0) - shown_at (agx, 452, 285, 0) > 0.08f,
		   "bent as a Panini picture is, the lamp's face reaches further from the middle");
	CHECK (fabsf (shown_at (bent, 350, 40, 1) - shown_at (agx, 350, 40, 1)) < 0.01f, "and still nothing is added where the place opposite is dark");
	printf ("beside the lamp the glow adds %.3f, further off %.3f; a middling grey is shown at %.3f, four times white at %.3f\n", beside, further, shown_at (agx, 140, 260, 1), shown_at (agx, 20, 350, 1));
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
