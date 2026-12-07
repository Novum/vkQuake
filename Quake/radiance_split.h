/* Split Radiance Cascades indirect lighting (r_radiance 2).
 * Freeman, Sannikov, Pitt-Francis, "Split Radiance Cascades: Real-Time Global
 * Illumination via Sparse Radiance Probes" (2026). See
 * Shaders/radiance_split_common.glsl for the algorithm.
 *
 * The passes run inside the receiver compute work, right after the receiver
 * direct pass, and write the receivers' indirect image and its status bit.
 * Pipelines belong to a receiver slot; the probe buffers are shared, because
 * all passes of a frame are recorded into one command buffer after a full
 * barrier. Capacities must match Shaders/radiance_split_resources.glsl. */
#ifndef RADIANCE_SPLIT_H
#define RADIANCE_SPLIT_H
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#define RC_SPLIT_CASCADES 4u
#define RC_SPLIT_SLOTS 131072u
#define RC_SPLIT_PROBES 46080u            /* 32768 + 8192 + 4096 + 1024 */
#define RC_SPLIT_PROBES0 32768u
#define RC_SPLIT_RECORDS 6291456u         /* sum of probes * directions per cascade */
#define RC_SPLIT_IRRADIANCE_TEXELS 36u
#define RC_SPLIT_MAX_PIXELS (3840u * 2160u)
/* GPU timing points: start, build, trace, merge, irradiance, shade. */
#define RC_SPLIT_TIMESTAMPS 6u

typedef struct rc_split_pipelines_s
{
	VkDevice device;
	VkPhysicalDevice physical;
	VkPipelineLayout layout;
	VkPipeline build, trace, resolve;
	bool hardware;
} rc_split_pipelines_t;

typedef struct
{
	float camera[3];
	float spacing;      /* base probe spacing (LOD 0, cascade 0), world units */
	float t0;           /* cascade 0 ray length in units of probe spacing */
	float length_scale; /* l: ray length growth per cascade */
	float lod_cells;    /* LOD L covers Chebyshev distances below lod_cells * spacing * 2^(L + 1) */
	float ray_offset;   /* ray start offset along the receiver normal */
	uint32_t stride;    /* one ray per stride x stride pixels, rotating each frame */
	uint32_t ray_cap;   /* most rays per cascade 0 probe, chosen at random among its pixels (0: no cap) */
	uint32_t frame;
	bool sampled_lights; /* one importance-sampled shadow ray per off-screen hit instead of one per light */
	bool bounce;         /* hits add last frame's irradiance (multiple bounces) */
	float history;       /* how much of last frame's light a cascade 0 direction keeps, 0 to 0.98 */
	bool enabled;
} rc_split_params_t;

/* Optional: false leaves the slot usable without r_radiance 2. direct is the
 * receiver direct-pass image set layout; radiance the combined receiver set. */
bool RCSplit_CreatePipelines (rc_split_pipelines_t *out, VkPhysicalDevice physical, VkDevice device, VkPipelineCache cache,
	VkDescriptorSetLayout direct, VkDescriptorSetLayout radiance, bool hardware);
void RCSplit_DestroyPipelines (rc_split_pipelines_t *pipelines);
/* Frame parameters (engine) and pipelines (receiver frame recorder) for the
 * next receiver recording. Disabled parameters or NULL pipelines skip it. */
void RCSplit_SetParams (const rc_split_params_t *params);
/* The next recording takes nothing from the frames before it (a new map). */
void RCSplit_ForgetHistory (void);
void RCSplit_SetPipelines (const struct rc_split_pipelines_s *pipelines);
/* Records every pass. Call outside a render pass after the receiver direct
 * dispatch, with the direct set's images in their direct-pass layouts. */
bool RCSplit_Record (VkCommandBuffer command, VkDescriptorSet direct_set, VkDescriptorSet radiance_set,
	uint32_t width, uint32_t height, const float inverse_view_projection[16], const int32_t viewport[4], float divisor);
/* Mean GPU ms of build, trace, merge, irradiance and shade over the last
 * 32 timed frames (zero until then). */
void RCSplit_Timings (float out[RC_SPLIT_TIMESTAMPS - 1]);
/* Last read-back counters: probes inserted per cascade (including those past
 * capacity), rays handed to top-level probes, probes dropped. */
void RCSplit_Counts (uint32_t out[6]);
/* True when the last RCSplit_Record call recorded the passes. */
bool RCSplit_Recorded (void);
/* Whether the split pass recorded in this frame or the last two. */
bool RCSplit_RecordedRecent (void);
/* Frees the shared probe buffers; the device must be idle. */
void RCSplit_Shutdown (void);
#endif
