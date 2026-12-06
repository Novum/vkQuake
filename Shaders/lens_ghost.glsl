// What a lens throws back of the bright parts of a picture: the same parts turned through the middle of the
// frame, so that what is at the top left lies over the bottom right, upside down and left to right. It is the
// picture itself that is thrown back and not a shape standing for it: a lamp's face keeps its outline, a row of
// lit windows is a row of windows.
//
// `glow` is the image Shaders/post_bloom.comp makes of the picture: sizes of it, each half the last. A size is
// the bright parts of the picture at that size, as light, with the glow of the sizes below spread over them;
// taking that glow away again leaves the bright parts as they are in the picture, with their own edges. Only
// what is brighter by `least` than where the glow begins is thrown back. The three colours are thrown back at
// sizes a little apart, as glass does it.
//
// `blur` is how soft what is thrown back is: 0 as sharp as the picture, and each 1 more is the size below, half
// as fine. `panini` bends it as a Panini picture is bent beside a straight one, 0 not at all and 1 fully. The
// sides of the frame stay where they are, so what is thrown back is larger about the middle of the frame and
// drawn in toward its sides, and a little of its top and bottom is lost. `tan_half` is the tangent of half the
// angle the frame takes in, across and down: how much the bending is depends on how wide the lens is.
const float LENS_GHOST_GLOW_BELOW = 0.65; // what post_bloom.comp adds to a size of the size below it: its BLOOM_WIDER

// What post_bloom.comp added to a size of the size below it: that size spread over three of its texels each way.
vec3 lens_ghost_below (sampler2D glow, vec2 uv, float size)
{
	const vec2 t = 1.0 / vec2 (textureSize (glow, int (size)));
	vec3	   below = textureLod (glow, uv, size).rgb * 4.0;
	below += (textureLod (glow, uv + vec2 (-t.x, 0.0), size).rgb + textureLod (glow, uv + vec2 (t.x, 0.0), size).rgb + textureLod (glow, uv + vec2 (0.0, -t.y), size).rgb +
			  textureLod (glow, uv + vec2 (0.0, t.y), size).rgb) * 2.0;
	below += textureLod (glow, uv + vec2 (-t.x, -t.y), size).rgb + textureLod (glow, uv + vec2 (t.x, -t.y), size).rgb + textureLod (glow, uv + vec2 (-t.x, t.y), size).rgb +
			 textureLod (glow, uv + vec2 (t.x, t.y), size).rgb;
	return below / 16.0 * LENS_GHOST_GLOW_BELOW;
}

// The bright part at one size, without the glow of the sizes below it, about a place `out_from` the middle of the
// frame: red from a little further out and blue from a little nearer in. The glow taken away is smooth, and is
// taken as one for the three.
vec3 lens_ghost_size (sampler2D glow, vec2 out_from, float size)
{
	const vec3 own = vec3 (
		textureLod (glow, vec2 (0.5) + out_from * 1.012, size).r, textureLod (glow, vec2 (0.5) + out_from, size).g, textureLod (glow, vec2 (0.5) + out_from * 0.988, size).b);
	return own - lens_ghost_below (glow, vec2 (0.5) + out_from, size + 1.0);
}

vec3 lens_ghost_bright (sampler2D glow, vec2 out_from, float blur)
{
	if (any (greaterThan (abs (out_from), vec2 (0.5)))) return vec3 (0.0); // nothing is thrown back from outside the picture
	const float soft = clamp (blur, 0.0, float (max (textureQueryLevels (glow) - 2, 0)));
	const float size = floor (soft), between = soft - size;
	vec3		bright = lens_ghost_size (glow, out_from, size);
	if (between > 0.0) bright = mix (bright, lens_ghost_size (glow, out_from, size + 1.0), between);
	return max (bright, vec3 (0.0));
}

// Where a point of a Panini picture is on a straight one of the same view. Both are measured as the frame is,
// from -1 to 1 across and down, and both have the frame's sides in the same place.
vec2 lens_ghost_straight (vec2 at, float d, vec2 tan_half)
{
	if (d <= 0.0) return at;
	const float side = atan (tan_half.x);
	const float reach = (d + 1.0) * sin (side) / (d + cos (side)); // where the side of the frame is in the Panini picture
	const vec2	p = vec2 (at.x * reach, at.y * tan_half.y * reach / tan_half.x);
	const float k = p.x * p.x / ((d + 1.0) * (d + 1.0));
	const float cos_across = (-k * d + sqrt (max (k * k * d * d - (k + 1.0) * (k * d * d - 1.0), 0.0))) / (k + 1.0);
	const float s = (d + 1.0) / (d + cos_across);
	const float across = atan (p.x, s * cos_across), down = atan (p.y, s);
	return vec2 (tan (across), tan (down) / cos (across)) / tan_half;
}

vec3 lens_ghost (sampler2D glow, vec2 uv, float least, float blur, float panini, vec2 tan_half)
{
	// From the middle of the frame to the place opposite, from -1 to 1; and where that is on the picture.
	const vec2 opposite = lens_ghost_straight (vec2 (1.0) - 2.0 * uv, clamp (panini, 0.0, 4.0), max (tan_half, vec2 (1e-3))) * 0.5;
	const vec3 thrown = lens_ghost_bright (glow, opposite, blur);
	const float most = max (thrown.r, max (thrown.g, thrown.b));
	return thrown * (max (most - least, 0.0) / max (most, 1e-5));
}
