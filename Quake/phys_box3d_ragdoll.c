/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Ragdolls of rigid bodies by Box3D. See phys_box3d_ragdoll.h. */
#include "phys_box3d_ragdoll.h"
#include "phys_box3d_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MOST RAGDOLL_MOST_JOINTS
#define TO_M (1.0f / PHYSB3_UNITS_PER_METRE)
#define TO_U PHYSB3_UNITS_PER_METRE
#define DEG	 (3.14159265358979f / 180.0f)

/* Along the trunk a part is this much thicker than a limb. */
#define TRUNK_THICKER 1.25f
/* A joint with nothing below it, a hand, is a part of its own if its bone is
 * at least this many limb thicknesses long and is no stub. */
#define LEAF_LEAST 0.75f
/* How far a hinge goes past straight, and how far from straight it folds. */
#define HINGE_OVER 3.0f
#define HINGE_FOLD 145.0f
/* What every joint's friction is made from, for a man of 70 kilograms, 1.8
 * metres tall, under the Earth's gravity, in newton metres: more for one
 * heavier, taller, or under more. */
#define FRICTION 6.0f
/* A hinge's share of it. */
#define HINGE_FRICTION 0.3f
/* How its parts slide and roll on what they lie on, as cloth on stone; and
 * how much of a part's spin it loses each second. */
#define SKIN_FRICTION 0.6f
#define ROLLING		  0.1f
#define TURN_DAMPING  0.3f
/* A joint further past its limit than this has no friction until it is back:
 * Box3D brings a joint back to its limit softly, and friction would hold it
 * where it is, past it, for good. In degrees. */
#define LET_GO 1.0f

/* How a joint that turns any way may turn: within a cone about how its bone
 * lies in the bind pose, and about that bone so far either way, in degrees;
 * and its share of the friction. */
typedef struct
{
	float cone, twist, friction;
} limits_t;
static const limits_t TRUNK = {25, 18, 1.0f};	  /* a spine: a little at each joint */
static const limits_t NECK = {30, 30, 0.4f};	  /* a stiff joint with a head on it */
static const limits_t COLLAR = {12, 10, 0.5f};	  /* a stiff joint with an arm on it */
static const limits_t HIP = {70, 15, 0.5f};		  /* a limb on the lowest part of the trunk */
static const limits_t SHOULDER = {90, 60, 0.4f}; /* one higher up, or on a collarbone */
static const limits_t END = {40, 25, 0.1f};		  /* a hand, a foot: nothing below it */
static const limits_t HEAD = {20, 20, 0.2f};	  /* nothing below it, on a stiff joint: a head on a neck */
static const limits_t OTHER = {35, 20, 0.3f};	  /* a tail, a tentacle, a finger, a jaw */

struct physb3_ragdoll_s
{
	int			joint_count, body_count;
	b3BodyId	bodies[MOST];
	int16_t		joint_of[MOST]; /* a body's joint */
	int16_t		carrier[MOST];	/* a joint's body */
	b3Transform carried[MOST];	/* a joint in its body's frame, in metres */
	/* Each body's joint to the body above it, none for the root's. */
	b3JointId joints[MOST];
	int16_t	  above[MOST]; /* the body that joint holds it to */
	uint8_t	  hinge[MOST];
	float	  friction[MOST]; /* the most torque that joint's friction has, N m */
	uint8_t	  let_go[MOST];	  /* nonzero while it has none: PhysB3_RagdollSettle */
	int		  root, apart;
};

static b3Vec3 PlaceOf (const float m[12])
{
	return (b3Vec3){m[3], m[7], m[11]};
}

static b3Vec3 Metres (b3Vec3 v)
{
	return (b3Vec3){v.x * TO_M, v.y * TO_M, v.z * TO_M};
}

/* A joint's transform, in metres, from three rows of four in units. */
static b3Transform TransformOf (const float m[12])
{
	const b3Matrix3 r = {{m[0], m[4], m[8]}, {m[1], m[5], m[9]}, {m[2], m[6], m[10]}};
	return (b3Transform){Metres (PlaceOf (m)), b3NormalizeQuat (b3MakeQuatFromMatrix (&r))};
}

static void RowsOf (b3Transform t, float m[12])
{
	const b3Matrix3 r = b3MakeMatrixFromQuat (t.q);
	m[0] = r.cx.x, m[1] = r.cy.x, m[2] = r.cz.x, m[3] = t.p.x * TO_U;
	m[4] = r.cx.y, m[5] = r.cy.y, m[6] = r.cz.y, m[7] = t.p.y * TO_U;
	m[8] = r.cx.z, m[9] = r.cy.z, m[10] = r.cz.z, m[11] = t.p.z * TO_U;
}

/* A turn whose z axis is `z`. */
static b3Quat Along (b3Vec3 z)
{
	const b3Vec3 any = fabsf (z.z) < 0.9f ? (b3Vec3){0, 0, 1} : (b3Vec3){1, 0, 0};
	const b3Vec3 x = b3Normalize (b3Cross (any, z)), y = b3Cross (z, x);
	const b3Matrix3 m = {x, y, z};
	return b3NormalizeQuat (b3MakeQuatFromMatrix (&m));
}

/* How near two segments come. */
static float SegmentsApart (b3Vec3 p1, b3Vec3 q1, b3Vec3 p2, b3Vec3 q2)
{
	const b3Vec3 d1 = b3Sub (q1, p1), d2 = b3Sub (q2, p2), r = b3Sub (p1, p2);
	const float	 a = b3Dot (d1, d1), e = b3Dot (d2, d2), f = b3Dot (d2, r);
	float		 s = 0, t = 0;
	if (a < 1e-9f && e < 1e-9f) return b3Length (r);
	if (a < 1e-9f) t = fminf (1, fmaxf (0, f / e));
	else
	{
		const float c = b3Dot (d1, r);
		if (e < 1e-9f) s = fminf (1, fmaxf (0, -c / a));
		else
		{
			const float b = b3Dot (d1, d2), denom = a * e - b * b;
			s = denom > 1e-9f ? fminf (1, fmaxf (0, (b * f - c * e) / denom)) : 0;
			t = (b * s + f) / e;
			if (t < 0)
			{
				t = 0;
				s = fminf (1, fmaxf (0, -c / a));
			}
			else if (t > 1)
			{
				t = 1;
				s = fminf (1, fmaxf (0, (b - c) / a));
			}
		}
	}
	return b3Length (b3Sub (b3MulAdd (p1, s, d1), b3MulAdd (p2, t, d2)));
}

typedef struct
{
	b3Vec3 from, to; /* in the bind pose, in units; a loose piece's in the pose it begins in */
	float  radius;
	int	   body;
	bool   loose;
} piece_t;

/* A place in units, on a part as the bind pose has it, as that part begins. */
static b3Vec3 Begun (b3Vec3 at, b3Transform start, b3Transform bind)
{
	return b3MulSV (TO_U, b3TransformPoint (start, b3InvTransformPoint (bind, Metres (at))));
}

physb3_ragdoll_t *PhysB3_AddRagdoll (physb3_t *w, const ragdoll_rig_t *rig, const uint8_t *kinds, const float (*pose)[12], const float velocity[3],
	float radius, float weight)
{
	if (!w || !rig || !pose || !rig->particle_count || rig->root < 0) return NULL;
	const int n = (int)rig->joint_count;
	if (n < 1 || n > MOST) return NULL;
	for (int j = 0; j < n; ++j)
		for (int k = 0; k < 12; ++k)
			if (!isfinite (pose[j][k])) return NULL;
	if (!(radius > 0) || !isfinite (radius)) radius = 2;
	const b3WorldId world = PhysB3_WorldId (w);
	physb3_ragdoll_t *r = calloc (1, sizeof (*r));
	if (!r) return NULL;
	r->joint_count = n;
#define PART(j) (rig->particle_of[j] >= 0 && !rig->loose[j])
	/* What hangs from each joint. */
	int	  kids[MOST] = {0};
	float bone[MOST] = {0};
	for (int j = 0; j < n; ++j)
	{
		const int p = rig->rig_parent[j];
		if (!PART (j) || p < 0) continue;
		bone[j] = b3Length (b3Sub (PlaceOf (rig->bind[j]), PlaceOf (rig->bind[p])));
		++kids[p];
	}
	/* Which joints are parts of their own. */
	int16_t body_of[MOST];
	for (int j = 0; j < n; ++j)
	{
		body_of[j] = -1;
		if (!PART (j)) continue;
		const bool own = j == rig->root || kids[j] > 0 || (rig->tells[j] && bone[j] >= LEAF_LEAST * radius);
		if (!own) continue;
		body_of[j] = (int16_t)r->body_count;
		r->joint_of[r->body_count++] = (int16_t)j;
	}
	r->root = body_of[rig->root];
	if (r->root < 0)
	{
		free (r);
		return NULL;
	}
	/* What carries each joint that is no part of its own: the part above it;
	 * for a loose part of the skeleton, the part nearest it; for a joint
	 * nothing is simulated at, what carries the joint it is said to go with. */
	for (int j = 0; j < n; ++j)
	{
		r->carrier[j] = -1;
		if (!PART (j)) continue;
		r->carrier[j] = body_of[j] >= 0 ? body_of[j] : r->carrier[rig->rig_parent[j]];
	}
	for (int j = 0; j < n; ++j)
	{
		if (rig->particle_of[j] < 0 || !rig->loose[j]) continue;
		float least = 1e30f;
		for (int b = 0; b < r->body_count; ++b)
		{
			const float apart = b3Length (b3Sub (PlaceOf (pose[j]), PlaceOf (pose[r->joint_of[b]])));
			if (apart < least)
			{
				least = apart;
				r->carrier[j] = (int16_t)b;
			}
		}
	}
	for (int j = 0; j < n; ++j)
		if (r->carrier[j] < 0)
		{
			const int p = rig->rig_parent[j] >= 0 ? rig->rig_parent[j] : rig->root;
			r->carrier[j] = r->carrier[p] >= 0 ? r->carrier[p] : (int16_t)r->root;
		}
	/* The bodies, each where its joint is in the pose, of the bones that hang
	 * from the joints it carries. */
	static piece_t	   pieces[MOST * 3];
	int				   piece_count = 0;
	static b3Transform start_of[MOST], bind_of[MOST]; /* each part's frame as it begins and in the bind pose */
	b3BodyDef	   body_def = b3DefaultBodyDef ();
	body_def.type = b3_dynamicBody;
	body_def.angularDamping = TURN_DAMPING;
	if (velocity && isfinite (velocity[0] + velocity[1] + velocity[2]))
		body_def.linearVelocity = (b3Vec3){velocity[0] * TO_M, velocity[1] * TO_M, velocity[2] * TO_M};
	b3ShapeDef shape_def = b3DefaultShapeDef ();
	shape_def.density = 1000;
	shape_def.baseMaterial.friction = SKIN_FRICTION;
	shape_def.baseMaterial.rollingResistance = ROLLING;
	shape_def.filter.categoryBits = PHYSB3_LIMBS;
	shape_def.filter.maskBits = ~PHYSB3_BOXES;
	float mass = 0;
	for (int b = 0; b < r->body_count; ++b)
	{
		const int		  j = r->joint_of[b];
		const b3Transform start = TransformOf (pose[j]), bind = TransformOf (rig->bind[j]);
		start_of[b] = start;
		bind_of[b] = bind;
		body_def.position = start.p;
		body_def.rotation = start.q;
		r->bodies[b] = b3CreateBody (world, &body_def);
		int made = 0;
		for (int k = 0; k < n; ++k)
		{
			if (!PART (k) || r->carrier[k] != b) continue;
			for (int c = 0; c < n; ++c)
			{
				if (!PART (c) || rig->rig_parent[c] != k) continue;
				const float	 thick = (rig->trunk[k] && rig->trunk[c] ? TRUNK_THICKER : 1) * radius;
				const b3Vec3 from = PlaceOf (rig->bind[k]), to = PlaceOf (rig->bind[c]);
				const b3Vec3 a = b3InvTransformPoint (bind, Metres (from)), z = b3InvTransformPoint (bind, Metres (to));
				if (b3Length (b3Sub (z, a)) < 0.01f * TO_M)
				{
					const b3Sphere ball = {a, thick * TO_M};
					b3CreateSphereShape (r->bodies[b], &shape_def, &ball);
				}
				else
				{
					const b3Capsule capsule = {a, z, thick * TO_M};
					b3CreateCapsuleShape (r->bodies[b], &shape_def, &capsule);
				}
				if (piece_count < MOST * 3) pieces[piece_count++] = (piece_t){from, to, thick, b, false};
				++made;
			}
		}
		if (!made)
		{
			const b3Sphere ball = {{0, 0, 0}, radius * TO_M};
			b3CreateSphereShape (r->bodies[b], &shape_def, &ball);
			const b3Vec3 at = PlaceOf (rig->bind[j]);
			if (piece_count < MOST * 3) pieces[piece_count++] = (piece_t){at, at, radius, b, false};
		}
		/* A loose part of the skeleton, a gun a hand held, is a ball where it
		 * is, held where it is: it was a particle of the engine's own body. */
		for (int k = 0; k < n; ++k)
		{
			if (rig->particle_of[k] < 0 || !rig->loose[k] || r->carrier[k] != b) continue;
			const b3Vec3   at = PlaceOf (pose[k]);
			const b3Sphere ball = {b3InvTransformPoint (start, Metres (at)), radius * TO_M};
			b3CreateSphereShape (r->bodies[b], &shape_def, &ball);
			if (piece_count < MOST * 3) pieces[piece_count++] = (piece_t){at, at, radius, b, true};
		}
		mass += b3Body_GetMass (r->bodies[b]);
	}
	/* As heavy as it is said to be, its weight shared as the shapes have it.
	 * Capsules that meet at a joint are counted twice there. */
	if (weight > 0 && isfinite (weight) && mass > 0)
	{
		for (int b = 0; b < r->body_count; ++b)
		{
			b3ShapeId shapes[MOST];
			const int count = b3Body_GetShapes (r->bodies[b], shapes, MOST);
			for (int s = 0; s < count; ++s)
				b3Shape_SetDensity (shapes[s], 1000 * weight / mass, false);
			b3Body_ApplyMassFromShapes (r->bodies[b]);
		}
		mass = weight;
	}
	/* Joints. */
	const float gravity = b3Length (b3World_GetGravity (world));
	const float friction = FRICTION * (mass / 70) * (2 * rig->reach * TO_M / 1.8f) * (gravity / 9.8f);
	/* The lowest part of the trunk that branches: a limb from it is a leg. */
	int hips = rig->root;
	while (hips >= 0)
	{
		int next = -1, count = 0;
		for (int c = 0; c < n; ++c)
			if (PART (c) && rig->rig_parent[c] == hips && rig->tells[c])
			{
				++count;
				if (rig->trunk[c]) next = c;
			}
		if (count >= 2 || next < 0) break;
		hips = next;
	}
	for (int b = 0; b < r->body_count; ++b)
	{
		r->joints[b] = b3_nullJointId;
		r->above[b] = -1;
		const int j = r->joint_of[b];
		if (b == r->root) continue;
		const int above = r->carrier[rig->rig_parent[j]];
		if (above < 0 || above == b) continue;
		r->above[b] = (int16_t)above;
		const int		  aj = r->joint_of[above];
		const b3Transform bind = TransformOf (rig->bind[j]), bind_above = TransformOf (rig->bind[aj]);
		const b3Vec3	  at = PlaceOf (rig->bind[j]);
		int				  h = -1;
		for (uint32_t i = 0; i < rig->hinge_count && h < 0; ++i)
			if (rig->joint_of[rig->hinges[i].at] == j) h = (int)i;
		if (h >= 0)
		{
			/* A hinge: its axis is the one about which the bone below turns
			 * from the bone above toward where it lies, so that it folds the
			 * more the greater its angle. */
			const b3Vec3 upper = b3Sub (at, PlaceOf (rig->bind[rig->joint_of[rig->hinges[h].above]]));
			const b3Vec3 lower = b3Sub (PlaceOf (rig->bind[rig->joint_of[rig->hinges[h].below]]), at);
			const b3Vec3 bent = b3Cross (upper, lower);
			b3Vec3		 axis = b3Normalize ((b3Vec3){rig->hinge_axis[h][0], rig->hinge_axis[h][1], rig->hinge_axis[h][2]});
			if (b3Length (bent) > 1e-4f * b3Length (upper) * b3Length (lower) && b3Dot (axis, bent) < 0) axis = b3Neg (axis);
			const float		  fold = atan2f (b3Length (bent), b3Dot (upper, lower));
			const b3Transform frame = {Metres (at), Along (axis)};
			b3RevoluteJointDef def = b3DefaultRevoluteJointDef ();
			def.base.bodyIdA = r->bodies[above];
			def.base.bodyIdB = r->bodies[b];
			def.base.localFrameA = b3InvMulTransforms (bind_above, frame);
			def.base.localFrameB = b3InvMulTransforms (bind, frame);
			def.enableLimit = true;
			def.lowerAngle = fmaxf (-0.99f * B3_PI, -(fold + HINGE_OVER * DEG));
			def.upperAngle = fminf (0.99f * B3_PI, fmaxf (def.lowerAngle + 0.1f, HINGE_FOLD * DEG - fold));
			def.enableMotor = true;
			def.maxMotorTorque = friction * HINGE_FRICTION;
			r->friction[b] = def.maxMotorTorque;
			r->joints[b] = b3CreateRevoluteJoint (world, &def);
			r->hinge[b] = 1;
			continue;
		}
		/* Any other joint turns within a cone about its bone. */
		b3Vec3 bone_way = {0, 0, 0};
		for (int c = 0; c < n; ++c)
			if (PART (c) && rig->rig_parent[c] == j)
			{
				const b3Vec3 way = b3Sub (PlaceOf (rig->bind[c]), at);
				if (b3Length (way) > 1e-3f) bone_way = b3Add (bone_way, b3Normalize (way));
			}
		if (b3Length (bone_way) < 1e-3f) bone_way = b3Sub (at, PlaceOf (rig->bind[rig->rig_parent[j]]));
		if (b3Length (bone_way) < 1e-3f) bone_way = (b3Vec3){0, 0, 1};
		const uint8_t kind = kinds ? kinds[j] : RAGDOLL_JOINT_UNKNOWN;
		const bool	  on_stiff = kinds && kinds[aj] == RAGDOLL_JOINT_STIFF;
		/* How many parts of their own hang from it: an arm is two or more, a head one. */
		int hanging = 0;
		for (int c = 0; c < n; ++c)
			if (body_of[c] >= 0 && c != j)
				for (int p = rig->rig_parent[c]; p >= 0; p = rig->rig_parent[p])
					if (p == j)
					{
						++hanging;
						break;
					}
		limits_t limits = OTHER;
		if (rig->trunk[j] && rig->trunk[aj]) limits = TRUNK;
		else if (kind == RAGDOLL_JOINT_STIFF) limits = hanging >= 2 ? COLLAR : NECK;
		else if (!kids[j]) limits = on_stiff ? HEAD : END;
		else if (rig->trunk[aj] || on_stiff) limits = aj == hips && !on_stiff ? HIP : SHOULDER;
		const b3Transform	frame = {Metres (at), Along (b3Normalize (bone_way))};
		b3SphericalJointDef def = b3DefaultSphericalJointDef ();
		def.base.bodyIdA = r->bodies[above];
		def.base.bodyIdB = r->bodies[b];
		def.base.localFrameA = b3InvMulTransforms (bind_above, frame);
		def.base.localFrameB = b3InvMulTransforms (bind, frame);
		def.enableConeLimit = true;
		def.coneAngle = limits.cone * DEG;
		def.enableTwistLimit = true;
		def.lowerTwistAngle = -limits.twist * DEG;
		def.upperTwistAngle = limits.twist * DEG;
		def.enableMotor = true;
		def.maxMotorTorque = friction * limits.friction;
		r->friction[b] = def.maxMotorTorque;
		r->joints[b] = b3CreateSphericalJoint (world, &def);
	}
	/* Parts that lie against each other in the bind pose, and are not joined,
	 * do not collide: they would be in each other from the start. */
	for (int a = 0; a < r->body_count; ++a)
		for (int b = a + 1; b < r->body_count; ++b)
		{
			if (r->above[a] == b || r->above[b] == a) continue;
			bool near = false;
			for (int i = 0; i < piece_count && !near; ++i)
				for (int k = 0; k < piece_count && !near; ++k)
				{
					if (pieces[i].body != a || pieces[k].body != b) continue;
					/* A loose piece is where it begins, and so what it may lie in. */
					piece_t one = pieces[i], other = pieces[k];
					if (one.loose != other.loose)
					{
						piece_t *bound = one.loose ? &other : &one;
						bound->from = Begun (bound->from, start_of[bound->body], bind_of[bound->body]);
						bound->to = Begun (bound->to, start_of[bound->body], bind_of[bound->body]);
					}
					near = SegmentsApart (one.from, one.to, other.from, other.to) < one.radius + other.radius;
				}
			if (!near) continue;
			b3FilterJointDef def = b3DefaultFilterJointDef ();
			def.base.bodyIdA = r->bodies[a];
			def.base.bodyIdB = r->bodies[b];
			b3CreateFilterJoint (world, &def);
			++r->apart;
		}
	/* Each joint in its part's frame, as they lie in this pose. */
	for (int j = 0; j < n; ++j)
		r->carried[j] = b3InvMulTransforms (TransformOf (pose[r->joint_of[r->carrier[j]]]), TransformOf (pose[j]));
#undef PART
	return r;
}

float PhysB3_RagdollWeight (float reach)
{
	const float size = reach > 0 && isfinite (reach) ? reach / 27 : 1;
	return 70 * size * size * size;
}

void PhysB3_RemoveRagdoll (physb3_t *w, physb3_ragdoll_t *r)
{
	if (!r) return;
	if (w)
		for (int b = 0; b < r->body_count; ++b)
			if (b3Body_IsValid (r->bodies[b])) b3DestroyBody (r->bodies[b]);
	free (r);
}

void PhysB3_ShoveRagdoll (physb3_t *w, physb3_ragdoll_t *r, const float velocity[3], float topple)
{
	if (!w || !r || !velocity || !isfinite (velocity[0] + velocity[1] + velocity[2])) return;
	float low = 1e30f, high = -1e30f;
	for (int b = 0; b < r->body_count; ++b)
	{
		const float z = b3Body_GetPosition (r->bodies[b]).z;
		low = fminf (low, z);
		high = fmaxf (high, z);
	}
	const b3Vec3 v = {velocity[0] * TO_M, velocity[1] * TO_M, velocity[2] * TO_M};
	for (int b = 0; b < r->body_count; ++b)
	{
		const float up = high > low ? (b3Body_GetPosition (r->bodies[b]).z - low) / (high - low) : 0;
		b3Body_SetLinearVelocity (r->bodies[b], b3MulAdd (b3Body_GetLinearVelocity (r->bodies[b]), 1 + topple * up, v));
		b3Body_SetAwake (r->bodies[b], true);
	}
}

void PhysB3_RagdollPose (const physb3_t *w, const physb3_ragdoll_t *r, float (*pose)[12])
{
	if (!w || !r) return;
	for (int j = 0; j < r->joint_count; ++j)
		RowsOf (b3MulTransforms (b3Body_GetTransform (r->bodies[r->carrier[j]]), r->carried[j]), pose[j]);
}

/* The box a part's shapes are in as they are, not as Box3D pads them for
 * what they may meet next. */
static b3AABB PartBox (b3BodyId body)
{
	const b3Transform at = b3Body_GetTransform (body);
	b3ShapeId		  shapes[MOST];
	const int		  count = b3Body_GetShapes (body, shapes, MOST);
	b3AABB			  box = {at.p, at.p};
	for (int s = 0; s < count; ++s)
	{
		b3AABB one;
		if (b3Shape_GetType (shapes[s]) == b3_capsuleShape)
		{
			const b3Capsule capsule = b3Shape_GetCapsule (shapes[s]);
			one = b3ComputeCapsuleAABB (&capsule, at);
		}
		else if (b3Shape_GetType (shapes[s]) == b3_sphereShape)
		{
			const b3Sphere ball = b3Shape_GetSphere (shapes[s]);
			one = b3ComputeSphereAABB (&ball, at);
		}
		else
			one = b3Shape_GetAABB (shapes[s]);
		box = s ? b3AABB_Union (box, one) : one;
	}
	return box;
}

void PhysB3_RagdollBounds (const physb3_t *w, const physb3_ragdoll_t *r, float root[3], float mins[3], float maxs[3])
{
	if (!w || !r) return;
	const b3Vec3 at = b3Body_GetPosition (r->bodies[r->root]);
	root[0] = at.x * TO_U, root[1] = at.y * TO_U, root[2] = at.z * TO_U;
	b3AABB box = PartBox (r->bodies[0]);
	for (int b = 1; b < r->body_count; ++b)
		box = b3AABB_Union (box, PartBox (r->bodies[b]));
	mins[0] = box.lowerBound.x * TO_U, mins[1] = box.lowerBound.y * TO_U, mins[2] = box.lowerBound.z * TO_U;
	maxs[0] = box.upperBound.x * TO_U, maxs[1] = box.upperBound.y * TO_U, maxs[2] = box.upperBound.z * TO_U;
}

bool PhysB3_RagdollAwake (const physb3_t *w, const physb3_ragdoll_t *r)
{
	if (!w || !r) return false;
	for (int b = 0; b < r->body_count; ++b)
		if (b3Body_IsAwake (r->bodies[b])) return true;
	return false;
}

void PhysB3_WakeRagdoll (physb3_t *w, physb3_ragdoll_t *r)
{
	if (!w || !r) return;
	for (int b = 0; b < r->body_count; ++b)
		b3Body_SetAwake (r->bodies[b], true);
}

float PhysB3_RagdollFastest (const physb3_t *w, const physb3_ragdoll_t *r)
{
	float fastest = 0;
	if (w && r)
		for (int b = 0; b < r->body_count; ++b)
			fastest = fmaxf (fastest, b3Length (b3Body_GetLinearVelocity (r->bodies[b])) * TO_U);
	return fastest;
}

/* How far a body's joint is past its limits, in radians; 0 or less within them. */
static float PastLimit (const physb3_ragdoll_t *r, int b)
{
	const b3JointId joint = r->joints[b];
	if (r->hinge[b])
	{
		const float angle = b3RevoluteJoint_GetAngle (joint);
		return fmaxf (b3RevoluteJoint_GetLowerLimit (joint) - angle, angle - b3RevoluteJoint_GetUpperLimit (joint));
	}
	const float twist = b3SphericalJoint_GetTwistAngle (joint);
	return fmaxf (b3SphericalJoint_GetConeAngle (joint) - b3SphericalJoint_GetConeLimit (joint),
		fmaxf (b3SphericalJoint_GetLowerTwistLimit (joint) - twist, twist - b3SphericalJoint_GetUpperTwistLimit (joint)));
}

void PhysB3_RagdollSettle (physb3_t *w, physb3_ragdoll_t *r)
{
	if (!w || !r) return;
	for (int b = 0; b < r->body_count; ++b)
	{
		if (B3_IS_NULL (r->joints[b]) || !b3Body_IsAwake (r->bodies[b])) continue;
		const uint8_t let_go = PastLimit (r, b) > LET_GO * DEG;
		if (let_go == r->let_go[b]) continue;
		r->let_go[b] = let_go;
		const float torque = let_go ? 0 : r->friction[b];
		if (r->hinge[b]) b3RevoluteJoint_SetMaxMotorTorque (r->joints[b], torque);
		else
			b3SphericalJoint_SetMaxMotorTorque (r->joints[b], torque);
	}
}

void PhysB3_RagdollStats (const physb3_t *w, const physb3_ragdoll_t *r, physb3_ragdoll_stats_t *s)
{
	memset (s, 0, sizeof (*s));
	s->worst_joint = -1;
	if (!w || !r) return;
	s->bodies = r->body_count;
	s->apart = r->apart;
	for (int b = 0; b < r->body_count; ++b)
	{
		s->mass += b3Body_GetMass (r->bodies[b]);
		if (B3_IS_NULL (r->joints[b])) continue;
		const b3JointId joint = r->joints[b];
		s->worst_gap = fmaxf (s->worst_gap, b3Joint_GetLinearSeparation (joint) * TO_U);
		if (r->hinge[b]) ++s->hinges;
		else
			++s->balls;
		const float past = PastLimit (r, b);
		if (past / DEG > s->worst_limit)
		{
			s->worst_limit = past / DEG;
			s->worst_joint = r->joint_of[b];
		}
	}
}
