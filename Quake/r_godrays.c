/* God rays: the sun's light scattered toward the eye, on the graphics card. */
#include "quakedef.h"
#include "r_godrays.h"
#include "radiance_runtime.h"
#include "radiance_matrix.h"

/* How bright the shafts are: 1 as the sun is, 0 for none. */
cvar_t r_godrays = {"r_godrays", "1", CVAR_ARCHIVE};
/* How bright they are against the sun's own brightness. */
cvar_t r_godrays_strength = {"r_godrays_strength", "4", CVAR_ARCHIVE};
/* How much of the light a unit of the air stops, where it is as thick as 1. */
cvar_t r_godrays_density = {"r_godrays_density", "0.001", CVAR_ARCHIVE};
/* How high the air is before it thins to a third of that: in units. */
cvar_t r_godrays_height = {"r_godrays_height", "384", CVAR_ARCHIVE};
/* The furthest a line of sight is followed, in units. */
cvar_t r_godrays_reach = {"r_godrays_reach", "3072", CVAR_ARCHIVE};
/* How far a ray to the sun is followed, in units: what can be in its way. */
cvar_t r_godrays_shadow = {"r_godrays_shadow", "4096", CVAR_ARCHIVE};
/* How many steps along each line of sight: more is finer and slower. */
cvar_t r_godrays_steps = {"r_godrays_steps", "12", CVAR_ARCHIVE};
/* On supported devices, 2 shades each 2x2 block using one depth input pixel. */
static cvar_t r_godrays_shading_rate = {"r_godrays_shading_rate", "1", CVAR_ARCHIVE};
/* How much more light goes on the way it came than back: 0 for the same all
 * round, toward 1 for a shaft seen against the sun. */
cvar_t r_godrays_phase = {"r_godrays_phase", "0.6", CVAR_ARCHIVE};
/* How much of what it is doing is said in the console: 0 for nothing. */
cvar_t r_godrays_debug = {"r_godrays_debug", "0", CVAR_NONE};

static double godrays_told;

/* What the shader needs to know, as it has it. */
typedef struct
{
	float unproject[16]; /* from the screen to the world */
	float eye[4];		 /* where the eye is */
	float sun[4];		 /* xyz: the way to the sun; w: how bright it is */
	float sun_color[4];	 /* rgb: the sun's colour, brightness included */
	float fog[4];		 /* rgb: the fog's colour; a: how thick a unit of it is */
	float shape[4];		 /* x: how far a line of sight reaches; y: how high the fog falls off; z: the phase; w: steps */
	float shadow[4];	 /* x: how far a ray to the sun reaches */
} godray_uniforms_t;

/* The pipelines are built against the scene's descriptor set layout, which is
 * made when the ray-traced scene comes up: so they are made then, and remade
 * if it ever changes. */
static VkDescriptorSetLayout built_layout;
static qboolean				 built;
static qboolean				 failed;

void R_GodRays_Init (void)
{
	Cvar_RegisterVariable (&r_godrays);
	Cvar_RegisterVariable (&r_godrays_strength);
	Cvar_RegisterVariable (&r_godrays_density);
	Cvar_RegisterVariable (&r_godrays_height);
	Cvar_RegisterVariable (&r_godrays_reach);
	Cvar_RegisterVariable (&r_godrays_shadow);
	Cvar_RegisterVariable (&r_godrays_steps);
	Cvar_RegisterVariable (&r_godrays_shading_rate);
	Cvar_RegisterVariable (&r_godrays_phase);
	Cvar_RegisterVariable (&r_godrays_debug);
	built_layout = VK_NULL_HANDLE;
	built = false;
	failed = false;
	godrays_told = 0;
}

void R_GodRays_Shutdown (void)
{
	R_DestroyGodRayPipelines ();
	built_layout = VK_NULL_HANDLE;
	built = false;
	failed = false;
}

static qboolean R_GodRays_Pipelines (VkDescriptorSetLayout scene_layout)
{
	if (failed) return false;
	if (built && built_layout == scene_layout) return true;
	R_DestroyGodRayPipelines ();
	if (!R_CreateGodRayPipelines (scene_layout))
	{
		/* The pipelines could not be made: no point asking every frame. */
		failed = true;
		Con_Warning ("God rays: pipelines could not be made\n");
		return false;
	}
	built_layout = scene_layout;
	built = true;
	if (r_godrays_debug.value > 0) Con_Printf ("God rays: pipelines made\n");
	return true;
}

void R_GodRays_Draw (cb_context_t *cbx)
{
	if (!(r_godrays.value > 0) || !cl.worldmodel) return;

	/* The map's own sun, or the one the sky and its clouds are lit by. */
	float	 toward[3] = {0}, color[3] = {0};
	qboolean from_clouds = false;
	qboolean sun = R_RadianceSun (toward, color);
	if (!sun)
	{
		float through;
		if (CL_Clouds_Sun (toward, &through))
		{
			color[0] = through;
			color[1] = through * 0.86f;
			color[2] = through * 0.68f;
			sun = true;
			from_clouds = true;
		}
	}

	VkDescriptorSet		 scene_set = VK_NULL_HANDLE;
	VkDescriptorSetLayout scene_layout = VK_NULL_HANDLE;
	const qboolean		 scene = R_RadianceSceneTrace (&scene_set, &scene_layout);

	const bool report = r_godrays_debug.value > 0 && realtime - godrays_told >= 1.0;
	if (report)
	{
		godrays_told = realtime;
		Con_Printf ("God rays: sun=%d%s toward=(%.3f %.3f %.3f) color=(%.3f %.3f %.3f) scene=%d density=%.4f strength=%.3f steps=%.0f enabled=%.2f\n",
			sun ? 1 : 0, from_clouds ? " (clouds)" : "", toward[0], toward[1], toward[2], color[0], color[1], color[2],
			scene ? 1 : 0, q_max (r_godrays_density.value, Fog_GetDensity () / 64.0f), r_godrays_strength.value, r_godrays_steps.value,
			r_godrays.value);
	}

	/* A sun with no direction gives no shafts. */
	if (!sun || VectorNormalize (toward) < 0.5f) return;
	if (!scene) return;
	if (!R_GodRays_Pipelines (scene_layout)) return;

	const vulkan_pipeline_t pipeline = vulkan_globals.godray_pipelines[cbx->pipeline_variant];
	if (!pipeline.handle) return;

	float unproject[16];
	if (!Radiance_InvertMatrix (vulkan_globals.view_projection_matrix, unproject)) return;

	VkBuffer		   buffer;
	uint32_t		   offset;
	VkDescriptorSet	   uniform_set;
	godray_uniforms_t *u = (godray_uniforms_t *)R_UniformAllocate (sizeof (*u), &buffer, &offset, &uniform_set);
	memset (u, 0, sizeof (*u));
	memcpy (u->unproject, unproject, sizeof (unproject));
	VectorCopy (r_refdef.vieworg, u->eye);
	VectorCopy (toward, u->sun);
	u->sun[3] = q_max (r_godrays_strength.value, 0.0f);
	VectorCopy (color, u->sun_color);
	Fog_GetColor (u->fog);
	u->fog[3] = q_max (q_max (r_godrays_density.value, Fog_GetDensity () / 64.0f), 0.0f);
	u->shape[0] = q_max (r_godrays_reach.value, 1.0f);
	u->shape[1] = q_max (r_godrays_height.value, 1.0f);
	u->shape[2] = CLAMP (-0.95f, r_godrays_phase.value, 0.95f);
	u->shape[3] = (float)CLAMP (1, r_godrays_steps.value, 128);
	u->shadow[0] = q_max (r_godrays_shadow.value, 1.0f);
	u->shadow[1] = r_godrays_debug.value >= 2 ? r_godrays_debug.value : 0.0f;

	R_BeginDebugUtilsLabel (cbx, "God Rays");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	const uint32_t requested_rate = r_godrays_shading_rate.value >= 2 ? 2u : 1u;
	uint32_t active_rate = 1;
#if defined(VK_KHR_fragment_shading_rate)
	if (vulkan_globals.godray_dynamic_rate[cbx->pipeline_variant])
	{
		active_rate = requested_rate;
		const VkExtent2D size = {active_rate, active_rate};
		const VkFragmentShadingRateCombinerOpKHR combine[2] = {
			VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
		};
		vulkan_globals.vk_cmd_set_fragment_shading_rate (cbx->cb, &size, combine);
	}
#endif
	if (report)
		Con_Printf ("God rays: shading rate requested=%ux%u active=%ux%u\n", requested_rate, requested_rate, active_rate, active_rate);
	const VkDescriptorSet sets[3] = {uniform_set, vulkan_globals.particle_depth_descriptor_set, scene_set};
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 0, 3, sets, 1, &offset);
	vulkan_globals.vk_cmd_draw (cbx->cb, 3, 1, 0, 0);
	R_EndDebugUtilsLabel (cbx);
}
