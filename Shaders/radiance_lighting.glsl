/* Runtime direct-light and material evaluation shared by cascade backends.
 * Include radiance_scene_trace.glsl before this file. All radiometric values
 * are linear; the host applies Quake lightstyles before uploading lights.
 *
 * set 2 binding 0: RCLight[] (80-byte records, radiance_lights.h)
 *       binding 1: counts, sky radiance, and optional light-grid parameters
 *       binding 2: RCMaterial[] (80-byte records)
 *       binding 3: albedo/emission texture array, sampled with repeat UVs
 *       binding 4: CSR light-grid cell offsets
 *       binding 5: CSR light-grid light indices
 * A material with no corresponding texture uses its constant value. Texture
 * layers are supplied by the scene uploader, not BSP lightmap atlases.
 *
 * Visibility is a colour: one where nothing lies between a point and a light,
 * zero where something opaque does, and the product of the transmission of
 * the transmissive surfaces crossed otherwise.
 */
#ifndef RC_LIGHTING_GLSL
#define RC_LIGHTING_GLSL
#ifndef RC_LIGHT_SET
#define RC_LIGHT_SET 2
#endif
#ifndef RC_LIGHT_BINDING_BASE
#define RC_LIGHT_BINDING_BASE 0
#endif

#include "radiance_light_query_free.glsl"
#include "radiance_light_record.glsl"
/* Shaders that enable GL_EXT_control_flow_attributes define this as
 * [[dont_unroll]] so that each ray loop inlines one scene traversal. */
#ifndef RC_DONT_UNROLL
#define RC_DONT_UNROLL
#endif

const uint RC_MATERIAL_ALBEDO_TEXTURE = 1u;
const uint RC_MATERIAL_EMISSION_TEXTURE = 2u;
/* Must match RC_ATLAS_PAGES in radiance_lights.h. */
#ifndef RC_ATLAS_PAGES
#define RC_ATLAS_PAGES 5
#endif

struct RCMaterial
{
	vec4 albedo_alpha;
	vec4 emission;
	uvec4 layers_flags; // albedo layer, emission layer, flags, transmission (OpenPBR_TransmissionWord)
	uvec4 albedo_rect; // x, y, width, height in texels
	uvec4 emission_rect;
};
layout (std430, set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 2) readonly buffer RCMaterials { RCMaterial rcMaterials[]; };
layout (set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 3) uniform sampler2DArray rcMaterialAtlas[RC_ATLAS_PAGES];
/* Bindless per-material textures, streamed by the texture manager. The array
 * index is the material id, so a ray can fetch any material's texture. */
#ifndef RC_BINDLESS_MATERIALS
#define RC_BINDLESS_MATERIALS 4096u
#endif
layout (set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 8) uniform sampler2D rcRadianceAlbedo[RC_BINDLESS_MATERIALS];
layout (set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 9) uniform sampler2D rcRadianceEmission[RC_BINDLESS_MATERIALS];
layout (std430, set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 4) readonly buffer RCLightGridOffsets { uint rcLightGridOffsets[]; };
layout (std430, set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 5) readonly buffer RCLightGridIndices { uint rcLightGridIndices[]; };

#if RC_RECEIVER_SHADOW_EXPORT
/* Visibility of the light evaluated last, for the soft shadow selection. */
vec3 rcShadowLast = vec3 (0.0);
#endif

/* The receiver's normal turned to the side the light is on. A receiver lit
 * on both sides evaluates every light with it. */
vec3 RC_LightSideNormal (RCLight light, vec3 position, vec3 normal)
{
	vec3 toLight = light.metadata.x == RC_LIGHT_DIRECTIONAL ? -light.direction_cone.xyz :
		(light.metadata.x == RC_LIGHT_EMISSIVE ? RC_ClosestEmissionPoint (light, position) : light.position_radius.xyz) - position;
	return dot (normal, toLight) < 0.0 ? -normal : normal;
}

float RC_BounceGain ()
{
	if ((rcLighting.counts.w & 8u) == 0u) return 1.0;
	float gain = rcLighting.bounce_parameters.x;
	return isnan (gain) || isinf (gain) ? 1.0 : max (gain, 0.0);
}

/* Apply only at receivers. Probe transport remains camera-independent. */
float RC_IndirectDistanceWeight (vec3 position)
{
	float endDistance = rcLighting.gi_camera_fade.w;
	if (endDistance <= 0.0) return 1.0;
	endDistance = max (endDistance, 1.0); /* keep smoothstep edges distinct */
	return 1.0 - smoothstep (endDistance * 0.75, endDistance, distance (position, rcLighting.gi_camera_fade.xyz));
}

/* Select a page by constant index so no nonuniform-descriptor extension is
 * required. `page` varies per material, but each branch indexes a constant
 * sampler element, which is ordinary dynamic control flow. */
vec4 RC_AtlasFetch (uint page, ivec3 coord)
{
	if (page == 0u) return texelFetch (rcMaterialAtlas[0], coord, 0);
	if (page == 1u) return texelFetch (rcMaterialAtlas[1], coord, 0);
	if (page == 2u) return texelFetch (rcMaterialAtlas[2], coord, 0);
	if (page == 3u) return texelFetch (rcMaterialAtlas[3], coord, 0);
	return texelFetch (rcMaterialAtlas[RC_ATLAS_PAGES - 1], coord, 0);
}

vec4 RC_AtlasNearest (vec2 uv, uint packed_layer, uvec4 rect)
{
	if (rect.z == 0u || rect.w == 0u) return vec4 (0.0);
	/* Fetch only original texels, including across negative/repeated UVs.
	 * Unlike normalized sampling this never bleeds into a neighboring rect. */
	const uint page = packed_layer >> 16;
	const uint layer = packed_layer & 0xffffu;
	uvec2 pixel = min (uvec2 (fract (uv) * vec2 (rect.zw)), rect.zw - uvec2 (1));
	return RC_AtlasFetch (page, ivec3 (ivec2 (rect.xy + pixel), int (layer)));
}

vec4 RC_MaterialAlbedo (RCSceneHit hit)
{
	if (hit.material >= rcLighting.counts.y) return vec4 (0.0);
	RCMaterial material = rcMaterials[hit.material];
	vec4 result = material.albedo_alpha;
	if ((material.layers_flags.z & RC_MATERIAL_ALBEDO_TEXTURE) != 0u)
		result *= texture (rcRadianceAlbedo[nonuniformEXT(hit.material)], hit.uv);
	return result;
}

/* Diffuse reflectance at a hit: a transmissive material reflects what it
 * does not let through. */
vec3 RC_MaterialDiffuse (RCSceneHit hit)
{
	vec3 albedo = clamp (RC_MaterialAlbedo (hit).rgb, vec3 (0.0), vec3 (1.0));
	if (hit.material >= rcLighting.counts.y) return albedo;
	return albedo * (1.0 - float (rcMaterials[hit.material].layers_flags.w >> 24) * (1.0 / 255.0));
}

/* Whether a cutout or transmissive hit stops a shadow ray. A hole in a cutout
 * does not. With `cross`, light goes on through a transmissive material and
 * `through` takes its colour, until too little is left to matter. One read of
 * the material and its texel serves both rules. */
bool RC_ShadowHit (RCSceneHit hit, vec3 direction, bool cross, inout vec3 through)
{
	/* A surface that casts no shadow is not there for a ray going to a light. */
	if (cross && (hit.flags & RC_SCENE_NO_SHADOW) != 0u) return false;
	vec4 albedo = vec4 (0.0);
	uint word = 0u;
	if (hit.material < rcLighting.counts.y)
	{
		RCMaterial material = rcMaterials[hit.material];
		albedo = material.albedo_alpha;
		if ((material.layers_flags.z & RC_MATERIAL_ALBEDO_TEXTURE) != 0u)
			albedo *= texture (rcRadianceAlbedo[nonuniformEXT(hit.material)], hit.uv);
		word = material.layers_flags.w;
	}
	if ((hit.flags & RC_SCENE_CUTOUT) != 0u && albedo.a < 0.666) return false;
	if (!cross || (hit.flags & RC_SCENE_TRANSMISSIVE) == 0u) return true;
	/* A brush is crossed twice; its material counts once, where the ray enters. */
	if ((hit.flags & RC_SCENE_ORIENTED) != 0u && dot (hit.normal, direction) > 0.0) return false;
	through *= vec3 (word & 255u, (word >> 8) & 255u, (word >> 16) & 255u) * (1.0 / 255.0) * clamp (albedo.rgb, vec3 (0.0), vec3 (1.0));
	return max (through.r, max (through.g, through.b)) <= 0.002;
}

vec3 RC_MaterialEmission (RCSceneHit hit)
{
	if (hit.material >= rcLighting.counts.y) return vec3 (0.0);
	RCMaterial material = rcMaterials[hit.material];
	vec3 result = material.emission.rgb * material.emission.a;
	if ((material.layers_flags.z & RC_MATERIAL_EMISSION_TEXTURE) != 0u)
	{
		vec4 texel = texture (rcRadianceEmission[nonuniformEXT(hit.material)], hit.uv);
		result *= texel.rgb * texel.a;
	}
	return max (result, vec3 (0.0));
}

bool RC_AcceptHit (RCSceneHit hit)
{
	/* Sky is a terminal environment hit; otherwise a ray could continue into
	 * unrelated geometry behind the sky boundary. Liquids remain transparent. */
	if ((hit.flags & RC_SCENE_SKY) != 0u) return true;
	if ((hit.flags & RC_SCENE_LIQUID) != 0u) return false;
	if ((hit.flags & RC_SCENE_CUTOUT) != 0u) return RC_MaterialAlbedo (hit).a >= 0.666;
	return true;
}

/* Ray direction points away from the shaded point toward the light. A local
 * light's ray may meet its surfaces in any order, so the traversal crosses the
 * transmissive ones itself. The sun's ray needs the nearest surface, which
 * must be sky: it crosses a transmissive one and goes on from there. */
vec3 RC_LightTransmittance (vec3 position, vec3 normal, vec3 direction, float distance, bool directional)
{
	vec3 start = position + normal * 0.05, through = vec3 (1.0);
	float reach = max (0.01, distance - 0.1), from = 0.01;
#if RC_LIGHT_LOOP_V2 && !defined(RC_HARDWARE_RAY_QUERY)
	/* One scene query for both kinds, so callers inline one traversal. The
	 * software backend has no batch instances to test. */
	RC_DONT_UNROLL for (uint layer = 0u; layer <= RC_TRANSMISSION_LAYERS; ++layer)
	{
		uint blockerTriangle, blockerFlags; float blockerT; vec2 blockerBary;
		if (!RC_SceneQuery (start, direction, from, reach, !directional, through,
			blockerTriangle, blockerFlags, blockerT, blockerBary)) return through;
		if (!directional) break;
		if ((blockerFlags & RC_SCENE_SKY) != 0u) return through;
		if ((blockerFlags & (RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW)) == 0u ||
			RC_ShadowHit (RC_MakeHit (blockerTriangle, start, direction, blockerT, blockerBary), direction, true, through)) break;
		from = blockerT + 0.01;
	}
	return vec3 (0.0);
#else
	if (!directional)
		return RC_SceneOccluded (start, direction, from, reach, through) ? vec3 (0.0) : through;
	RC_DONT_UNROLL for (uint layer = 0u; layer <= RC_TRANSMISSION_LAYERS; ++layer)
	{
		RCSceneHit blocker;
		if (!RC_SceneTrace (start, direction, from, reach, blocker))
			return RC_SceneBatchOccluded (start, direction, 0.01, reach) ? vec3 (0.0) : through;
		/* A sky portal exposes an environment/directional source, but it is still
		 * a boundary between the receiver and an ordinary point or spot light. */
		if ((blocker.flags & RC_SCENE_SKY) != 0u)
			return RC_SceneBatchOccluded (start, direction, 0.01, blocker.distance) ? vec3 (0.0) : through;
		if ((blocker.flags & (RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW)) == 0u || RC_ShadowHit (blocker, direction, true, through)) break;
		from = blocker.distance + 0.01;
	}
	return vec3 (0.0);
#endif
}

bool RC_LightVisible (vec3 position, vec3 normal, vec3 direction, float distance, bool directional)
{
	vec3 through = RC_LightTransmittance (position, normal, direction, distance, directional);
	return max (through.r, max (through.g, through.b)) > 0.0;
}





vec3 RC_EmissiveVisibilitySamples (RCLight light, vec3 position, vec3 normal, bool singleSample)
{
	vec3 centerDelta = light.position_radius.xyz - position;
	float centerDistance = length (centerDelta);
	if (centerDistance <= 1e-5) return vec3 (0.0);
	vec3 axis, tangent, bitangent;
	float halfWidth = max (light.area_axis.w, 0.0), halfHeight = max (light.direction_cone.w, 0.0);
	if (!RC_EmissiveBasis (light, axis, tangent, bitangent))
		return RC_LightTransmittance (position, normal, centerDelta / centerDistance, centerDistance, false);
	/* Tap a rectangle in the actual emitting plane. Move endpoints slightly toward
	 * the receiver so that the emissive polygon does not shadow itself. */
	float facing = dot (position - light.position_radius.xyz, axis) >= 0.0 ? 1.0 : -1.0;
	vec3 center = light.position_radius.xyz + axis * (0.1 * facing);
	/* Low quality keeps every source and its occlusion test, but approximates
	 * area visibility with one sample. Aim at the same closest point used by
	 * its attenuation: a large emitter's center can be hidden while the
	 * nearby part that illuminates this receiver is visible. */
	if (singleSample)
	{
		vec3 offset = position - light.position_radius.xyz;
		vec3 target = center + tangent * clamp (dot (offset, tangent), -halfWidth, halfWidth) +
			bitangent * clamp (dot (offset, bitangent), -halfHeight, halfHeight);
		vec3 delta = target - position;
		float distance = length (delta);
		if (distance <= 1e-5) return vec3 (0.0);
		vec3 toTarget = delta / distance;
		return RC_LightTransmittance (position, normal, toTarget, RC_EmissiveRayReach (light, position, toTarget, distance), false);
	}
	const vec2 taps[4] = vec2[4](vec2(-0.5, -0.5), vec2(0.5, -0.5), vec2(-0.5, 0.5), vec2(0.5, 0.5));
	vec3 visible = vec3 (0.0);
	for (uint i = 0u; i < 4u; ++i)
	{
		vec3 target = center + tangent * (halfWidth * taps[i].x) + bitangent * (halfHeight * taps[i].y);
		vec3 delta = target - position;
		float distance = length (delta);
		if (distance <= 1e-5) continue;
		vec3 toTarget = delta / distance;
		visible += 0.25 * RC_LightTransmittance (position, normal, toTarget, RC_EmissiveRayReach (light, position, toTarget, distance), false);
	}
	return visible;
}

vec3 RC_EmissiveVisibility (RCLight light, vec3 position, vec3 normal)
{
	return RC_EmissiveVisibilitySamples (light, position, normal, rcLighting.bounce_parameters.y >= 0.5);
}

/* Quake's compiled map `delay` selects the attenuation formula. `wait` is
 * stored in the upper bits of metadata.w; dynamic lights retain their usual
 * finite-range falloff. Values match GetLightValue in the map light tool,
 * with finite inverse-light bounds chosen by the CPU light grid. */




/* Compiler angle sensitivity gives exactly grazing receivers a nonzero
 * contribution. Reconstruction and derivative noise can cross zero; keep
 * that numerical neighborhood on the same side of the angular step. */

#if RC_LIGHT_LOOP_V2
/* r_radiance_light_loop 1: each light is set up once (shared with soft-shadow
 * scoring) and all of its rays go through one RC_LightVisible call site. */
/* Shadow rays of one light: its direction, an emitter without a basis (its
 * centre), an emitter's closest point, or four emitter taps worth 0.25 each. */
const uint RC_RAYS_LIGHT = 0u;
const uint RC_RAYS_SUN = 1u;
const uint RC_RAYS_EMISSIVE_CENTRE = 2u;
const uint RC_RAYS_EMISSIVE_CLOSEST = 3u;
const uint RC_RAYS_EMISSIVE_TAPS = 4u;

/* Everything about one light at a receiver except visibility. False means it
 * contributes nothing. Otherwise its contribution is color * (scale *
 * visibility), or color * scale for a local minimum light when visibility is
 * positive, where visibility comes from RC_LightVisibility. With rays == 0 the
 * light is still lit for soft-shadow scoring but certainly invisible. */
bool RC_LightSetup (RCLight light, vec3 position, vec3 normal, out vec3 color, out float scale,
	out vec3 direction, out float distance, out uint mode, out uint rays)
{
	color = vec3 (0.0); scale = 0.0; direction = vec3 (0.0); distance = 0.0; mode = RC_RAYS_LIGHT; rays = 1u;
	/* Only the side an emitter shines to (RC_EmitterSideLit). */
	if (!RC_EmitterSideLit (light, position)) return false;
	/* area_axis.z marks compiler-style angle and spot parameters. Emissive,
	 * dynamic, KEX and older synthetic sources retain their existing shading. */
	bool compilerLight = (light.metadata.z & 17u) == 1u && light.metadata.x != RC_LIGHT_EMISSIVE && light.area_axis.z == 1.0;
	float gain = 1.0;
	if ((rcLighting.counts.w & 4u) != 0u)
	{
		if (light.metadata.x == RC_LIGHT_EMISSIVE) gain = max (rcLighting.grid_inv_cell_size.w, 0.0);
		else if (light.metadata.x != RC_LIGHT_DIRECTIONAL) gain = max (rcLighting.grid_origin.w, 0.0);
	}
	color = max (light.color_intensity.rgb, vec3 (0.0));
	if (gain <= 0.0 || light.color_intensity.w == 0.0 ||
		(light.color_intensity.w < 0.0 && (light.metadata.z & 17u) != 1u) ||
		max (max (color.r, color.g), color.b) <= 0.0) return false;
	if (RC_IsLocalMinLight (light))
	{
		vec3 delta = light.position_radius.xyz - position;
		distance = length (delta);
		if (distance < 1e-5 || light.color_intensity.w < 0.0) return false;
		direction = delta / distance;
		scale = light.color_intensity.w * gain;
		return true;
	}
	float attenuation = 1.0;
	if (light.metadata.x == RC_LIGHT_DIRECTIONAL)
	{
		direction = -light.direction_cone.xyz;
		float len = length (direction);
		if (len < 1e-6) return false;
		direction /= len;
		/* The sun has no finite position. Limiting this ray to a fixed map
		 * distance leaks light through occluders farther away on large maps.
		 * Keep the endpoint finite for ray-query implementations while
		 * covering any representable Quake map geometry. */
		distance = 1e30;
		mode = RC_RAYS_SUN;
	}
	else
	{
		vec3 source = light.metadata.x == RC_LIGHT_EMISSIVE ? RC_ClosestEmissionPoint (light, position) : light.position_radius.xyz;
		vec3 delta = source - position;
		/* Scale the compiler-only grazing tolerance by source distance so this
		 * early rejection agrees with the normalized cosine test below. */
		float facing = dot (normal, delta);
		/* An emitter counts when some of it is in front (RC_EmitterInFront). */
		if (light.metadata.x == RC_LIGHT_EMISSIVE ? !RC_EmitterInFront (light, position, normal) :
			(!compilerLight && facing <= 0.0)) return false;
		distance = length (delta);
		if (distance < 1e-5 || (compilerLight && facing < -RC_COMPILER_GRAZING_COSINE * distance)) return false;
		direction = delta / distance;
		attenuation = RC_LightFalloff (light, distance);
		if (light.metadata.x == RC_LIGHT_SPOT)
		{
			float cone = dot (-direction, light.direction_cone.xyz);
			float edge = clamp (light.direction_cone.w, -1.0, compilerLight ? 1.0 : 0.9999);
			if (compilerLight)
			{
				float inner = clamp (light.area_axis.y, edge, 1.0);
				/* ericw uses a hard cone by default; _softangle supplies a
				 * smaller inner cone with a linear transition in cosine space. */
				attenuation *= cone < edge ? 0.0 : (inner > edge && cone < inner ? (cone - edge) / (inner - edge) : 1.0);
			}
			else if ((light.metadata.z & 16u) != 0u)
				/* KEX ComputeSpotLight fades linearly in cosine space from
				 * the cone edge to its axis. */
				attenuation *= clamp ((cone - edge) / (1.0 - edge), 0.0, 1.0);
			else attenuation *= smoothstep (edge, mix (edge, 1.0, 0.25), cone);
		}
	}
	float rawCosine = dot (normal, direction);
	if (light.metadata.x == RC_LIGHT_EMISSIVE && attenuation > 0.0)
	{
		/* Over the emitter's whole rectangle, not its closest point. Not for
		 * a light out of reach: it is dropped below. */
		vec3 seenFrom;
		rawCosine = RC_EmissiveCosine (light, position, normal, direction, distance, seenFrom);
	}
	if (rawCosine < (compilerLight ? -RC_COMPILER_GRAZING_COSINE : 0.0) ||
		(rawCosine == 0.0 && !compilerLight) || attenuation <= 0.0) return false;
	float cosine = max (rawCosine, 0.0);
	if (compilerLight) cosine = mix (1.0, cosine, clamp (light.area_axis.x, 0.0, 1.0));
	scale = light.color_intensity.w * cosine * attenuation * gain;
	if (light.metadata.x == RC_LIGHT_EMISSIVE)
	{
		/* RC_EmissiveVisibilitySamples' cases, traced by RC_LightRay. */
		vec3 axis, tangent, bitangent;
		if (length (light.position_radius.xyz - position) <= 1e-5) rays = 0u;
		else if (!RC_EmissiveBasis (light, axis, tangent, bitangent)) mode = RC_RAYS_EMISSIVE_CENTRE;
		else if (rcLighting.bounce_parameters.y >= 0.5) mode = RC_RAYS_EMISSIVE_CLOSEST;
		else { mode = RC_RAYS_EMISSIVE_TAPS; rays = 4u; }
	}
	return true;
}

/* Ray `index` of a light set up by RC_LightSetup. False skips the ray. */
bool RC_LightRay (RCLight light, vec3 position, uint mode, uint index, vec3 direction, float distance,
	out vec3 rayDirection, out float rayDistance)
{
	rayDirection = direction; rayDistance = distance;
	if (mode <= RC_RAYS_SUN) return true;
	if (mode == RC_RAYS_EMISSIVE_CENTRE)
	{
		vec3 centerDelta = light.position_radius.xyz - position;
		rayDistance = length (centerDelta);
		rayDirection = centerDelta / rayDistance;
		return true;
	}
	vec3 axis, tangent, bitangent;
	RC_EmissiveBasis (light, axis, tangent, bitangent);
	float halfWidth = max (light.area_axis.w, 0.0), halfHeight = max (light.direction_cone.w, 0.0);
	float facing = dot (position - light.position_radius.xyz, axis) >= 0.0 ? 1.0 : -1.0;
	vec3 center = light.position_radius.xyz + axis * (0.1 * facing), target;
	if (mode == RC_RAYS_EMISSIVE_CLOSEST)
	{
		vec3 offset = position - light.position_radius.xyz;
		target = center + tangent * clamp (dot (offset, tangent), -halfWidth, halfWidth) +
			bitangent * clamp (dot (offset, bitangent), -halfHeight, halfHeight);
	}
	else
	{
		vec2 tap = vec2 ((index & 1u) != 0u ? 0.5 : -0.5, (index & 2u) != 0u ? 0.5 : -0.5);
		target = center + tangent * (halfWidth * tap.x) + bitangent * (halfHeight * tap.y);
	}
	vec3 delta = target - position;
	rayDistance = length (delta);
	if (rayDistance <= 1e-5) return false;
	rayDirection = delta / rayDistance;
	rayDistance = RC_EmissiveRayReach (light, position, rayDirection, rayDistance);
	return true;
}

/* All shadow rays of a light through one RC_LightTransmittance call site. */
vec3 RC_LightVisibility (RCLight light, vec3 position, vec3 normal, vec3 direction, float distance, uint mode, uint rays)
{
	float weight = mode == RC_RAYS_EMISSIVE_TAPS ? 0.25 : 1.0;
	vec3 visible = vec3 (0.0);
	RC_DONT_UNROLL for (uint i = 0u; i < rays; ++i)
	{
		vec3 rayDirection; float rayDistance;
		if (RC_LightRay (light, position, mode, i, direction, distance, rayDirection, rayDistance))
			visible += weight * RC_LightTransmittance (position, normal, rayDirection, rayDistance, mode == RC_RAYS_SUN);
	}
	return visible;
}

/* Hard contribution of one light. hidden: the light grid proved every shadow
 * ray from this receiver blocked (RADIANCE_GRID_HIDDEN), so none is traced. */
vec3 RC_LightValue (RCLight light, vec3 position, vec3 normal, bool hidden, out vec3 unshadowed)
{
	vec3 color, direction; float scale, distance; uint mode, rays;
	unshadowed = vec3 (0.0);
#if RC_RECEIVER_SHADOW_EXPORT
	rcShadowLast = vec3 (0.0);
#endif
	if (!RC_LightSetup (light, position, normal, color, scale, direction, distance, mode, rays)) return vec3 (0.0);
	bool minimum = RC_IsLocalMinLight (light);
	if (!minimum) unshadowed = color * scale;
	if (hidden) return vec3 (0.0);
	vec3 visibility = RC_LightVisibility (light, position, normal, direction, distance, mode, rays);
	if (max (visibility.r, max (visibility.g, visibility.b)) <= 0.0) return vec3 (0.0);
#if RC_RECEIVER_SHADOW_EXPORT
	rcShadowLast = visibility;
#endif
	return minimum ? color * scale : color * (scale * visibility);
}

vec3 RC_EvaluateOneLight (RCLight light, vec3 position, vec3 normal)
{
	vec3 unshadowed;
	return RC_LightValue (light, position, normal, false, unshadowed);
}

#else
vec3 RC_EvaluateOneLight (RCLight light, vec3 position, vec3 normal)
{
#if RC_RECEIVER_SHADOW_EXPORT
	rcShadowLast = vec3 (0.0);
#endif
#if RC_LIGHT_RECORD_EXPORT
	rcRecordUnshadowed = vec3 (0.0);
#endif
	/* Only the side an emitter shines to (RC_EmitterSideLit). */
	if (!RC_EmitterSideLit (light, position)) return vec3 (0.0);
	/* area_axis.z marks compiler-style angle and spot parameters. Emissive,
	 * dynamic, KEX and older synthetic sources retain their existing shading. */
	bool compilerLight = (light.metadata.z & 17u) == 1u && light.metadata.x != RC_LIGHT_EMISSIVE && light.area_axis.z == 1.0;
	float gain = 1.0;
	if ((rcLighting.counts.w & 4u) != 0u)
	{
		if (light.metadata.x == RC_LIGHT_EMISSIVE) gain = max (rcLighting.grid_inv_cell_size.w, 0.0);
		else if (light.metadata.x != RC_LIGHT_DIRECTIONAL) gain = max (rcLighting.grid_origin.w, 0.0);
	}
	vec3 color = max (light.color_intensity.rgb, vec3 (0.0));
	if (gain <= 0.0 || light.color_intensity.w == 0.0 ||
		(light.color_intensity.w < 0.0 && (light.metadata.z & 17u) != 1u) ||
		max (max (color.r, color.g), color.b) <= 0.0) return vec3 (0.0);
	if (RC_IsLocalMinLight (light))
	{
		vec3 delta = light.position_radius.xyz - position;
		float distance = length (delta);
		if (distance < 1e-5 || light.color_intensity.w < 0.0) return vec3 (0.0);
		return RC_LightVisible (position, normal, delta / distance, distance, false) ?
			color * (light.color_intensity.w * gain) : vec3 (0.0);
	}
	vec3 direction;
	float distance, attenuation = 1.0;
	if (light.metadata.x == RC_LIGHT_DIRECTIONAL)
	{
		direction = -light.direction_cone.xyz;
		float len = length (direction);
		if (len < 1e-6) return vec3 (0.0);
		direction /= len;
		/* The sun has no finite position. Limiting this ray to a fixed map
		 * distance leaks light through occluders farther away on large maps.
		 * Keep the endpoint finite for ray-query implementations while
		 * covering any representable Quake map geometry. */
		distance = 1e30;
	}
	else
	{
		vec3 source = light.metadata.x == RC_LIGHT_EMISSIVE ? RC_ClosestEmissionPoint (light, position) : light.position_radius.xyz;
		vec3 delta = source - position;
		/* Scale the compiler-only grazing tolerance by source distance so this
		 * early rejection agrees with the normalized cosine test below. */
		float facing = dot (normal, delta);
		/* An emitter counts when some of it is in front (RC_EmitterInFront). */
		if (light.metadata.x == RC_LIGHT_EMISSIVE ? !RC_EmitterInFront (light, position, normal) :
			(!compilerLight && facing <= 0.0)) return vec3 (0.0);
		distance = length (delta);
		if (distance < 1e-5 || (compilerLight && facing < -RC_COMPILER_GRAZING_COSINE * distance)) return vec3 (0.0);
		direction = delta / distance;
		attenuation = RC_LightFalloff (light, distance);
		if (light.metadata.x == RC_LIGHT_SPOT)
		{
			float cone = dot (-direction, light.direction_cone.xyz);
			float edge = clamp (light.direction_cone.w, -1.0, compilerLight ? 1.0 : 0.9999);
			if (compilerLight)
			{
				float inner = clamp (light.area_axis.y, edge, 1.0);
				/* ericw uses a hard cone by default; _softangle supplies a
				 * smaller inner cone with a linear transition in cosine space. */
				attenuation *= cone < edge ? 0.0 : (inner > edge && cone < inner ? (cone - edge) / (inner - edge) : 1.0);
			}
			else if ((light.metadata.z & 16u) != 0u)
				/* KEX ComputeSpotLight fades linearly in cosine space from
				 * the cone edge to its axis. */
				attenuation *= clamp ((cone - edge) / (1.0 - edge), 0.0, 1.0);
			else attenuation *= smoothstep (edge, mix (edge, 1.0, 0.25), cone);
		}
	}
	float rawCosine = dot (normal, direction);
	if (light.metadata.x == RC_LIGHT_EMISSIVE && attenuation > 0.0)
	{
		/* Over the emitter's whole rectangle, not its closest point. Not for
		 * a light out of reach: it is dropped below. */
		vec3 seenFrom;
		rawCosine = RC_EmissiveCosine (light, position, normal, direction, distance, seenFrom);
	}
	if (rawCosine < (compilerLight ? -RC_COMPILER_GRAZING_COSINE : 0.0) ||
		(rawCosine == 0.0 && !compilerLight) || attenuation <= 0.0) return vec3 (0.0);
	float cosine = max (rawCosine, 0.0);
	if (compilerLight) cosine = mix (1.0, cosine, clamp (light.area_axis.x, 0.0, 1.0));
#if RC_LIGHT_RECORD_EXPORT
	rcRecordUnshadowed = color * (light.color_intensity.w * cosine * attenuation * gain);
#endif
	vec3 visibility = light.metadata.x == RC_LIGHT_EMISSIVE ? RC_EmissiveVisibility (light, position, normal) :
		RC_LightTransmittance (position, normal, direction, distance, light.metadata.x == RC_LIGHT_DIRECTIONAL);
	if (max (visibility.r, max (visibility.g, visibility.b)) <= 0.0) return vec3 (0.0);
#if RC_RECEIVER_SHADOW_EXPORT
	rcShadowLast = visibility;
#endif
	return color * ((light.color_intensity.w * cosine * attenuation * gain) * visibility);
}

#endif

#if RC_RECEIVER_SHADOW_EXPORT || RC_RECEIVER_SOFT_POST
#include "radiance_light_unshadowed.glsl"
#include "radiance_receiver_shadow_source.glsl"
#endif
#if RC_RECEIVER_SHADOW_EXPORT
#include "radiance_receiver_shadow_metadata.glsl"
#endif
#if RC_RECEIVER_SOFT_POST
#include "radiance_receiver_shadows.glsl"
#endif

/* Keep signed additive light separate from the local minimum, which must be
 * applied after indirect lighting. Both outputs are in irradiance units.
 * twoSided: the receiver's material lets light through, so the light arriving
 * on its back counts as well, evaluated and traced from that side. */
void RC_EvaluateDirectSided (vec3 position, vec3 normal, bool twoSided, out vec3 direct, out vec3 minimum)
{
#if RC_RECEIVER_SHADOW_EXPORT
    RC_ReceiverShadowReset();
#endif
#if RC_LIGHT_RECORD_EXPORT
	RC_LightRecordReset ();
#endif
	direct = vec3 (0.0);
	minimum = vec3 (0.0);
	vec3 cell_float = floor ((position - rcLighting.grid_origin.xyz) * rcLighting.grid_inv_cell_size.xyz);
	bool use_grid = (rcLighting.counts.w & 1u) != 0u && all (greaterThanEqual (cell_float, vec3 (0.0))) &&
		all (lessThan (cell_float, vec3 (rcLighting.grid_dimensions.xyz)));
#if RC_LIGHT_LOOP_V2
	/* Invalid/unavailable grids and hits outside the grid keep all sources.
	 * One loop for both keeps one inlined copy of the light and its rays. */
	uint first = 0u, end = rcLighting.counts.x;
	if (use_grid)
	{
		uvec3 cell = uvec3 (cell_float);
		uint index = (cell.z * rcLighting.grid_dimensions.y + cell.y) * rcLighting.grid_dimensions.x + cell.x;
		uint gridFirst = rcLightGridOffsets[index], gridEnd = rcLightGridOffsets[index + 1u];
		if (gridFirst <= gridEnd && gridEnd <= rcLighting.grid_dimensions.w) { first = gridFirst; end = gridEnd; }
		else use_grid = false;
	}
	for (uint j = first; j < end; ++j)
	{
		uint entry = use_grid ? rcLightGridIndices[j] : j;
		uint light_index = entry & 0x7fffffffu;
#ifdef RC_LIGHT_GRID_HIDDEN
		/* The host proved rays from front-facing receivers in this cell
		 * blocked. Probe hits may be back faces, whose rays start in solid,
		 * so only receiver shaders define RC_LIGHT_GRID_HIDDEN. */
		bool hidden = (entry & 0x80000000u) != 0u;
#else
		bool hidden = false;
#endif
		if (light_index >= rcLighting.counts.x) continue;
		RCLight light = rcLights[light_index];
		vec3 unshadowed;
		vec3 value = RC_LightValue (light, position, twoSided ? RC_LightSideNormal (light, position, normal) : normal, hidden, unshadowed);
#if RC_RECEIVER_SHADOW_EXPORT
		RC_ReceiverShadowSelectScored (light_index, light, unshadowed, value, hidden);
#endif
#if RC_LIGHT_RECORD_EXPORT
		if (!hidden) RC_LightRecordNote (light_index, unshadowed, value);
#endif
		if (RC_IsLocalMinLight (light)) minimum = max (minimum, value);
		else direct += value;
	}
	direct *= 0.3183098861837907;
	minimum *= 0.3183098861837907;
}
#else
	if (use_grid)
	{
		uvec3 cell = uvec3 (cell_float);
		uint index = (cell.z * rcLighting.grid_dimensions.y + cell.y) * rcLighting.grid_dimensions.x + cell.x;
		uint first = rcLightGridOffsets[index], end = rcLightGridOffsets[index + 1u];
		if (first <= end && end <= rcLighting.grid_dimensions.w)
		{
			for (uint j = first; j < end; ++j)
			{
				uint entry = rcLightGridIndices[j];
				uint light_index = entry & 0x7fffffffu;
#ifdef RC_LIGHT_GRID_HIDDEN
				/* The host proved rays from front-facing receivers in this cell
				 * blocked. Probe hits may be back faces, whose rays start in
				 * solid, so only receiver shaders define RC_LIGHT_GRID_HIDDEN. */
				bool hidden = (entry & 0x80000000u) != 0u;
#else
				bool hidden = false;
#endif
				if (light_index < rcLighting.counts.x)
				{
					RCLight light = rcLights[light_index];
					vec3 side = twoSided ? RC_LightSideNormal (light, position, normal) : normal;
					vec3 value = hidden ? vec3 (0.0) : RC_EvaluateOneLight (light, position, side);
#if RC_RECEIVER_SHADOW_EXPORT
					RC_ReceiverShadowSelectHidden (light_index, light, position, side, value, hidden);
#endif
#if RC_LIGHT_RECORD_EXPORT
					if (!hidden) RC_LightRecordNote (light_index, rcRecordUnshadowed, value);
#endif
					if (RC_IsLocalMinLight (light)) minimum = max (minimum, value);
					else direct += value;
				}
			}
			direct *= 0.3183098861837907;
			minimum *= 0.3183098861837907;
			return;
		}
	}
	/* Invalid/unavailable grids and hits outside the grid keep all sources. */
	for (uint i = 0u; i < rcLighting.counts.x; ++i)
	{
		RCLight light = rcLights[i];
		vec3 side = twoSided ? RC_LightSideNormal (light, position, normal) : normal;
		vec3 value = RC_EvaluateOneLight (light, position, side);
#if RC_RECEIVER_SHADOW_EXPORT
		RC_ReceiverShadowSelect (i, light, position, side, value);
#endif
#if RC_LIGHT_RECORD_EXPORT
		RC_LightRecordNote (i, rcRecordUnshadowed, value);
#endif
		if (RC_IsLocalMinLight (light)) minimum = max (minimum, value);
		else direct += value;
	}
	direct *= 0.3183098861837907;
	minimum *= 0.3183098861837907;
}
#endif

void RC_EvaluateDirectComponents (vec3 position, vec3 normal, out vec3 direct, out vec3 minimum)
{
	RC_EvaluateDirectSided (position, normal, false, direct, minimum);
}

/* `indirect` is in receiver irradiance units. Apply local minimums after all
 * additive and subtractive sources, so the result does not depend on source
 * order and a minimum never increases already brighter lighting. */
vec3 RC_CombineDirectIndirect (vec3 direct, vec3 minimum, vec3 indirect)
{
	return max (max (direct + indirect, minimum), vec3 (0.0));
}

vec3 RC_EvaluateLighting (vec3 position, vec3 normal, vec3 indirect)
{
	vec3 direct, minimum;
	RC_EvaluateDirectComponents (position, normal, direct, minimum);
	return RC_CombineDirectIndirect (direct, minimum, indirect);
}

/* Compatibility helper for direct-only callers and tests. */
vec3 RC_EvaluateDirect (vec3 position, vec3 normal)
{
	return RC_EvaluateLighting (position, normal, vec3 (0.0)) * 3.141592653589793;
}

vec3 RC_SkyRadiance (vec3 ray_direction)
{
	vec3 upper = max (rcLighting.sky_radiance.rgb * rcLighting.sky_radiance.a, vec3 (0.0));
	vec3 lower = max (rcLighting.ground_radiance.rgb * rcLighting.ground_radiance.a, vec3 (0.0));
	return mix (lower, upper, smoothstep (-0.05, 0.05, ray_direction.z));
}

/* The least indirect light a surface has: the sky's own, whether or not a
 * probe or a cascade reached it. It fills distant geometry and rooms the
 * probes do not cover instead of letting them go black, without adding to
 * surfaces that already have more. A very dark sky is lifted to a small
 * ambient of its own hue, so an enclosed room still has some fill. */
vec3 RC_SkyAmbient (vec3 normal)
{
	vec3 upper = max (rcLighting.sky_radiance.rgb * rcLighting.sky_radiance.a, vec3 (0.0));
	vec3 lower = max (rcLighting.ground_radiance.rgb * rcLighting.ground_radiance.a, vec3 (0.0));
	vec3 sky = mix (lower, upper, clamp (normal.z * 0.5 + 0.5, 0.0, 1.0));
	float peak = max (sky.r, max (sky.g, sky.b));
	if (peak < 0.12 && peak > 0.0) sky *= 0.12 / peak;
	float amount = max (rcLighting.ambient_parameters.x, 0.0);
	return sky * amount;
}

vec3 RC_ShadeHit (RCSceneHit hit, vec3 ray_direction)
{
	if ((hit.flags & RC_SCENE_SKY) != 0u)
		return RC_SkyRadiance (ray_direction);
	/* The back of a one-sided face is the inside of a wall: a ray that meets
	 * it started in solid, as from a probe inside a wall or out in the void,
	 * and sees nothing. Lit as a surface, it would pass the light of the
	 * room on the face's side to the room behind the wall. Sky and liquid
	 * faces come in coincident pairs facing both ways, and are exempt. */
	if ((hit.flags & (RC_SCENE_ORIENTED | RC_SCENE_LIQUID)) == RC_SCENE_ORIENTED &&
		dot (hit.normal, ray_direction) >= 0.0) return vec3 (0.0);
	vec3 normal = dot (hit.normal, ray_direction) > 0.0 ? -hit.normal : hit.normal;
	vec3 diffuse = RC_MaterialDiffuse (hit);
	vec3 indirect = vec3 (0.0);
#if RC_INDIRECT_BOUNCE
	/* Trace reads the previous merged field while writing raw intervals; the
	 * dispatch barrier precedes the merge. Repeated updates therefore converge
	 * toward multi-bounce diffuse transport rather than stopping after the
	 * first reflection. Missing/invalid probes contribute zero until ready. */
	/* Bound the recursive gain below one even when the artist raises the
	 * displayed bounce gain above one. */
	float bounce_gain = min (RC_BounceGain (), 0.95);
	if (bounce_gain > 0.0 && RC_SampleDiffuse (hit.position + normal * 0.05, normal, indirect)) indirect *= bounce_gain;
#endif
	vec3 incoming = RC_EvaluateLighting (hit.position, normal, max (indirect, RC_SkyAmbient (normal)));
	/* Complete proxy coverage supplies direct emission separately; preserve
	 * hit emission for any material with omitted proxies. */
	vec3 emission = (hit.flags & RC_SCENE_EMISSIVE_PROXY) != 0u ? vec3 (0.0) : RC_MaterialEmission (hit);
	/* Proxy-covered emitters receive this gain in direct-light evaluation.
	 * Omitted surfaces still emit through traced hits and must use the same
	 * control, including when emission is disabled. */
	if ((rcLighting.counts.w & 4u) != 0u) emission *= max (rcLighting.grid_inv_cell_size.w, 0.0);
	return emission + diffuse * incoming;
}

#endif
