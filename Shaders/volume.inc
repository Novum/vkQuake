// What hangs in the air, drawn by going through it along each line of sight.
//
// A volume is cells of how thick it is, kept in a texture that the world is
// laid over again and again: a place is at its own texel and at no other
// within the reach of what is drawn. Red is how thick a cell was at the step
// before the last and green how thick it is at the last, each half of what a
// byte holds, and what is drawn is between the two; blue is how warm it is.
// A second texture has one texel to each block of eight cells a side: the
// light at the block's least corner, half of it, and whether there is
// anything in the block at all.

#define VOLUME_LIGHTS 12

struct VolumeLight
{
	vec4 at_radius; // where it is, and how far it reaches
	vec4 color;		// as bright as the engine has it; a: 1 for one that shades
	vec4 toward;	// which way it shines, and the cosine of its cone, -1 for all round
};

layout (std140, set = VOLUME_UNIFORM_SET, binding = 0) uniform VolumeUniforms
{
	mat4		unproject; // from the screen to the world
	vec4		eye_time;  // where the eye is; w: seconds
	vec4		cells;	   // xyz: one over how many units the texture of cells is across; w: units a cell
	vec4		blocks;	   // xyz: one over how many units the texture of blocks is across; w: units a block
	vec4		low;	   // xyz: the least corner of all there is; w: how far along it is from the state before to the last
	vec4		high;	   // xyz: the greatest corner; w: units between two looks along a line of sight
	vec4		stuff;	   // rgb: what colour it is in white light; a: how much of the light a unit of it as thick as 1 stops
	vec4		glow;	   // rgb: the colour of its fire; a: how warm it is before it is fire
	vec4		detail;	   // x: one over how many units its curls are across; y: how much they eat of it; z: how fast they drift up; w: how much finer the small ones are
	vec4		lighting;  // x: the least light there is; y: how much it shades itself; z: how much it throws light on past it; w: how many lights
	vec4		fog;	   // rgb: the fog's colour; a: its density
	vec4		grain;	   // x: how much each point of the screen is made lighter or darker than the next, at most; y: how much of the light a unit of fire stops; z: how bright fire is
	VolumeLight lights[VOLUME_LIGHTS];
}
volume;

layout (set = 0, binding = 0) uniform sampler3D volume_cells;
layout (set = 1, binding = 0) uniform sampler3D volume_blocks;
layout (set = 2, binding = 0) uniform sampler3D volume_curls;

// How thick it is at a place, before its curls.
float volume_thick (vec3 at)
{
	const vec2 pair = textureLod (volume_cells, at * volume.cells.xyz, 0.0).rg;
	return mix (pair.r, pair.g, volume.low.w) * 2.0;
}

// The light fire gives, by how much warmer it is than where it begins to be fire: dull red where it is going out,
// its own colour in the middle, and near white where it is hottest; and the hotter the brighter, far brighter
// than a screen can show.
vec3 volume_fire (float heat)
{
	const vec3 middling = volume.glow.rgb / max (max (volume.glow.r, volume.glow.g), max (volume.glow.b, 1e-4));
	vec3	   colour = mix (middling * vec3 (1.0, 0.4, 0.12), middling, smoothstep (0.0, 0.7, heat));
	colour = mix (colour, mix (middling, vec3 (1.0), 0.8), smoothstep (0.7, 2.0, heat));
	return colour * min (0.35 + 1.6 * heat * heat, 12.0) * volume.grain.z;
}

// The light that reaches a place from the lights the game has made.
vec3 volume_lights (vec3 at, vec3 sight, float thick)
{
	vec3 sum = vec3 (0.0);
	const int count = int (volume.lighting.w);
	for (int i = 0; i < count; ++i)
	{
		const VolumeLight light = volume.lights[i];
		const vec3		  from = at - light.at_radius.xyz;
		const float		  away = length (from);
		float			  much = light.at_radius.w - away;
		if (much <= 0.0) continue;
		const vec3 out_of = from / max (away, 0.01);
		if (light.toward.w > -1.0)
		{
			// A spotlight: nothing outside its cone, and soft toward the edge.
			const float soft = light.toward.w + (1.0 - light.toward.w) * 0.25;
			much *= clamp ((dot (out_of, light.toward.xyz) - light.toward.w) / max (soft - light.toward.w, 0.0001), 0.0, 1.0);
			if (much <= 0.0) continue;
		}
		// What is between the place and the light is in the way.
		if (light.color.a > 0.5)
		{
			const float between = volume_thick (at - out_of * volume.cells.w * 1.25) + volume_thick (at - out_of * volume.cells.w * 3.0);
			much *= exp (-volume.lighting.y * volume.stuff.a * volume.cells.w * 2.0 * between);
		}
		// It throws more light on the way it was going than back.
		const float g = volume.lighting.z, cosine = dot (out_of, -sight);
		const float onward = (1.0 - g * g) / pow (1.0 + g * g - 2.0 * g * cosine, 1.5);
		sum += light.color.rgb * (much * onward / 200.0);
	}
	return sum;
}

// What is seen of it along a line of sight from `near` to `far` units from
// the eye: its light, and how much of what is behind it is hidden.
vec4 volume_march (vec3 sight, float near, float far, float shift)
{
	const vec3 eye = volume.eye_time.xyz;
	// No further than all there is reaches.
	// A line of sight along an axis goes a very little the other ways too, the way it leans.
	const vec3	lean = mix (vec3 (-1.0), vec3 (1.0), greaterThanEqual (sight, vec3 (0.0)));
	const vec3	going = mix (sight, lean * 1e-6, lessThan (abs (sight), vec3 (1e-6)));
	const vec3	one_over = 1.0 / going;
	const vec3	to_low = (volume.low.xyz - eye) * one_over, to_high = (volume.high.xyz - eye) * one_over;
	const vec3	first = min (to_low, to_high), last = max (to_low, to_high);
	const float from = max (near, max (first.x, max (first.y, first.z))), to = min (far, min (last.x, min (last.y, last.z)));
	if (from >= to) return vec4 (0.0);

	const float block = volume.blocks.w, stride = volume.high.w;
	const ivec3 many = textureSize (volume_blocks, 0);
	ivec3		at = ivec3 (floor ((eye + sight * (from + 0.01)) / block));
	const ivec3 way = ivec3 (lean);
	vec3		next = (vec3 (at + max (way, ivec3 (0))) * block - eye) * one_over;
	const vec3	each = abs (block * one_over);

	vec3  light = vec3 (0.0);
	float clear = 1.0, t = from;
	for (int blocks_gone = 0; blocks_gone < 96 && t < to && clear > 0.01; ++blocks_gone)
	{
		const float leave = min (min (next.x, next.y), min (next.z, to));
		const vec4	here = texelFetch (volume_blocks, ivec3 (mod (vec3 (at), vec3 (many))), 0);
		if (here.a > 0.0)
		{
			// Looks are at the same distances from the eye whatever block they fall in.
			float s = (ceil (t / stride - shift) + shift) * stride;
			for (int looks = 0; looks < 48 && s < leave && clear > 0.01; ++looks, s += stride)
			{
				const vec3	place = eye + sight * s;
				const vec4	cell = textureLod (volume_cells, place * volume.cells.xyz, 0.0);
				float		thick = mix (cell.r, cell.g, volume.low.w) * 2.0;
				// Where it is warm enough it is fire, which is seen with smoke about it or without.
				float fire = max (cell.b * 4.0 - volume.glow.a, 0.0);
				if (thick < 0.004 && fire <= 0.0) continue;
				// Its curls: thin where they are, and drifting up with it.
				const vec3	drift = vec3 (0.0, 0.0, -volume.eye_time.w * volume.detail.z);
				const float curls = 0.65 * textureLod (volume_curls, (place + drift) * volume.detail.x, 0.0).r +
									0.35 * textureLod (volume_curls, (place + drift * 1.7) * volume.detail.x * volume.detail.w, 0.0).r;
				// Where it is thin they break it into wisps, and where it is thick they only make it uneven. Fire has tongues along them.
				thick = max (thick - curls * volume.detail.y * 0.2, 0.0) * (1.0 + volume.detail.y * (1.0 - 2.0 * curls));
				fire *= 1.0 + 1.2 * volume.detail.y * (1.0 - 2.0 * curls);
				const float of_smoke = thick >= 0.004 ? volume.stuff.a * thick : 0.0, of_fire = fire > 0.0 ? volume.grain.y * fire : 0.0;
				if (of_smoke + of_fire <= 0.0) continue;

				vec3 seen = vec3 (0.0);
				if (of_smoke > 0.0)
				{
					// The light of the map where it is, less under what is over it.
					vec3		lit = textureLod (volume_blocks, (place / block + 0.5) * volume.blocks.xyz * block, 0.0).rgb * 2.0;
					const float over = volume_thick (place + vec3 (0.0, 0.0, volume.cells.w * 2.0));
					lit *= mix (1.0, exp (-volume.lighting.y * volume.stuff.a * volume.cells.w * 2.0 * over), 0.6);
					lit = max (lit, vec3 (volume.lighting.x));
					lit += volume_lights (place, sight, thick);
					seen = volume.stuff.rgb * lit * of_smoke;
				}
				// Fire gives light of its own, and is in the way of what is behind it as smoke is.
				if (of_fire > 0.0) seen += volume_fire (fire) * of_fire;
				seen /= of_smoke + of_fire;
				if (volume.fog.a > 0.0) seen = mix (volume.fog.rgb, seen, clamp (exp (-volume.fog.a * volume.fog.a * s * s), 0.0, 1.0));

				const float stopped = 1.0 - exp (-(of_smoke + of_fire) * stride);
				light += clear * stopped * seen;
				clear *= 1.0 - stopped;
			}
		}
		if (next.x <= next.y && next.x <= next.z)
		{
			at.x += way.x;
			next.x += each.x;
		}
		else if (next.y <= next.z)
		{
			at.y += way.y;
			next.y += each.y;
		}
		else
		{
			at.z += way.z;
			next.z += each.z;
		}
		t = leave;
	}
	return vec4 (light, 1.0 - clear);
}
