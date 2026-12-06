// Clouds: a volume of a size that comes round at its sides, laid over the
// sky above the eye and gone through along each line of sight. Its cells are
// in a texture as a volume's are in Shaders/volume.inc: red how thick a cell
// was at the step before the last, green how thick it is at the last.

layout (std140, set = CLOUD_UNIFORM_SET, binding = 0) uniform CloudUniforms
{
	vec4 cells;	 // xyz: one over how many cells it is along each axis; w: how far along it is from the state before to the last
	vec4 slab;	 // x: how many cells above the eye its underside is; y: how many cells thick it is; z: how many looks along a line of sight; w: seconds
	vec4 drift;	 // xy: how far the wind has carried it, in cells; z: how fast its curls change; w: beyond how many cells nothing of it is seen
	vec4 sun;	 // xyz: toward the sun; w: how much it shades itself
	vec4 bright; // rgb: its colour in the sun; a: how much of the light a cell of it as thick as 1 stops
	vec4 dark;	 // rgb: its colour in its own shade; a: how much its curls eat of it
	vec4 detail; // x: one over how many cells its curls are across; y: how many times finer the small ones are; z, w: the heights of a line of sight between which it fades in
	vec4 behind; // rgb: the sky behind it, overhead; a: how much each point of the screen is made lighter or darker than the next, at most
}
clouds;

layout (set = CLOUD_CELLS_SET, binding = 0) uniform sampler3D cloud_cells;
layout (set = CLOUD_CURLS_SET, binding = 0) uniform sampler3D cloud_curls;

// How thick it is at a place counted in cells from its underside, before its curls.
float cloud_thick (vec3 at)
{
	if (at.z < 0.0 || at.z > clouds.slab.y) return 0.0;
	const vec2 pair = textureLod (cloud_cells, at * clouds.cells.xyz, 0.0).rg;
	return mix (pair.r, pair.g, clouds.cells.w) * 2.0;
}

// The sky behind it along a line of sight: plain, lighter toward the horizon, with the sun in it.
vec3 cloud_sky (vec3 sight)
{
	// The sun is in it: a small bright disc, and the sky lighter about it.
	const float toward = max (dot (sight, clouds.sun.xyz), 0.0);
	const vec3	sun = vec3 (1.0, 0.86, 0.68) * (4.0 * smoothstep (0.9994, 0.9998, toward) + 0.5 * pow (toward, 600.0) + 0.1 * pow (toward, 24.0));
	return clouds.behind.rgb * mix (1.6, 1.0, smoothstep (0.0, 0.7, sight.z)) + sun;
}

// What is seen of it along a line of sight: its light, and how much of the sky behind it is hidden.
vec4 cloud_march (vec3 sight, float shift)
{
	if (sight.z <= clouds.detail.z) return vec4 (0.0);
	const float enter = clouds.slab.x / sight.z, leave = min ((clouds.slab.x + clouds.slab.y) / sight.z, clouds.drift.w);
	if (enter >= leave) return vec4 (0.0);
	const int	looks = int (clouds.slab.z);
	const float stride = (leave - enter) / float (looks);
	vec3		light = vec3 (0.0);
	float		clear = 1.0;
	for (int i = 0; i < looks && clear > 0.02; ++i)
	{
		const float t = enter + (float (i) + shift) * stride;
		const vec3	at = vec3 (clouds.drift.xy, -clouds.slab.x) + sight * t;
		float		thick = cloud_thick (at);
		if (thick < 0.004) continue;
		// Its curls: they eat its edges, and go with it on the wind.
		const vec3	place = vec3 (at.xy, at.z + clouds.slab.w * clouds.drift.z);
		const float curls = 0.6 * textureLod (cloud_curls, place * clouds.detail.x, 0.0).r + 0.4 * textureLod (cloud_curls, place * clouds.detail.x * clouds.detail.y, 0.0).r;
		thick = max (thick - curls * clouds.dark.a, 0.0) / (1.0 - 0.5 * clouds.dark.a);
		if (thick < 0.004) continue;
		// What is between it and the sun is in the way of the sun.
		const float between = cloud_thick (at + clouds.sun.xyz * 1.5) * 1.5 + cloud_thick (at + clouds.sun.xyz * 4.0) * 2.5 + cloud_thick (at + clouds.sun.xyz * 8.0) * 4.0 +
							  cloud_thick (at + clouds.sun.xyz * 14.0) * 6.0;
		const float sunlit = exp (-clouds.sun.w * clouds.bright.a * between);
		// It is lighter toward its top, where the sky is over it.
		vec3 seen = mix (clouds.dark.rgb, clouds.bright.rgb, sunlit) * mix (0.7, 1.1, at.z / clouds.slab.y);
		// Far off it goes into the sky.
		const float near = 1.0 - smoothstep (clouds.drift.w * 0.45, clouds.drift.w, t);
		const float stopped = (1.0 - exp (-clouds.bright.a * thick * stride)) * near;
		light += clear * stopped * seen;
		clear *= 1.0 - stopped;
	}
	return vec4 (light, 1.0 - clear) * smoothstep (clouds.detail.z, clouds.detail.w, sight.z);
}
