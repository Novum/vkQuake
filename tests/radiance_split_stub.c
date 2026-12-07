/* No-op Split Radiance Cascades for receiver unit tests, which stub Vulkan. */
#include "radiance_split.h"
#include <string.h>
bool RCSplit_CreatePipelines (rc_split_pipelines_t *out, VkPhysicalDevice physical, VkDevice device, VkPipelineCache cache,
	VkDescriptorSetLayout direct, VkDescriptorSetLayout radiance, bool hardware)
{ (void)out; (void)physical; (void)device; (void)cache; (void)direct; (void)radiance; (void)hardware; return false; }
void RCSplit_DestroyPipelines (rc_split_pipelines_t *pipelines) { if (pipelines) memset (pipelines, 0, sizeof (*pipelines)); }
void RCSplit_SetParams (const rc_split_params_t *params) { (void)params; }
void RCSplit_ForgetHistory (void) {}
void RCSplit_SetPipelines (const struct rc_split_pipelines_s *pipelines) { (void)pipelines; }
bool RCSplit_Record (VkCommandBuffer command, VkDescriptorSet direct_set, VkDescriptorSet radiance_set, uint32_t width, uint32_t height,
	const float inverse_view_projection[16], const int32_t viewport[4], float divisor)
{ (void)command; (void)direct_set; (void)radiance_set; (void)width; (void)height; (void)inverse_view_projection; (void)viewport; (void)divisor; return false; }
bool RCSplit_Recorded (void) { return false; }
void RCSplit_Shutdown (void) {}
void RCSplit_Timings (float out[RC_SPLIT_TIMESTAMPS - 1]) { memset (out, 0, sizeof (float) * (RC_SPLIT_TIMESTAMPS - 1)); }
void RCSplit_Counts (uint32_t out[6]) { memset (out, 0, sizeof (uint32_t) * 6); }
