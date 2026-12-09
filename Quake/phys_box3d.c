/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Rigid bodies by Box3D, in Quake's units and angles. See phys_box3d.h. */
#include "phys_box3d_internal.h"
#include "phys_box3d_torque.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TO_M   (1.0f / PHYSB3_UNITS_PER_METRE)
#define TO_U   PHYSB3_UNITS_PER_METRE
#define DEG	   (3.14159265358979f / 180.0f)
/* The most corners asked of a piece at once. */
#define CORNERS 512
/* How far a point that is stopped is kept off what stopped it, in units, as
 * Quake keeps a point off the hull. A box is kept off by Box3D's own slop. */
#define POINT_SKIN 0.03125f

/* What a shape of a piece with holes knows: whom to ask, and about which piece. */
typedef struct
{
	const physb3_holes_t *holes;
	uint32_t			  piece;
} physb3_hole_t;

/* A model's holes, for as long as its body is there. */
typedef struct
{
	physb3_holes_t holes;
	physb3_hole_t *of; /* by piece */
} physb3_holed_t;

typedef struct
{
	b3BodyId		id;
	physb3_kind_t	kind;
	bool			used;
	float			went_up; /* a mover's: how fast it went up in the step before, in metres a second */
	physb3_holed_t *holed;	 /* a model's with holes */
	b3BodyId		anchor;	 /* a hinged body's: the still body its hinge holds it to */
	bool			anchored;
} physb3_slot_t;

struct physb3_s
{
	b3WorldId	   world;
	physb3_slot_t *slots;
	int32_t		   count, room;
};

static b3Vec3 ToMetres (const float v[3])
{
	return (b3Vec3){v[0] * TO_M, v[1] * TO_M, v[2] * TO_M};
}

static void ToUnits (b3Vec3 v, float out[3])
{
	out[0] = v.x * TO_U;
	out[1] = v.y * TO_U;
	out[2] = v.z * TO_U;
}

/* A turn about one axis. Box3D's own is made with a sine of its own, the
 * same on every machine and a third of a degree out at worst. */
static b3Quat AboutAxis (int axis, float degrees)
{
	b3Quat q = {{0, 0, 0}, cosf (degrees * DEG * 0.5f)};
	(&q.v.x)[axis] = sinf (degrees * DEG * 0.5f);
	return q;
}

void PhysB3_AnglesToQuat (const float angles[3], float quat[4])
{
	const b3Quat yaw = AboutAxis (2, angles[1]), pitch = AboutAxis (1, angles[0]), roll = AboutAxis (0, angles[2]);
	const b3Quat q = b3NormalizeQuat (b3MulQuat (yaw, b3MulQuat (pitch, roll)));
	quat[0] = q.v.x;
	quat[1] = q.v.y;
	quat[2] = q.v.z;
	quat[3] = q.s;
}

void PhysB3_QuatToAngles (const float quat[4], float angles[3])
{
	const b3Matrix3 m = b3MakeMatrixFromQuat (b3NormalizeQuat ((b3Quat){{quat[0], quat[1], quat[2]}, quat[3]}));
	/* m = Rz(yaw) Ry(pitch) Rx(roll): its first column is (cy cp, sy cp, -sp),
	 * and its last row (-sp, cp sr, cp cr). */
	const float down = fminf (1, fmaxf (-1, -m.cx.z));
	angles[0] = asinf (down) / DEG;
	if (fabsf (m.cx.z) > 0.99999f)
	{
		/* Straight up or down, a turn about z and one about x are the same
		 * turn: it is all given to the yaw. */
		angles[1] = atan2f (-m.cy.x, m.cy.y) / DEG;
		angles[2] = 0;
	}
	else
	{
		angles[1] = atan2f (m.cx.y, m.cx.x) / DEG;
		angles[2] = atan2f (m.cy.z, m.cz.z) / DEG;
	}
}

static b3Quat Turn (const float angles[3])
{
	float q[4];
	PhysB3_AnglesToQuat (angles, q);
	return (b3Quat){{q[0], q[1], q[2]}, q[3]};
}

static physb3_slot_t *Slot (const physb3_t *w, physb3_body_t body)
{
	if (!w || body < 0 || body >= w->count || !w->slots[body].used) return NULL;
	return &w->slots[body];
}

/* A box that pushes only up and down is marked so. A shape's user data is
 * that, or a physb3_hole_t for a shape of a piece with holes, or nothing. */
static char sideways_free;

/* The box a shape is in, in units, in the frame of a body that is at `frame`. */
static void PhysB3_ShapeBox (b3ShapeId shape, b3WorldTransform frame, float mins[3], float maxs[3])
{
	const b3WorldTransform at = b3Body_GetTransform (b3Shape_GetBody (shape));
	b3Vec3				   points[B3_MAX_HULL_VERTICES];
	int					   count = 0;
	float				   radius = 0;
	switch (b3Shape_GetType (shape))
	{
	case b3_sphereShape:
	{
		const b3Sphere sphere = b3Shape_GetSphere (shape);
		points[count++] = sphere.center;
		radius = sphere.radius;
		break;
	}
	case b3_capsuleShape:
	{
		const b3Capsule capsule = b3Shape_GetCapsule (shape);
		points[count++] = capsule.center1;
		points[count++] = capsule.center2;
		radius = capsule.radius;
		break;
	}
	case b3_hullShape:
	{
		const b3HullData *hull = b3Shape_GetHull (shape);
		const b3Vec3	 *corners = b3GetHullPoints (hull);
		for (int i = 0; i < hull->vertexCount && count < B3_MAX_HULL_VERTICES; ++i)
			points[count++] = corners[i];
		break;
	}
	default:
	{
		/* Whatever else: the box Box3D keeps it in, as the shape. */
		const b3AABB box = b3Shape_GetAABB (shape);
		for (int c = 0; c < 8; ++c)
		{
			const b3Vec3 corner = {(c & 1) ? box.upperBound.x : box.lowerBound.x, (c & 2) ? box.upperBound.y : box.lowerBound.y,
				(c & 4) ? box.upperBound.z : box.lowerBound.z};
			points[count++] = b3InvRotateVector (at.q, b3Sub (corner, at.p));
		}
		break;
	}
	}
	for (int k = 0; k < 3; ++k)
	{
		mins[k] = 1e30f;
		maxs[k] = -1e30f;
	}
	for (int i = 0; i < count; ++i)
	{
		const b3Vec3 world = b3Add (b3RotateVector (at.q, points[i]), at.p);
		float		 in[3];
		ToUnits (b3InvRotateVector (frame.q, b3Sub (world, frame.p)), in);
		for (int k = 0; k < 3; ++k)
		{
			mins[k] = fminf (mins[k], in[k] - radius * TO_U);
			maxs[k] = fmaxf (maxs[k], in[k] + radius * TO_U);
		}
	}
}

/* Whether a shape of a piece with holes holds `other`. */
static bool PhysB3_Holds (b3ShapeId shape, const physb3_hole_t *hole, b3ShapeId other)
{
	float mins[3], maxs[3];
	PhysB3_ShapeBox (other, b3Body_GetTransform (b3Shape_GetBody (shape)), mins, maxs);
	return hole->holes->holds (hole->holes->user, hole->piece, mins, maxs);
}

/* What a box that pushes only up and down meets beside it is not pushed by
 * it while that box is moving: it is held off only from above and below, and
 * whoever moves the box pushes what is beside it as it will. A box that is
 * standing still is a wall beside it too, so a door with nothing to slow it
 * does not swing through a player who is not walking. What meets a piece with
 * holes goes through it where it holds nothing. */
static bool PhysB3_MovingSideways (b3BodyId body)
{
	const b3Vec3 v = b3Body_GetLinearVelocity (body);
	/* 0.25 m/s is 8 units a second: slower than a walk, and none for a box
	 * left where it is. */
	return v.x * v.x + v.y * v.y > 0.25f * 0.25f;
}

static bool PhysB3_PreSolve (b3ShapeId a, b3ShapeId b, b3Pos point, b3Vec3 normal, void *context)
{
	(void)point;
	(void)context;
	const void *on_a = b3Shape_GetUserData (a), *on_b = b3Shape_GetUserData (b);
	if (fabsf (normal.z) < 0.7f)
	{
		const bool a_side = on_a == &sideways_free, b_side = on_b == &sideways_free;
		if ((a_side && PhysB3_MovingSideways (b3Shape_GetBody (a))) || (b_side && PhysB3_MovingSideways (b3Shape_GetBody (b))))
			return false;
	}
	if (on_a && on_a != &sideways_free && !PhysB3_Holds (a, on_a, b)) return false;
	if (on_b && on_b != &sideways_free && !PhysB3_Holds (b, on_b, a)) return false;
	return true;
}

physb3_t *PhysB3_Create (float gravity)
{
	physb3_t *w = calloc (1, sizeof (*w));
	if (!w) return NULL;
	b3WorldDef def = b3DefaultWorldDef ();
	def.gravity = (b3Vec3){0, 0, -gravity * TO_M};
	w->world = b3CreateWorld (&def);
	b3World_SetPreSolveCallback (w->world, PhysB3_PreSolve, NULL);
	return w;
}

b3WorldId PhysB3_WorldId (const physb3_t *w)
{
	return w->world;
}

static void PhysB3_FreeHoled (physb3_holed_t *holed)
{
	if (!holed) return;
	free (holed->of);
	free (holed);
}

void PhysB3_Free (physb3_t *w)
{
	if (!w) return;
	b3DestroyWorld (w->world);
	for (int32_t i = 0; i < w->count; ++i)
		if (w->slots[i].used) PhysB3_FreeHoled (w->slots[i].holed);
	free (w->slots);
	free (w);
}

void PhysB3_SetGravity (physb3_t *w, float gravity)
{
	if (w) b3World_SetGravity (w->world, (b3Vec3){0, 0, -gravity * TO_M});
}

static physb3_body_t NewSlot (physb3_t *w)
{
	for (int32_t i = 0; i < w->count; ++i)
		if (!w->slots[i].used) return i;
	if (w->count == w->room)
	{
		const int32_t  room = w->room ? w->room * 2 : 64;
		physb3_slot_t *grown = realloc (w->slots, (size_t)room * sizeof (*grown));
		if (!grown) return -1;
		w->slots = grown;
		w->room = room;
	}
	return w->count++;
}

static b3BodyType TypeOf (physb3_kind_t kind)
{
	return kind == PHYSB3_LOOSE ? b3_dynamicBody : kind == PHYSB3_MOVER ? b3_kinematicBody : b3_staticBody;
}

/* One shape of up to `count` corners, in units about the body's origin. */
static bool AddHull (b3BodyId body, const b3ShapeDef *def, float (*corners)[3], int count)
{
	if (count < 4) return false;
	b3Vec3 points[CORNERS];
	for (int i = 0; i < count; ++i)
		points[i] = ToMetres (corners[i]);
	b3HullData *hull = b3CreateHull (points, count, B3_MAX_HULL_VERTICES);
	if (!hull) return false;
	b3CreateHullShape (body, def, hull);
	b3DestroyHull (hull);
	return true;
}

physb3_body_t PhysB3_AddModel (physb3_t *w, physb3_kind_t kind, const boxw_t *pieces, const float mins[3], const float maxs[3], const float origin[3],
	const float angles[3], float density, int *shapes)
{
	return PhysB3_AddModelWithHoles (w, kind, pieces, NULL, mins, maxs, origin, angles, density, shapes);
}

physb3_body_t PhysB3_AddModelWithHoles (physb3_t *w, physb3_kind_t kind, const boxw_t *pieces, const physb3_holes_t *holes, const float mins[3],
	const float maxs[3], const float origin[3], const float angles[3], float density, int *shapes)
{
	if (shapes) *shapes = 0;
	if (!w || !pieces) return -1;
	const physb3_body_t slot = NewSlot (w);
	if (slot < 0) return -1;
	physb3_holed_t *holed = NULL;
	if (holes && holes->asked && holes->holds && holes->count)
	{
		holed = calloc (1, sizeof (*holed));
		if (holed) holed->of = calloc (holes->count, sizeof (*holed->of));
		if (!holed || !holed->of)
		{
			PhysB3_FreeHoled (holed);
			return -1;
		}
		holed->holes = *holes;
		for (uint32_t p = 0; p < holes->count; ++p)
			holed->of[p] = (physb3_hole_t){&holed->holes, p};
	}
	b3BodyDef body_def = b3DefaultBodyDef ();
	body_def.type = TypeOf (kind);
	body_def.position = ToMetres (origin);
	body_def.rotation = Turn (angles);
	const b3BodyId body = b3CreateBody (w->world, &body_def);
	b3ShapeDef def = b3DefaultShapeDef ();
	def.density = density;
	def.updateBodyMass = false;
	def.baseMaterial.friction = 0.6f;
	static float corners[CORNERS][3];
	int			 made = 0;
	for (uint32_t p = 0; p < BoxWorld_Pieces (pieces); ++p)
	{
		const int count = BoxWorld_PieceCorners (pieces, p, mins, maxs, corners, CORNERS);
		if (count < 4) continue;
		/* A piece with holes asks about what meets it. */
		const bool holey = holed && p < holed->holes.count && holed->holes.asked[p];
		def.userData = holey ? &holed->of[p] : NULL;
		def.enablePreSolveEvents = holey;
		float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
		for (int i = 0; i < count; ++i)
			for (int k = 0; k < 3; ++k)
			{
				low[k] = fminf (low[k], corners[i][k]);
				high[k] = fmaxf (high[k], corners[i][k]);
			}
		if (high[0] - low[0] <= PHYSB3_PART && high[1] - low[1] <= PHYSB3_PART && high[2] - low[2] <= PHYSB3_PART)
		{
			made += AddHull (body, &def, corners, count);
			continue;
		}
		/* A large piece in parts, a part to each square of a grid. */
		int cells[3];
		for (int k = 0; k < 3; ++k)
			cells[k] = (int)ceilf ((high[k] - low[k]) / PHYSB3_PART);
		for (int x = 0; x < cells[0]; ++x)
			for (int y = 0; y < cells[1]; ++y)
				for (int z = 0; z < cells[2]; ++z)
				{
					const int at[3] = {x, y, z};
					float	  from[3], to[3];
					for (int k = 0; k < 3; ++k)
					{
						from[k] = low[k] + (float)at[k] * PHYSB3_PART;
						to[k] = fminf (high[k], from[k] + PHYSB3_PART);
					}
					made += AddHull (body, &def, corners, BoxWorld_PieceCorners (pieces, p, from, to, corners, CORNERS));
				}
	}
	if (!made)
	{
		b3DestroyBody (body);
		PhysB3_FreeHoled (holed);
		return -1;
	}
	if (kind == PHYSB3_LOOSE) b3Body_ApplyMassFromShapes (body);
	w->slots[slot] = (physb3_slot_t){body, kind, true, 0, holed};
	if (shapes) *shapes = made;
	return slot;
}

physb3_body_t PhysB3_AddBox (physb3_t *w, const float mins[3], const float maxs[3], const float origin[3], bool sideways)
{
	if (!w) return -1;
	for (int k = 0; k < 3; ++k)
		if (!(maxs[k] > mins[k])) return -1;
	const physb3_body_t slot = NewSlot (w);
	if (slot < 0) return -1;
	b3BodyDef body_def = b3DefaultBodyDef ();
	body_def.type = b3_kinematicBody;
	body_def.position = ToMetres (origin);
	const b3BodyId body = b3CreateBody (w->world, &body_def);
	const b3BoxHull box = b3MakeOffsetBoxHull ((maxs[0] - mins[0]) * 0.5f * TO_M, (maxs[1] - mins[1]) * 0.5f * TO_M, (maxs[2] - mins[2]) * 0.5f * TO_M,
		(b3Vec3){(maxs[0] + mins[0]) * 0.5f * TO_M, (maxs[1] + mins[1]) * 0.5f * TO_M, (maxs[2] + mins[2]) * 0.5f * TO_M});
	b3ShapeDef def = b3DefaultShapeDef ();
	def.baseMaterial.friction = 0.6f;
	def.filter.categoryBits = PHYSB3_BOXES;
	def.filter.maskBits = ~PHYSB3_LIMBS;
	if (!sideways)
	{
		def.userData = &sideways_free;
		def.enablePreSolveEvents = true;
	}
	b3CreateHullShape (body, &def, &box.base);
	w->slots[slot] = (physb3_slot_t){body, PHYSB3_MOVER, true};
	return slot;
}

physb3_body_t PhysB3_AddStill (physb3_t *w, const float mins[3], const float maxs[3])
{
	if (!w) return -1;
	for (int k = 0; k < 3; ++k)
		if (!(maxs[k] > mins[k])) return -1;
	const physb3_body_t slot = NewSlot (w);
	if (slot < 0) return -1;
	b3BodyDef body_def = b3DefaultBodyDef ();
	body_def.type = b3_staticBody;
	const b3BodyId	body = b3CreateBody (w->world, &body_def);
	const b3BoxHull box = b3MakeOffsetBoxHull ((maxs[0] - mins[0]) * 0.5f * TO_M, (maxs[1] - mins[1]) * 0.5f * TO_M, (maxs[2] - mins[2]) * 0.5f * TO_M,
		(b3Vec3){(maxs[0] + mins[0]) * 0.5f * TO_M, (maxs[1] + mins[1]) * 0.5f * TO_M, (maxs[2] + mins[2]) * 0.5f * TO_M});
	b3ShapeDef def = b3DefaultShapeDef ();
	def.baseMaterial.friction = 0.6f;
	b3CreateHullShape (body, &def, &box.base);
	w->slots[slot] = (physb3_slot_t){body, PHYSB3_STILL, true};
	return slot;
}

void PhysB3_Remove (physb3_t *w, physb3_body_t body)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return;
	b3DestroyBody (slot->id);
	if (slot->anchored) b3DestroyBody (slot->anchor);
	slot->anchored = false;
	PhysB3_FreeHoled (slot->holed);
	slot->holed = NULL;
	slot->used = false;
}

bool PhysB3_Exists (const physb3_t *w, physb3_body_t body)
{
	return Slot (w, body) != NULL;
}

void PhysB3_MoveTo (physb3_t *w, physb3_body_t body, const float origin[3], const float angles[3], float seconds)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_MOVER || !(seconds > 0)) return;
	const b3WorldTransform now = b3Body_GetTransform (slot->id);
	const b3Vec3		   p = ToMetres (origin);
	const b3Quat		   q = Turn (angles);
	/* One that stays where it is is left alone, to sleep. */
	const float moved = fabsf (p.x - now.p.x) + fabsf (p.y - now.p.y) + fabsf (p.z - now.p.z);
	const float turned = fabsf (b3Dot (q.v, now.q.v) + q.s * now.q.s);
	if (moved < 1e-6f && turned > 1 - 1e-7f)
	{
		const b3Vec3 v = b3Body_GetLinearVelocity (slot->id), a = b3Body_GetAngularVelocity (slot->id);
		if (v.x || v.y || v.z || a.x || a.y || a.z)
		{
			b3Body_SetLinearVelocity (slot->id, (b3Vec3){0, 0, 0});
			b3Body_SetAngularVelocity (slot->id, (b3Vec3){0, 0, 0});
		}
		return;
	}
	b3Body_SetTargetTransform (slot->id, (b3WorldTransform){p, q}, seconds, true);
}

void PhysB3_Put (physb3_t *w, physb3_body_t body, const float origin[3], const float angles[3], const float velocity[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return;
	b3Body_SetTransform (slot->id, ToMetres (origin), Turn (angles));
	if (slot->kind != PHYSB3_STILL)
	{
		b3Body_SetAwake (slot->id, true);
		b3Body_SetLinearVelocity (slot->id, velocity ? ToMetres (velocity) : (b3Vec3){0, 0, 0});
		b3Body_SetAngularVelocity (slot->id, (b3Vec3){0, 0, 0});
	}
}

/* What a ragdoll is at most: its parts, and each part's joints. */
#define RIDERS_MOST 64

/* Whether a body lies on something that is not going up or down at `going`,
 * metres a second: a floor, a ledge, another mover. What else lies under it,
 * a crate, another part of a ragdoll, holds nothing up here. */
static bool PhysB3_HeldOtherwise (b3BodyId body, float going)
{
	static b3ContactData contacts[RIDERS_MOST];
	const int			 count = b3Body_GetContactData (body, contacts, RIDERS_MOST);
	for (int c = 0; c < count; ++c)
	{
		const b3BodyId a = b3Shape_GetBody (contacts[c].shapeIdA), b = b3Shape_GetBody (contacts[c].shapeIdB);
		const bool	   first = B3_ID_EQUALS (a, body);
		const b3BodyId under = first ? b : a;
		const b3BodyType type = b3Body_GetType (under);
		if (type == b3_dynamicBody) continue;
		for (int m = 0; m < contacts[c].manifoldCount; ++m)
		{
			const b3Manifold *manifold = &contacts[c].manifolds[m];
			/* From the first shape to the second: up, from what is under to the body. */
			const float up = first ? -manifold->normal.z : manifold->normal.z;
			if (manifold->pointCount < 1 || up < 0.7f) continue;
			if (type == b3_staticBody || fabsf (b3Body_GetLinearVelocity (under).z - going) > 1e-3f) return true;
		}
	}
	return false;
}

/* `body` lies on a mover that now goes up or down at `going`. It goes so
 * too, and so does all that is jointed to it, a ragdoll's other parts, an
 * arm across a chest and a knee left up as well as what lies on the mover:
 * left to fall, they would lag behind, and come down after it. Unless
 * something else holds some of it up: a body with a hand on a lift and the
 * rest of it on the floor is not pulled down by the lift. `done` is what
 * has gone so already. */
static void PhysB3_Ride (b3BodyId body, float going, bool down, bool up_more, b3BodyId *done, int *done_count)
{
	for (int k = 0; k < *done_count; ++k)
		if (B3_ID_EQUALS (done[k], body)) return;
	b3BodyId group[RIDERS_MOST];
	int		 n = 0;
	group[n++] = body;
	for (int i = 0; i < n; ++i)
	{
		b3JointId joints[RIDERS_MOST];
		const int count = b3Body_GetJoints (group[i], joints, RIDERS_MOST);
		for (int j = 0; j < count; ++j)
		{
			const b3BodyId a = b3Joint_GetBodyA (joints[j]), b = b3Joint_GetBodyB (joints[j]);
			const b3BodyId next = B3_ID_EQUALS (a, group[i]) ? b : a;
			if (b3Body_GetType (next) != b3_dynamicBody) continue;
			bool seen = false;
			for (int k = 0; k < n && !seen; ++k)
				seen = B3_ID_EQUALS (group[k], next);
			if (!seen && n < RIDERS_MOST) group[n++] = next;
		}
	}
	bool held = false;
	for (int i = 0; i < n && !held && n > 1; ++i)
		held = PhysB3_HeldOtherwise (group[i], going);
	const int riding = held ? 1 : n;
	for (int i = 0; i < riding; ++i)
	{
		b3Vec3 v = b3Body_GetLinearVelocity (group[i]);
		if ((down && v.z > going) || (up_more && v.z < going))
		{
			v.z = going;
			b3Body_SetLinearVelocity (group[i], v);
		}
		if (!held && *done_count < RIDERS_MOST * 4) done[(*done_count)++] = group[i];
	}
}

/* What lies on a mover going down goes down with it. Left to fall, it would
 * be left behind by a lift that sets off downwards at once, as Quake's do,
 * and come down on it a moment later: a crate or a body hops at the top of
 * every ride down. And what lies on a mover that has slowed, stopped or
 * set off upwards goes as it now goes: Box3D would let it on into the mover
 * a little and push it back out, and a body on a lift that stops at once
 * would dip into it and bob up. */
static void PhysB3_Riders (physb3_t *w)
{
	static b3ContactData contacts[256];
	static b3BodyId		 done[RIDERS_MOST * 4];
	int					 done_count = 0;
	for (int32_t i = 0; i < w->count; ++i)
	{
		physb3_slot_t *slot = &w->slots[i];
		if (!slot->used || slot->kind != PHYSB3_MOVER) continue;
		const b3Vec3 going = b3Body_GetLinearVelocity (slot->id);
		const bool	 down = going.z < -1e-3f, up_more = going.z > slot->went_up + 1e-3f;
		slot->went_up = going.z;
		if (!down && !up_more) continue;
		const int count = b3Body_GetContactData (slot->id, contacts, (int)(sizeof (contacts) / sizeof (contacts[0])));
		for (int c = 0; c < count; ++c)
		{
			const b3BodyId a = b3Shape_GetBody (contacts[c].shapeIdA), b = b3Shape_GetBody (contacts[c].shapeIdB);
			const bool	   first = B3_ID_EQUALS (a, slot->id);
			const b3BodyId other = first ? b : a;
			if (b3Body_GetType (other) != b3_dynamicBody) continue;
			for (int m = 0; m < contacts[c].manifoldCount; ++m)
			{
				const b3Manifold *manifold = &contacts[c].manifolds[m];
				/* Its normal is from the first shape to the second: up, from the mover to what lies on it. */
				const float up = first ? manifold->normal.z : -manifold->normal.z;
				if (manifold->pointCount < 1 || up < 0.7f) continue;
				PhysB3_Ride (other, going.z, down, up_more, done, &done_count);
				break;
			}
		}
	}
}

void PhysB3_Step (physb3_t *w, float seconds)
{
	if (!w || !(seconds > 0)) return;
	PhysB3_Riders (w);
	b3World_Step (w->world, seconds, 4);
}

void PhysB3_Place (const physb3_t *w, physb3_body_t body, float origin[3], float angles[3], float velocity[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return;
	const b3WorldTransform at = b3Body_GetTransform (slot->id);
	if (origin) ToUnits (at.p, origin);
	if (angles)
	{
		const float q[4] = {at.q.v.x, at.q.v.y, at.q.v.z, at.q.s};
		PhysB3_QuatToAngles (q, angles);
	}
	if (velocity) ToUnits (b3Body_GetLinearVelocity (slot->id), velocity);
}

void PhysB3_Bounds (const physb3_t *w, physb3_body_t body, float mins[3], float maxs[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return;
	const b3AABB box = b3Body_ComputeAABB (slot->id);
	ToUnits (box.lowerBound, mins);
	ToUnits (box.upperBound, maxs);
}

bool PhysB3_Awake (const physb3_t *w, physb3_body_t body)
{
	physb3_slot_t *slot = Slot (w, body);
	return slot && b3Body_IsAwake (slot->id);
}

float PhysB3_Mass (const physb3_t *w, physb3_body_t body)
{
	physb3_slot_t *slot = Slot (w, body);
	return slot ? b3Body_GetMass (slot->id) : 0;
}

void PhysB3_PointVelocity (const physb3_t *w, physb3_body_t body, const float point[3], float velocity[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot)
	{
		velocity[0] = velocity[1] = velocity[2] = 0;
		return;
	}
	ToUnits (b3Body_GetWorldPointVelocity (slot->id, ToMetres (point)), velocity);
}

void PhysB3_Push (physb3_t *w, physb3_body_t body, const float point[3], const float impulse[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE) return;
	b3Body_ApplyLinearImpulse (slot->id, ToMetres (impulse), ToMetres (point), true);
}

/* Torque is in newton metres, as Box3D has it: a force in newtons times a
 * lever in metres. Nothing to scale; a caller with a lever in units divides
 * by PHYSB3_UNITS_PER_METRE first. */
bool PhysB3_ApplyTorque (physb3_t *w, physb3_body_t body, const float torque[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE || !torque) return false;
	b3Body_ApplyTorque (slot->id, (b3Vec3){torque[0], torque[1], torque[2]}, true);
	return true;
}

physb3_body_t PhysB3_AddLooseBox (physb3_t *w, const float mins[3], const float maxs[3], const float origin[3], const float angles[3], float mass,
	float angular_damping)
{
	if (!w || !mins || !maxs || !origin) return -1;
	float volume = 1;
	for (int k = 0; k < 3; ++k)
	{
		if (!(maxs[k] > mins[k])) return -1;
		volume *= (maxs[k] - mins[k]) * TO_M;
	}
	if (!(mass > 0)) return -1;
	const physb3_body_t slot = NewSlot (w);
	if (slot < 0) return -1;
	const float		   zero[3] = {0, 0, 0};
	b3BodyDef		   body_def = b3DefaultBodyDef ();
	body_def.type = b3_dynamicBody;
	body_def.position = ToMetres (origin);
	body_def.rotation = Turn (angles ? angles : zero);
	body_def.angularDamping = angular_damping > 0 ? angular_damping : 0;
	const b3BodyId	body = b3CreateBody (w->world, &body_def);
	const b3BoxHull box = b3MakeOffsetBoxHull ((maxs[0] - mins[0]) * 0.5f * TO_M, (maxs[1] - mins[1]) * 0.5f * TO_M, (maxs[2] - mins[2]) * 0.5f * TO_M,
		(b3Vec3){(maxs[0] + mins[0]) * 0.5f * TO_M, (maxs[1] + mins[1]) * 0.5f * TO_M, (maxs[2] + mins[2]) * 0.5f * TO_M});
	b3ShapeDef def = b3DefaultShapeDef ();
	def.density = mass / volume; /* kilograms a cubic metre, so that the box weighs `mass` */
	def.baseMaterial.friction = 0.6f;
	b3CreateHullShape (body, &def, &box.base);
	b3Body_ApplyMassFromShapes (body);
	w->slots[slot] = (physb3_slot_t){body, PHYSB3_LOOSE, true};
	return slot;
}

/* A frame whose z is `z`, as a revolute joint turns about its frame's z. */
static b3Quat AlongZ (b3Vec3 z)
{
	const b3Vec3	any = fabsf (z.z) < 0.9f ? (b3Vec3){0, 0, 1} : (b3Vec3){1, 0, 0};
	const b3Vec3	x = b3Normalize (b3Cross (any, z)), y = b3Cross (z, x);
	const b3Matrix3 m = {x, y, z};
	return b3NormalizeQuat (b3MakeQuatFromMatrix (&m));
}

bool PhysB3_CreateHinge (physb3_t *w, physb3_body_t body, const float pivot[3], const float axis[3], float lower_deg, float upper_deg, bool enable_limit)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE || slot->anchored || !pivot || !axis) return false;
	const b3Vec3 a = {axis[0], axis[1], axis[2]};
	if (!(b3Length (a) > 1e-6f)) return false;
	/* What it is held to: a still body with no shape, at the pivot. */
	b3BodyDef anchor_def = b3DefaultBodyDef ();
	anchor_def.type = b3_staticBody;
	anchor_def.position = ToMetres (pivot);
	const b3BodyId	  anchor = b3CreateBody (w->world, &anchor_def);
	const b3Transform frame = {ToMetres (pivot), AlongZ (b3Normalize (a))};
	const b3Transform at = b3Body_GetTransform (slot->id);
	b3RevoluteJointDef def = b3DefaultRevoluteJointDef ();
	def.base.bodyIdA = anchor;
	def.base.bodyIdB = slot->id;
	def.base.localFrameA = b3InvMulTransforms ((b3Transform){anchor_def.position, b3Quat_identity}, frame);
	def.base.localFrameB = b3InvMulTransforms (at, frame);
	if (enable_limit)
	{
		float lower = fminf (lower_deg, upper_deg) * DEG, upper = fmaxf (lower_deg, upper_deg) * DEG;
		lower = fmaxf (lower, -0.99f * B3_PI);
		upper = fminf (upper, 0.99f * B3_PI);
		def.enableLimit = upper > lower;
		def.lowerAngle = lower;
		def.upperAngle = upper;
	}
	b3CreateRevoluteJoint (w->world, &def);
	b3Body_SetAwake (slot->id, true);
	slot->anchor = anchor;
	slot->anchored = true;
	return true;
}

/* A frame whose x is `x`, as a prismatic joint slides along its frame's x. */
static b3Quat AlongX (b3Vec3 x)
{
	const b3Vec3	any = fabsf (x.z) < 0.9f ? (b3Vec3){0, 0, 1} : (b3Vec3){1, 0, 0};
	const b3Vec3	z = b3Normalize (b3Cross (x, any)), y = b3Cross (z, x);
	const b3Matrix3 m = {x, y, z};
	return b3NormalizeQuat (b3MakeQuatFromMatrix (&m));
}

/* The still body a joint holds a body to, at `pivot`; the body's slot owns it. */
static b3BodyId MakeAnchor (physb3_t *w, physb3_slot_t *slot, const float pivot[3])
{
	b3BodyDef anchor_def = b3DefaultBodyDef ();
	anchor_def.type = b3_staticBody;
	anchor_def.position = ToMetres (pivot);
	const b3BodyId anchor = b3CreateBody (w->world, &anchor_def);
	slot->anchor = anchor;
	slot->anchored = true;
	return anchor;
}

bool PhysB3_CreateSlider (physb3_t *w, physb3_body_t body, const float pivot[3], const float axis[3], float lower, float upper, bool enable_limit)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE || slot->anchored || !pivot || !axis) return false;
	const b3Vec3 a = {axis[0], axis[1], axis[2]};
	if (!(b3Length (a) > 1e-6f)) return false;
	const b3BodyId	  anchor = MakeAnchor (w, slot, pivot);
	const b3Transform frame = {ToMetres (pivot), AlongX (b3Normalize (a))};
	const b3Transform at = b3Body_GetTransform (slot->id);
	b3PrismaticJointDef def = b3DefaultPrismaticJointDef ();
	def.base.bodyIdA = anchor;
	def.base.bodyIdB = slot->id;
	def.base.localFrameA = b3InvMulTransforms ((b3Transform){ToMetres (pivot), b3Quat_identity}, frame);
	def.base.localFrameB = b3InvMulTransforms (at, frame);
	if (enable_limit)
	{
		const float low = fminf (lower, upper) * TO_M, high = fmaxf (lower, upper) * TO_M;
		def.enableLimit = high > low;
		def.lowerTranslation = low;
		def.upperTranslation = high;
	}
	b3CreatePrismaticJoint (w->world, &def);
	b3Body_SetAwake (slot->id, true);
	return true;
}

bool PhysB3_CreateWeld (physb3_t *w, physb3_body_t body, const float pivot[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE || slot->anchored || !pivot) return false;
	const b3BodyId	  anchor = MakeAnchor (w, slot, pivot);
	const b3Transform frame = {ToMetres (pivot), b3Quat_identity};
	const b3Transform at = b3Body_GetTransform (slot->id);
	b3WeldJointDef def = b3DefaultWeldJointDef (); /* zero hertz: as stiff as it goes */
	def.base.bodyIdA = anchor;
	def.base.bodyIdB = slot->id;
	def.base.localFrameA = b3InvMulTransforms (frame, frame);
	def.base.localFrameB = b3InvMulTransforms (at, frame);
	b3CreateWeldJoint (w->world, &def);
	b3Body_SetAwake (slot->id, true);
	return true;
}

bool PhysB3_SetLinearDamping (physb3_t *w, physb3_body_t body, float damping)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE) return false;
	b3Body_SetLinearDamping (slot->id, damping > 0 ? damping : 0);
	return true;
}

/* Newtons, as Box3D has them, at the centre of mass. */
bool PhysB3_ApplyForce (physb3_t *w, physb3_body_t body, const float force[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE || !force) return false;
	b3Body_ApplyForceToCenter (slot->id, (b3Vec3){force[0], force[1], force[2]}, true);
	return true;
}

void PhysB3_AngularVelocity (const physb3_t *w, physb3_body_t body, float velocity[3])
{
	physb3_slot_t *slot = Slot (w, body);
	const b3Vec3   v = slot ? b3Body_GetAngularVelocity (slot->id) : (b3Vec3){0, 0, 0};
	velocity[0] = v.x;
	velocity[1] = v.y;
	velocity[2] = v.z;
}

bool PhysB3_JointRoom (const physb3_t *w, physb3_body_t body, float *below, float *above)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || slot->kind != PHYSB3_LOOSE) return false;
	b3JointId joints[4];
	const int n = b3Body_GetJoints (slot->id, joints, 4);
	for (int i = 0; i < n; ++i)
	{
		const b3JointType type = b3Joint_GetType (joints[i]);
		if (type == b3_revoluteJoint)
		{
			if (!b3RevoluteJoint_IsLimitEnabled (joints[i])) return false;
			const float angle = b3RevoluteJoint_GetAngle (joints[i]);
			if (below) *below = angle - b3RevoluteJoint_GetLowerLimit (joints[i]);
			if (above) *above = b3RevoluteJoint_GetUpperLimit (joints[i]) - angle;
			return true;
		}
		if (type == b3_prismaticJoint)
		{
			if (!b3PrismaticJoint_IsLimitEnabled (joints[i])) return false;
			const float at = b3PrismaticJoint_GetTranslation (joints[i]) * TO_U;
			if (below) *below = at - b3PrismaticJoint_GetLowerLimit (joints[i]) * TO_U;
			if (above) *above = b3PrismaticJoint_GetUpperLimit (joints[i]) * TO_U - at;
			return true;
		}
	}
	return false;
}

void PhysB3_Enable (physb3_t *w, physb3_body_t body, bool enabled)
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot || b3Body_IsEnabled (slot->id) == enabled) return;
	if (enabled) b3Body_Enable (slot->id);
	else b3Body_Disable (slot->id);
}

/* A box's corners about where it is, in metres, each once: a box flat in
 * some way has fewer. */
static b3ShapeProxy BoxProxy (const float mins[3], const float maxs[3], b3Vec3 points[8])
{
	int count = 0;
	for (int i = 0; i < 8; ++i)
	{
		const b3Vec3 corner = {(i & 1 ? maxs[0] : mins[0]) * TO_M, (i & 2 ? maxs[1] : mins[1]) * TO_M, (i & 4 ? maxs[2] : mins[2]) * TO_M};
		bool		 known = false;
		for (int j = 0; j < count && !known; ++j)
			known = corner.x == points[j].x && corner.y == points[j].y && corner.z == points[j].z;
		if (!known) points[count++] = corner;
	}
	return (b3ShapeProxy){points, count, 0};
}

bool PhysB3_Overlaps (const physb3_t *w, physb3_body_t body, const float origin[3], const float mins[3], const float maxs[3])
{
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return false;
	b3Vec3			   points[8];
	const b3ShapeProxy proxy = BoxProxy (mins, maxs, points);
	return b3Body_OverlapShape (slot->id, ToMetres (origin), &proxy, b3DefaultQueryFilter (), b3Body_GetTransform (slot->id));
}

void PhysB3_Sweep (const physb3_t *w, physb3_body_t body, const float start[3], const float end[3], const float mins[3], const float maxs[3], boxw_trace_t *trace)
{
	memset (trace, 0, sizeof (*trace));
	trace->fraction = 1;
	physb3_slot_t *slot = Slot (w, body);
	if (!slot) return;
	const float way[3] = {end[0] - start[0], end[1] - start[1], end[2] - start[2]};
	const float length = sqrtf (way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
	const b3WorldTransform at = b3Body_GetTransform (slot->id);
	const b3QueryFilter	   filter = b3DefaultQueryFilter ();
	const b3Vec3		   origin = ToMetres (start);
	b3Vec3				   points[8];
	const b3ShapeProxy	   proxy = BoxProxy (mins, maxs, points);
	/* In it already: on its way out, or put there by the body. The body is
	 * pushed off it, if it is a player's, by the box Box3D has of it. */
	if (b3Body_OverlapShape (slot->id, origin, &proxy, filter, at)) return;
	if (length < 1e-4f) return;
	b3BodyCastResult hit;
	float			 fraction;
	if (proxy.count == 1)
	{
		hit = b3Body_CastRay (slot->id, b3Add (origin, points[0]), ToMetres (way), filter, 1, at);
		fraction = hit.fraction - POINT_SKIN / length;
	}
	else
	{
		/* It may begin a little off the body, where the last move left it:
		 * from there only a move that goes nearer is stopped. */
		hit = b3Body_CastShape (slot->id, origin, &proxy, ToMetres (way), filter, 1, true, at);
		fraction = hit.fraction;
	}
	if (!hit.hit) return;
	trace->fraction = fminf (1, fmaxf (0, fraction));
	trace->normal[0] = hit.normal.x;
	trace->normal[1] = hit.normal.y;
	trace->normal[2] = hit.normal.z;
	float point[3];
	ToUnits (hit.point, point);
	trace->dist = trace->normal[0] * point[0] + trace->normal[1] * point[1] + trace->normal[2] * point[2];
}

int PhysB3_Bodies (const physb3_t *w, int *awake)
{
	int count = 0, up = 0;
	if (w)
		for (int32_t i = 0; i < w->count; ++i)
			if (w->slots[i].used)
			{
				++count;
				up += b3Body_IsAwake (w->slots[i].id);
			}
	if (awake) *awake = up;
	return count;
}
