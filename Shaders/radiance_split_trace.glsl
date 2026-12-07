/* Split Radiance Cascades ray pass (paper sections 5 and 5.1): one ray per
 * tracing receiver pixel, direction from the R2 sequence slice of its
 * cascade 0 probe, flipped into the receiver's hemisphere. The hit distance
 * picks the cascade n whose interval holds it; cascades below n receive a
 * transparent deposit and cascade n the hit radiance (ray splitting). The
 * including shader selects software or hardware traversal. */
/* Hits read indirect light like probe hits do (no receiver camera fade). */
#define RC_INDIRECT_BOUNCE 1
#include "radiance_split_common.glsl"
#include "radiance_split_resources.glsl"
#define RC_RECEIVER_SET 1
#include "radiance_split_receiver.glsl"
/* Set 2 is the receivers' combined radiance set: the world-space probe field
 * at 0, scene at 9, lights at 14. */
#define RC_SET 2
#define RC_RECEIVER_READONLY 1
#include "radiance_cascades.glsl"
#include "radiance_lookup.glsl"
#define RC_SCENE_SET 2
#define RC_SCENE_BINDING_BASE 9
#define RC_LIGHT_SET 2
#define RC_LIGHT_BINDING_BASE 14
#include "radiance_scene_trace.glsl"
#include "radiance_lighting.glsl"
#include "radiance_light_unshadowed.glsl"

layout (local_size_x = 64) in;

/* Cascade of a hit distance: interval n is (t0 * l^(n-1), t0 * l^n], with
 * cascade 0 starting at the ray origin and the top cascade unbounded. t0 is
 * proportional to the probe spacing of the receiver's LOD. */
uint RC_SplitCascadeOf (float t, uint lod)
{
	float t0 = rcSplit.lengths.x * RC_SplitSpacing (rcSplit, 0u, lod), l = rcSplit.lengths.y;
	uint n = 0u;
	for (float end = t0; n + 1u < RC_SPLIT_CASCADES && t > end; end *= l) ++n;
	return n;
}

void RC_SplitDeposit (uint cascade, uint probe, vec3 direction, vec3 radiance, bool transparent)
{
	uint record = RC_SplitRecord (cascade, probe, RC_SplitDirectionIndex (direction, cascade));
	if (!transparent)
	{
		uvec3 fixedRadiance = uvec3 (clamp (radiance, vec3 (0.0), vec3 (RC_SPLIT_DEPOSIT_MAX)) * RC_SPLIT_FIXED + 0.5);
		if (fixedRadiance.r != 0u) atomicAdd (rcSplitDeposit[record].x, fixedRadiance.r);
		if (fixedRadiance.g != 0u) atomicAdd (rcSplitDeposit[record].y, fixedRadiance.g);
		if (fixedRadiance.b != 0u) atomicAdd (rcSplitDeposit[record].z, fixedRadiance.b);
	}
	atomicAdd (rcSplitDeposit[record].w, transparent ? 0x10001u : 1u);
}

/* Direct light at a ray hit that is a visible receiver this frame: the
 * receiver direct pass already lit it (soft shadows included), so no shadow
 * rays are needed. The hit must project onto a receiver pixel whose stored
 * surface agrees in position and facing; otherwise the caller shades it. */
bool RC_SplitScreenDirect (RCSceneHit hit, vec3 facingNormal, out vec3 direct, out vec3 minimum)
{
	direct = vec3 (0.0); minimum = vec3 (0.0);
	vec4 clip = rcSplitViewProjection * vec4 (hit.position, 1.0);
	if (!(clip.w > 1e-4)) return false;
	vec2 ndc = clip.xy / clip.w;
	if (any (greaterThan (abs (ndc), vec2 (1.0)))) return false;
	vec2 full = (ndc * 0.5 + 0.5) * rcSplitViewport.zw;
	ivec2 pixel = ivec2 (floor (full / max (rcSplitDivisor.x, 1.0)));
	if (any (lessThan (pixel, ivec2 (0))) || any (greaterThanEqual (uvec2 (pixel), rcSplit.extent.xy))) return false;
	vec3 position, normal;
	if (!RC_SplitReceiver (pixel, position, normal)) return false;
	/* A receiver pixel covers about distance * divisor / height world units. */
	float footprint = clip.w * 2.0 * max (rcSplitDivisor.x, 1.0) / max (rcSplitViewport.w, 1.0);
	if (distance (position, hit.position) > 2.0 * footprint + 0.25 || dot (normal, facingNormal) < 0.9) return false;
	vec4 d = imageLoad (rcSplitReceiverDirect, pixel), m = imageLoad (rcSplitReceiverMinimum, pixel);
	if (d.a < 0.5) return false;
	direct = d.rgb; minimum = m.rgb;
	return true;
}

float RC_SplitRandom (inout uint state)
{
	state = RC_SplitHash (state + 0x9e3779b9u);
	return float (state >> 8) * (1.0 / 16777216.0);
}

/* Direct light at an off-screen hit with at most two shadow rays: every
 * additive light of the hit's grid cell is evaluated unshadowed; the
 * strongest (by unshadowed luminance) always traces its ray, and one of the
 * others is picked in proportion to its luminance (a one-sample weighted
 * reservoir), its visibility scaling their whole sum. The estimate stays
 * unbiased and, where one light dominates, nearly noise-free. Local-minimum
 * lights combine by max, so they keep their own rays. */
vec3 RC_SplitSampledVisibility (uint index, vec3 position, vec3 normal, vec3 direction, float distance)
{
	RCLight light = rcLights[index];
	return light.metadata.x == RC_LIGHT_EMISSIVE ? RC_EmissiveVisibilitySamples (light, position, normal, true) :
		RC_LightTransmittance (position, normal, direction, distance, light.metadata.x == RC_LIGHT_DIRECTIONAL);
}
void RC_SplitSampledDirect (vec3 position, vec3 normal, inout uint random, out vec3 direct, out vec3 minimum)
{
	direct = vec3 (0.0); minimum = vec3 (0.0);
	vec3 cell_float = floor ((position - rcLighting.grid_origin.xyz) * rcLighting.grid_inv_cell_size.xyz);
	bool use_grid = (rcLighting.counts.w & 1u) != 0u && all (greaterThanEqual (cell_float, vec3 (0.0))) &&
		all (lessThan (cell_float, vec3 (rcLighting.grid_dimensions.xyz)));
	uint first = 0u, end = rcLighting.counts.x;
	if (use_grid)
	{
		uvec3 cell = uvec3 (cell_float);
		uint index = (cell.z * rcLighting.grid_dimensions.y + cell.y) * rcLighting.grid_dimensions.x + cell.x;
		uint gridFirst = rcLightGridOffsets[index], gridEnd = rcLightGridOffsets[index + 1u];
		if (gridFirst <= gridEnd && gridEnd <= rcLighting.grid_dimensions.w) { first = gridFirst; end = gridEnd; }
		else use_grid = false;
	}
	const uint none = 0xffffffffu;
	/* top: the strongest light so far; pick: the reservoir over all others. */
	uint top = none, pick = none;
	float topWeight = 0.0, topDistance = 0.0, rest = 0.0, pickWeight = 0.0, pickDistance = 0.0;
	vec3 topValue = vec3 (0.0), topDirection = vec3 (0.0), pickValue = vec3 (0.0), pickDirection = vec3 (0.0);
	for (uint j = first; j < end; ++j)
	{
		uint light_index = (use_grid ? rcLightGridIndices[j] : j) & 0x7fffffffu;
		if (light_index >= rcLighting.counts.x) continue;
		RCLight light = rcLights[light_index];
		if (RC_IsLocalMinLight (light)) { minimum = max (minimum, RC_EvaluateOneLight (light, position, normal)); continue; }
		vec3 direction; float distance;
		vec3 value = RC_EvaluateUnshadowedLight (light, position, normal, direction, distance);
		float weight = abs (dot (value, vec3 (0.2126, 0.7152, 0.0722)));
		if (!(weight > 0.0)) continue;
		if (weight > topWeight)
		{
			/* The previous strongest joins the reservoir. */
			uint t = top; float tw = topWeight, td = topDistance; vec3 tv = topValue, tdir = topDirection;
			top = light_index; topWeight = weight; topValue = value; topDirection = direction; topDistance = distance;
			if (t == none) continue;
			light_index = t; weight = tw; value = tv; direction = tdir; distance = td;
		}
		rest += weight;
		if (RC_SplitRandom (random) * rest < weight)
		{
			pick = light_index; pickWeight = weight; pickValue = value; pickDirection = direction; pickDistance = distance;
		}
	}
	if (top != none) direct = topValue * RC_SplitSampledVisibility (top, position, normal, topDirection, topDistance);
	if (pick != none) direct += pickValue * (RC_SplitSampledVisibility (pick, position, normal, pickDirection, pickDistance) * rest / pickWeight);
	direct *= 0.3183098861837907;
	minimum *= 0.3183098861837907;
}

uint RC_SplitFindPrevious (uint key)
{
	if (key == RC_SPLIT_EMPTY) return 0u;
	uint slot = RC_SplitHash (key) & (RC_SPLIT_SLOTS - 1u);
	for (uint i = 0u; i < 32u; ++i, slot = (slot + 1u) & (RC_SPLIT_SLOTS - 1u))
	{
		uint stored = rcSplitPreviousKeys[slot];
		if (stored == key) return rcSplitPreviousSlotProbe[slot];
		if (stored == RC_SPLIT_EMPTY) return 0u;
	}
	return 0u;
}

/* Last frame's cascade 0 irradiance / PI at a hit, from the probe of the
 * cell holding it (nearest octahedral texel). A second bounce averaged over
 * many rays per direction needs no trilinear blend. Probes exist only near
 * surfaces that were visible, so other hits get none (false). */
bool RC_SplitPreviousIrradiance (vec3 position, vec3 normal, out vec3 irradiance)
{
	irradiance = vec3 (0.0);
	if (!(rcSplitPreviousCameraSpacing.w > 0.0)) return false;
	RCSplitFrame previous = rcSplit;
	previous.camera_spacing = rcSplitPreviousCameraSpacing;
	previous.lengths.z = rcSplitPreviousLengths.x;
	uint lod = RC_SplitLod (previous, position);
	uint probe = RC_SplitFindPrevious (RC_SplitKey (RC_SplitNearestCell (previous, position, RC_SplitSpacing (previous, 0u, lod)), lod));
	if (probe == 0u) return false;
	const uint side = RC_SPLIT_IRRADIANCE_SIDE;
	uvec2 texel = min (uvec2 (RC_SplitOctEncode (normal) * float (side)), uvec2 (side - 1u));
	irradiance = RC_SplitUnpackRGB9E5 (rcSplitPreviousIrradiance[(probe - 1u) * side * side + texel.y * side + texel.x]);
	return true;
}

/* RC_ShadeHit for split rays: on-screen hits reuse the receiver's direct
 * light; others evaluate it (all shadow rays, or sampled rays). With bounces,
 * a hit's indirect light is last frame's split irradiance where a probe
 * existed, else the world-space probe field (which r_radiance 2 keeps
 * updating): probes exist only near visible surfaces, and most hits land on
 * surfaces the camera does not see. Repeated frames converge toward
 * multi-bounce transport as in RC_ShadeHit. */
vec3 RC_SplitShadeHit (RCSceneHit hit, vec3 direction, inout uint random)
{
	if ((hit.flags & RC_SCENE_SKY) != 0u) return RC_SkyRadiance (direction);
	/* The back of a one-sided face is the inside of a wall (RC_ShadeHit). */
	if ((hit.flags & (RC_SCENE_ORIENTED | RC_SCENE_LIQUID)) == RC_SCENE_ORIENTED &&
		dot (hit.normal, direction) >= 0.0) return vec3 (0.0);
	vec3 normal = dot (hit.normal, direction) > 0.0 ? -hit.normal : hit.normal;
	vec3 indirect = vec3 (0.0);
	float bounceGain = min (RC_BounceGain (), 0.95);
	if ((rcPush.flags & RC_SPLIT_FLAG_BOUNCE) != 0u && bounceGain > 0.0)
	{
		vec3 point = hit.position + normal * 0.05;
		if (RC_SplitPreviousIrradiance (point, normal, indirect) || RC_SampleDiffuse (point, normal, indirect)) indirect *= bounceGain;
		else indirect = vec3 (0.0);
	}
	vec3 direct, minimum;
	if (!RC_SplitScreenDirect (hit, normal, direct, minimum))
	{
		if ((rcPush.flags & RC_SPLIT_FLAG_SAMPLED_LIGHTS) != 0u) RC_SplitSampledDirect (hit.position, normal, random, direct, minimum);
		else RC_EvaluateDirectComponents (hit.position, normal, direct, minimum);
	}
	vec3 incoming = RC_CombineDirectIndirect (direct, minimum, max (indirect, RC_SkyAmbient (normal)));
	vec3 diffuse = RC_MaterialDiffuse (hit);
	vec3 emission = (hit.flags & RC_SCENE_EMISSIVE_PROXY) != 0u ? vec3 (0.0) : RC_MaterialEmission (hit);
	if ((rcLighting.counts.w & 4u) != 0u) emission *= max (rcLighting.grid_inv_cell_size.w, 0.0);
	return emission + diffuse * incoming;
}

void main ()
{
	/* One invocation per ray-stride square, in 8x8 tiles of squares, so
	 * every lane has a ray unless the cap dropped it. */
	uint lane = gl_LocalInvocationIndex;
	uvec2 square = gl_WorkGroupID.xy * 8u + uvec2 (lane & 7u, lane >> 3u);
	ivec2 pixel = ivec2 (square * max (rcSplit.extent.z, 1u) + RC_SplitTracePhase ());
	if (any (greaterThanEqual (uvec2 (pixel), rcSplit.extent.xy))) return;
	uint probe0 = rcSplitPixelProbe[pixel.y * rcSplit.extent.x + pixel.x];
	vec3 position, normal;
	if (probe0 == 0u || !RC_SplitReceiver (pixel, position, normal)) return;
	--probe0;
	uint self = rcSplitProbeBase[0] + probe0;
	uint index = rcSplitProbes[self].offset + atomicAdd (rcSplitCursor[self], 1u);
	/* A per-frame jitter moves the whole sequence; the R2 slices stay intact. */
	vec2 jitter = RC_SplitR2 (rcSplit.extent.w * 7919u + 13u);
	vec3 direction = RC_SplitDecodeDir (fract (RC_SplitR2 (index) + jitter));
	direction *= dot (direction, normal) < 0.0 ? -1.0 : 1.0;
	vec3 origin = position + normal * rcSplit.lengths.w;
	uint random = RC_SplitHash (uint (pixel.x) * 73856093u ^ uint (pixel.y) * 19349663u ^ rcSplit.extent.w * 83492791u);
	RCSceneHit hit;
	vec3 radiance = vec3 (0.0);
	float t = 3.0e38;
	if (RC_SceneTrace (origin, direction, 0.0, 1.0e30, hit))
	{
		radiance = max (RC_SplitShadeHit (hit, direction, random), vec3 (0.0));
		t = hit.distance;
	}
	else if ((rcLighting.counts.w & 16u) == 0u) radiance = max (RC_SkyRadiance (direction), vec3 (0.0));
	uint hitCascade = RC_SplitCascadeOf (t, RC_SplitLod (rcSplit, position));
	/* Walk the parent chain: the parent of the nearest cascade n probe is the
	 * nearest cascade n + 1 probe, because cells nest. */
	uint probe = probe0;
	for (uint cascade = 0u; cascade <= hitCascade; ++cascade)
	{
		RC_SplitDeposit (cascade, probe, direction, radiance, cascade < hitCascade);
		if (cascade == hitCascade) break;
		probe = rcSplitProbes[rcSplitProbeBase[cascade] + probe].parent;
		if (probe == RC_SPLIT_NONE) break;
	}
}
