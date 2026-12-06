/* Shared radiance-cascade scene query. The caller must define
 *   bool RC_AcceptHit(RCSceneHit hit)
 *   bool RC_ShadowHit(RCSceneHit hit, vec3 direction, bool cross, inout vec3 through)
 * after this include. Rejected hits (e.g. cutout texels) do not occlude.
 * RC_ShadowHit answers for a shadow ray whether a cutout or transmissive
 * triangle stops it: a hole does not, and with `cross` a triangle flagged
 * RC_SCENE_TRANSMISSIVE lets the ray on and gives `through` its colour.
 * Every other query treats such a triangle as a surface.
 *
 * Hardware mode requires GL_EXT_ray_query, enabled by the including shader,
 * and an acceleration structure containing the same world-space triangles.
 * Instance custom index is the base into rcSceneIndices; primitive index is
 * the offset within that instance's one triangle geometry. */
#ifndef RC_SCENE_TRACE_GLSL
#define RC_SCENE_TRACE_GLSL
#ifndef RC_SCENE_SET
#define RC_SCENE_SET 1
#endif
#ifndef RC_SCENE_BINDING_BASE
#define RC_SCENE_BINDING_BASE 0
#endif

const uint RC_SCENE_CUTOUT = 1u;
const uint RC_SCENE_LIQUID = 2u;
const uint RC_SCENE_SKY = 4u;
const uint RC_SCENE_EMISSIVE = 8u;
const uint RC_SCENE_DYNAMIC = 16u;
const uint RC_SCENE_EMISSIVE_PROXY = 32u;
const uint RC_SCENE_ORIENTED = 64u;
const uint RC_SCENE_TRANSMISSIVE = 128u;
const uint RC_SCENE_NO_SHADOW = 256u;
/* Transmissive surfaces one sun ray crosses before it counts as blocked. */
const uint RC_TRANSMISSION_LAYERS = 8u;

struct RCSceneTriangle { vec4 p0; vec4 p1; vec4 p2; vec4 uv01; vec4 uv2; uvec4 metadata; };
struct RCSceneNode { vec4 mins; vec4 maxs; uvec4 metadata; };
struct RCSceneHit
{
	vec3 position;
	vec3 normal;
	vec3 barycentric;
	vec2 uv;
	float distance;
	uint material;
	uint flags;
	uint surface;
	uint instance;
	uint triangle;
};
layout (std430, set = RC_SCENE_SET, binding = RC_SCENE_BINDING_BASE + 0) readonly buffer RCSceneNodes { RCSceneNode rcSceneNodes[]; };
layout (std430, set = RC_SCENE_SET, binding = RC_SCENE_BINDING_BASE + 1) readonly buffer RCSceneIndices { uint rcSceneIndices[]; };
layout (std430, set = RC_SCENE_SET, binding = RC_SCENE_BINDING_BASE + 2) readonly buffer RCSceneTriangles { RCSceneTriangle rcSceneTriangles[]; };
layout (std430, set = RC_SCENE_SET, binding = RC_SCENE_BINDING_BASE + 3) readonly buffer RCSceneCounts { uvec4 rcSceneCounts; }; // nodes, indices, triangles, reserved
#ifdef RC_HARDWARE_RAY_QUERY
layout (set = RC_SCENE_SET, binding = RC_SCENE_BINDING_BASE + 4) uniform accelerationStructureEXT rcSceneAcceleration;
#endif

bool RC_AcceptHit (RCSceneHit hit);
bool RC_ShadowHit (RCSceneHit hit, vec3 direction, bool cross, inout vec3 through);

/* Conservative sparse-brick activity query. Expand the queried box by the
 * interpolation support radius. A leaf bounding box can give a safe false
 * positive. Also mark receiver/light bounds and far-cascade parent support;
 * geometry alone cannot represent visibility through empty space. */
bool RC_SceneAnyGeometryAABB (vec3 mins, vec3 maxs)
{
	uint nodeIndex = 0u;
	while (nodeIndex < rcSceneCounts.x)
	{
		RCSceneNode node = rcSceneNodes[nodeIndex];
		if (any (lessThan (node.maxs.xyz, mins)) || any (greaterThan (node.mins.xyz, maxs)))
		{
			if (node.metadata.z <= nodeIndex) break;
			nodeIndex = node.metadata.z;
			continue;
		}
		if (node.metadata.y != 0u) return true;
		++nodeIndex;
	}
	return false;
}

RCSceneHit RC_MakeHit (uint triangle, vec3 origin, vec3 direction, float t, vec2 bary)
{
	RCSceneTriangle tri = rcSceneTriangles[triangle];
	RCSceneHit hit;
	hit.position = origin + t * direction;
	hit.normal = normalize (cross (tri.p1.xyz - tri.p0.xyz, tri.p2.xyz - tri.p0.xyz));
	hit.barycentric = vec3 (1.0 - bary.x - bary.y, bary.x, bary.y);
	hit.uv = tri.uv01.xy * hit.barycentric.x + tri.uv01.zw * bary.x + tri.uv2.xy * bary.y;
	hit.distance = t;
	hit.material = tri.metadata.x;
	hit.flags = tri.metadata.y;
	hit.surface = tri.metadata.z;
	hit.instance = tri.metadata.w;
	hit.triangle = triangle;
	return hit;
}

#ifndef RC_HARDWARE_RAY_QUERY
/* Per-ray reciprocal: slab tests multiply instead of dividing. A zero
 * component becomes 1e30, so a slab that excludes the origin yields an empty
 * interval and one that contains it yields an unbounded one. Quake extents
 * keep (bound - origin) * 1e30 finite. */
vec3 RC_InverseDirection (vec3 d)
{
	return vec3 (1.0) / mix (d, vec3 (1e-30), equal (d, vec3 (0.0)));
}

bool RC_IntersectsBox (vec3 mins, vec3 maxs, vec3 o, vec3 inverse, float tmin, float tmax)
{
	vec3 x = (mins - o) * inverse, y = (maxs - o) * inverse;
	vec3 near = min (x, y), far = max (x, y);
	return max (tmin, max (near.x, max (near.y, near.z))) <= min (tmax, min (far.x, min (far.y, far.z)));
}

/* p0 and edges e1 = p1 - p0, e2 = p2 - p0. */
bool RC_IntersectsTriangle (vec3 p0, vec3 e1, vec3 e2, vec3 o, vec3 d, float tmin, float tmax, out float t, out vec2 bary)
{
	vec3 p = cross (d, e2);
	float det = dot (e1, p);
	if (abs (det) < 1e-8) return false;
	float inv = 1.0 / det;
	vec3 s = o - p0;
	bary.x = dot (s, p) * inv;
	if (bary.x < 0.0 || bary.x > 1.0) return false;
	vec3 q = cross (s, e1);
	bary.y = dot (d, q) * inv;
	if (bary.y < 0.0 || bary.x + bary.y > 1.0) return false;
	t = dot (e2, q) * inv;
	return t >= tmin && t <= tmax;
}
#endif

#ifndef RC_HARDWARE_RAY_QUERY
/* One traversal for every software query, so a shader inlines as few copies
 * as it has call sites (r_radiance_light_loop 1 builds, RC_LIGHT_LOOP_V2). anyHit returns the first accepted hit found; otherwise
 * the nearest accepted hit. Sky is accepted and terminal, liquid never is,
 * cutouts pass RC_AcceptHit; flags are the hit triangle's. With anyHit the
 * ray crosses transmissive triangles and `through` takes their colour: every
 * triangle in range lies between the ends. The nearest hit is ordered, so a
 * transmissive triangle is returned like any other for the caller to cross. */
bool RC_SceneQuery (vec3 origin, vec3 direction, float tmin, float tmax, bool anyHit, inout vec3 through,
	out uint hitTriangle, out uint hitFlags, out float hitT, out vec2 hitBary)
{
	hitTriangle = 0xffffffffu; hitFlags = 0u; hitT = tmax; hitBary = vec2 (0.0);
	if (tmax < tmin) return false;
	vec3 inverse = RC_InverseDirection (direction);
	uint nodeIndex = 0u;
	while (nodeIndex < rcSceneCounts.x)
	{
		RCSceneNode node = rcSceneNodes[nodeIndex];
		if (!RC_IntersectsBox (node.mins.xyz, node.maxs.xyz, origin, inverse, tmin, tmax))
		{
			/* Escape links always advance; terminate safely on corrupt data. */
			if (node.metadata.z <= nodeIndex) break;
			nodeIndex = node.metadata.z;
			continue;
		}
		uint first = node.metadata.x, count = node.metadata.y;
		if (first < rcSceneCounts.y && count <= rcSceneCounts.y - first)
			for (uint i = 0u; i < count; ++i)
			{
				uint triangle = rcSceneIndices[first + i];
				if (triangle >= rcSceneCounts.z) continue;
				RCSceneTriangle tri = rcSceneTriangles[triangle];
				uint flags = tri.metadata.y;
				if ((flags & RC_SCENE_LIQUID) != 0u && (flags & RC_SCENE_SKY) == 0u) continue;
				float t; vec2 bary;
				if (!RC_IntersectsTriangle (tri.p0.xyz, tri.p1.xyz - tri.p0.xyz, tri.p2.xyz - tri.p0.xyz,
					origin, direction, tmin, tmax, t, bary)) continue;
				if ((flags & RC_SCENE_SKY) == 0u && (flags & (anyHit ? RC_SCENE_CUTOUT | RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW : RC_SCENE_CUTOUT)) != 0u &&
					!RC_ShadowHit (RC_MakeHit (triangle, origin, direction, t, bary), direction, anyHit, through)) continue;
				hitTriangle = triangle; hitFlags = flags; hitT = t; hitBary = bary; tmax = t;
				if (anyHit) return true;
			}
		++nodeIndex;
	}
	return hitTriangle != 0xffffffffu;
}
#endif

bool RC_SceneTrace (vec3 origin, vec3 direction, float tmin, float tmax, out RCSceneHit hit)
{
	bool found = false;
	if (tmax < tmin) return false;
#ifdef RC_HARDWARE_RAY_QUERY
	rayQueryEXT query;
	/* Force triangle candidates through the material callback even if a BLAS
	 * was built opaque, so cutouts behave like the software backend. */
	rayQueryInitializeEXT (query, rcSceneAcceleration, gl_RayFlagsNoOpaqueEXT, 1, origin, tmin, direction, tmax);
	while (rayQueryProceedEXT (query))
	{
		if (rayQueryGetIntersectionTypeEXT (query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
		uint base = rayQueryGetIntersectionInstanceCustomIndexEXT (query, false);
		uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT (query, false);
		if (base >= rcSceneCounts.y || primitive >= rcSceneCounts.y - base) continue;
		uint triangle = rcSceneIndices[base + primitive];
		if (triangle >= rcSceneCounts.z) continue;
		RCSceneHit candidate = RC_MakeHit (triangle, origin, direction, rayQueryGetIntersectionTEXT (query, false),
			rayQueryGetIntersectionBarycentricsEXT (query, false));
		if (RC_AcceptHit (candidate)) rayQueryConfirmIntersectionEXT (query);
	}
	if (rayQueryGetIntersectionTypeEXT (query, true) == gl_RayQueryCommittedIntersectionTriangleEXT)
	{
		uint base = rayQueryGetIntersectionInstanceCustomIndexEXT (query, true);
		uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT (query, true);
		if (base < rcSceneCounts.y && primitive < rcSceneCounts.y - base)
		{
			uint triangle = rcSceneIndices[base + primitive];
			if (triangle < rcSceneCounts.z)
			{
				hit = RC_MakeHit (triangle, origin, direction, rayQueryGetIntersectionTEXT (query, true),
					rayQueryGetIntersectionBarycentricsEXT (query, true));
				found = true;
			}
		}
	}
#else
	/* Opaque and sky hits are accepted from flags alone (RC_AcceptHit's rules,
	 * shared with RC_SceneOccluded); only cutouts need the full hit for their
	 * texel. The winner's hit is built once after traversal. */
	vec3 inverse = RC_InverseDirection (direction);
	uint best = 0xffffffffu; float bestT = tmax; vec2 bestBary = vec2 (0.0);
	uint nodeIndex = 0u;
	while (nodeIndex < rcSceneCounts.x)
	{
		RCSceneNode node = rcSceneNodes[nodeIndex];
		if (!RC_IntersectsBox (node.mins.xyz, node.maxs.xyz, origin, inverse, tmin, tmax))
		{
			/* Escape links always advance; terminate safely on corrupt data. */
			if (node.metadata.z <= nodeIndex) break;
			nodeIndex = node.metadata.z;
			continue;
		}
		uint first = node.metadata.x, count = node.metadata.y;
		if (first < rcSceneCounts.y && count <= rcSceneCounts.y - first)
		{
			for (uint i = 0u; i < count; ++i)
			{
				uint triangle = rcSceneIndices[first + i];
				if (triangle >= rcSceneCounts.z) continue;
				RCSceneTriangle tri = rcSceneTriangles[triangle];
				float t; vec2 bary;
				if (!RC_IntersectsTriangle (tri.p0.xyz, tri.p1.xyz - tri.p0.xyz, tri.p2.xyz - tri.p0.xyz,
					origin, direction, tmin, tmax, t, bary)) continue;
				uint flags = tri.metadata.y;
				if ((flags & RC_SCENE_SKY) == 0u)
				{
					if ((flags & RC_SCENE_LIQUID) != 0u) continue;
					if ((flags & RC_SCENE_CUTOUT) != 0u && !RC_AcceptHit (RC_MakeHit (triangle, origin, direction, t, bary))) continue;
				}
				best = triangle; bestT = t; bestBary = bary; tmax = t;
			}
		}
		++nodeIndex;
	}
	if (best != 0xffffffffu) { hit = RC_MakeHit (best, origin, direction, bestT, bestBary); found = true; }
#endif
	return found;
}

/* Batch instances are verified opaque and carry no material data, so sun rays
 * only need to know whether one lies before the sky. */
bool RC_SceneBatchOccluded (vec3 origin, vec3 direction, float tmin, float tmax)
{
#ifdef RC_HARDWARE_RAY_QUERY
	if (tmax < tmin) return false;
	rayQueryEXT query;
	rayQueryInitializeEXT (query, rcSceneAcceleration, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, 2, origin, tmin, direction, tmax);
	while (rayQueryProceedEXT (query)) {}
	return rayQueryGetIntersectionTypeEXT (query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
#else
	return false;
#endif
}

/* Local-light visibility only needs to know whether any accepted surface
 * blocks the segment. It need not find the closest hit or build normals/UVs
 * for opaque triangles. Sky blocks local lights; liquid is transparent, and
 * `through` takes the colour of the transmissive triangles crossed. */
bool RC_SceneOccluded (vec3 origin, vec3 direction, float tmin, float tmax, inout vec3 through)
{
	if (tmax < tmin) return false;
#ifdef RC_HARDWARE_RAY_QUERY
	rayQueryEXT query;
	rayQueryInitializeEXT (query, rcSceneAcceleration, gl_RayFlagsNoOpaqueEXT, 3, origin, tmin, direction, tmax);
	while (rayQueryProceedEXT (query))
	{
		if (rayQueryGetIntersectionTypeEXT (query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
		uint base = rayQueryGetIntersectionInstanceCustomIndexEXT (query, false);
		/* Translation-only batch instances are verified opaque at build time.
		 * They cast direct shadows but remain excluded from closest-hit GI. */
		if (base == 0xffffffu) return true;
		uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT (query, false);
		if (base >= rcSceneCounts.y || primitive >= rcSceneCounts.y - base) continue;
		uint triangle = rcSceneIndices[base + primitive];
		if (triangle >= rcSceneCounts.z) continue;
		uint flags = rcSceneTriangles[triangle].metadata.y;
		if ((flags & RC_SCENE_SKY) != 0u) return true;
		if ((flags & RC_SCENE_LIQUID) != 0u) continue;
		if ((flags & (RC_SCENE_CUTOUT | RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW)) == 0u) return true;
		/* The host builds transmissive geometry so that a triangle is a candidate once. */
		RCSceneHit candidate = RC_MakeHit (triangle, origin, direction, rayQueryGetIntersectionTEXT (query, false),
			rayQueryGetIntersectionBarycentricsEXT (query, false));
		if (RC_ShadowHit (candidate, direction, true, through)) return true;
	}
#else
	vec3 inverse = RC_InverseDirection (direction);
	uint nodeIndex = 0u;
	while (nodeIndex < rcSceneCounts.x)
	{
		RCSceneNode node = rcSceneNodes[nodeIndex];
		if (!RC_IntersectsBox (node.mins.xyz, node.maxs.xyz, origin, inverse, tmin, tmax))
		{
			if (node.metadata.z <= nodeIndex) break;
			nodeIndex = node.metadata.z;
			continue;
		}
		uint first = node.metadata.x, count = node.metadata.y;
		if (first < rcSceneCounts.y && count <= rcSceneCounts.y - first)
			for (uint i = 0u; i < count; ++i)
			{
				uint triangle = rcSceneIndices[first + i];
				if (triangle >= rcSceneCounts.z) continue;
				RCSceneTriangle tri = rcSceneTriangles[triangle];
				uint flags = tri.metadata.y;
				if ((flags & RC_SCENE_LIQUID) != 0u && (flags & RC_SCENE_SKY) == 0u) continue;
				float t; vec2 bary;
				if (!RC_IntersectsTriangle (tri.p0.xyz, tri.p1.xyz - tri.p0.xyz, tri.p2.xyz - tri.p0.xyz,
					origin, direction, tmin, tmax, t, bary)) continue;
				if ((flags & RC_SCENE_SKY) != 0u || (flags & (RC_SCENE_CUTOUT | RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW)) == 0u) return true;
				if (RC_ShadowHit (RC_MakeHit (triangle, origin, direction, t, bary), direction, true, through)) return true;
			}
		++nodeIndex;
	}
#endif
	return false;
}

bool RC_SceneOccluded (vec3 origin, vec3 direction, float tmin, float tmax)
{
	vec3 through = vec3 (1.0);
	return RC_SceneOccluded (origin, direction, tmin, tmax, through);
}
#endif
