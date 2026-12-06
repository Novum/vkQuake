// A picture drawn larger than the screen, brought down to it through a tent: each of the screen's pixels is the
// picture weighed by W(x, y) = (1 - |x|)(1 - |y|) about the pixel's middle, with x and y in the screen's pixels,
// so that the tent is two of them wide each way and reaches the middles of the pixels beside it. See docs/tent.md.
//
// Each pixel of the larger picture is a small square of one colour, and its share of a screen pixel is the tent's
// volume over that square, found exactly from the area under one side of the tent. The shares one such square has
// in all the screen's pixels come to one whatever the two sizes are: no light is made or lost, and nothing has to
// be divided by what the shares came to.
//
// The includer defines TENT_SOURCE(at) before including this: the light at one pixel of the larger picture, an
// ivec2 that is inside it.

// The area under 1 - |u| from nought to x, for x within the tent and held to it.
float tent_area (float x)
{
	x = clamp (x, -1.0, 1.0);
	return x - 0.5 * x * abs (x);
}

// How many of the larger picture's pixels a side the tent reaches at most, for a picture up to three times the
// screen's size: six that it covers and one more that it covers a part of at each end when they do not line up.
const int TENT_MOST = 8;

// `middle` is the screen pixel's middle and `scale` how many of the larger picture's pixels go to one of the
// screen's each way, both in the larger picture's pixels; `size` is the larger picture's.
vec3 tent_resolve (vec2 middle, vec2 scale, ivec2 size)
{
	const ivec2 first = ivec2 (floor (middle - scale));
	const ivec2 count = min (ivec2 (ceil (middle + scale)) - first, ivec2 (TENT_MOST));
	float		across[TENT_MOST];
	for (int i = 0; i < count.x; ++i)
		across[i] = tent_area ((float (first.x + i + 1) - middle.x) / scale.x) - tent_area ((float (first.x + i) - middle.x) / scale.x);
	vec3 light = vec3 (0.0);
	for (int j = 0; j < count.y; ++j)
	{
		const float down = tent_area ((float (first.y + j + 1) - middle.y) / scale.y) - tent_area ((float (first.y + j) - middle.y) / scale.y);
		if (down <= 0.0) continue;
		for (int i = 0; i < count.x; ++i)
			if (across[i] > 0.0) light += TENT_SOURCE (clamp (first + ivec2 (i, j), ivec2 (0), size - 1)) * (across[i] * down);
	}
	return light;
}
