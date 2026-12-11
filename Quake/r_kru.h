#ifndef R_KRU_H
#define R_KRU_H

typedef struct
{
	float inverse_view_projection[16];
	float previous_view_projection[16];
	float jitter[2];
	int32_t viewport[4];
	float near_plane;
	qboolean previous_valid;
	qboolean stationary;
} kru_camera_t;

#define R_KRU_MAX_OBJECT_MOTIONS 8192u
typedef struct
{
	float current_to_previous[16];
	uint32_t token;
	uint32_t padding[3];
} kru_object_motion_t;

qboolean R_KRU_Active (void);
const kru_camera_t *R_KRU_GetCamera (uint32_t frame);
void R_KRU_InvalidateCamera (void);
uint32_t R_KRU_TrackObject (const entity_t *entity, const void *geometry, const float transform[16], int pose_a, int pose_b, float blend);
void R_KRU_RecordObjectDraw (uint32_t object, uint32_t token);
uint32_t R_KRU_CopyObjectMotions (uint32_t frame, kru_object_motion_t *out, uint32_t capacity, uint32_t *first_dynamic_token);

qboolean R_KRU_Create (VkImageView scene, VkImage depth, VkImageView depth_view, int render_width, int render_height, int width, int height);
void R_KRU_Destroy (void);
void R_KRU_Record (cb_context_t *cbx, VkImage scene, uint32_t frame, qboolean allow_history);
VkDescriptorSet R_KRU_DisplaySet (uint32_t frame);
VkQueryPool GL_GPUKRUQueries (uint32_t *first_query);

#endif
