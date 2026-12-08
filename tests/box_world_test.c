/* A box of any size moved through a tree of planes: the pieces the tree's
 * solid parts are made into, where a box first meets them against a slow
 * and plain reckoning of the same thing, a low beam that a short box goes
 * under and a tall one does not, the corner of a pillar set cornerwise, a
 * box that begins in something, and trees that are not trees. */
#include "box_world.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The world: a floor at 0 and a ceiling at 128; a beam across y from x 64
 * to 96 with its underside at 40; a pillar set cornerwise at (-100, 0), 32
 * from its middle to each corner; a wall at x 200; and a pyramid on the
 * floor at (100, -80), 64 high and set cornerwise, so that neither its
 * faces nor its ridges lie along an axis or square to one. */
#define S 0.70710678f
/* a face of the pyramid: 64 up for every 32 out */
#define PU 0.4472136f
#define PO 0.8944272f
enum { BRUSHES = 6, MOST_PLANES = 4 };
static const int		  brush_planes[BRUSHES] = {1, 1, 3, 4, 1, 4};
static const boxw_plane_t brushes[BRUSHES][MOST_PLANES] = {
	{{{0, 0, 1}, 0}},
	{{{0, 0, -1}, -128}},
	{{{-1, 0, 0}, -64}, {{1, 0, 0}, 96}, {{0, 0, -1}, -40}},
	{{{S, S, 0}, S * (-100 + 32)}, {{S, -S, 0}, S * (-100 + 32)}, {{-S, S, 0}, S * (100 + 32)}, {{-S, -S, 0}, S * (100 + 32)}},
	{{{-1, 0, 0}, -200}},
	/* each face goes through the top, (100, -80, 64) */
	{{{S * PO, S * PO, PU}, S * PO * 20 + PU * 64}, {{S * PO, -S * PO, PU}, S * PO * 180 + PU * 64}, {{-S * PO, S * PO, PU}, S * PO * -180 + PU * 64},
		{{-S * PO, -S * PO, PU}, S * PO * -20 + PU * 64}},
};

static boxw_node_t	nodes[4096];
static boxw_plane_t planes[4096];
static int			node_count, plane_count;

/* A tree of the brushes from `brush` on: a cut for each plane of the first,
 * in front of which, outside it, is a tree of the rest, and behind the last
 * of which is solid. */
static int32_t Tree (int brush)
{
	if (brush == BRUSHES) return -1;
	int32_t first = -1, last = -1;
	for (int p = 0; p < brush_planes[brush]; ++p)
	{
		const int32_t node = node_count++;
		assert (node_count <= 4096);
		planes[plane_count] = brushes[brush][p];
		nodes[node].plane = plane_count++;
		nodes[node].children[1] = -2;
		if (last >= 0) nodes[last].children[1] = node;
		else
			first = node;
		last = node;
		nodes[node].children[0] = Tree (brush + 1);
	}
	return first;
}

static float Apart (float low, float high, float at)
{
	return low > at ? low - at : high < at ? at - high : 0;
}

/* Whether a box at a place is in anything, reckoned plainly. */
static bool Inside (const float at[3], const float mins[3], const float maxs[3])
{
	const float lo[3] = {at[0] + mins[0], at[1] + mins[1], at[2] + mins[2]}, hi[3] = {at[0] + maxs[0], at[1] + maxs[1], at[2] + maxs[2]};
	if (lo[2] < 0 || hi[2] > 128 || hi[0] > 200) return true;
	if (hi[0] > 64 && lo[0] < 96 && hi[2] > 40) return true;
	if (Apart (lo[0], hi[0], -100) + Apart (lo[1], hi[1], 0) < 32) return true;
	/* The pyramid is where the two ways out from its middle, added, and the
	 * height, each weighed as its faces lean, come to less than its top. */
	return S * PO * (Apart (lo[0], hi[0], 100) + Apart (lo[1], hi[1], -80)) + PU * lo[2] < PU * 64;
}

/* How far along the way a box first is in something, a fiftieth of a unit
 * at a time; or the whole length if it never is. */
static float Plainly (const float start[3], const float end[3], const float mins[3], const float maxs[3], float length)
{
	const int steps = (int)(length * 50) + 1;
	for (int i = 0; i <= steps; ++i)
	{
		const float t = (float)i / (float)steps, at[3] = {start[0] + (end[0] - start[0]) * t, start[1] + (end[1] - start[1]) * t, start[2] + (end[2] - start[2]) * t};
		if (Inside (at, mins, maxs)) return t * length;
	}
	return length;
}

static float Random (float low, float high)
{
	return low + (high - low) * (float)(rand () % 10001) / 10000.0f;
}

/* A filter for the fence test: says where a box is held, as told. */
typedef struct
{
	int	  asked;  /* how many times it was asked */
	float hold;	  /* past `from` by this much of the way, or never if negative; at once if 0 */
	float normal[3];
} fence_say_t;

static float FenceHeld (void *user, uint32_t piece, const float start[3], const float end[3], const float mins[3], const float maxs[3], float from, float until, float normal[3])
{
	(void)piece, (void)start, (void)end, (void)mins, (void)maxs;
	fence_say_t *say = user;
	++say->asked;
	if (say->hold < 0) return until + 1;
	if (say->hold == 0) return from;
	memcpy (normal, say->normal, sizeof (say->normal));
	return from + say->hold;
}

/* A slab from x 0 to 4, a fence, and a wall at x 100: a filter has its say
 * over the fence's piece, and none over the wall's. */
static void FenceFilter (void)
{
	boxw_plane_t	   cuts[3] = {{{1, 0, 0}, 100}, {{1, 0, 0}, 4}, {{1, 0, 0}, 0}};
	const boxw_node_t  tree[3] = {{0, {-2, 1}}, {1, {-1, 2}}, {2, {-2, -1}}};
	boxw_t *w = BoxWorld_Build (tree, 3, cuts, 3, 0, 1u << 2, 4096);
	assert (w && BoxWorld_Pieces (w) == 2);
	const int32_t fence = BoxWorld_PieceOf (w, 2, 0), wall = BoxWorld_PieceOf (w, 0, 0);
	assert (fence >= 0 && wall >= 0 && fence != wall);
	assert (BoxWorld_PieceOf (w, 1, 0) == -1 && BoxWorld_PieceOf (w, 2, 1) == -1 && BoxWorld_PieceOf (w, 3, 0) == -1 && BoxWorld_PieceOf (NULL, 0, 0) == -1);
	uint8_t		  asked[2] = {0, 0};
	asked[fence] = 1;
	fence_say_t	  say = {0, -1, {0, 1, 0}};
	boxw_filter_t filter = {asked, 2, FenceHeld, &say};
	const float	  mins[3] = {-8, -8, -8}, maxs[3] = {8, 8, 8}, a[3] = {-50, 0, 0}, b[3] = {150, 0, 0};
	boxw_trace_t  plain, through;
	/* Without the filter the fence stops the box a thirty-second off it. */
	BoxWorld_Sweep (w, a, b, mins, maxs, &plain);
	const float at_fence = (-8 - 0.03125f + 50) / 200, at_wall = (100 - 8 - 0.03125f + 50) / 200;
	assert (fabsf (plain.fraction - at_fence) < 1e-4f && plain.normal[0] < -0.99f);
	/* Never held: through the fence to the wall, which is not asked about. */
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, &filter, &through);
	assert (fabsf (through.fraction - at_wall) < 1e-4f && through.normal[0] < -0.99f && say.asked == 1 && !through.startsolid);
	/* Held at once: as without the filter. */
	say.hold = 0;
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, &filter, &through);
	assert (through.fraction == plain.fraction && through.normal[0] == plain.normal[0] && say.asked == 2);
	/* Held once it is in: there, from the way the filter says. */
	say.hold = 0.01f;
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, &filter, &through);
	assert (fabsf (through.fraction - (at_fence + 0.01f)) < 1e-4f && through.normal[1] > 0.99f && !through.startsolid);
	/* The plane is where the box's face that way then is: its -y face. */
	assert (fabsf (through.dist - (0 - 8)) < 1e-3f);
	/* A box that begins in the fence is stuck only if held where it is. */
	const float inside[3] = {2, 0, 0}, out[3] = {50, 0, 0};
	BoxWorld_Sweep (w, inside, out, mins, maxs, &plain);
	assert (plain.startsolid);
	say.hold = -1;
	BoxWorld_SweepFiltered (w, inside, out, mins, maxs, &filter, &through);
	assert (!through.startsolid && !through.allsolid && through.fraction == 1);
	/* The box is out of the fence once its back is past x 4: a fifth of the way. Held before that, it stops there. */
	say.hold = 0.1f;
	BoxWorld_SweepFiltered (w, inside, out, mins, maxs, &filter, &through);
	assert (!through.startsolid && fabsf (through.fraction - 0.1f) < 1e-4f);
	/* Held only past where it leaves the fence: the fence no longer has a say. */
	say.hold = 0.25f;
	BoxWorld_SweepFiltered (w, inside, out, mins, maxs, &filter, &through);
	assert (!through.startsolid && through.fraction == 1);
	say.hold = 0;
	BoxWorld_SweepFiltered (w, inside, out, mins, maxs, &filter, &through);
	assert (through.startsolid);
	/* Not moving, in the fence: stuck only if held. */
	say.hold = -1;
	BoxWorld_SweepFiltered (w, inside, inside, mins, maxs, &filter, &through);
	assert (!through.startsolid && through.fraction == 1);
	/* A filter that asks about no piece, or none at all, changes nothing. */
	asked[fence] = 0;
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, &filter, &through);
	assert (fabsf (through.fraction - at_fence) < 1e-4f);
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, NULL, &through);
	assert (fabsf (through.fraction - at_fence) < 1e-4f);
	filter.count = 0;
	asked[fence] = 1;
	BoxWorld_SweepFiltered (w, a, b, mins, maxs, &filter, &through);
	assert (fabsf (through.fraction - at_fence) < 1e-4f);
	printf ("a fence with a say over it: stopped at %.4f without, through to the wall at %.4f with\n", at_fence, at_wall);
	BoxWorld_Free (w);
}

int main (void)
{
	const int32_t head = Tree (0);
	const uint32_t solid = 1u << 2;
	boxw_t		 *world = BoxWorld_Build (nodes, node_count, planes, plane_count, head, solid, 4096);
	assert (world && node_count == 77);
	/* A piece for each solid end of the tree that has room in it. The
	 * floor is one; the rest are cut up by what lies before them. */
	printf ("%d cuts made %u pieces of %u planes\n", node_count, BoxWorld_Pieces (world), BoxWorld_Planes (world));
	assert (BoxWorld_Pieces (world) >= BRUSHES && BoxWorld_Pieces (world) <= 40 && BoxWorld_Planes (world) >= BoxWorld_Pieces (world) * 6);

	const float standing_mins[3] = {-16, -16, -24}, standing_maxs[3] = {16, 16, 32}, crouched_maxs[3] = {16, 16, 6};
	boxw_trace_t trace;
	/* Dropped, a box comes down on the floor, its feet on it. */
	{
		const float from[3] = {0, 100, 90}, to[3] = {0, 100, -50};
		BoxWorld_Sweep (world, from, to, standing_mins, standing_maxs, &trace);
		const float z = from[2] + (to[2] - from[2]) * trace.fraction;
		assert (!trace.startsolid && z >= 24 && z < 24.1f && trace.normal[2] == 1 && trace.normal[0] == 0 && trace.dist == 0);
	}
	/* Along the floor toward the beam, whose underside is 40 up: a box 56
	 * tall is stopped at its face, and one 30 tall goes under it and on to
	 * the wall. A box 40 tall exactly does not go under: it would touch. */
	{
		const float from[3] = {0, 100, 24.5f}, to[3] = {300, 100, 24.5f};
		BoxWorld_Sweep (world, from, to, standing_mins, standing_maxs, &trace);
		float x = from[0] + 300 * trace.fraction;
		assert (x > 47.9f && x <= 48 && trace.normal[0] == -1 && trace.dist == -64);
		BoxWorld_Sweep (world, from, to, standing_mins, crouched_maxs, &trace);
		x = from[0] + 300 * trace.fraction;
		assert (x > 183.9f && x <= 184 && trace.normal[0] == -1 && trace.dist == -200);
		const float just[3] = {16, 16, 15.6f};
		BoxWorld_Sweep (world, from, to, standing_mins, just, &trace);
		x = from[0] + 300 * trace.fraction;
		assert (x > 47.9f && x <= 48);
		/* Under the beam, a short box that stands up is stopped by it. */
		const float under[3] = {80, 100, 24.5f}, up[3] = {80, 100, 80};
		BoxWorld_Sweep (world, under, up, standing_mins, crouched_maxs, &trace);
		const float z = under[2] + (up[2] - under[2]) * trace.fraction;
		assert (z > 33.9f && z <= 34 && trace.normal[2] == -1);
		/* And a tall box put there is in it from the start, and stays in it. */
		BoxWorld_Sweep (world, under, under, standing_mins, standing_maxs, &trace);
		assert (trace.startsolid && trace.allsolid);
		BoxWorld_Sweep (world, under, from, standing_mins, standing_maxs, &trace);
		assert (trace.startsolid && !trace.allsolid);
		BoxWorld_Sweep (world, under, under, standing_mins, crouched_maxs, &trace);
		assert (!trace.startsolid && !trace.allsolid && trace.fraction == 1);
	}
	/* At the pillar's corner, straight on: the box's flat face meets the
	 * corner itself, 32 from the pillar's middle, and not the place where
	 * the pillar's two faces, moved out by the box, would cross, which is
	 * further off. The plane met is one square to an axis, which the pillar
	 * has no face along. */
	{
		const float from[3] = {0, 0, 24.5f}, to[3] = {-100, 0, 24.5f};
		BoxWorld_Sweep (world, from, to, standing_mins, standing_maxs, &trace);
		const float x = from[0] - 100 * trace.fraction;
		assert (x >= -52 && x < -51.9f && trace.normal[0] == 1 && trace.normal[1] == 0 && fabsf (trace.dist + 68) < 1e-3f);
	}
	/* At a ridge of the pyramid, straight on: the box's lower front edge
	 * meets the ridge, edge across edge. What is met is a plane along the
	 * ridge and along the box's edge: none of the pyramid's faces, and not
	 * square to any axis. Without it the box would stop short. */
	{
		const float from[3] = {180, -80, 44}, to[3] = {100, -80, 44}, length = 80;
		BoxWorld_Sweep (world, from, to, standing_mins, crouched_maxs, &trace);
		const float got = trace.fraction * length, plain = Plainly (from, to, standing_mins, crouched_maxs, length);
		printf ("a box at a ridge of the pyramid: met at %.3f, plainly %.3f, on a plane %.3f %.3f %.3f\n", got, plain, trace.normal[0], trace.normal[1], trace.normal[2]);
		assert (trace.fraction < 1 && fabsf (got - plain) < 0.15f && got <= plain + 0.03f && fabsf (got - 32.9f) < 0.2f);
		assert (fabsf (trace.normal[0] - 0.8165f) < 1e-3f && fabsf (trace.normal[1]) < 1e-3f && fabsf (trace.normal[2] - 0.5774f) < 1e-3f);
	}
	/* Thrown about the room a thousand ways, boxes of all sizes first meet
	 * something where the plain reckoning says, and never further on. */
	{
		srand (11);
		int	  met = 0, corners = 0;
		float worst = 0;
		for (int i = 0; i < 1000; ++i)
		{
			const float half = Random (1, 30), mins[3] = {-half, -half, -Random (1, 30)}, maxs[3] = {half, half, Random (1, 40)};
			float		from[3], to[3];
			do
			{
				from[0] = Random (-190, 190);
				from[1] = Random (-150, 150);
				from[2] = Random (2, 126);
			} while (Inside (from, mins, maxs));
			to[0] = Random (-260, 260);
			to[1] = Random (-150, 150);
			to[2] = Random (-40, 170);
			const float way[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]}, length = sqrtf (way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			if (length < 1) continue;
			const float plain = Plainly (from, to, mins, maxs, length);
			BoxWorld_Sweep (world, from, to, mins, maxs, &trace);
			const float got = trace.fraction * length, off = fabsf (got - plain);
			if (off > worst) worst = off;
			/* A box is stopped a thirty-second of a unit off what it meets,
			 * which along a way that only grazes it is further. */
			const float square = trace.fraction < 1 ? fabsf (trace.normal[0] * way[0] + trace.normal[1] * way[1] + trace.normal[2] * way[2]) / length : 1;
			const float allowed = 0.05f + 0.04f / (square > 1e-4f ? square : 1e-4f);
			if (off > allowed) printf ("box %g by %g..%g from %g %g %g to %g %g %g: met at %g, plainly %g\n", half, mins[2], maxs[2], from[0], from[1], from[2], to[0], to[1], to[2], got, plain);
			assert (!trace.startsolid && off <= allowed && got <= plain + 0.03f);
			if (trace.fraction < 1)
			{
				++met;
				const float n = sqrtf (trace.normal[0] * trace.normal[0] + trace.normal[1] * trace.normal[1] + trace.normal[2] * trace.normal[2]);
				assert (fabsf (n - 1) < 1e-3f && trace.normal[0] * way[0] + trace.normal[1] * way[1] + trace.normal[2] * way[2] < 0);
				/* the pillar met on a plane that is none of its faces: at a corner */
				if (trace.normal[2] == 0 && trace.normal[0] != 0 && fabsf (fabsf (trace.normal[0]) - S) > 0.01f && to[0] < -40 && fabsf (trace.dist) < 150 && trace.dist != -64) ++corners;
			}
			else
				assert (plain == length);
		}
		printf ("a thousand boxes thrown: %d met something, %d of them a corner of the pillar; furthest from the plain reckoning %.3f\n", met, corners, worst);
		assert (met > 600 && corners > 5);
	}
	/* A box whose middle is on one side of a cut reaches across it: what
	 * is on the other side stops it too. A cut at x 0, with a slab from x
	 * 10 on in front of it and nothing behind: a box 16 to a side whose
	 * middle is behind the cut and stays there is in the slab all the same,
	 * and one that comes from further back meets the slab's face. */
	{
		const boxw_node_t  two[2] = {{0, {1, -1}}, {1, {-2, -1}}};
		const boxw_plane_t at[2] = {{{1, 0, 0}, 0}, {{1, 0, 0}, 10}};
		boxw_t			  *w = BoxWorld_Build (two, 2, at, 2, 0, solid, 4096);
		assert (w && BoxWorld_Pieces (w) == 1);
		const float half_mins[3] = {-16, -16, -16}, half_maxs[3] = {16, 16, 16};
		const float a[3] = {-5, 0, 0}, b[3] = {-4, 0, 0}, far[3] = {-20, 0, 0}, on[3] = {20, 0, 0};
		BoxWorld_Sweep (w, a, b, half_mins, half_maxs, &trace);
		assert (trace.startsolid && trace.allsolid);
		BoxWorld_Sweep (w, far, on, half_mins, half_maxs, &trace);
		assert (!trace.startsolid && fabsf (trace.fraction * 40 - 14) < 0.05f && trace.normal[0] == -1 && trace.dist == -10);
		BoxWorld_Free (w);
	}
	/* A box closer to a face than the thirty-second it is kept off it, as a
	 * box stopped off one face of a creased wall is off the other: here
	 * 0.004 off a face of the user's map's corrugated wall. Going across the
	 * face, however little, it is met where it is; it was let through into
	 * the wall, where the next tick found it stuck and put it back, and a
	 * player hung in the air against the wall. Staying outside the face, it
	 * slides along it, and nothing is met. */
	{
		const boxw_node_t  one[1] = {{0, {-1, -2}}};
		const boxw_plane_t face[1] = {{{0.99933f, -0.02998f, -0.02082f}, 436.2957f}};
		boxw_t			  *w = BoxWorld_Build (one, 1, face, 1, 0, solid, 4096);
		assert (w && BoxWorld_Pieces (w) == 1);
		const float thin_mins[3] = {-12, -12, -24}, thin_maxs[3] = {12, 12, 44};
		/* the box's corner nearest the face is at the low x, high y, top */
		const float corner = -12 * face[0].normal[0] + 12 * face[0].normal[1] + 44 * face[0].normal[2];
		float		from[3] = {0, 463, 88}, in[3] = {0, 462, 88}, along[3] = {0, 462, 88};
		from[0] = (face[0].dist + 0.004f - corner - face[0].normal[1] * from[1] - face[0].normal[2] * from[2]) / face[0].normal[0];
		in[0] = (face[0].dist - 0.005f - corner - face[0].normal[1] * in[1] - face[0].normal[2] * in[2]) / face[0].normal[0];
		along[0] = (face[0].dist + 0.002f - corner - face[0].normal[1] * along[1] - face[0].normal[2] * along[2]) / face[0].normal[0];
		BoxWorld_Sweep (w, from, from, thin_mins, thin_maxs, &trace);
		assert (!trace.startsolid);
		BoxWorld_Sweep (w, from, in, thin_mins, thin_maxs, &trace);
		assert (!trace.startsolid && trace.fraction == 0 && trace.normal[0] == face[0].normal[0]);
		BoxWorld_Sweep (w, from, along, thin_mins, thin_maxs, &trace);
		assert (!trace.startsolid && trace.fraction == 1);
		BoxWorld_Sweep (w, along, along, thin_mins, thin_maxs, &trace);
		assert (!trace.startsolid);
		BoxWorld_Free (w);
	}
	/* A wall that leans back a little, cut through level at 200 inside, as a
	 * map's tree cuts walls; a box moved down along it within the
	 * thirty-second it is kept off, drifting a little toward it but never
	 * into it, past the cut. The piece of wall below the cut was met where
	 * the box's feet crossed the cut, on the cut's plane: a floor in the
	 * air, beside the wall. The box only slides. */
	{
		const float		   lean = 0.096f, upright = sqrtf (1 - lean * lean);
		const boxw_node_t  cut[3] = {{0, {1, 2}}, {1, {-1, -2}}, {1, {-1, -2}}};
		const boxw_plane_t at[2] = {{{0, 0, 1}, 200}, {{0, -upright, lean}, -upright * 480}};
		boxw_t			  *w = BoxWorld_Build (cut, 3, at, 2, 0, solid, 4096);
		assert (w && BoxWorld_Pieces (w) == 2);
		const float thin_mins[3] = {-12, -12, -24}, thin_maxs[3] = {12, 12, 44}, corner = at[1].normal[1] * 12 + at[1].normal[2] * -24;
		const float down[3] = {0, -lean, -upright}; /* along the face */
		int			floors = 0, sweeps = 0;
		for (int g = -6; g <= 6; ++g)
			for (int d = 1; d <= 6; ++d)
			{
				const float gap = 0.03125f + (float)g * 0.000005f, drift = (float)d * 1e-5f;
				float		from[3] = {0, 0, 230}, to[3];
				from[1] = (gap + at[1].dist - at[1].normal[2] * from[2] - corner) / at[1].normal[1];
				for (int k = 0; k < 3; ++k)
					to[k] = from[k] + down[k] * 60 - at[1].normal[k] * drift;
				BoxWorld_Sweep (w, from, to, thin_mins, thin_maxs, &trace);
				++sweeps;
				if (trace.fraction < 1 && trace.normal[2] > 0.7f) ++floors;
				assert (!trace.startsolid);
			}
		printf ("a box sliding down a leaning wall within a thirty-second of it: %d of %d sweeps met a floor\n", floors, sweeps);
		assert (floors == 0);
		BoxWorld_Free (w);
	}
	/* Nothing to move through, or nothing to move: nothing is met. */
	{
		const float a[3] = {0, 0, 50}, b[3] = {0, 0, -50}, bad[3] = {NAN, 0, 0};
		BoxWorld_Sweep (NULL, a, b, standing_mins, standing_maxs, &trace);
		assert (trace.fraction == 1 && !trace.startsolid);
		BoxWorld_Sweep (world, a, bad, standing_mins, standing_maxs, &trace);
		assert (trace.fraction == 1);
		BoxWorld_Sweep (world, a, b, standing_maxs, standing_mins, &trace);
		assert (trace.fraction == 1);
		BoxWorld_Sweep (world, a, b, standing_mins, standing_maxs, NULL);
		/* a point is a box too */
		const float none[3] = {0, 0, 0};
		BoxWorld_Sweep (world, a, b, none, none, &trace);
		assert (fabsf (trace.fraction - 0.5f) < 1e-3f);
	}
	BoxWorld_Free (world);
	BoxWorld_Free (NULL);
	/* What is no tree: a child that is not there, a plane that is not
	 * there, a cut reached twice, a plane that is no plane, no world to be
	 * in. And a tree of nothing, or one that is all one thing, has no pieces. */
	{
		boxw_node_t bad[2] = {{0, {1, -2}}, {0, {-1, -2}}};
		boxw_plane_t one[1] = {{{0, 0, 1}, 0}}, flat[1] = {{{0, 0, 0}, 0}};
		boxw_t		*w = BoxWorld_Build (bad, 2, one, 1, 0, solid, 4096);
		assert (w && BoxWorld_Pieces (w) == 1);
		BoxWorld_Free (w);
		bad[0].children[0] = 5;
		assert (!BoxWorld_Build (bad, 2, one, 1, 0, solid, 4096));
		bad[0].children[0] = 0;
		assert (!BoxWorld_Build (bad, 2, one, 1, 0, solid, 4096));
		bad[0].children[0] = 1;
		bad[1].plane = 3;
		assert (!BoxWorld_Build (bad, 2, one, 1, 0, solid, 4096));
		bad[1].plane = 0;
		assert (!BoxWorld_Build (bad, 2, flat, 1, 0, solid, 4096) && !BoxWorld_Build (bad, 2, one, 1, 2, solid, 4096));
		assert (!BoxWorld_Build (bad, 2, one, 1, 0, solid, 0) && !BoxWorld_Build (NULL, 2, one, 1, 0, solid, 4096));
		w = BoxWorld_Build (NULL, 0, NULL, 0, -2, solid, 4096);
		assert (w && BoxWorld_Pieces (w) == 0 && BoxWorld_Pieces (NULL) == 0 && BoxWorld_Planes (NULL) == 0);
		const float a[3] = {0, 0, 50}, b[3] = {0, 0, -50};
		BoxWorld_Sweep (w, a, b, standing_mins, standing_maxs, &trace);
		assert (trace.fraction == 1);
		BoxWorld_Free (w);
		/* what is not solid stops nothing */
		w = BoxWorld_Build (bad, 2, one, 1, 0, 1u << 3, 4096);
		assert (w && BoxWorld_Pieces (w) == 0);
		BoxWorld_Free (w);
	}
	FenceFilter ();
	puts ("PASS: boxes moved through a tree of planes");
	return 0;
}
