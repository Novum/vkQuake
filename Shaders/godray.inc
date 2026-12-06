#extension GL_ARB_separate_shader_objects : enable
#extension GL_ARB_shading_language_420pack : enable
#extension GL_EXT_ray_query : require

/* Volumetric god rays: the sun's light scattered toward the eye along each line
 * of sight through a thin fog, and shaded by the world it traces. Drawn over
 * the scene, under the smoke (blend ONE, ONE).
 *
 * The scene is the radiance renderer's own: the same triangles, with the same
 * flags, so a sky portal does not count as an occluder and light shafts come
 * through openings the way the sun does. */

#define RC_HARDWARE_RAY_QUERY 1
#define RC_SCENE_SET 2
#define RC_SCENE_BINDING_BASE 0
#include "radiance_scene_trace.glsl"

layout (set = 0, binding = 0, std140) uniform GodRayUniforms
{
	mat4 unproject;	 // from the screen to the world
	vec4 eye;		 // where the eye is
	vec4 sun;		 // xyz: the way to the sun; w: how bright it is
	vec4 sun_color;	 // rgb: the sun's colour, brightness included
	vec4 fog;		 // rgb: the fog's colour; a: how thick a unit of it is
	vec4 shape;		 // x: how far a line of sight reaches; y: how high the fog falls off; z: the phase; w: steps
	vec4 shadow;	 // x: how far a ray to the sun reaches; y: the debug view, 0 for the picture
} gr;

layout (constant_id = 0) const uint sample_count = 1;

#ifdef MSAA
layout (input_attachment_index = 0, set = 1, binding = 0) uniform subpassInputMS scene_depth;
#else
layout (input_attachment_index = 0, set = 1, binding = 0) uniform subpassInput scene_depth;
#endif

layout (location = 0) in vec2 in_screen;
layout (location = 0) out vec4 out_frag_color;

/* A light shaft does not care about the fine rules of a surface: a cutout is a
 * gap to go through, and a pane of glass is not a wall. Anything else stops.
 * The scene trace's callbacks are not used here (the sun is asked about
 * directly below), but its declarations call for them. */
bool RC_AcceptHit (RCSceneHit hit) { return true; }
bool RC_ShadowHit (RCSceneHit hit, vec3 direction, bool cross, inout vec3 through) { return true; }

/* Whether the world stops the way from `from` toward the sun. The nearest
 * surface decides: a sky portal is the way out and not a wall, and liquids,
 * glass, and grates let the sun through so the ray goes on. Batch instances
 * (doors and the like) are solid. */
bool sun_blocked (vec3 from)
{
	const float reach = max (gr.shadow.x, 1.0);
	float		tmin = 0.01;
	for (int layer = 0; layer < 8; ++layer)
	{
		rayQueryEXT query;
		/* Opaque, nearest: the driver need not call anything back. */
		rayQueryInitializeEXT (query, rcSceneAcceleration, gl_RayFlagsOpaqueEXT, 0xFF, from, tmin, gr.sun.xyz, reach);
		while (rayQueryProceedEXT (query)) {}
		if (rayQueryGetIntersectionTypeEXT (query, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return false;

		const uint  instance = rayQueryGetIntersectionInstanceCustomIndexEXT (query, true);
		const uint  primitive = rayQueryGetIntersectionPrimitiveIndexEXT (query, true);
		const float at = rayQueryGetIntersectionTEXT (query, true);
		/* A batch instance carries no triangle data: it is an opaque model. */
		if (instance == 0xffffffu || instance >= rcSceneCounts.y || primitive >= rcSceneCounts.y - instance) return true;
		const uint triangle = rcSceneIndices[instance + primitive];
		if (triangle >= rcSceneCounts.z) return true;
		const uint flags = rcSceneTriangles[triangle].metadata.y;
		if ((flags & RC_SCENE_SKY) != 0u) return false;
		if ((flags & (RC_SCENE_LIQUID | RC_SCENE_TRANSMISSIVE | RC_SCENE_NO_SHADOW | RC_SCENE_CUTOUT)) == 0u) return true;
		tmin = at + 0.01;
	}
	return true;
}

/* Henyey-Greenstein: how much more light goes on the way it came than back. */
float phase (float cosine)
{
	const float g = clamp (gr.shape.z, -0.95, 0.95);
	const float g2 = g * g;
	return (1.0 - g2) / (12.566370614 * pow (max (1.0 + g2 - 2.0 * g * cosine, 1e-4), 1.5));
}

void main ()
{
	vec3  light = vec3 (0.0);
	float seen_lit = 0.0;
	float seen_reach = 0.0;
	float sun_phase = 0.0;
	float clear = 1.0;
	if (gr.sun.w > 0.0 && gr.fog.a > 0.0)
	{
		// Depth runs from 1 at the nearest to 0 at the furthest.
		const vec4 nearest = gr.unproject * vec4 (in_screen, 1.0, 1.0), further = gr.unproject * vec4 (in_screen, 0.5, 1.0);
		const vec3 sight = normalize (further.xyz / further.w - nearest.xyz / nearest.w);
#ifdef MSAA
		float depth = 0.0;
		for (int sample_index = 0; sample_index < int (sample_count); ++sample_index)
			depth = max (depth, subpassLoad (scene_depth, sample_index).r);
#else
		const float depth = subpassLoad (scene_depth).r;
#endif
		// What is drawn there hides what is behind it.
		float reach = gr.shape.x;
		if (depth > 0.0)
		{
			const vec4 there = gr.unproject * vec4 (in_screen, depth, 1.0);
			reach = min (distance (there.xyz / there.w, gr.eye.xyz), reach);
		}
		seen_reach = reach;
		const int	steps = max (int (gr.shape.w), 1);
		const float step = reach / float (steps);
		// Each line of sight starts its steps at a different place, so that the
		// steps do not show as bands.
		const float shift = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));
		const float falloff = max (gr.shape.y, 1.0);
		sun_phase = phase (dot (sight, gr.sun.xyz));
		for (int i = 0; i < steps; ++i)
		{
			const vec3 at = gr.eye.xyz + sight * (step * (float (i) + shift));
			// The fog is thickest near the ground.
			const float height = exp (-max (at.z, 0.0) / falloff);
			const float thick = gr.fog.a * height * step;
			if (thick <= 0.0) continue;
			const float lit = sun_blocked (at) ? 0.0 : 1.0;
			seen_lit = max (seen_lit, lit);
			light += clear * thick * lit * sun_phase;
			clear *= exp (-thick);
			if (clear < 0.02) break;
		}
		light *= gr.sun_color.rgb * gr.sun.w;
	}
	/* The debug view: what the pass draws, or what it sees, however little
	 * light it gathered. */
	if (gr.shadow.y >= 3.5)
		out_frag_color = vec4 (vec3 (seen_lit), 1.0);
	else if (gr.shadow.y >= 2.5)
		out_frag_color = vec4 (vec3 (clamp (seen_reach / max (gr.shape.x, 1.0), 0.0, 1.0)), 1.0);
	else
	{
		if (gr.shadow.y >= 1.5) light += vec3 (0.12, 0.0, 0.12);
		out_frag_color = vec4 (max (light, vec3 (0.0)), 1.0);
	}
}
