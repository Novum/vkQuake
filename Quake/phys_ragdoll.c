#include "phys_ragdoll.h"

#include <math.h>
#include <string.h>

/* How far a limb's joint may fold: the joint below a bend comes no nearer the
 * joint above it than this share of the two bones laid end to end. */
#define RAGDOLL_FOLD 0.45f
/* Along a spine, how much nearer than in the bind pose. */
#define RAGDOLL_SPINE 0.92f
/* Rods that hold each joint of a loose part to the body. */
#define RAGDOLL_TETHERS 3
/* A joint that branches is part of the trunk, a pelvis or a chest and not a
 * hand, if this share of all the body's bones hangs from it. */
#define RAGDOLL_TRUNK 0.25f
/* A joint whose bone is shorter than this share of the longest bone that
 * hangs from the same joint says nothing of how that joint is turned, and is
 * no branch of it: the place a muzzle's flame is drawn at, a unit from a
 * spine whose next joint is seven off. Read from so short a bone, a turn is
 * whatever the solver left of the bone's length. */
#define RAGDOLL_STUB 0.3f
/* How much nearer or further than in the bind pose the joint below a stiff
 * joint may come to what it is held to, as a share of that distance. */
#define RAGDOLL_STIFF_GIVE 0.12f
/* A joint nothing is said of is a hinge if it is drawn bent by between two
 * degrees and a hundred: these are the cosines. */
#define RAGDOLL_HINGE_LEAST 0.99939f
#define RAGDOLL_HINGE_MOST	-0.17365f
/* How far past straight a hinge may go: the sine of three degrees. */
#define RAGDOLL_HINGE_OVER 0.0523f
/* How far a part of the trunk may turn about the spine against the part
 * below it, either way, in radians: thirty-five degrees, as a spine turns. */
#define RAGDOLL_TRUNK_TWIST 0.61f
/* How near the middles of two bones may come, in bone thicknesses: a little
 * under two, so that limbs lie against each other and not on a cushion. */
#define RAGDOLL_BONES_APART 1.8f
/* How far the bone above a hinge may turn about itself, either way, as
 * tangents. A thigh hardly turns at the hip: fifteen degrees. An upper arm
 * turns freely at the shoulder: sixty. A bone with a hinge above it too, a
 * shin over an ankle, turns twenty-five. */
#define RAGDOLL_TWIST_LEG	 0.268f
#define RAGDOLL_TWIST_ARM	 1.732f
#define RAGDOLL_TWIST_FOLLOW 0.466f

static void Place (const float matrix[12], float out[3])
{
	out[0] = matrix[3];
	out[1] = matrix[7];
	out[2] = matrix[11];
}

static float Length (const float v[3])
{
	return sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static float Apart (const float a[3], const float b[3])
{
	const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
	return Length (d);
}

static void Cross (const float a[3], const float b[3], float out[3])
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

static bool AddLink (ragdoll_rig_t *rig, int a, int b, float shortest, float longest)
{
	if (rig->link_count >= RAGDOLL_MOST_LINKS) return false;
	rig->links[rig->link_count++] = (phys_link_t){(uint16_t)rig->particle_of[a], (uint16_t)rig->particle_of[b], shortest, longest};
	return true;
}

bool Ragdoll_BuildRig (ragdoll_rig_t *rig, const ragdoll_skeleton_t *s)
{
	if (!rig) return false;
	memset (rig, 0, sizeof (*rig));
	if (!s || !s->parents || !s->bind || !s->skinned || !s->joint_count || s->joint_count > RAGDOLL_MOST_JOINTS) return false;
	const int n = (int)s->joint_count;
	uint8_t	  below[RAGDOLL_MOST_JOINTS] = {0}, above[RAGDOLL_MOST_JOINTS] = {0}, simulated[RAGDOLL_MOST_JOINTS] = {0};
	for (int j = 0; j < n; ++j)
	{
		if (s->parents[j] < -1 || s->parents[j] >= j) return false;
		for (int k = 0; k < 12; ++k)
			if (!isfinite (s->bind[j][k])) return false;
	}
	/* A joint is simulated if some of the mesh hangs on it, or if it lies
	 * between two that are. */
	for (int j = n - 1; j >= 0; --j)
	{
		if (s->skinned[j]) below[j] = 1;
		if (below[j] && s->parents[j] >= 0) below[s->parents[j]] = 1;
	}
	for (int j = 0; j < n; ++j)
	{
		const int p = s->parents[j];
		above[j] = p >= 0 && (s->skinned[p] || above[p]);
		simulated[j] = s->skinned[j] || (below[j] && above[j]);
	}
	int own_root[RAGDOLL_MOST_JOINTS], size[RAGDOLL_MOST_JOINTS] = {0}, children[RAGDOLL_MOST_JOINTS] = {0};
	rig->joint_count = (uint32_t)n;
	for (int j = 0; j < n; ++j)
	{
		rig->particle_of[j] = -1;
		rig->rig_parent[j] = -1;
		rig->aim[j][0] = rig->aim[j][1] = -1;
		own_root[j] = -1;
		if (!simulated[j]) continue;
		int p = s->parents[j];
		while (p >= 0 && !simulated[p])
			p = s->parents[p];
		rig->rig_parent[j] = (int16_t)p;
		own_root[j] = p >= 0 ? own_root[p] : j;
		rig->joint_of[rig->particle_count] = (int16_t)j;
		rig->particle_of[j] = (int16_t)rig->particle_count++;
		++size[own_root[j]];
		if (p >= 0) ++children[p];
	}
	if (!rig->particle_count) return false;
	/* The body is the largest part; the rest are loose. */
	rig->root = -1;
	for (int j = 0; j < n; ++j)
		if (simulated[j] && own_root[j] == j && (rig->root < 0 || size[j] > size[rig->root])) rig->root = (int16_t)j;
	float root_place[3];
	Place (s->bind[rig->root], root_place);
	for (int j = 0; j < n; ++j)
	{
		float at[3];
		Place (s->bind[j], at);
		if (Apart (at, root_place) > rig->reach) rig->reach = Apart (at, root_place);
		if (simulated[j])
		{
			rig->loose[j] = own_root[j] != rig->root;
			continue;
		}
		/* Carried by the nearest simulated joint above it, or by the root. */
		int p = s->parents[j];
		while (p >= 0 && !simulated[p])
			p = s->parents[p];
		rig->rig_parent[j] = (int16_t)(p >= 0 ? p : rig->root);
	}
	/* The joints below a joint that are far enough from it to say how it is
	 * turned, and how many of them each joint has: its branches. */
	uint8_t tells[RAGDOLL_MOST_JOINTS] = {0}, branches[RAGDOLL_MOST_JOINTS] = {0};
	float	bone_of[RAGDOLL_MOST_JOINTS] = {0}, longest_below[RAGDOLL_MOST_JOINTS] = {0};
	for (int j = 0; j < n; ++j)
	{
		const int p = rig->rig_parent[j];
		if (!simulated[j] || p < 0) continue;
		float at[3], parent[3];
		Place (s->bind[j], at);
		Place (s->bind[p], parent);
		bone_of[j] = Apart (at, parent);
		if (bone_of[j] > longest_below[p]) longest_below[p] = bone_of[j];
	}
	for (int j = 0; j < n; ++j)
	{
		const int p = rig->rig_parent[j];
		if (!simulated[j] || p < 0 || bone_of[j] < 1e-3f || bone_of[j] < longest_below[p] * RAGDOLL_STUB) continue;
		tells[j] = 1;
		++branches[p];
	}
	/* What a joint's turn is read from: the two joints below it whose bones
	 * are furthest from lying along one line, or the only one. */
	/* The trunk: the joints with a great part of the body hanging from more
	 * than one place below them, and those between them. A hand with its
	 * fingers is not that, and the arm it is on is a limb. */
	uint8_t trunk[RAGDOLL_MOST_JOINTS] = {0};
	float	hanging[RAGDOLL_MOST_JOINTS] = {0}, whole = 0;
	for (int j = n - 1; j >= 0; --j)
	{
		const int p = rig->rig_parent[j];
		if (!simulated[j] || p < 0) continue;
		float at[3], parent[3];
		Place (s->bind[j], at);
		Place (s->bind[p], parent);
		hanging[p] += hanging[j] + Apart (at, parent);
		whole += Apart (at, parent);
	}
	for (int j = n - 1; j >= 0; --j)
	{
		if (!simulated[j]) continue;
		if (branches[j] >= 2 && hanging[j] >= whole * RAGDOLL_TRUNK) trunk[j] = 1;
		if (trunk[j] && rig->rig_parent[j] >= 0) trunk[rig->rig_parent[j]] = 1;
	}
	for (int j = 0; j < n; ++j)
	{
		if (!simulated[j] || !children[j]) continue;
		float at[3], best = -1;
		Place (s->bind[j], at);
		int first = -1;
		for (int a = j + 1; a < n; ++a)
		{
			if (!simulated[a] || rig->rig_parent[a] != j) continue;
			/* The first that says anything, or failing one, the first. */
			if (first < 0 || (tells[a] && !tells[first])) first = a;
			if (!tells[a]) continue;
			float pa[3], da[3];
			Place (s->bind[a], pa);
			for (int k = 0; k < 3; ++k) da[k] = pa[k] - at[k];
			for (int b = a + 1; b < n; ++b)
			{
				if (!simulated[b] || rig->rig_parent[b] != j || !tells[b]) continue;
				float pb[3], db[3], normal[3];
				Place (s->bind[b], pb);
				for (int k = 0; k < 3; ++k) db[k] = pb[k] - at[k];
				Cross (da, db, normal);
				const float spread = Length (normal);
				if (spread > best)
				{
					best = spread;
					rig->aim[j][0] = (int16_t)a;
					rig->aim[j][1] = (int16_t)b;
				}
			}
		}
		if (best < 1e-3f)
		{
			rig->aim[j][0] = (int16_t)first;
			rig->aim[j][1] = -1;
		}
	}
	/* The links. */
	for (int j = 0; j < n; ++j)
	{
		if (!simulated[j]) continue;
		const int p = rig->rig_parent[j];
		float	  at[3];
		Place (s->bind[j], at);
		if (p >= 0)
		{
			float parent[3];
			Place (s->bind[p], parent);
			const float bone = Apart (at, parent);
			if (!AddLink (rig, j, p, bone, bone)) return false;
			const int g = rig->rig_parent[p];
			if (g >= 0)
			{
				float grand[3];
				Place (s->bind[g], grand);
				const float straight = bone + Apart (parent, grand), bound = Apart (at, grand);
				float		shortest = trunk[p] ? bound * RAGDOLL_SPINE : straight * RAGDOLL_FOLD;
				if (shortest > bound * 0.9f) shortest = bound * (trunk[p] ? RAGDOLL_SPINE : 0.9f);
				/* The joint above is stiff, a neck or a collarbone, and this is no knee
				 * or elbow that the bone between them has to swing for: this joint stays
				 * about where it is against the joint two above and against those that
				 * hang from that beside the stiff one, a head between its shoulders. */
				if (s->kinds && s->kinds[p] == RAGDOLL_JOINT_STIFF && s->kinds[j] != RAGDOLL_JOINT_HINGE && tells[j])
				{
					if (!AddLink (rig, j, g, bound * (1 - RAGDOLL_STIFF_GIVE), bound * (1 + RAGDOLL_STIFF_GIVE))) return false;
					for (int beside = g + 1; beside < n; ++beside)
					{
						if (beside == p || !simulated[beside] || rig->rig_parent[beside] != g || !tells[beside]) continue;
						float other[3];
						Place (s->bind[beside], other);
						const float apart = Apart (at, other);
						if (!AddLink (rig, j, beside, apart * (1 - RAGDOLL_STIFF_GIVE), apart * (1 + RAGDOLL_STIFF_GIVE))) return false;
					}
					/* And against what is held the same way by a stiff joint that begins
					 * where its own does: one shoulder against the other, on a chest
					 * whose collarbones both begin at one point. Nothing else says
					 * which way such a chest faces. Collarbones that begin apart are
					 * held by each other already, and one more hold on a shoulder is
					 * one more thing for it to be caught between. */
					for (int other = 0; other < j; ++other)
					{
						const int its = simulated[other] ? rig->rig_parent[other] : -1;
						if (its < 0 || its == p || rig->rig_parent[its] != g || s->kinds[its] != RAGDOLL_JOINT_STIFF || s->kinds[other] == RAGDOLL_JOINT_HINGE || !tells[other])
							continue;
						float there[3], begins[3];
						Place (s->bind[its], begins);
						if (Apart (begins, parent) > 1e-2f) continue;
						Place (s->bind[other], there);
						const float apart = Apart (at, there);
						if (apart > 1e-3f && !AddLink (rig, j, other, apart * (1 - RAGDOLL_STIFF_GIVE), apart * (1 + RAGDOLL_STIFF_GIVE))) return false;
					}
				}
				else if (straight > 1e-3f && !AddLink (rig, j, g, shortest, straight > bound ? straight : bound))
					return false;
			}
		}
		/* Joints that hang from this one keep their places among themselves. */
		for (int a = j + 1; a < n && children[j] >= 2; ++a)
		{
			if (!simulated[a] || rig->rig_parent[a] != j) continue;
			float pa[3];
			Place (s->bind[a], pa);
			for (int b = a + 1; b < n; ++b)
			{
				if (!simulated[b] || rig->rig_parent[b] != j) continue;
				float pb[3];
				Place (s->bind[b], pb);
				if (!AddLink (rig, a, b, Apart (pa, pb), Apart (pa, pb))) return false;
			}
		}
	}
	/* The hinges: a joint of a limb with one bone above it and one below,
	 * and not the limb's first. The first of a limb's is hung from the pelvis
	 * or the chest the limb is on; one below another follows it. */
	float places[RAGDOLL_MOST_JOINTS][3];
	int	  hinge_at[RAGDOLL_MOST_JOINTS];
	for (uint32_t i = 0; i < rig->particle_count; ++i)
		Place (s->bind[rig->joint_of[i]], places[i]);
	for (int j = 0; j < n; ++j)
		hinge_at[j] = rig->hinge_below[j] = -1;
	for (int b = 0; b < n && rig->hinge_count < RAGDOLL_MOST_HINGES; ++b)
	{
		if (!simulated[b] || children[b] != 1 || trunk[b]) continue;
		const int a = rig->rig_parent[b];
		if (a < 0 || children[a] != 1 || rig->rig_parent[a] < 0) continue;
		const uint8_t kind = s->kinds ? s->kinds[b] : RAGDOLL_JOINT_UNKNOWN;
		if (kind == RAGDOLL_JOINT_BALL || kind == RAGDOLL_JOINT_STIFF) continue;
		int c = b + 1;
		while (c < n && (!simulated[c] || rig->rig_parent[c] != b))
			++c;
		if (c >= n) continue;
		const float *above = places[rig->particle_of[a]], *at = places[rig->particle_of[b]], *below = places[rig->particle_of[c]];
		const float	 upper[3] = {at[0] - above[0], at[1] - above[1], at[2] - above[2]}, lower[3] = {below[0] - at[0], below[1] - at[1], below[2] - at[2]};
		const float	 lengths = Length (upper) * Length (lower);
		if (!(lengths > 1e-6f)) continue;
		const float cosine = (upper[0] * lower[0] + upper[1] * lower[1] + upper[2] * lower[2]) / lengths;
		if (kind != RAGDOLL_JOINT_HINGE && (cosine > RAGDOLL_HINGE_LEAST || cosine < RAGDOLL_HINGE_MOST)) continue;
		phys_hinge_t hinge;
		memset (&hinge, 0, sizeof (hinge));
		hinge.above = (uint16_t)rig->particle_of[a];
		hinge.at = (uint16_t)rig->particle_of[b];
		hinge.below = (uint16_t)rig->particle_of[c];
		hinge.follows = (int16_t)hinge_at[a];
		hinge.over = RAGDOLL_HINGE_OVER;
		hinge.twist = RAGDOLL_TWIST_FOLLOW;
		if (hinge.follows < 0)
		{
			int hub = rig->rig_parent[a];
			while (hub >= 0 && children[hub] < 2)
				hub = rig->rig_parent[hub];
			if (hub < 0 || rig->aim[hub][0] < 0 || rig->aim[hub][1] < 0) continue;
			/* A limb on the lowest part of the trunk is a leg; one higher up, an arm. */
			int lower = rig->rig_parent[hub];
			while (lower >= 0 && children[lower] < 2)
				lower = rig->rig_parent[lower];
			hinge.twist = lower < 0 ? RAGDOLL_TWIST_LEG : RAGDOLL_TWIST_ARM;
			hinge.frame[0] = (uint16_t)rig->particle_of[hub];
			hinge.frame[1] = (uint16_t)rig->particle_of[rig->aim[hub][0]];
			hinge.frame[2] = (uint16_t)rig->particle_of[rig->aim[hub][1]];
		}
		float axis[3];
		if (!Phys_MeasureHinge (&hinge, (const float (*)[3])places, rig->particle_count, hinge.follows >= 0 ? rig->hinge_axis[hinge.follows] : NULL, axis)) continue;
		hinge_at[b] = rig->hinge_below[a] = (int16_t)rig->hinge_count;
		memcpy (rig->hinge_axis[rig->hinge_count], axis, sizeof (axis));
		rig->hinges[rig->hinge_count++] = hinge;
	}
	/* Twist: each part of the trunk that branches, against the one below
	 * it. The pair that says how each is turned is the two joints hanging
	 * from it that lie furthest apart across the spine between them: a
	 * pair of shoulders, a pair of hips. */
	for (int h = 0; h < n && rig->twist_count < RAGDOLL_MOST_TWISTS; ++h)
	{
		if (!simulated[h] || rig->loose[h] || !trunk[h] || branches[h] < 2) continue;
		int below_it = rig->rig_parent[h];
		while (below_it >= 0 && branches[below_it] < 2)
			below_it = rig->rig_parent[below_it];
		if (below_it < 0) continue;
		phys_twist_t twist;
		memset (&twist, 0, sizeof (twist));
		twist.low = (uint16_t)rig->particle_of[below_it];
		twist.high = (uint16_t)rig->particle_of[h];
		twist.limit = RAGDOLL_TRUNK_TWIST;
		const float *low = places[twist.low], *high = places[twist.high];
		float		 spine[3] = {high[0] - low[0], high[1] - low[1], high[2] - low[2]};
		const float	 long_spine = Length (spine);
		if (long_spine < 1e-3f) continue;
		for (int k = 0; k < 3; ++k)
			spine[k] /= long_spine;
		bool both = true;
		for (int end = 0; end < 2 && both; ++end)
		{
			const int hub = end ? h : below_it;
			float	  widest = 2.0f; /* a pair nearer than this across the spine says nothing */
			int		  pair[2] = {-1, -1};
			for (int a = hub + 1; a < n; ++a)
			{
				if (!simulated[a] || rig->rig_parent[a] != hub || !tells[a]) continue;
				for (int b = a + 1; b < n; ++b)
				{
					if (!simulated[b] || rig->rig_parent[b] != hub || !tells[b]) continue;
					const float *pa = places[rig->particle_of[a]], *pb = places[rig->particle_of[b]];
					float		 across[3] = {pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
					const float	 along = across[0] * spine[0] + across[1] * spine[1] + across[2] * spine[2];
					for (int k = 0; k < 3; ++k)
						across[k] -= spine[k] * along;
					if (Length (across) > widest)
					{
						widest = Length (across);
						pair[0] = a;
						pair[1] = b;
					}
				}
			}
			/* A hub whose own joints say nothing, all at one point, is read from what its
			 * stiff joints hold to it: a pair of shoulders at the ends of two collarbones. */
			for (int a = hub + 1; a < n && pair[0] < 0 && s->kinds; ++a)
			{
				const int stiff_a = simulated[a] ? rig->rig_parent[a] : -1;
				if (stiff_a < 0 || rig->rig_parent[stiff_a] != hub || s->kinds[stiff_a] != RAGDOLL_JOINT_STIFF || s->kinds[a] == RAGDOLL_JOINT_HINGE || !tells[a]) continue;
				for (int b = a + 1; b < n; ++b)
				{
					const int stiff_b = simulated[b] ? rig->rig_parent[b] : -1;
					if (stiff_b < 0 || stiff_b == stiff_a || rig->rig_parent[stiff_b] != hub || s->kinds[stiff_b] != RAGDOLL_JOINT_STIFF || s->kinds[b] == RAGDOLL_JOINT_HINGE || !tells[b])
						continue;
					const float *pa = places[rig->particle_of[a]], *pb = places[rig->particle_of[b]];
					float		 across[3] = {pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
					const float	 along = across[0] * spine[0] + across[1] * spine[1] + across[2] * spine[2];
					for (int k = 0; k < 3; ++k)
						across[k] -= spine[k] * along;
					if (Length (across) > widest)
					{
						widest = Length (across);
						pair[0] = a;
						pair[1] = b;
					}
				}
			}
			if (pair[0] < 0) both = false;
			else if (end)
			{
				twist.high_pair[0] = (uint16_t)rig->particle_of[pair[0]];
				twist.high_pair[1] = (uint16_t)rig->particle_of[pair[1]];
			}
			else
			{
				twist.low_pair[0] = (uint16_t)rig->particle_of[pair[0]];
				twist.low_pair[1] = (uint16_t)rig->particle_of[pair[1]];
			}
		}
		if (both && Phys_MeasureTwist (&twist, (const float (*)[3])places, rig->particle_count)) rig->twists[rig->twist_count++] = twist;
	}
	for (int j = 0; j < n && rig->bone_count < PHYS_MOST_BONES; ++j)
	{
		if (!simulated[j] || rig->loose[j] || rig->rig_parent[j] < 0) continue;
		rig->bones[rig->bone_count][0] = (uint16_t)rig->particle_of[rig->rig_parent[j]];
		rig->bones[rig->bone_count++][1] = (uint16_t)rig->particle_of[j];
	}
	memcpy (rig->bind, s->bind, sizeof (rig->bind[0]) * (size_t)n);
	memcpy (rig->trunk, trunk, sizeof (trunk));
	memcpy (rig->tells, tells, sizeof (tells));
	/* Room must be left for the rods that tether loose parts. */
	uint32_t loose = 0;
	for (int j = 0; j < n; ++j)
		loose += rig->loose[j];
	if (rig->link_count + loose * RAGDOLL_TETHERS > RAGDOLL_MOST_LINKS) return false;
	return true;
}

bool Ragdoll_Start (ragdoll_t *r, const ragdoll_rig_t *rig, const float (*pose)[12], const float velocity[3], float radius)
{
	if (!r || !rig || !pose || !rig->particle_count || rig->particle_count > RAGDOLL_MOST_JOINTS) return false;
	memset (r, 0, sizeof (*r));
	for (uint32_t i = 0; i < rig->particle_count; ++i)
	{
		phys_particle_t *p = &r->particles[i];
		Place (pose[rig->joint_of[i]], p->position);
		if (!isfinite (p->position[0] + p->position[1] + p->position[2])) return false;
		for (int k = 0; k < 3; ++k) p->velocity[k] = velocity && isfinite (velocity[k]) ? velocity[k] : 0;
		p->inverse_mass = 1;
		p->radius = radius > 0 && isfinite (radius) ? radius : 0;
	}
	memcpy (r->links, rig->links, rig->link_count * sizeof (rig->links[0]));
	uint32_t links = rig->link_count;
	/* A loose part is rodded to what was nearest it in this pose. */
	for (uint32_t i = 0; i < rig->particle_count; ++i)
	{
		if (!rig->loose[rig->joint_of[i]]) continue;
		int taken[RAGDOLL_TETHERS];
		for (int t = 0; t < RAGDOLL_TETHERS; ++t)
		{
			int	  nearest = -1;
			float least = 0;
			for (uint32_t o = 0; o < rig->particle_count; ++o)
			{
				if (rig->loose[rig->joint_of[o]]) continue;
				bool used = false;
				for (int u = 0; u < t; ++u) used |= taken[u] == (int)o;
				const float distance = Apart (r->particles[i].position, r->particles[o].position);
				if (!used && (nearest < 0 || distance < least))
				{
					nearest = (int)o;
					least = distance;
				}
			}
			taken[t] = nearest;
			if (nearest < 0 || links >= RAGDOLL_MOST_LINKS) break;
			r->links[links++] = (phys_link_t){(uint16_t)i, (uint16_t)nearest, least, least};
		}
	}
	Phys_Init (&r->body, r->particles, rig->particle_count, r->links, links);
	memcpy (r->hinges, rig->hinges, rig->hinge_count * sizeof (rig->hinges[0]));
	Phys_SetHinges (&r->body, r->hinges, rig->hinge_count);
	memcpy (r->twists, rig->twists, rig->twist_count * sizeof (rig->twists[0]));
	Phys_SetTwists (&r->body, r->twists, rig->twist_count);
	/* Its bones keep out of each other, by their thickness and a little
	 * less: but not those that the skeleton was made with nearer than that. */
	if (radius > 0 && isfinite (radius) && rig->bone_count)
	{
		const float apart = radius * RAGDOLL_BONES_APART;
		for (uint32_t i = 0; i < rig->bone_count; ++i)
		{
			r->bones[i].a = rig->bones[i][0];
			r->bones[i].b = rig->bones[i][1];
			r->bones[i].lets = 0;
		}
		for (uint32_t i = 0; i < rig->bone_count; ++i)
			for (uint32_t j = i + 1; j < rig->bone_count; ++j)
			{
				float ends[4][3];
				Place (rig->bind[rig->joint_of[rig->bones[i][0]]], ends[0]);
				Place (rig->bind[rig->joint_of[rig->bones[i][1]]], ends[1]);
				Place (rig->bind[rig->joint_of[rig->bones[j][0]]], ends[2]);
				Place (rig->bind[rig->joint_of[rig->bones[j][1]]], ends[3]);
				if (Phys_BonesApart (ends[0], ends[1], ends[2], ends[3]) < apart * 1.15f) r->bones[i].lets |= (uint64_t)1 << j;
			}
		Phys_SetBones (&r->body, r->bones, rig->bone_count, apart);
	}
	return true;
}

void Ragdoll_Shove (ragdoll_t *r, const float velocity[3], float topple)
{
	if (!r || !velocity || !r->body.particle_count || !isfinite (velocity[0] + velocity[1] + velocity[2])) return;
	float low = r->particles[0].position[2], high = low;
	for (uint32_t i = 1; i < r->body.particle_count; ++i)
	{
		if (r->particles[i].position[2] < low) low = r->particles[i].position[2];
		if (r->particles[i].position[2] > high) high = r->particles[i].position[2];
	}
	if (!(topple > 0) || !isfinite (topple)) topple = 0;
	for (uint32_t i = 0; i < r->body.particle_count; ++i)
	{
		const float share = 1 + (high > low ? topple * (r->particles[i].position[2] - low) / (high - low) : 0);
		const float push[3] = {velocity[0] * share, velocity[1] * share, velocity[2] * share};
		Phys_PushParticle (&r->body, i, push);
	}
}

void Ragdoll_Bounds (const ragdoll_t *r, float middle[3], float *radius)
{
	if (middle) middle[0] = middle[1] = middle[2] = 0;
	if (radius) *radius = 0;
	if (!r || !r->body.particle_count || !middle) return;
	for (uint32_t i = 0; i < r->body.particle_count; ++i)
		for (int k = 0; k < 3; ++k) middle[k] += r->particles[i].position[k] / (float)r->body.particle_count;
	for (uint32_t i = 0; radius && i < r->body.particle_count; ++i)
		if (Apart (r->particles[i].position, middle) > *radius) *radius = Apart (r->particles[i].position, middle);
}

static void Identity (float m[9])
{
	memset (m, 0, 9 * sizeof (float));
	m[0] = m[4] = m[8] = 1;
}

static void Rotate (const float m[9], const float v[3], float out[3])
{
	const float x = v[0], y = v[1], z = v[2];
	out[0] = m[0] * x + m[1] * y + m[2] * z;
	out[1] = m[3] * x + m[4] * y + m[5] * z;
	out[2] = m[6] * x + m[7] * y + m[8] * z;
}

static void Multiply (const float a[9], const float b[9], float out[9])
{
	float m[9];
	for (int row = 0; row < 3; ++row)
		for (int column = 0; column < 3; ++column)
			m[row * 3 + column] = a[row * 3] * b[column] + a[row * 3 + 1] * b[3 + column] + a[row * 3 + 2] * b[6 + column];
	memcpy (out, m, sizeof (m));
}

/* The least turn that takes the direction of `from` to that of `to`. */
static void Arc (const float from[3], const float to[3], float out[9])
{
	Identity (out);
	const float lf = Length (from), lt = Length (to);
	if (lf < 1e-6f || lt < 1e-6f) return;
	const float u[3] = {from[0] / lf, from[1] / lf, from[2] / lf}, v[3] = {to[0] / lt, to[1] / lt, to[2] / lt};
	const float c = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
	float		k[3];
	Cross (u, v, k);
	if (c < -0.9999f)
	{
		/* Right round: half a turn about anything across the direction. */
		const float side[3] = {fabsf (u[0]) < 0.9f ? 1.0f : 0.0f, fabsf (u[0]) < 0.9f ? 0.0f : 1.0f, 0};
		float		axis[3];
		Cross (u, side, axis);
		const float la = Length (axis);
		for (int i = 0; i < 3; ++i) axis[i] /= la;
		for (int row = 0; row < 3; ++row)
			for (int column = 0; column < 3; ++column) out[row * 3 + column] = 2 * axis[row] * axis[column] - (row == column ? 1.0f : 0.0f);
		return;
	}
	const float f = 1 / (1 + c);
	out[0] = c + k[0] * k[0] * f;
	out[1] = k[0] * k[1] * f - k[2];
	out[2] = k[0] * k[2] * f + k[1];
	out[3] = k[1] * k[0] * f + k[2];
	out[4] = c + k[1] * k[1] * f;
	out[5] = k[1] * k[2] * f - k[0];
	out[6] = k[2] * k[0] * f - k[1];
	out[7] = k[2] * k[1] * f + k[0];
	out[8] = c + k[2] * k[2] * f;
}

/* Three axes at right angles from two directions: along the first, across
 * both, and the third. False if the two lie along one line. */
static bool Frame (const float u[3], const float v[3], float out[9])
{
	float		e1[3], e2[3], e3[3];
	const float lu = Length (u);
	Cross (u, v, e3);
	const float l3 = Length (e3);
	if (lu < 1e-6f || l3 < 1e-4f * lu * Length (v) || l3 < 1e-9f) return false;
	for (int i = 0; i < 3; ++i)
	{
		e1[i] = u[i] / lu;
		e3[i] /= l3;
	}
	Cross (e3, e1, e2);
	/* columns */
	for (int row = 0; row < 3; ++row)
	{
		out[row * 3] = e1[row];
		out[row * 3 + 1] = e2[row];
		out[row * 3 + 2] = e3[row];
	}
	return true;
}

void Ragdoll_Pose (const ragdoll_t *r, const ragdoll_rig_t *rig, float (*pose)[12])
{
	if (!r || !rig || !pose || !rig->joint_count || rig->joint_count > RAGDOLL_MOST_JOINTS) return;
	const int n = (int)rig->joint_count;
	float	  turn[RAGDOLL_MOST_JOINTS][9], at[RAGDOLL_MOST_JOINTS][3], bound[RAGDOLL_MOST_JOINTS][3];
	for (int j = 0; j < n; ++j)
		Place (rig->bind[j], bound[j]);
	/* The simulated joints, each after the one it hangs from: the body
	 * first, and then the loose parts, which begin from the way the body's
	 * root is turned, since they go about with it. */
	for (int pass = 0; pass < 2 * n; ++pass)
	{
		const int j = pass % n;
		const int particle = rig->particle_of[j];
		if (particle < 0 || (rig->loose[j] != 0) != (pass >= n)) continue;
		memcpy (at[j], r->particles[particle].position, sizeof (at[j]));
		const int p = rig->rig_parent[j], a = rig->aim[j][0], b = rig->aim[j][1];
		float	  base[9];
		if (p >= 0) memcpy (base, turn[p], sizeof (base));
		else if (rig->loose[j] && rig->root >= 0)
			memcpy (base, turn[rig->root], sizeof (base));
		else
			Identity (base);
		memcpy (turn[j], base, sizeof (base));
		if (a < 0) continue; /* an end: it lies as the bone it is on lies */
		float was_a[3], is_a[3];
		for (int k = 0; k < 3; ++k)
		{
			was_a[k] = bound[a][k] - bound[j][k];
			is_a[k] = r->particles[rig->particle_of[a]].position[k] - at[j][k];
		}
		const int hinge = rig->hinge_below[j];
		float	  axis[3], hung[9], hangs[9];
		if (hinge >= 0 && Phys_HingeAxis (&r->body, (uint32_t)hinge, axis) && Frame (was_a, rig->hinge_axis[hinge], hung) && Frame (is_a, axis, hangs))
		{
			/* The bone and the axis of the hinge at its end fix it altogether:
			 * the joint is drawn bending the way it does bend. */
			float back[9];
			for (int row = 0; row < 3; ++row)
				for (int column = 0; column < 3; ++column) back[row * 3 + column] = hung[column * 3 + row];
			Multiply (hangs, back, turn[j]);
			continue;
		}
		if (b >= 0)
		{
			/* Two bones fix it altogether. */
			float was_b[3], is_b[3], before[9], now[9];
			for (int k = 0; k < 3; ++k)
			{
				was_b[k] = bound[b][k] - bound[j][k];
				is_b[k] = r->particles[rig->particle_of[b]].position[k] - at[j][k];
			}
			if (Frame (was_a, was_b, before) && Frame (is_a, is_b, now))
			{
				/* now * transpose (before) */
				float back[9];
				for (int row = 0; row < 3; ++row)
					for (int column = 0; column < 3; ++column) back[row * 3 + column] = before[column * 3 + row];
				Multiply (now, back, turn[j]);
				continue;
			}
		}
		/* One bone: as the joint above is turned, and then the least more
		 * that lays the bone where it lies. */
		float carried[3], arc[9];
		Rotate (base, was_a, carried);
		Arc (carried, is_a, arc);
		Multiply (arc, base, turn[j]);
	}
	/* The carried joints, and every joint's transform. */
	for (int j = 0; j < n; ++j)
	{
		if (rig->particle_of[j] < 0)
		{
			const int carrier = rig->rig_parent[j];
			if (carrier < 0 || rig->particle_of[carrier] < 0)
			{
				Identity (turn[j]);
				memcpy (at[j], bound[j], sizeof (at[j]));
			}
			else
			{
				float offset[3] = {bound[j][0] - bound[carrier][0], bound[j][1] - bound[carrier][1], bound[j][2] - bound[carrier][2]}, moved[3];
				memcpy (turn[j], turn[carrier], sizeof (turn[j]));
				Rotate (turn[carrier], offset, moved);
				for (int k = 0; k < 3; ++k) at[j][k] = at[carrier][k] + moved[k];
			}
		}
		const float *m = rig->bind[j];
		const float	 was[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
		float		 is[9];
		Multiply (turn[j], was, is);
		for (int row = 0; row < 3; ++row)
		{
			pose[j][row * 4] = is[row * 3];
			pose[j][row * 4 + 1] = is[row * 3 + 1];
			pose[j][row * 4 + 2] = is[row * 3 + 2];
			pose[j][row * 4 + 3] = at[j][row];
		}
	}
}
