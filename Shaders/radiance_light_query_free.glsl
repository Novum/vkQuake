#ifndef RC_LIGHT_QUERY_FREE_GLSL
#define RC_LIGHT_QUERY_FREE_GLSL
/* Light records and shared radiometric math only: no scene, material,
 * acceleration-structure or visibility declarations. */
const uint RC_LIGHT_POINT = 0u;
const uint RC_LIGHT_SPOT = 1u;
const uint RC_LIGHT_DIRECTIONAL = 2u;
const uint RC_LIGHT_EMISSIVE = 3u;

struct RCLight { vec4 position_radius; vec4 color_intensity; vec4 direction_cone; uvec4 metadata; vec4 area_axis; };
#ifndef RC_LIGHT_QUERY_FREE_TEST
layout (std430, set = RC_LIGHT_SET, binding = RC_LIGHT_BINDING_BASE + 0) readonly buffer RCLights { RCLight rcLights[]; };
#include "radiance_parameters.glsl"
#endif

bool RC_EmissiveBasis (RCLight light, out vec3 axis, out vec3 tangent, out vec3 bitangent)
{
	axis = light.direction_cone.xyz;
	float axisLength = length (axis);
	if (axisLength < 1e-6 || light.area_axis.w < 1e-4 || light.direction_cone.w < 1e-4) return false;
	axis /= axisLength;
	tangent = light.area_axis.xyz - axis * dot (axis, light.area_axis.xyz);
	float tangentLength = length (tangent);
	if (tangentLength < 1e-6) return false;
	tangent /= tangentLength;
	bitangent = cross (axis, tangent);
	return true;
}

vec3 RC_ClosestEmissionPoint (RCLight light, vec3 position)
{
	vec3 axis, tangent, bitangent;
	if (!RC_EmissiveBasis (light, axis, tangent, bitangent)) return light.position_radius.xyz;
	vec3 offset = position - light.position_radius.xyz;
	float x = clamp (dot (offset, tangent), -light.area_axis.w, light.area_axis.w);
	float y = clamp (dot (offset, bitangent), -light.direction_cone.w, light.direction_cone.w);
	return light.position_radius.xyz + tangent * x + bitangent * y;
}

/* How far in front of a one-sided emitter's plane a surface must be to take
 * its light, and how far some of an emitter must be in front of a surface's
 * plane. Tested against nothing, a wall in an emitter's own plane, or one a
 * ceiling panel meets at its edge, measured only rounding there: its sign
 * changed from pixel to pixel, and a highlight raised by the emissive
 * reflection gain showed as speckle on the wall. */
const float RC_EMITTER_PLANE_BIAS = 0.125;

/* Whether `position` is on the side an emitter shines to. Brush texture
 * emission belongs to the visible side of the BSP face; unoriented model
 * emitters keep their previous two-sided behavior. */
bool RC_EmitterSideLit (RCLight light, vec3 position)
{
	if (light.metadata.x != RC_LIGHT_EMISSIVE || (light.metadata.z & 32u) == 0u) return true;
	float axisLength = length (light.direction_cone.xyz);
	return axisLength > 1e-6 &&
		dot (position - light.position_radius.xyz, light.direction_cone.xyz) > RC_EMITTER_PLANE_BIAS * axisLength;
}

/* Whether some of an emitter's rectangle is in front of the plane through
 * `position` with `normal`. Its closest point is not enough: under a panel
 * that meets the wall at an edge, that point is on the wall's own plane while
 * the rest of the panel is plainly in front of it. */
bool RC_EmitterInFront (RCLight light, vec3 position, vec3 normal)
{
	vec3 axis, tangent, bitangent;
	float reach = dot (normal, light.position_radius.xyz - position);
	if (RC_EmissiveBasis (light, axis, tangent, bitangent))
		reach += abs (dot (normal, tangent)) * light.area_axis.w + abs (dot (normal, bitangent)) * light.direction_cone.w;
	return reach > RC_EMITTER_PLANE_BIAS;
}

/* Lambert's term for one edge of a polygon seen from a point: the angle the
 * edge spans times the unit normal of the plane through the edge and the
 * point. a and b: unit directions to its ends. */
vec3 RC_EdgeIrradiance (vec3 a, vec3 b)
{
	float cosine = clamp (dot (a, b), -1.0, 1.0);
	/* The angle over its sine, which cross (a, b) has as its length. (1 - c)
	 * is exact near one, so the two stay in step for a short edge. */
	float sineSquared = (1.0 - cosine) * (1.0 + cosine);
	return cross (a, b) * (acos (cosine) * inversesqrt (max (sineSquared, 1e-12)));
}

/* Corner i of an emitter's rectangle, i from 0 to 3 around it, from the
 * rectangle's centre and its two half sides, all relative to the surface. */
vec3 RC_RectangleCorner (vec3 centre, vec3 u, vec3 v, int i)
{
	return centre + (i == 0 || i == 3 ? -u : u) + (i < 2 ? -v : v);
}

/* The cosine an emitter's light reaches a surface with. The cosine to its
 * closest point gave a wall a ceiling panel meets at its edge no light at
 * all, as that point is on the wall's own plane, though the rest of the panel
 * is plainly in front of it. Instead: by Lambert's formula, how much of the
 * rectangle the surface's normal takes in, cut off at its horizon, over how
 * much a surface turned to the closest point would. That is one wherever the
 * surface faces the closest point, as the old cosine was, so the light's
 * strength and falloff mean what they did. For an emitter small for its
 * distance the two agree, and the cosine to the closest point is used there.
 * toClosest, closestDistance: the unit direction and the distance to the
 * closest point. direction: where the light the surface takes in comes from
 * on average, for a lobe or a tilted normal. The edges are walked in loops,
 * not written out: this is inlined into every light loop. */
float RC_EmissiveCosine (RCLight light, vec3 position, vec3 normal, vec3 toClosest, float closestDistance, out vec3 direction)
{
	direction = toClosest;
	float pointCosine = max (dot (normal, toClosest), 0.0);
	vec3 axis, tangent, bitangent;
	if (!RC_EmissiveBasis (light, axis, tangent, bitangent)) return pointCosine;
	/* From 1/16 to 1/8 of the distance across the two are blended. */
	float halfDiagonal = length (vec2 (light.area_axis.w, light.direction_cone.w));
	float near = smoothstep (0.0625, 0.125, halfDiagonal / max (closestDistance, 1e-5));
	if (near <= 0.0) return pointCosine;
	vec3 centre = light.position_radius.xyz - position;
	vec3 u = tangent * light.area_axis.w, v = bitangent * light.direction_cone.w;
	/* The whole rectangle, and whether any of it is below the horizon. */
	vec3 whole = vec3 (0.0), unit = normalize (RC_RectangleCorner (centre, u, v, 0));
	bool clipped = false;
	for (int i = 0; i < 4; ++i)
	{
		vec3 next = RC_RectangleCorner (centre, u, v, (i + 1) & 3);
		clipped = clipped || dot (normal, next) < 0.0;
		vec3 nextUnit = normalize (next);
		whole += RC_EdgeIrradiance (unit, nextUnit);
		unit = nextUnit;
	}
	/* All of the rectangle is in front of a surface turned to the closest
	 * point, so this needs no horizon. Its sign is the winding's. */
	float facing = dot (toClosest, whole);
	if (abs (facing) < 1e-12) return pointCosine;
	vec3 seen = whole;
	if (clipped)
	{
		/* The part above the horizon: each corner above it, and where an
		 * edge crosses it, in order around the rectangle. */
		seen = vec3 (0.0);
		vec3 first = vec3 (0.0), last = vec3 (0.0);
		bool started = false;
		vec3 corner = RC_RectangleCorner (centre, u, v, 0);
		float height = dot (normal, corner);
		for (int i = 0; i < 4; ++i)
		{
			vec3 next = RC_RectangleCorner (centre, u, v, (i + 1) & 3);
			float nextHeight = dot (normal, next);
			for (int k = 0; k < 2; ++k)
			{
				bool keep = k == 0 ? height >= 0.0 : (height >= 0.0) != (nextHeight >= 0.0);
				if (!keep) continue;
				vec3 point = normalize (k == 0 ? corner : mix (corner, next, height / (height - nextHeight)));
				if (started) seen += RC_EdgeIrradiance (last, point); else { first = point; started = true; }
				last = point;
			}
			corner = next; height = nextHeight;
		}
		if (started) seen += RC_EdgeIrradiance (last, first);
	}
	float areaCosine = clamp (dot (normal, seen) / facing, 0.0, 1.0);
	vec3 toward = seen * sign (facing);
	if (dot (toward, toward) > 1e-24) direction = normalize (mix (toClosest, normalize (toward), near));
	return mix (pointCosine, areaCosine, near);
}

/* How far a shadow ray from `position` toward a point of an emitter goes.
 * The emitter is a rectangle through the middle of what glows; for a bulb or
 * a tube that is inside it, and a ray to the rectangle would be stopped by
 * the emitter's own surface. metadata.w has how far those surfaces reach off
 * the rectangle's plane (float bits, the low three zero): the ray ends where
 * it enters the box that holds them. A flat emitter keeps its whole ray. */
float RC_EmissiveRayReach (RCLight light, vec3 position, vec3 rayDirection, float rayDistance)
{
	float depth = uintBitsToFloat (light.metadata.w & ~7u);
	vec3 axis, tangent, bitangent;
	if (!(depth > 0.25) || isinf (depth) || !RC_EmissiveBasis (light, axis, tangent, bitangent)) return rayDistance;
	vec3 halfSize = vec3 (light.area_axis.w, light.direction_cone.w, depth) + vec3 (0.1);
	vec3 offset = position - light.position_radius.xyz;
	vec3 local = vec3 (dot (offset, tangent), dot (offset, bitangent), dot (offset, axis));
	vec3 along = vec3 (dot (rayDirection, tangent), dot (rayDirection, bitangent), dot (rayDirection, axis));
	along = mix (along, vec3 (1e-6), lessThan (abs (along), vec3 (1e-6)));
	vec3 first = (-halfSize - local) / along, second = (halfSize - local) / along;
	vec3 nearer = min (first, second), farther = max (first, second);
	float enter = max (nearer.x, max (nearer.y, nearer.z)), leave = min (farther.x, min (farther.y, farther.z));
	if (enter > leave || leave <= 0.0) return rayDistance;
	return clamp (enter, 0.0, rayDistance);
}

float RC_LightFalloff (RCLight light, float distance)
{
	uint formula = (light.metadata.z & 17u) == 1u ? light.metadata.w & 7u : 0u;
	float radius = light.position_radius.w;
	if ((light.metadata.z & 8u) != 0u)
	{
		float minlight = uintBitsToFloat (light.metadata.y);
		if (isnan (minlight) || isinf (minlight) || minlight < 0.0) minlight = 0.0;
		if (radius <= 0.0 || distance >= radius - minlight) return 0.0;
		return max (1.0 - distance / radius, 0.0);
	}
	if (light.metadata.x == RC_LIGHT_EMISSIVE)
	{
		if (radius <= 0.0 || distance >= radius) return 0.0;
		return 1.0 - max (distance, 0.0) / radius;
	}
	if (formula != 3u && formula != 4u && (radius <= 0.0 || distance >= radius)) return 0.0;
	if (formula == 3u || formula == 4u) return 1.0;
	if (formula >= 1u && formula <= 5u)
	{
		float wait = uintBitsToFloat (light.metadata.w & ~7u);
		if (isnan (wait) || isinf (wait) || wait <= 0.0) wait = 1.0;
		float scaledDistance = max (distance * wait / 128.0, 0.0001);
		if (formula == 1u) return 1.0 / scaledDistance;
		if (formula == 2u) return 1.0 / (scaledDistance * scaledDistance);
		if (formula == 5u) return 1.0 / ((scaledDistance + 1.0) * (scaledDistance + 1.0));
	}
	float falloff = 1.0 - distance / radius;
	/* Compiler delay 0 and rerelease KEX dynamic lights use linear
	 * attenuation. Other synthetic lights keep their existing falloff. */
	return (light.metadata.z & 17u) != 0u ? falloff : falloff * falloff;
}

bool RC_IsLocalMinLight (RCLight light)
{
	return (light.metadata.z & 17u) == 1u && (light.metadata.w & 7u) == 4u;
}

/* Keep compiler grazing tolerance identical in hard and query-free paths. */
const float RC_COMPILER_GRAZING_COSINE = 1e-3;
#endif
