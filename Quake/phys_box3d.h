/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Rigid bodies by Box3D (ThirdParty/box3d), in Quake's units and angles. No
 * engine dependencies: the server's use of it is in sv_box3d.c. See
 * docs/physics.md.
 *
 * Box3D works in metres; here everything is in Quake's units, 32 to a metre,
 * a player 56 tall being a man of 1.75. Up is +z. Angles are as Quake has them
 * for a brush model: pitch, yaw and roll in degrees, a point of the model at
 * `v` being drawn at origin + Rz(yaw) Ry(pitch) Rx(roll) v.
 *
 * A body is made of the convex pieces of a brush model (box_world.h), as the
 * model has them about its origin. */
#ifndef QUIVER_PHYS_BOX3D_H
#define QUIVER_PHYS_BOX3D_H
#include <stdbool.h>
#include <stdint.h>

#include "box_world.h"

#define PHYSB3_UNITS_PER_METRE 32.0f
/* The largest a part of a piece is made, along any axis, in units: a piece in
 * the void around a map can be as large as the map, and Box3D is good with
 * static shapes up to about 50 metres. */
#define PHYSB3_PART 1024.0f

typedef struct physb3_s physb3_t;
/* A body, or -1 for none. */
typedef int32_t physb3_body_t;

typedef enum
{
	PHYSB3_STILL,  /* never moves: the map */
	PHYSB3_MOVER,  /* moves where it is put, and pushes what is loose: a door, a lift, a player */
	PHYSB3_LOOSE,  /* falls, slides, tumbles and is pushed */
} physb3_kind_t;

/* gravity: how fast things fall faster, in units a second a second. */
physb3_t *PhysB3_Create (float gravity);
void	  PhysB3_Free (physb3_t *world);
void	  PhysB3_SetGravity (physb3_t *world, float gravity);

/* A body of the pieces of a brush model, each as much of it as is within
 * `mins` to `maxs` about the model's origin, at `origin` turned by `angles`.
 * density: kilograms a cubic metre, for a loose body. -1 if no piece makes a
 * shape. `shapes`, if not NULL, is given how many shapes were made. */
physb3_body_t PhysB3_AddModel (physb3_t *world, physb3_kind_t kind, const boxw_t *pieces, const float mins[3], const float maxs[3], const float origin[3],
	const float angles[3], float density, int *shapes);
/* Holes in a model that its pieces do not have: a fence whose texture has
 * holes in it (world_cutout.c). `asked` has a byte for each of the model's
 * pieces, `count` of them, 1 for a piece with holes. When a shape meets such
 * a piece, `holds` is asked whether the piece holds it, given the box the
 * shape is in, in units about the model's origin and turned with it; where
 * it does not, the two go through each other. It is asked while Box3D
 * steps, perhaps from several threads at once, so it must only read. */
typedef struct physb3_holes_s
{
	const uint8_t *asked;
	uint32_t	   count;
	bool (*holds) (void *user, uint32_t piece, const float mins[3], const float maxs[3]);
	void *user;
} physb3_holes_t;
/* PhysB3_AddModel, of a model with holes: `holes` is copied, and NULL is none. */
physb3_body_t PhysB3_AddModelWithHoles (physb3_t *world, physb3_kind_t kind, const boxw_t *pieces, const physb3_holes_t *holes, const float mins[3],
	const float maxs[3], const float origin[3], const float angles[3], float density, int *shapes);
/* A box that moves where it is put and is not turned: a player or a monster.
 * One that does not push `sideways` pushes what is loose only up and down
 * while it is moving: a crate lands on it and it stands on a crate, but one
 * it walks into is left for whoever moves it to push, as hard as it will.
 * Standing still, it is a wall beside it too, so a door does not swing
 * through a player who is not walking. */
physb3_body_t PhysB3_AddBox (physb3_t *world, const float mins[3], const float maxs[3], const float origin[3], bool sideways);
/* A box that never moves, from `mins` to `maxs` in the world: a floor, for a test. */
physb3_body_t PhysB3_AddStill (physb3_t *world, const float mins[3], const float maxs[3]);
void		  PhysB3_Remove (physb3_t *world, physb3_body_t body);
bool		  PhysB3_Exists (const physb3_t *world, physb3_body_t body);

/* Where a mover is to be at the end of the next step of `seconds`. It goes
 * there at the speed that takes it there, and pushes what is in its way. */
void PhysB3_MoveTo (physb3_t *world, physb3_body_t body, const float origin[3], const float angles[3], float seconds);
/* Puts a body where it is at once, and its speed with it (units a second). */
void PhysB3_Put (physb3_t *world, physb3_body_t body, const float origin[3], const float angles[3], const float velocity[3]);

void PhysB3_Step (physb3_t *world, float seconds);

/* Where a body is, turned how, and how fast it goes (units a second). */
void PhysB3_Place (const physb3_t *world, physb3_body_t body, float origin[3], float angles[3], float velocity[3]);
/* The box all of a body is in, in the world. */
void PhysB3_Bounds (const physb3_t *world, physb3_body_t body, float mins[3], float maxs[3]);
bool PhysB3_Awake (const physb3_t *world, physb3_body_t body);
/* Kilograms. */
float PhysB3_Mass (const physb3_t *world, physb3_body_t body);
/* How fast the point of a body at `point` goes, in units a second. */
void PhysB3_PointVelocity (const physb3_t *world, physb3_body_t body, const float point[3], float velocity[3]);
/* Gives a loose body at `point` a push of `impulse`, in kilograms units a second. */
void PhysB3_Push (physb3_t *world, physb3_body_t body, const float point[3], const float impulse[3]);
/* Takes a body out of the simulation, where it is, and puts it back. */
void PhysB3_Enable (physb3_t *world, physb3_body_t body, bool enabled);

/* Moves a box from `start` to `end` against one body, as BoxWorld_Sweep does
 * against pieces: `mins` and `maxs` are its corners from the place that
 * moves. A box with no size is a point. A box that begins in the body is not
 * stopped by it: it is on its way out. What stops it keeps it a little off,
 * about a sixth of a unit. */
void PhysB3_Sweep (const physb3_t *world, physb3_body_t body, const float start[3], const float end[3], const float mins[3], const float maxs[3], boxw_trace_t *trace);
/* Whether a box at `origin` is in a body. */
bool PhysB3_Overlaps (const physb3_t *world, physb3_body_t body, const float origin[3], const float mins[3], const float maxs[3]);

/* How many bodies there are, and how many of them are awake. */
int PhysB3_Bodies (const physb3_t *world, int *awake);

/* Quake's angles of a brush model, and a turn as Box3D has it, both ways.
 * quat: x, y, z, then w. */
void PhysB3_AnglesToQuat (const float angles[3], float quat[4]);
void PhysB3_QuatToAngles (const float quat[4], float angles[3]);
#endif
