#include "quakedef.h"
#include "radiance_runtime.h"
#include "radiance_receiver_scale.h"
#include "radiance_cascades.h"
#include "radiance_split.h"
#include <math.h>

static void R_RadianceStats_f (void);

/* Keep classic lighting as the default until the renderer and performance
 * acceptance checks have passed. */
cvar_t r_radiance = {"r_radiance", "0", CVAR_ARCHIVE};
/* 0: automatic, 1: software BVH, 2: hardware ray query. */
cvar_t r_radiance_backend = {"r_radiance_backend", "0", CVAR_ARCHIVE};
cvar_t r_radiance_quality = {"r_radiance_quality", "0", CVAR_ARCHIVE};
cvar_t r_radiance_point_gain = {"r_radiance_point_gain", "1", CVAR_ARCHIVE};
/* How bright the map itself is. Below 1 the world is dark and what lights it
 * is what the game brings: a flashlight, a muzzle flash, a rocket. */
cvar_t r_radiance_world_gain = {"r_radiance_world_gain", "0.3", CVAR_ARCHIVE};
/* Seconds between automatic radiance statistics in the console; 0 for none. */
cvar_t r_radiance_stats_report = {"r_radiance_stats_report", "0", CVAR_NONE};
/* How much of the sky's own light is the least indirect light any surface
 * gets, as a multiple of its average. 0 leaves unlit/distant surfaces black. */
cvar_t r_radiance_sky_ambient = {"r_radiance_sky_ambient", "0.5", CVAR_ARCHIVE};
/* How much of the radiance probes a wall's ambient specular sees, as a
 * multiple of the material's own strength. 0 uses the diffuse ambient. */
cvar_t r_openpbr_reflection = {"r_openpbr_reflection", "1", CVAR_ARCHIVE};
/* Multiplies every OpenPBR specular lobe, direct and ambient. 1 as the
 * material says; above 1 makes paint and trim glossier than authored. */
cvar_t r_openpbr_specular_gain = {"r_openpbr_specular_gain", "1", CVAR_ARCHIVE};
/* How strongly the emissive part of a probe reflection is lifted: lamps and
 * fire above white grow exponentially, 0 leaves the reflection linear. */
cvar_t r_openpbr_emissive_reflection = {"r_openpbr_emissive_reflection", "0.5", CVAR_ARCHIVE};
/* How opaque the probe reflection is on a surface: 1 as made, 0 leaves only
 * the surface's own light and the diffuse ambient. */
cvar_t r_openpbr_reflection_opacity = {"r_openpbr_reflection_opacity", "1", CVAR_ARCHIVE};
/* How strongly a light's own shadow removes its OpenPBR specular: 1 fully,
 * 0 not at all. A binary ray has a hard edge, so lower it on glossy walls. */
cvar_t r_openpbr_specular_shadows = {"r_openpbr_specular_shadows", "1", CVAR_ARCHIVE};
/* How many rays are traced over a light's soft-shadow radius for its
 * specular: more is a smoother penumbra and slower. */
cvar_t r_openpbr_specular_shadow_samples = {"r_openpbr_specular_shadow_samples", "4", CVAR_ARCHIVE};
/* Only lobes narrower than this roughness trace per-light specular shadows.
 * A rough lobe spreads its highlight over the whole surface, so the hard
 * shadow edge is invisible and the extra rays are wasted. 0 disables them. */
cvar_t r_openpbr_specular_shadow_roughness = {"r_openpbr_specular_shadow_roughness", "0.5", CVAR_ARCHIVE};
/* Traces the reflection ray on smooth OpenPBR surfaces and adds the emission
 * of an emissive surface it meets: 0 for probes only, 1 as made. */
cvar_t r_openpbr_specular_raytrace = {"r_openpbr_specular_raytrace", "1", CVAR_ARCHIVE};
/* The highest specular roughness that still traces the reflection ray: below
 * this the probe cannot resolve an emitter, above it the probe is enough. */
cvar_t r_openpbr_specular_raytrace_roughness = {"r_openpbr_specular_raytrace_roughness", "0.45", CVAR_ARCHIVE};

static double radiance_report_next;

float R_RadianceWorldGain (void)
{
	return isfinite (r_radiance_world_gain.value) && r_radiance_world_gain.value >= 0 ? r_radiance_world_gain.value : 1.0f;
}
/* How bright the sky is as a light on the map, besides how bright the map
 * is: 2 is twice the light from the sky and nothing else changed. */
cvar_t r_radiance_sky_gain = {"r_radiance_sky_gain", "1", CVAR_ARCHIVE};

float R_RadianceSkyGain (void)
{
	return isfinite (r_radiance_sky_gain.value) && r_radiance_sky_gain.value >= 0 ? r_radiance_sky_gain.value : 1.0f;
}
cvar_t r_radiance_emissive_gain = {"r_radiance_emissive_gain", "1", CVAR_ARCHIVE};
cvar_t r_radiance_bounce_gain = {"r_radiance_bounce_gain", "1", CVAR_ARCHIVE};
cvar_t r_radiance_sky_fallback = {"r_radiance_sky_fallback", "0.15", CVAR_ARCHIVE};
cvar_t r_radiance_probe_gaussian = {"r_radiance_probe_gaussian", "0", CVAR_ARCHIVE};
/* Applied at a synchronized frame boundary; no video restart required. */
cvar_t r_radiance_probe_spacing = {"r_radiance_probe_spacing", "32", CVAR_ARCHIVE};
cvar_t r_radiance_gi_distance = {"r_radiance_gi_distance", "0", CVAR_ARCHIVE};
/* GI lookup offset along the surface normal, as a fraction of probe spacing. */
cvar_t r_radiance_gi_normal_bias = {"r_radiance_gi_normal_bias", "0.1", CVAR_ARCHIVE};
/* Extra GI upscale radius in receiver texels below full resolution, 0 to 1. */
/* Keeps the majority surface of receiver blocks that cross a silhouette. */
cvar_t r_radiance_depth_aa = {"r_radiance_depth_aa", "0", CVAR_ARCHIVE};
cvar_t r_radiance_full_light = {"r_radiance_full_light", "1", CVAR_ARCHIVE};
/* Colours receiver surfaces by which lighting path shaded each pixel. */
cvar_t r_radiance_debug_fallback = {"r_radiance_debug_fallback", "0"};
cvar_t r_radiance_upscale_blur = {"r_radiance_upscale_blur", "1", CVAR_ARCHIVE};
/* Full kernel radius in receiver texels at blur 1, from 1 to 16. */
cvar_t r_radiance_upscale_blur_radius = {"r_radiance_upscale_blur_radius", "2", CVAR_ARCHIVE};
/* Widens the all-light filter on liquids, for a subsurface look. 1 matches other surfaces. */
cvar_t r_radiance_water_shadow_scale = {"r_radiance_water_shadow_scale", "4", CVAR_ARCHIVE};
cvar_t r_radiance_spot_softness = {"r_radiance_spot_softness", "0.5", CVAR_ARCHIVE};
cvar_t r_radiance_soft_shadows = {"r_radiance_soft_shadows", "0", CVAR_ARCHIVE};
cvar_t r_radiance_shadow_radius = {"r_radiance_shadow_radius", "2", CVAR_ARCHIVE};
/* Skip shadow rays the map's PVS proves blocked. Exact; 0 is for comparison. */
cvar_t r_radiance_shadow_pvs = {"r_radiance_shadow_pvs", "1", CVAR_NONE};
/* r_radiance 2 (Split Radiance Cascades): base probe spacing in world units,
 * cascade 0 ray length in probe spacings, LOD reach in probe cells, and one
 * ray per stride x stride receiver pixels. */
/* 1: receiver direct pipelines use the restructured light loop (one setup per
 * light, one ray call site). Faster on id1, slower on model-heavy scenes. */
cvar_t r_radiance_light_loop = {"r_radiance_light_loop", "0", CVAR_ARCHIVE};
cvar_t r_radiance_split_spacing = {"r_radiance_split_spacing", "4", CVAR_ARCHIVE};
cvar_t r_radiance_split_t0 = {"r_radiance_split_t0", "1.6", CVAR_ARCHIVE};
cvar_t r_radiance_split_lod = {"r_radiance_split_lod", "48", CVAR_ARCHIVE};
cvar_t r_radiance_split_stride = {"r_radiance_split_stride", "2", CVAR_ARCHIVE};
/* 0: GI ray hits off screen trace one importance-sampled shadow ray; 1: one per light. */
cvar_t r_radiance_split_hit_lights = {"r_radiance_split_hit_lights", "0", CVAR_ARCHIVE};
/* 1: single bounce; 2: hits add last frame's irradiance (multiple bounces). */
cvar_t r_radiance_split_bounces = {"r_radiance_split_bounces", "2", CVAR_ARCHIVE};
/* Most GI rays per cascade 0 probe and frame (0: one per r_radiance_split_stride square). */
cvar_t r_radiance_split_probe_rays = {"r_radiance_split_probe_rays", "64", CVAR_ARCHIVE};
/* Temporal denoising of the split cascades: how much of its light from the
 * frame before each near probe direction keeps, 0 (none: this frame's rays
 * alone) to 0.98. Directions no ray reached this frame keep theirs. */
cvar_t r_radiance_split_history = {"r_radiance_split_history", "0.9", CVAR_ARCHIVE};
/* World-space blur of the split cascades' receiver indirect light, in units of
 * r_radiance_split_spacing: 0 leaves it unfiltered, 1 a gentle 1.5-cell, 2 a
 * wide 2.5-cell kernel. Needs r_radiance_receiver_filter 1. */
cvar_t r_radiance_split_blur = {"r_radiance_split_blur", "1", CVAR_ARCHIVE};
/* Angular radius in degrees, rather than angular diameter. */
cvar_t r_radiance_shadow_sun_angle = {"r_radiance_shadow_sun_angle", "0.5", CVAR_ARCHIVE};
/* Spatial all-light smoothing; zero keeps the unfiltered soft-shadow result. */
cvar_t r_radiance_shadow_filter = {"r_radiance_shadow_filter", "1", CVAR_ARCHIVE};
cvar_t r_radiance_shadow_filter_radius = {"r_radiance_shadow_filter_radius", "8", CVAR_ARCHIVE};
/* Non-persistent override: 0 camera grid, 1 map grid. */
cvar_t r_radiance_grid = {"r_radiance_grid", "1"};
cvar_t r_radiance_highlight = {"r_radiance_highlight", "1", CVAR_ARCHIVE};
cvar_t r_radiance_profile = {"r_radiance_profile", "0"};
/* Material atlas budget in MB. Images are downscaled to fit; larger budgets
 * keep more detail for maps with thousands of textures. Applied at startup. */
cvar_t r_radiance_atlas_mb = {"r_radiance_atlas_mb", "1024", CVAR_ARCHIVE};
/* Hardware-only direct shadows from every eligible ECS batch instance. */
cvar_t r_radiance_batch_shadows = {"r_radiance_batch_shadows", "1", CVAR_ARCHIVE};
/* Reduced-resolution receiver lighting is opt-in while being validated. */
cvar_t r_radiance_resolution_scale = {"r_radiance_resolution_scale", "1", CVAR_ARCHIVE};
/* Compatibility alias for older configs; the scale is the persisted setting. */
cvar_t r_radiance_checkerboard = {"r_radiance_checkerboard", "0", CVAR_ARCHIVE};
/* 0: reference probe filtering; 1: depth-guided indirect texture filtering. */
cvar_t r_radiance_receiver_filter = {"r_radiance_receiver_filter", "1", CVAR_ARCHIVE};
cvar_t r_radiance_receiver_diagnostics = {"r_radiance_receiver_diagnostics", "0"};
/* Shared opaque model/world lighting, including the full-resolution grid.
 * Zero retains the original reduced-world/forward-model reference path. */
cvar_t r_radiance_deferred = {"r_radiance_deferred", "0", CVAR_ARCHIVE};

void R_RadianceShadowParameters (float output[4])
{
	output[0] = isfinite (r_radiance_soft_shadows.value) && r_radiance_soft_shadows.value > 0 ? 1.0f : 0.0f;
	output[1] = isfinite (r_radiance_shadow_radius.value) ? fminf (fmaxf (r_radiance_shadow_radius.value, 0.0f), 64.0f) : 0.0f;
	const float degrees = isfinite (r_radiance_shadow_sun_angle.value) ? fminf (fmaxf (r_radiance_shadow_sun_angle.value, 0.0f), 15.0f) : 0.0f;
	output[2] = degrees * 0.01745329251994329577f;
	output[3] = isfinite (r_radiance_shadow_filter.value) ? fminf (fmaxf (r_radiance_shadow_filter.value, 0.0f), 2.0f) : 0.0f;
}

float R_RadianceShadowFilterRadius (void)
{
	return isfinite (r_radiance_shadow_filter_radius.value) ?
		fminf (fmaxf (r_radiance_shadow_filter_radius.value, 0.0f), 128.0f) : 0.0f;
}

/* Blur strength the receiver filter applies to split cascades' indirect light.
 * Zero unless r_radiance 2 actually recorded, so it never widens the probe
 * field's filter or pays for an unused pass. */
float R_RadianceSplitBlur (void)
{
	if (r_radiance.value < 2 || !RCSplit_RecordedRecent () || !isfinite (r_radiance_split_blur.value)) return 0.0f;
	return CLAMP (0.0f, r_radiance_split_blur.value, 2.0f);
}

/* Any scale in (0,1] works; invalid values use full resolution. Rounded
 * spellings such as 0.333 keep selecting the exact fraction they mean.
 * A picture drawn larger to be brought down through the tent (r_tent) does
 * not have its lighting found at the larger size: the scale is of the size
 * the picture would have had, so the divisor is that many times more. */
float R_RadianceResolutionDivisor (void)
{
	static const float exact[] = {1.5f, 2, 3, 4};
	const float		   scale = r_radiance_resolution_scale.value, larger = VID_TentLightingScale ();
	float			   divisor = !isfinite (scale) || scale <= 0 || scale >= 1 ? 1.0f : 1.0f / scale;
	/* The fraction that was meant first, and then the tent's share: once for a picture no larger than the screen. */
	for (int pass = 0; pass < 2; ++pass)
	{
		for (size_t i = 0; i < sizeof (exact) / sizeof (exact[0]); ++i)
			if (fabsf (divisor - exact[i]) <= exact[i] * 0.0025f) divisor = exact[i];
		if (pass || !isfinite (larger) || larger <= 1) break;
		divisor *= larger;
	}
	return divisor < RC_RECEIVER_MAX_DIVISOR ? divisor : RC_RECEIVER_MAX_DIVISOR;
}

static void R_RadianceProbeSpacingChanged (cvar_t *var)
{
	const float spacing = RC_ReceiverSpacing (var->value);
	if (!isfinite (var->value) || spacing != var->value)
		Con_Printf ("r_radiance_probe_spacing: using %.6g world units (range 8 to 128; invalid/nonpositive values use 32)\n", spacing);
}

static void R_RadianceResolutionChanged (cvar_t *var)
{
	if (isfinite (var->value) && var->value > 0 && var->value < 1.0f / RC_RECEIVER_MAX_DIVISOR)
		Con_Printf ("r_radiance_resolution_scale: using %.6g (minimum 1/%.0f)\n", 1.0 / RC_RECEIVER_MAX_DIVISOR, RC_RECEIVER_MAX_DIVISOR);
}

/* Extra GI upscale radius in receiver texels, beyond bilinear's one. */
float R_RadianceUpscaleExtent (void)
{
	const float blur = isfinite (r_radiance_upscale_blur.value) ? CLAMP (0.0f, r_radiance_upscale_blur.value, 1.0f) : 0.0f;
	const float radius = isfinite (r_radiance_upscale_blur_radius.value) ? CLAMP (1.0f, r_radiance_upscale_blur_radius.value, 16.0f) : 2.0f;
	return blur * (radius - 1.0f);
}

static radiance_runtime_stats_t radiance_stats;
/* Receiver passes may be recorded on a render worker. */
static atomic_uint32_t radiance_receiver_use, radiance_receiver_divisor;
static atomic_uint32_t radiance_receiver_soft_use;
/* Monotonic world-path selections let timing tools detect even a single
 * full-resolution fallback between their state snapshots. Unsigned wrap is
 * intentional; no diagnostic GPU pass or per-frame console output is needed. */
static atomic_uint32_t radiance_receiver_reduced_frames;
static atomic_uint32_t radiance_receiver_full_frames;
static atomic_uint32_t radiance_soft_active_frames;
static atomic_uint32_t radiance_soft_inactive_frames;
static atomic_uint32_t radiance_shadow_filter_use;
static atomic_uint32_t radiance_shadow_filter_radius_use;
static atomic_uint32_t radiance_shadow_filter_active_frames, radiance_shadow_filter_inactive_frames;
static atomic_uint32_t radiance_model_draws, radiance_model_triangles, radiance_model_reused;
static atomic_uint32_t radiance_model_active_frames, radiance_model_fallback_frames;
static atomic_uint32_t radiance_brush_draws, radiance_water_draws, radiance_brush_active_frames, radiance_brush_fallback_frames;
static rc_receiver_diagnostic_stats_t radiance_receiver_diagnostics;
static bool radiance_receiver_diagnostics_valid;
static char radiance_reason[128] = "renderer resources unavailable";

void R_RadianceSetStats (const radiance_runtime_stats_t *stats, const char *reason)
{
	if (stats) radiance_stats = *stats;
	else memset (&radiance_stats, 0, sizeof (radiance_stats));
	q_strlcpy (radiance_reason, reason ? reason : "", sizeof (radiance_reason));
	if (stats && r_radiance_stats_report.value > 0 && realtime >= radiance_report_next)
	{
		radiance_report_next = realtime + r_radiance_stats_report.value;
		R_RadianceStats_f ();
	}
}

void R_RadianceSetReceiverUse (float divisor, bool checkerboard, bool texture_filter)
{
	texture_filter &= RCReceiver_ValidDivisor (divisor);
	if (!RCReceiver_ValidDivisor (divisor)) divisor = 1;
	uint32_t bits; memcpy (&bits, &divisor, sizeof (bits));
	Atomic_StoreUInt32 (&radiance_receiver_divisor, bits);
	Atomic_StoreUInt32 (&radiance_receiver_use, (divisor > 1 && checkerboard ? 8u : 0u) | (texture_filter ? 16u : 0u));
	if (!texture_filter) {
		R_RadianceSetReceiverDiagnostics (NULL);
		R_RadianceSetReceiverSoftUse (false);
		R_RadianceSetReceiverShadowFilterUse (0, 0);
	}
}

void R_RadianceSetReceiverSoftUse (bool active)
{
	Atomic_StoreUInt32 (&radiance_receiver_soft_use, active ? 1u : 0u);
}

void R_RadianceSetReceiverShadowFilterUse (float strength, float radius)
{
	strength = isfinite (strength) && strength > 0 ? fminf (strength, 2.0f) : 0;
	radius = isfinite (radius) && radius > 0 ? fminf (radius, 128.0f) : 0;
	if (strength <= 0 || radius <= 0) strength = radius = 0;
	uint32_t bits;
	memcpy (&bits, &strength, sizeof (bits));
	Atomic_StoreUInt32 (&radiance_shadow_filter_use, bits);
	memcpy (&bits, &radius, sizeof (bits));
	Atomic_StoreUInt32 (&radiance_shadow_filter_radius_use, bits);
}

float R_RadianceActiveShadowFilter (void)
{
	const uint32_t bits = Atomic_LoadUInt32 (&radiance_shadow_filter_use);
	float strength;
	memcpy (&strength, &bits, sizeof (strength));
	return strength;
}

float R_RadianceActiveShadowFilterRadius (void)
{
	const uint32_t bits = Atomic_LoadUInt32 (&radiance_shadow_filter_radius_use);
	float radius;
	memcpy (&radius, &bits, sizeof (radius));
	return radius;
}

void R_RadianceRecordReceiverShadowFilterUse (float strength, float radius)
{
	const bool active = isfinite (strength) && strength > 0 && isfinite (radius) && radius > 0;
	Atomic_IncrementUInt32 (active ? &radiance_shadow_filter_active_frames : &radiance_shadow_filter_inactive_frames);
	R_RadianceSetReceiverShadowFilterUse (strength, radius);
}

void R_RadianceRecordReceiverSoftUse (bool active)
{
	Atomic_IncrementUInt32 (active ? &radiance_soft_active_frames : &radiance_soft_inactive_frames);
	R_RadianceSetReceiverSoftUse (active);
}

void R_RadianceRecordReceiverUse (float divisor, bool checkerboard, bool texture_filter)
{
	Atomic_IncrementUInt32 (RCReceiver_ValidDivisor (divisor) && divisor > 1 ? &radiance_receiver_reduced_frames : &radiance_receiver_full_frames);
	R_RadianceSetReceiverUse (divisor, checkerboard, texture_filter);
}

void R_RadianceRecordModelReceiverUse (uint32_t draws, uint32_t triangles, bool reused)
{
	Atomic_StoreUInt32 (&radiance_model_draws, draws);
	Atomic_StoreUInt32 (&radiance_model_triangles, triangles);
	Atomic_StoreUInt32 (&radiance_model_reused, reused ? 1u : 0u);
	Atomic_IncrementUInt32 (reused ? &radiance_model_active_frames : &radiance_model_fallback_frames);
}

void R_RadianceRecordBrushReceiverUse (uint32_t draws, uint32_t water_draws, bool reused)
{
	Atomic_StoreUInt32 (&radiance_brush_draws, draws);
	Atomic_StoreUInt32 (&radiance_water_draws, water_draws);
	if (draws) Atomic_IncrementUInt32 (reused ? &radiance_brush_active_frames : &radiance_brush_fallback_frames);
}

void R_RadianceSetReceiverDiagnostics (const rc_receiver_diagnostic_stats_t *stats)
{
	if (stats) radiance_receiver_diagnostics = *stats;
	radiance_receiver_diagnostics_valid = stats != NULL;
}

float R_RadianceActiveProbeSpacing (void)
{
	return radiance_stats.probe_spacing;
}

void R_RadianceReset (const char *reason)
{
	R_RadianceSetStats (NULL, reason ? reason : "renderer resources unavailable");
	/* Frame preparation temporarily clears publication every frame. Keep the
	 * last recorded receiver/soft-pass selection and fence-completed coverage
	 * until actual world-path selection changes. Clearing here made settled
	 * soft-shadow frames intermittently report inactive between recordings. */
}

bool R_RadianceActive (void)
{
	return r_radiance.value > 0 && radiance_stats.active;
}

const char *R_RadianceMenuStatus (void)
{
	if (r_radiance.value <= 0) return "Off";
	return R_RadianceActive () ? "On" : "Unavailable";
}

static void R_RadianceStats_f (void)
{
	const uint32_t receiver_use = Atomic_LoadUInt32 (&radiance_receiver_use);
	const uint32_t receiver_bits = Atomic_LoadUInt32 (&radiance_receiver_divisor);
	float receiver_divisor; memcpy (&receiver_divisor, &receiver_bits, sizeof (receiver_divisor));
	if (!RCReceiver_ValidDivisor (receiver_divisor)) receiver_divisor = 1;
	const char *backend = radiance_stats.backend == RADIANCE_BACKEND_SOFTWARE ? "software" :
		radiance_stats.backend == RADIANCE_BACKEND_HARDWARE ? "ray-query" : "none";
	Con_Printf ("Radiance: requested=%u active=%u backend=%s quality=%d\n",
		(unsigned)(r_radiance.value > 0), (unsigned)R_RadianceActive (), backend, (int)r_radiance_quality.value);
	Con_Printf ("Radiance: gains point=%.3g emissive=%.3g bounce=%.3g world=%.3g sky=%.3g\n",
		r_radiance_point_gain.value, r_radiance_emissive_gain.value, r_radiance_bounce_gain.value, R_RadianceWorldGain (), R_RadianceSkyGain ());
	float shadows[4]; R_RadianceShadowParameters (shadows);
	Con_Printf ("Radiance: soft shadows requested=%u active=%u radius=%.3g sun_radius_deg=%.3g max_extra_rays=3\n",
		(unsigned)(r_radiance_soft_shadows.value > 0),
		(unsigned)(R_RadianceActive () && Atomic_LoadUInt32 (&radiance_receiver_soft_use) != 0),
		shadows[1], shadows[2] * 57.29577951308232088f);
	Con_Printf ("Radiance: soft shadow frames active=%u inactive=%u\n",
		Atomic_LoadUInt32 (&radiance_soft_active_frames), Atomic_LoadUInt32 (&radiance_soft_inactive_frames));
	Con_Printf ("Radiance: shadow filter requested=%.6g active=%.6g radius=%.6g active_radius=%.6g\n", shadows[3],
		R_RadianceActive () ? R_RadianceActiveShadowFilter () : 0, R_RadianceShadowFilterRadius (),
		R_RadianceActive () ? R_RadianceActiveShadowFilterRadius () : 0);
	Con_Printf ("Radiance: shadow filter frames active=%u inactive=%u\n",
		Atomic_LoadUInt32 (&radiance_shadow_filter_active_frames), Atomic_LoadUInt32 (&radiance_shadow_filter_inactive_frames));
	const float effective_spacing = RC_ReceiverSpacing (r_radiance_probe_spacing.value);
	Con_Printf ("Radiance: probe spacing requested=%.6g active=%.6g effective=%.6g%s\n",
		r_radiance_probe_spacing.value, radiance_stats.probe_spacing, effective_spacing,
		radiance_stats.probe_spacing > 0 && radiance_stats.probe_spacing != effective_spacing ? " (not applied yet)" : "");
	Con_Printf ("Radiance: GI distance=%.3g (0 disables fade)\n", r_radiance_gi_distance.value);
	Con_Printf ("Radiance: world submission indirect=%d mesh=%d\n", indirect ? 1 : 0, R_MeshletsDrawWorld () ? 1 : 0);
	Con_Printf ("Radiance: GI normal_bias=%.3g depth_aa=%.3g depth_samples=%u upscale_blur=%.3g upscale_blur_radius=%.3g water_shadow_scale=%.3g\n", r_radiance_gi_normal_bias.value, r_radiance_depth_aa.value, R_ReceiverDepthSamples (),
		r_radiance_upscale_blur.value, r_radiance_upscale_blur_radius.value, r_radiance_water_shadow_scale.value);
	Con_Printf ("Radiance: material atlas repacks=%u last_repack_ms=%.1f revision=%llu layers=%u size=%ux%u bytes=%llu pages=%u/%u\n", radiance_stats.atlas_repacks,
		radiance_stats.atlas_repack_ms, (unsigned long long)radiance_stats.atlas_revision, radiance_stats.atlas_layers,
		radiance_stats.atlas_width, radiance_stats.atlas_height, (unsigned long long)radiance_stats.atlas_bytes,
		radiance_stats.atlas_pages, RC_ATLAS_PAGES);
	Con_Printf ("Radiance: material atlas page_layers=");
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) Con_Printf ("%s%u", p ? "/" : "", radiance_stats.atlas_page_layers[p]);
	Con_Printf (" (total %u) near=%u\n", radiance_stats.atlas_layers, radiance_stats.near_materials);
	Con_Printf ("Radiance: sky=%s fallback_gain=%.3g upper_rgb=(%.3g %.3g %.3g) intensity=%.3g\n",
		radiance_stats.sky_fallback ? "sky texture" : radiance_stats.sky_authored ? "authored" : "none", r_radiance_sky_fallback.value,
		radiance_stats.sky_radiance[0], radiance_stats.sky_radiance[1], radiance_stats.sky_radiance[2], radiance_stats.sky_radiance[3]);
	Con_Printf ("Radiance: scene_target=%s hdr_requested=%u hdr_supported=%u highlight=%u spotlight_softness=%.3g\n",
		vulkan_globals.scene_hdr_active ? "RGBA16F" : "classic UNORM",
		(unsigned)(Cvar_VariableValue ("r_radiance_hdr") > 0), (unsigned)vulkan_globals.scene_hdr_supported,
		(unsigned)(r_radiance_highlight.value > 0), r_radiance_spot_softness.value);
	if (!isfinite (r_radiance_bounce_gain.value))
		Con_Printf ("Radiance: effective bounce gain=1 (invalid value)\n");
	else if (r_radiance_bounce_gain.value < 0)
		Con_Printf ("Radiance: effective bounce gain=0 (negative value)\n");
	if (!R_RadianceActive ())
		Con_Printf ("Radiance: classic lighting in use%s%s\n", radiance_reason[0] ? ": " : "", radiance_reason);
	Con_Printf ("Radiance: tracked_memory=%llu probe_capacity=%llu intervals_updated=%llu lights=%u emissive=%u emissive_omitted=%u dynamic=%u omitted=%llu overflow=%u\n",
		(unsigned long long)radiance_stats.allocation_bytes, (unsigned long long)radiance_stats.probes,
		(unsigned long long)radiance_stats.intervals_updated, radiance_stats.source_count, radiance_stats.emissive_count, radiance_stats.omitted_emitters,
		radiance_stats.dynamic_occluders, (unsigned long long)radiance_stats.omitted_occluders, radiance_stats.sparse_overflow);
	Con_Printf ("Radiance: surface templates=%llu generated static=%llu dynamic=%llu unmatched=%llu\n",
		(unsigned long long)radiance_stats.surface_templates, (unsigned long long)radiance_stats.surface_static,
		(unsigned long long)radiance_stats.surface_dynamic, (unsigned long long)radiance_stats.surface_unmatched);
	Con_Printf ("Radiance: occluder candidates=%u ECS_batch=%u omitted limit=%u unsupported=%u transparent=%u\n",
		radiance_stats.occluders_considered, radiance_stats.occluders_ecs_batch, radiance_stats.occluders_limit,
		radiance_stats.occluders_unsupported, radiance_stats.occluders_transparent);
	Con_Printf ("Radiance: ECS direct-shadow selected=%u omitted=%u; GI selected=%u omitted=%u\n",
		radiance_stats.ecs_local_shadow_selected, radiance_stats.ecs_local_shadow_omitted,
		radiance_stats.ecs_gi_selected, radiance_stats.ecs_gi_omitted);
	Con_Printf ("Radiance: ECS batch shadows requested=%u active=%u\n",
		(unsigned)(r_radiance_batch_shadows.value > 0), (unsigned)radiance_stats.ecs_batch_shadow_active);
	Con_Printf ("Radiance: receiver scale requested=%.6g active=%.6g divisor=%g\n",
		r_radiance_resolution_scale.value, 1.0 / receiver_divisor, receiver_divisor);
	Con_Printf ("Radiance: receiver filter requested=%s active=%s\n",
		r_radiance_receiver_filter.value > 0 ? "texture" : "probe",
		(receiver_use & 16u) ? "texture" : receiver_divisor <= 1 ? "full" : "probe");
	Con_Printf ("Radiance: deferred opaque requested=%u models_active=%u draws=%u triangles=%u frames_active=%u frames_fallback=%u\n",
		(unsigned)(r_radiance_deferred.value > 0), Atomic_LoadUInt32 (&radiance_model_reused),
		Atomic_LoadUInt32 (&radiance_model_draws), Atomic_LoadUInt32 (&radiance_model_triangles),
		Atomic_LoadUInt32 (&radiance_model_active_frames), Atomic_LoadUInt32 (&radiance_model_fallback_frames));
	Con_Printf ("Radiance: brush entities receiver draws=%u brush_frames_active=%u brush_frames_fallback=%u water_draws=%u\n",
		Atomic_LoadUInt32 (&radiance_brush_draws), Atomic_LoadUInt32 (&radiance_brush_active_frames), Atomic_LoadUInt32 (&radiance_brush_fallback_frames),
		Atomic_LoadUInt32 (&radiance_water_draws));
	Con_Printf ("Radiance: reduced receiver requested=%u active=%u checkerboard requested=%u active=%u\n",
		(unsigned)(R_RadianceResolutionDivisor () > 1), (unsigned)(receiver_divisor > 1),
		(unsigned)(r_radiance_checkerboard.value > 0), (unsigned)((receiver_use & 8u) != 0));
	Con_Printf ("Radiance: receiver frames reduced=%u full=%u\n",
		Atomic_LoadUInt32 (&radiance_receiver_reduced_frames), Atomic_LoadUInt32 (&radiance_receiver_full_frames));
	if (r_radiance_receiver_diagnostics.value > 0 && radiance_receiver_diagnostics_valid)
	{
		const rc_receiver_diagnostic_stats_t *d = &radiance_receiver_diagnostics;
		Con_Printf ("Radiance: estimated receiver coverage frame=%llu viewport=%ux%u divisor=%g output=%s\n",
			(unsigned long long)d->frame_serial, d->width, d->height, d->divisor, d->use_resolved ? "filtered" : "raw");
		Con_Printf ("Radiance: receiver blocks total=%u empty=%u reusable=%u mixed=%u raw_GI_valid=%u selected_GI_valid=%u\n",
			d->count[RC_DIAG_TOTAL_BLOCKS], d->count[RC_DIAG_EMPTY_BLOCKS], d->count[RC_DIAG_REUSABLE_BLOCKS],
			d->count[RC_DIAG_MIXED_BLOCKS], d->count[RC_DIAG_RAW_GI_VALID], d->count[RC_DIAG_SELECTED_GI_VALID]);
		Con_Printf ("Radiance: receiver pixels covered=%u GI_reuse=%u GI_fallback=%u direct_reuse=%u direct_fallback=%u invalid_geometry=%u\n",
			d->count[RC_DIAG_COVERED_PIXELS], d->count[RC_DIAG_GI_REUSE], d->count[RC_DIAG_GI_FALLBACK],
			d->count[RC_DIAG_DIRECT_REUSE], d->count[RC_DIAG_DIRECT_FALLBACK], d->count[RC_DIAG_INVALID_GEOMETRY]);
	}
	Con_Printf ("Radiance: GPU allocations inputs=%llu scene=%llu cascades=%llu acceleration=%llu B (driver overhead excluded)\n",
		(unsigned long long)radiance_stats.input_gpu_bytes, (unsigned long long)radiance_stats.scene_gpu_bytes,
		(unsigned long long)radiance_stats.cascade_gpu_bytes, (unsigned long long)radiance_stats.acceleration_gpu_bytes);
	Con_Printf ("Radiance: PVS hidden light-grid entries=%zu of %zu\n", radiance_stats.pvs_hidden, radiance_stats.pvs_entries);
	if (r_radiance.value >= 2)
		Con_Printf ("Radiance: split cascades (r_radiance 2) recorded=%d spacing=%g t0=%g lod=%g stride=%d hit_lights=%d bounces=%d blur=%g\n", (int)RCSplit_Recorded (),
			r_radiance_split_spacing.value, r_radiance_split_t0.value, r_radiance_split_lod.value, (int)r_radiance_split_stride.value,
			(int)r_radiance_split_hit_lights.value, (int)r_radiance_split_bounces.value, R_RadianceSplitBlur ());
	if (r_radiance.value >= 2)
	{
		float t[RC_SPLIT_TIMESTAMPS - 1];
		RCSplit_Timings (t);
		Con_Printf ("Radiance: split GPU build=%.3f trace=%.3f merge=%.3f irradiance=%.3f shade=%.3f ms\n", t[0], t[1], t[2], t[3], t[4]);
		uint32_t n[6];
		RCSplit_Counts (n);
		Con_Printf ("Radiance: split probes per cascade %u %u %u %u (capacity 32768 8192 4096 1024) dropped=%u rays=%u\n",
			n[0], n[1], n[2], n[3], n[5], n[4]);
		Con_Printf ("Radiance: split indirect=%s\n", RCSplit_RecordedRecent () ? "cascades" :
			"probe fallback (the receiver did not record)");
	}
	Con_Printf ("Radiance: interval_budget=%u updated_level=%u\n", radiance_stats.interval_budget, radiance_stats.updated_level);
	if (radiance_stats.refresh_work)
		Con_Printf ("Radiance: refresh_slot=%u first=%u\n", radiance_stats.refresh_slot, radiance_stats.updated_first);
	Con_Printf ("Radiance: dynamic cached=%u updated=%u deferred=%u alias_interpolation_budget=%u\n",
		radiance_stats.dynamic_cached, radiance_stats.dynamic_updated, radiance_stats.dynamic_deferred, radiance_stats.alias_update_budget);
	Con_Printf ("Radiance: light_grid=%s cell=%.0f cells=%u indices=%u camera_candidates=%u\n",
		radiance_stats.grid_fine ? "map" : "camera", radiance_stats.grid_cell_size,
		radiance_stats.grid_cells, radiance_stats.grid_indices, radiance_stats.grid_camera_candidates);
	Con_Printf ("Radiance: last frame scene_upload=%llu B BLAS_upload static=%llu B dynamic=%llu B; builds static=%u dynamic=%u TLAS=%u; updates dynamic=%u TLAS=%u; light_grid_builds=%llu\n",
		(unsigned long long)radiance_stats.scene_upload_bytes, (unsigned long long)radiance_stats.static_blas_upload_bytes,
		(unsigned long long)radiance_stats.dynamic_blas_upload_bytes, radiance_stats.static_blas_builds,
		radiance_stats.dynamic_blas_builds, radiance_stats.tlas_builds, radiance_stats.dynamic_blas_updates,
		radiance_stats.tlas_updates, (unsigned long long)radiance_stats.light_grid_builds);
	if (radiance_stats.timing_available)
		Con_Printf ("Radiance: completed GPU prepass=%.3f ms (receiver shading excluded)\n", radiance_stats.gpu_ms);
	else
		Con_Printf ("Radiance: GPU timing unavailable\n");
	if (radiance_stats.cpu_profile_available)
		Con_Printf ("Radiance: CPU prepare=%.3f ms pipelines=%.3f scene=%.3f lights=%.3f upload=%.3f sparse=%.3f dispatch=%.3f\n",
			radiance_stats.cpu_prepare_ms, radiance_stats.cpu_pipeline_ms, radiance_stats.cpu_scene_ms,
			radiance_stats.cpu_lights_ms, radiance_stats.cpu_upload_ms, radiance_stats.cpu_sparse_ms, radiance_stats.cpu_dispatch_ms);
}

void R_RadianceInit (void)
{
	Cvar_RegisterVariable (&r_radiance);
	Cvar_RegisterVariable (&r_radiance_backend);
	Cvar_RegisterVariable (&r_radiance_quality);
	Cvar_RegisterVariable (&r_radiance_point_gain);
	Cvar_RegisterVariable (&r_radiance_world_gain);
	Cvar_RegisterVariable (&r_radiance_sky_gain);
	Cvar_RegisterVariable (&r_radiance_emissive_gain);
	Cvar_RegisterVariable (&r_radiance_bounce_gain);
	Cvar_RegisterVariable (&r_radiance_sky_fallback);
	Cvar_RegisterVariable (&r_radiance_probe_gaussian);
	Cvar_RegisterVariable (&r_radiance_probe_spacing);
	Cvar_SetCallback (&r_radiance_probe_spacing, R_RadianceProbeSpacingChanged);
	Cvar_RegisterVariable (&r_radiance_gi_distance);
	Cvar_RegisterVariable (&r_radiance_gi_normal_bias);
	Cvar_RegisterVariable (&r_radiance_depth_aa);
	Cvar_RegisterVariable (&r_radiance_full_light);
	Cvar_RegisterVariable (&r_radiance_debug_fallback);
	Cvar_RegisterVariable (&r_radiance_upscale_blur);
	Cvar_RegisterVariable (&r_radiance_upscale_blur_radius);
	Cvar_RegisterVariable (&r_radiance_water_shadow_scale);
	Cvar_RegisterVariable (&r_radiance_spot_softness);
	Cvar_RegisterVariable (&r_radiance_soft_shadows);
	Cvar_RegisterVariable (&r_radiance_shadow_radius);
	Cvar_RegisterVariable (&r_radiance_shadow_pvs);
	Cvar_RegisterVariable (&r_radiance_light_loop);
	Cvar_RegisterVariable (&r_radiance_split_spacing);
	Cvar_RegisterVariable (&r_radiance_split_t0);
	Cvar_RegisterVariable (&r_radiance_split_lod);
	Cvar_RegisterVariable (&r_radiance_split_stride);
	Cvar_RegisterVariable (&r_radiance_split_hit_lights);
	Cvar_RegisterVariable (&r_radiance_split_bounces);
	Cvar_RegisterVariable (&r_radiance_split_probe_rays);
	Cvar_RegisterVariable (&r_radiance_split_history);
	Cvar_RegisterVariable (&r_radiance_split_blur);
	Cvar_RegisterVariable (&r_radiance_stats_report);
	Cvar_RegisterVariable (&r_radiance_sky_ambient);
	Cvar_RegisterVariable (&r_openpbr_reflection);
	Cvar_RegisterVariable (&r_openpbr_specular_gain);
	Cvar_RegisterVariable (&r_openpbr_emissive_reflection);
	Cvar_RegisterVariable (&r_openpbr_reflection_opacity);
	Cvar_RegisterVariable (&r_openpbr_specular_shadows);
	Cvar_RegisterVariable (&r_openpbr_specular_shadow_samples);
	Cvar_RegisterVariable (&r_openpbr_specular_shadow_roughness);
	Cvar_RegisterVariable (&r_openpbr_specular_raytrace);
	Cvar_RegisterVariable (&r_openpbr_specular_raytrace_roughness);
	Cvar_RegisterVariable (&r_radiance_shadow_sun_angle);
	Cvar_RegisterVariable (&r_radiance_shadow_filter);
	Cvar_RegisterVariable (&r_radiance_shadow_filter_radius);
	Cvar_RegisterVariable (&r_radiance_grid);
	Cvar_RegisterVariable (&r_radiance_highlight);
	Cvar_RegisterVariable (&r_radiance_profile);
	Cvar_RegisterVariable (&r_radiance_atlas_mb);
	Cvar_RegisterVariable (&r_radiance_batch_shadows);
	Cvar_RegisterVariable (&r_radiance_resolution_scale);
	Cvar_SetCallback (&r_radiance_resolution_scale, R_RadianceResolutionChanged);
	Cvar_RegisterVariable (&r_radiance_checkerboard);
	Cvar_RegisterVariable (&r_radiance_deferred);
	Cvar_RegisterVariable (&r_radiance_receiver_filter);
	Cvar_RegisterVariable (&r_radiance_receiver_diagnostics);
	Cmd_AddCommand ("radiance_stats", R_RadianceStats_f);
	Cmd_AddCommand ("radiance_pvs_verify", R_RadiancePVSVerify_f);
	R_RadianceReset (NULL);
}
