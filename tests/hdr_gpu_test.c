/* Light brighter than white for an HDR10 screen, on a Vulkan device: the shaders the game sends its picture
 * through, against the same in C (Quake/hdr_output.c) and against the picture an ordinary screen is sent. */
#include "volume_gpu_test.h"
#include "hdr_output.h"

enum
{
	GREYS = 64,
	RESULTS = GREYS + 8
};

int main (int argc, char **argv)
{
	assert (argc == 2 || (argc == 3 && strcmp (argv[2], "--gated") == 0));
	if (argc == 3 && !getenv ("QUIVER_TEST_VULKAN"))
	{
		puts ("SKIP: set QUIVER_TEST_VULKAN to enable Vulkan tests");
		return 77;
	}
	setup ();
	const VkDeviceSize size = RESULTS * 16;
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
	vkCmdDispatch (cmd, 1, 1, 1);
	vkCmdPipelineBarrier (
		cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
		&(VkMemoryBarrier){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
	run (cmd);
	const float (*r)[4];
	OK (vkMapMemory (dev, memory, 0, size, 0, (void **)&r));

	bool passed = true;
#define CHECK(condition, what) \
	if (!(condition)) \
	{ \
		printf ("FAIL: %s\n", what); \
		passed = false; \
	}
	const float white = 203, most = 1000, headroom = most / white, top = powf (headroom, 1 / 2.2f);
	/* The greys. Up to twice middle grey a screen with headroom is sent what an ordinary one is: the picture is the
	 * same picture. Above that it is sent more, and more the brighter the light, and never more than it has. A screen
	 * with no headroom to speak of is sent the ordinary picture all the way. */
	bool same_below = true, more_above = true, rises = true, within = true, plain_without = true, sound = true;
	float last = -1, at_white = 0, at_most = 0;
	for (int i = 0; i < GREYS; ++i)
	{
		const float ordinary = r[i][0], wide = r[i][1], none = r[i][2], light = r[i][3];
		if (!isfinite (ordinary + wide + none)) sound = false;
		if (light <= 0.34f && fabsf (wide - ordinary) > 0.004f) same_below = false;
		if (light >= 0.5f && wide <= ordinary) more_above = false;
		if (wide < last - 1e-4f) rises = false;
		if (wide > top + 1e-3f || wide < 0) within = false;
		if (fabsf (none - ordinary) > 0.004f) plain_without = false;
		last = wide;
		if (fabsf (light - 2.9f) < 0.3f) at_white = wide;
		if (i == GREYS - 1) at_most = wide;
	}
	CHECK (sound, "every grey is a number");
	CHECK (same_below, "what is no brighter than twice middle grey is as an ordinary screen is sent it");
	CHECK (more_above && rises && within, "what is brighter is sent as more, the brighter the more, and within what the screen has");
	CHECK (plain_without, "a screen with no more than white is sent the ordinary picture");
	/* What an ordinary screen shows as all but white is a little over white here, and fifty times white is most of the way to the top. */
	CHECK (at_white > 1.02f && at_white < 0.75f * top, "the light an ordinary screen has as white is a little over white");
	CHECK (at_most > 0.9f * top, "the brightest light is near the most the screen has");
	printf ("light 2.9 is sent as %.3f and light 50 as %.3f; the screen has %.3f\n", at_white, at_most, top);

	/* A strong red far brighter than white. An ordinary screen has no room for it but toward white: its green is a
	 * good part of its red. With headroom it is brighter and is red still. */
	const float *plain = r[GREYS], *red = r[GREYS + 1], *punchy = r[GREYS + 2];
	CHECK (red[0] > 1.2f * plain[0] && red[1] / red[0] < 0.8f * plain[1] / plain[0], "a bright colour is brighter and keeps more of itself");
	CHECK (isfinite (punchy[0] + punchy[1] + punchy[2]) && punchy[0] <= top + 1e-3f && punchy[0] >= red[0] - 1e-3f && punchy[1] >= 0, "with more contrast it is within the screen still");
	printf ("a strong red: %.3f %.3f %.3f on an ordinary screen, %.3f %.3f %.3f with headroom\n", plain[0], plain[1], plain[2], red[0], red[1], red[2]);

	/* What the screen is sent, against the same in C. White is 203 nits in all three; an ordinary screen's red is that
	 * red in the wider colours; four times white as light is 812 nits; and nothing is more than the most. */
	const float *sent_white = r[GREYS + 3], *sent_red = r[GREYS + 4], *sent_four = r[GREYS + 5], *sent_over = r[GREYS + 6], *sent_none = r[GREYS + 7];
	float		 wide[3];
	bool		 agree = true;
	for (int c = 0; c < 3; ++c)
	{
		if (fabsf (sent_white[c] - HdrOutput_Signal (white)) > 0.002f) agree = false;
		if (fabsf (sent_four[c] - HdrOutput_Signal (4 * white)) > 0.002f) agree = false;
		if (fabsf (sent_over[c] - HdrOutput_Signal (most)) > 0.002f) agree = false;
		if (sent_none[c] > 0.001f) agree = false;
	}
	HdrOutput_Wide ((const float[3]){white, 0, 0}, wide);
	for (int c = 0; c < 3; ++c)
		if (fabsf (sent_red[c] - HdrOutput_Signal (wide[c])) > 0.002f) agree = false;
	CHECK (agree, "what the screen is sent is what the standards have for that light");
	CHECK (fabsf (sent_white[1] - 0.5807f) < 0.002f, "white is 58 parts in a hundred of the curve");
	printf ("white is sent as %.4f, four times white as %.4f, the most as %.4f\n", sent_white[1], sent_four[1], sent_over[1]);
	vkUnmapMemory (dev, memory);
	puts (passed ? "PASS" : "FAILED");
	return passed ? 0 : 1;
}
