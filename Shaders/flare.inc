// What a lens makes of a bright light: the parts of a flare. Each part is
// drawn on a square of its own, `uv` from -1 to 1 across it, and is added to
// what has been drawn.

const int FLARE_GLOW = 0;	// the light itself, spread: a bright middle and a wide skirt
const int FLARE_STREAK = 1; // a line across the picture, as a lens that squeezes the picture makes
const int FLARE_GHOST = 2;	// the shape of the iris, thrown across the picture
const int FLARE_RING = 3;	// a circle of colours
const int FLARE_STAR = 4;	// rays out of the light
const int FLARE_BARS = 5;	// a row of blocks of light across the picture, of all widths and heights

// A number between 0 and 1 for a whole number, the same each time.
float flare_chance (float n)
{
	return fract (sin (n * 127.1 + 3.7) * 43758.5453);
}

vec3 flare_shape (int kind, vec2 uv, vec3 tint, float seed)
{
	const float r = length (uv);
	if (kind == FLARE_GLOW)
	{
		const float much = exp (-r * r * 22.0) + 0.3 * exp (-r * r * 5.0) + 0.06 / (1.0 + r * r * 30.0);
		return tint * much * smoothstep (1.0, 0.55, r);
	}
	if (kind == FLARE_STREAK)
	{
		// A hard thin line, a soft one about it, and two fainter beside it.
		const float across = exp (-uv.y * uv.y * 90.0) + 0.35 * exp (-uv.y * uv.y * 7.0) + 0.25 * exp (-(uv.y - 0.38) * (uv.y - 0.38) * 260.0) +
							 0.18 * exp (-(uv.y + 0.52) * (uv.y + 0.52) * 400.0);
		const float along = pow (max (1.0 - abs (uv.x), 0.0), 2.4);
		// It is not even along its length.
		const float uneven = 0.82 + 0.18 * sin (uv.x * 23.0 + seed) * sin (uv.x * 7.3 - seed * 1.7);
		return tint * across * along * uneven * smoothstep (1.0, 0.8, abs (uv.y));
	}
	if (kind == FLARE_GHOST)
	{
		// Six blades, their corners rounded; brighter toward the edge, and the colours not quite in the same place.
		const float sector = 6.2831853 / 6.0, turn = mod (atan (uv.y, uv.x) + seed, sector) - sector * 0.5;
		const float out_to = mix (r, r * cos (turn) / cos (sector * 0.5), 0.55);
		const vec3	each = out_to * vec3 (1.0, 1.045, 1.09);
		return tint * smoothstep (vec3 (1.0), vec3 (0.88), each) * (0.22 + 0.78 * each * each);
	}
	if (kind == FLARE_RING)
	{
		const vec3	each = (vec3 (r) * vec3 (1.0, 1.04, 1.08) - 0.8) / 0.05;
		const float about = atan (uv.y, uv.x);
		const float rays = 0.6 + 0.4 * sin (about * 41.0 + seed * 11.0) * sin (about * 13.0 - seed * 5.0);
		return tint * exp (-each * each) * rays;
	}
	if (kind == FLARE_BARS)
	{
		// Three rows over each other: blocks, bars and fine bars, most of them taller than they are wide. In
		// each some places have one and some have none, and one is as wide, as high and as bright as chance has it.
		float much = 0.0;
		for (int row = 0; row < 3; ++row)
		{
			const float many = row == 0 ? 24.0 : row == 1 ? 52.0 : 100.0;
			const float along = uv.x * many + seed * 3.1 + float (row) * 17.0;
			const float place = floor (along) + float (row) * 91.7;
			if (flare_chance (place) < 0.5) continue;
			const float wide = mix (0.22, 0.9, flare_chance (place * 1.7 + 3.0)), high = mix (0.3, 1.0, flare_chance (place * 2.3 + 7.0)) * (row == 0 ? 0.7 : 1.0);
			// Their edges are soft, as of something out of focus.
			const float across = 1.0 - smoothstep (0.35, 1.0, abs (fract (along) - 0.5) / (wide * 0.5));
			const float up = 1.0 - smoothstep (0.25, 1.0, abs (uv.y) / high);
			much += across * up * mix (0.3, 1.0, flare_chance (place * 3.1 + 11.0)) * (row == 0 ? 1.0 : row == 1 ? 0.75 : 0.5);
		}
		// They go right across, fainter toward the ends.
		return tint * much * (0.3 + 0.7 * pow (max (1.0 - abs (uv.x), 0.0), 1.4));
	}
	// Rays: six strong, and many fine.
	const float about = atan (uv.y, uv.x);
	const float rays = pow (abs (cos (about * 3.0 + seed)), 60.0) + 0.45 * pow (abs (cos (about * 7.0 - seed * 2.0)), 120.0) +
					   0.3 * pow (abs (sin (about * 29.0 + seed * 5.0) * sin (about * 17.0 - seed)), 6.0);
	return tint * rays * exp (-r * 3.2) * smoothstep (1.0, 0.6, r);
}
