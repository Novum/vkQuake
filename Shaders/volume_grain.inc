// A number for a point of the screen that has nothing to do with the next
// point's or with the same point's a frame on: between -1 and 1, and most
// often near 0. Added to what is drawn, it breaks up the bands a smooth
// shade comes out in where there are few colours to draw it with.
float volume_grain (vec2 point, float seconds)
{
	const vec2 at = point + fract (seconds * vec2 (61.7, 43.3)) * 289.0;
	vec3	   a = fract (vec3 (at.xyx) * 0.1031), b = fract (vec3 (at.yxy + 17.3) * 0.1031);
	a += dot (a, a.yzx + 33.33);
	b += dot (b, b.yzx + 33.33);
	return fract ((a.x + a.y) * a.z) + fract ((b.x + b.y) * b.z) - 1.0;
}
