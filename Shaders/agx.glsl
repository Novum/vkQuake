// AgX: from the light of a scene to what a screen shows.
//
// A scene has more light in it than a screen can give out. Cut off at the
// most the screen has, a bright colour goes to a flat patch of one of the
// screen's own six strongest colours. AgX lets the brightest light roll off
// to white as film does, loses colour as it does so, and leaves what is of
// middling brightness about where it was: light of 0.18 comes out half way
// up the screen's range.
//
// The picture formation is Troy Sobotka's; these are the matrices and the
// fit to its curve of Benjamin Wrensch's "Minimal AgX".

// The curve, on light counted in stops and laid on 0 to 1.
vec3 agx_curve (vec3 x)
{
	const vec3 x2 = x * x, x4 = x2 * x2;
	return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

const mat3 agx_into = mat3 (0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336, 0.0792237451477643,
	0.0791661274605434, 0.879142973793104);
const mat3 agx_out_of = mat3 (1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
	-0.0990297440797205, -0.0989611768448433, 1.15107367264116);
const float agx_least = -12.47393, agx_most = 4.026069; // in stops about 1

// More contrast and colour than AgX has of itself, which is flat.
vec3 agx_punch (vec3 v, float punch)
{
	if (punch <= 0.0) return v;
	const vec3 weights = vec3 (0.2126, 0.7152, 0.0722);
	v = pow (max (v, vec3 (0.0)), vec3 (1.0 + 0.35 * punch));
	const float grey = dot (v, weights);
	return grey + (1.0 + 0.4 * punch) * (v - grey);
}

// What a screen is to show for light, as the numbers a screen is sent: 0 to
// 1, not to be made into light again. `punch` above 0 gives more contrast
// and colour than AgX has of itself, which is flat: 1 for its "punchy" look.
vec3 agx_display (vec3 light, float punch)
{
	vec3 v = agx_into * max (light, vec3 (1e-10));
	v = (clamp (log2 (v), agx_least, agx_most) - agx_least) / (agx_most - agx_least);
	v = agx_punch (agx_curve (v), punch);
	return clamp (agx_out_of * v, vec3 (0.0), vec3 (1.0));
}

// The same for a screen that can show light brighter than white, `headroom`
// times as bright. The numbers are as an ordinary screen is sent them, and go
// above 1: 1 is white still, and what is no brighter than twice middle grey
// is what agx_display has it, so that the picture is the same picture.
//
// AgX begins to bend toward white from there on, since white is all the room
// it has. Here the light goes on up from that point as steeply as AgX has it
// at that point, and bends toward the most the screen has instead. A colour
// loses itself to white as it nears that, and not as it nears white.
vec3 agx_display_hdr (vec3 light, float punch, float headroom)
{
	const vec3 x = agx_into * max (light, vec3 (1e-10));
	const vec3 v = (clamp (log2 (x), agx_least, agx_most) - agx_least) / (agx_most - agx_least);
	const vec3 plain = pow (max (agx_curve (v), vec3 (0.0)), vec3 (2.2)); // as light, white 1
	// Twice middle grey, the light AgX shows for it, and how steeply that rises there: by this power of the light.
	const float join = 0.36, at_join = 0.350676, steep = 0.624347;
	const float room = max (headroom - at_join, 0.05);
	const vec3	on_up = at_join * pow (max (x, vec3 (join)) / join, vec3 (steep));
	const vec3	high = at_join + room * (1.0 - exp (-(on_up - at_join) / room));
	// A screen with hardly more than white has hardly more than the plain picture.
	const vec3 shown = mix (plain, mix (plain, high, clamp (headroom - 1.0, 0.0, 1.0)), step (vec3 (join), x));
	const vec3 sent = agx_punch (pow (shown, vec3 (1.0 / 2.2)), punch);
	return clamp (agx_out_of * sent, vec3 (0.0), vec3 (pow (max (headroom, 1.0), 1.0 / 2.2)));
}
