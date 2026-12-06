/* Shadow rays through transmissive triangles, on the selected tracing backend:
 * colour per sheet crossed, opaque blockers, brush entry and exit, the sun's
 * ordered crossing and its limit, and receivers lit on both sides. */
#include "radiance_scene.h"
#include "radiance_lights.h"
#include "radiance_gpu_inputs.h"
#include "radiance_scene_vulkan.h"
#ifdef RC_TEST_HARDWARE
#include "radiance_scene_rt.h"
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { VkBuffer buffer; VkDeviceMemory memory; void *mapped; } readback_t;
/* A sheet over x in [column, column + 2], y in [0, 2] at height z, wound to
 * face up or down. */
static void sheet (rc_scene_t *scene, float column, float z, unsigned material, unsigned flags, bool up)
{
    rc_scene_triangle_t tri = {0};
    for (int i = 0; i < 3; ++i) { tri.position[i][0] = column - 1; tri.position[i][1] = -1; tri.position[i][2] = z; }
    tri.position[up ? 1 : 2][0] += 6; tri.position[up ? 2 : 1][1] += 6;
    tri.metadata[0] = material; tri.metadata[1] = flags;
    assert (RCScene_AppendTriangle (scene, &tri));
}
int main (int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[2], "--gated")) {
        const char *run = getenv("QUIVER_TEST_VULKAN");
        if (!run || strcmp(run, "1")) { puts("Vulkan GPU test disabled: set QUIVER_TEST_VULKAN=1"); return 77; }
    } else assert(argc == 2);
	#ifdef RC_TEST_HARDWARE
	VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
#else
	VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
#endif
	VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	VkInstance instance = VK_NULL_HANDLE;
	assert (vkCreateInstance (&instance_info, NULL, &instance) == VK_SUCCESS);
	uint32_t count = 0; assert (vkEnumeratePhysicalDevices (instance, &count, NULL) == VK_SUCCESS && count);
	VkPhysicalDevice *devices = calloc (count, sizeof (*devices)); assert (devices);
	assert (vkEnumeratePhysicalDevices (instance, &count, devices) == VK_SUCCESS);
	VkPhysicalDevice physical = devices[0]; free (devices);
	VkPhysicalDeviceProperties properties; VkPhysicalDeviceMemoryProperties memory;
	vkGetPhysicalDeviceProperties (physical, &properties); vkGetPhysicalDeviceMemoryProperties (physical, &memory);
	uint32_t family_count = 0; vkGetPhysicalDeviceQueueFamilyProperties (physical, &family_count, NULL);
	VkQueueFamilyProperties *families = calloc (family_count, sizeof (*families)); assert (families);
	vkGetPhysicalDeviceQueueFamilyProperties (physical, &family_count, families);
	uint32_t family;
	for (family = 0; family < family_count; ++family)
		if ((families[family].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
			(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) break;
	assert (family < family_count);
	free (families);
	float priority = 1;
	VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
	VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info};
	#ifdef RC_TEST_HARDWARE
	VkPhysicalDeviceRayQueryFeaturesKHR ray_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
	VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, .pNext = &ray_query};
	VkPhysicalDeviceBufferDeviceAddressFeatures bda = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, .pNext = &acceleration};
	VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &bda};
	vkGetPhysicalDeviceFeatures2 (physical, &features);
	if (!bda.bufferDeviceAddress || !acceleration.accelerationStructure || !ray_query.rayQuery) {
		vkDestroyInstance (instance, NULL); puts ("ray query unsupported: skipped"); return 77;
	}
	/* Enable only the features this test uses. */
	bda.bufferDeviceAddress = VK_TRUE; bda.bufferDeviceAddressCaptureReplay = VK_FALSE; bda.bufferDeviceAddressMultiDevice = VK_FALSE;
	acceleration.accelerationStructure = VK_TRUE; acceleration.accelerationStructureCaptureReplay = VK_FALSE;
	acceleration.accelerationStructureIndirectBuild = VK_FALSE; acceleration.accelerationStructureHostCommands = VK_FALSE;
	acceleration.descriptorBindingAccelerationStructureUpdateAfterBind = VK_FALSE; ray_query.rayQuery = VK_TRUE;
	const char *extensions[] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME};
	device_info.pNext = &bda; device_info.enabledExtensionCount = 3; device_info.ppEnabledExtensionNames = extensions;
#endif
	VkDevice device = VK_NULL_HANDLE; assert (vkCreateDevice (physical, &device_info, NULL, &device) == VK_SUCCESS);
	VkQueue queue; vkGetDeviceQueue (device, family, 0, &queue);
	VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = family};
	VkCommandPool pool = VK_NULL_HANDLE; assert (vkCreateCommandPool (device, &pool_info, NULL, &pool) == VK_SUCCESS);
	VkCommandBufferAllocateInfo cmd_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
	VkCommandBuffer command; assert (vkAllocateCommandBuffers (device, &cmd_info, &command) == VK_SUCCESS);
	readback_t readback = {0};
	VkBufferCreateInfo binfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 1024,
		.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	assert (vkCreateBuffer (device, &binfo, NULL, &readback.buffer) == VK_SUCCESS);
	VkMemoryRequirements req; vkGetBufferMemoryRequirements (device, readback.buffer, &req);
	uint32_t type;
	for (type = 0; type < memory.memoryTypeCount; ++type)
		if ((req.memoryTypeBits & (1u << type)) &&
			(memory.memoryTypes[type].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
			(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
	assert (type < memory.memoryTypeCount);
	VkMemoryAllocateInfo minfo = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = type};
	assert (vkAllocateMemory (device, &minfo, NULL, &readback.memory) == VK_SUCCESS);
	assert (vkBindBufferMemory (device, readback.buffer, readback.memory, 0) == VK_SUCCESS);
	assert (vkMapMemory (device, readback.memory, 0, VK_WHOLE_SIZE, 0, &readback.mapped) == VK_SUCCESS);

    rc_scene_t scene; RCScene_Init(&scene);
    enum { CLEAR = 0, AMBER = 1, GREEN = 2, PALE = 3, T = RC_SCENE_TRANSMISSIVE };
    sheet(&scene,   0, 5, AMBER, T, true);                                  /* one sheet */
    sheet(&scene,  10, 4, AMBER, T, true); sheet(&scene, 10, 6, AMBER, T, false); /* two: either winding */
    sheet(&scene,  20, 5, AMBER, T, true); sheet(&scene, 20, 7, CLEAR, 0, true);  /* then something opaque */
    /* A brush: the ray going up enters the face that looks down and leaves the one that looks up. */
    sheet(&scene,  30, 4, AMBER, T | RC_SCENE_ORIENTED, false); sheet(&scene, 30, 6, AMBER, T | RC_SCENE_ORIENTED, true);
    sheet(&scene,  40, 5, GREEN, T, true);                                  /* the texture colours the light */
    for (int i = 0; i < 8; ++i) sheet(&scene, 50, 1 + i, PALE, T, true);    /* as many as the sun crosses */
    for (int i = 0; i < 9; ++i) sheet(&scene, 60, 1 + i, PALE, T, true);    /* one more */
    sheet(&scene,  70, 5, CLEAR, RC_SCENE_NO_SHADOW, true);                 /* casts no shadow */
    sheet(&scene,  80, 5, CLEAR, RC_SCENE_NO_SHADOW, true); sheet(&scene, 80, 7, CLEAR, 0, true); /* then something that does */
    for (int column = 0; column <= 80; column += 10) sheet(&scene, (float)column, 20, CLEAR, RC_SCENE_SKY, false);
    assert(scene.triangle_count == 37);
    radiance_material_t materials[4] = {0};
    for(int i=0; i<4; ++i) for(int c=0; c<4; ++c) materials[i].albedo_alpha[c]=1;
    materials[AMBER].layers_flags[3] = 255u | 128u << 8 | 0u << 16 | 128u << 24;
    materials[GREEN].layers_flags[3] = 0x00ffffffu;
    materials[GREEN].layers_flags[2] = RADIANCE_MATERIAL_ALBEDO_TEXTURE;
    materials[GREEN].albedo_rect[0] = 1; materials[GREEN].albedo_rect[2] = materials[GREEN].albedo_rect[3] = 1;
    materials[PALE].layers_flags[3] = 250u | 250u << 8 | 250u << 16;
    uint8_t pixels[8]={255,255,255,255, 0,255,0,255};
    radiance_light_t light={0};
    light.position_radius[0] = 100.5f; light.position_radius[1] = .5f; light.position_radius[2] = 10; light.position_radius[3] = 350;
    light.color_intensity[0] = light.color_intensity[1] = light.color_intensity[2] = light.color_intensity[3] = 1;
    light.metadata[2] = RADIANCE_LIGHT_SOURCE_LEGACY_DYNAMIC;
    assert(RCScene_Build(&scene));
    rc_scene_vk_t gpu_scene;
#ifdef RC_TEST_HARDWARE
    const bool hardware = true;
    rc_scene_rt_t rt; assert(RCSceneRT_Create(&rt,physical,device,2));
#else
    const bool hardware = false;
#endif
    assert(RCSceneVk_Create(&gpu_scene,device,&memory,&properties.limits,2,hardware));
    assert(RCSceneVk_UpdateSplit(&gpu_scene,0,&scene));
    radiance_gpu_inputs_t inputs;
    assert(RadianceInputs_Create(&inputs,physical,device,&memory,&properties.limits,2));
    const uint32_t offsets[]={0,1}, indices[]={0};
    radiance_input_snapshot_t snapshot={.lights=&light,.light_count=1,.materials=materials,.material_count=4,
       .grid_offsets=offsets,.grid_offset_count=2,.grid_indices=indices,.grid_index_count=1,
       .atlas_rgba=pixels,.atlas_width=2,.atlas_height=1,.atlas_layers=1,.atlas_page_layers={1}};
    snapshot.parameters.counts[0]=1; snapshot.parameters.counts[1]=4; snapshot.parameters.counts[2]=1;
    assert(RadianceInputs_Update(&inputs,0,&snapshot));
	VkDescriptorSetLayoutBinding output_binding = {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
	VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = 1, .pBindings = &output_binding};
	VkDescriptorSetLayout output_layout; assert (vkCreateDescriptorSetLayout (device, &layout_info, NULL, &output_layout) == VK_SUCCESS);
	VkDescriptorPoolSize output_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
	VkDescriptorPoolCreateInfo dp_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &output_size};
	VkDescriptorPool output_pool; assert (vkCreateDescriptorPool (device, &dp_info, NULL, &output_pool) == VK_SUCCESS);
	VkDescriptorSetAllocateInfo ds_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = output_pool, .descriptorSetCount = 1, .pSetLayouts = &output_layout};
	VkDescriptorSet output_set; assert (vkAllocateDescriptorSets (device, &ds_info, &output_set) == VK_SUCCESS);
	VkDescriptorBufferInfo output_buffer = {readback.buffer, 0, 1024};
	VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = output_set, .dstBinding = 0,
		.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &output_buffer};
	vkUpdateDescriptorSets (device, 1, &write, 0, NULL);
	VkDescriptorSetLayout layouts[] = {output_layout, hardware ? gpu_scene.hardware_layout : gpu_scene.software_layout, inputs.layout};
	VkPipelineLayoutCreateInfo pl_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 3, .pSetLayouts = layouts};
	VkPipelineLayout pipeline_layout; assert (vkCreatePipelineLayout (device, &pl_info, NULL, &pipeline_layout) == VK_SUCCESS);
	FILE *file = fopen (argv[1], "rb"); assert (file); assert (fseek (file, 0, SEEK_END) == 0);
	long shader_size = ftell (file); assert (shader_size > 0 && shader_size % 4 == 0); rewind (file);
	uint32_t *shader_bytes = malloc ((size_t)shader_size); assert (shader_bytes);
	assert (fread (shader_bytes, 1, (size_t)shader_size, file) == (size_t)shader_size); fclose (file);
	VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = (size_t)shader_size, .pCode = shader_bytes};
	VkShaderModule module; assert (vkCreateShaderModule (device, &module_info, NULL, &module) == VK_SUCCESS); free (shader_bytes);
	VkComputePipelineCreateInfo cp_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
			.module = module, .pName = "main"}, .layout = pipeline_layout};
	VkPipeline pipeline; assert (vkCreateComputePipelines (device, VK_NULL_HANDLE, 1, &cp_info, NULL, &pipeline) == VK_SUCCESS);

    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    assert(vkBeginCommandBuffer(command,&begin)==VK_SUCCESS);
    assert(RadianceInputs_RecordUpload(&inputs,0,command));
#ifdef RC_TEST_HARDWARE
    assert(RCSceneRT_BuildSplit(&rt,0,&scene,scene.triangle_count,1,command));
    assert(RCSceneVk_SetAcceleration(&gpu_scene,0,RCSceneRT_Acceleration(&rt,0)));
#endif
    VkDescriptorSet sets[]={output_set,RCSceneVk_Descriptor(&gpu_scene,0,hardware),RadianceInputs_Descriptor(&inputs,0)};
    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline_layout,0,3,sets,0,NULL);
    vkCmdDispatch(command,1,1,1);
    VkMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,NULL,0,NULL);
    assert(vkEndCommandBuffer(command)==VK_SUCCESS);
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&command};
    assert(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE)==VK_SUCCESS);
#ifdef RC_TEST_HARDWARE
    RCSceneRT_Submitted(&rt,0);
#endif
    RadianceInputs_MarkSubmitted(&inputs,0);
    assert(vkQueueWaitIdle(queue)==VK_SUCCESS);
    const float (*observed)[4]=readback.mapped;
    const float amber[3] = {1, 128.0f / 255.0f, 0}, pale = 250.0f / 255.0f;
#define NEAR(slot, r, g, b) (fabsf (observed[slot][0] - (r)) < 1e-5f && fabsf (observed[slot][1] - (g)) < 1e-5f && fabsf (observed[slot][2] - (b)) < 1e-5f)
    for (int i = 0; i < 21; ++i) printf ("%2d: %g %g %g %g\n", i, observed[i][0], observed[i][1], observed[i][2], observed[i][3]);
    /* A local light (slots 0-6) and the sun (7-13), one column each. */
    for (int sun = 0; sun < 2; ++sun)
    {
        const int base = sun * 7;
        assert (NEAR (base + 0, amber[0], amber[1], amber[2]));
        assert (NEAR (base + 1, amber[0], amber[1] * amber[1], 0));
        assert (NEAR (base + 2, 0, 0, 0));
        assert (NEAR (base + 3, amber[0], amber[1], amber[2]));
        assert (NEAR (base + 4, 0, 1, 0));
        const float eight = powf (pale, 8);
        assert (NEAR (base + 5, eight, eight, eight));
        /* Local rays cross whatever lies between; the sun's ordered walk stops. */
        const float nine = sun ? 0 : powf (pale, 9);
        assert (NEAR (base + 6, nine, nine, nine));
    }
    /* Every other query still meets the sheet as a surface. */
    assert (fabsf (observed[14][0] - 5) < 1e-5f && observed[14][1] == AMBER && ((unsigned)observed[14][2] & RC_SCENE_TRANSMISSIVE));
    /* It reflects what it does not let through. */
    assert (fabsf (observed[14][3] - 127.0f / 255.0f) < 1e-5f);
    /* A receiver turned away from the light: dark, unless it is lit on both sides. */
    assert (observed[15][0] == 0 && observed[15][1] > 1e-3f && observed[15][1] == observed[15][2]);
    /* The old yes/no question: anything crossing counts as visible. */
    assert (observed[15][3] == 1 + 2 * 0 + 4);
    /* A surface that casts no shadow lets a light's ray and the sun's by untouched (16, 18); what is behind it still blocks (17, 19). */
    assert (NEAR (16, 1, 1, 1) && NEAR (18, 1, 1, 1));
    assert (NEAR (17, 0, 0, 0) && NEAR (19, 0, 0, 0));
    /* Every other query still meets it as a surface. */
    assert (fabsf (observed[20][0] - 5) < 1e-5f && observed[20][1] == CLEAR && ((unsigned)observed[20][2] & RC_SCENE_NO_SHADOW));
#undef NEAR
    vkDestroyPipeline(device,pipeline,NULL); vkDestroyShaderModule(device,module,NULL);
    vkDestroyPipelineLayout(device,pipeline_layout,NULL);
    vkDestroyDescriptorPool(device,output_pool,NULL); vkDestroyDescriptorSetLayout(device,output_layout,NULL);
    RadianceInputs_Destroy(&inputs); RCSceneVk_Destroy(&gpu_scene);
#ifdef RC_TEST_HARDWARE
    RCSceneRT_Destroy(&rt);
#endif
    RCScene_Clear(&scene);
    vkUnmapMemory(device,readback.memory); vkDestroyBuffer(device,readback.buffer,NULL); vkFreeMemory(device,readback.memory,NULL);
    vkDestroyCommandPool(device,pool,NULL); vkDestroyDevice(device,NULL); vkDestroyInstance(instance,NULL);
    puts(hardware ? "PASS: transmissive shadow rays through ray-query" : "PASS: transmissive shadow rays through software BVH");
    return 0;
}
