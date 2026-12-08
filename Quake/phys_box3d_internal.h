/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What phys_box3d.c and phys_box3d_ragdoll.c share. Not for the engine,
 * which knows nothing of Box3D's own types. */
#ifndef QUIVER_PHYS_BOX3D_INTERNAL_H
#define QUIVER_PHYS_BOX3D_INTERNAL_H
#include "phys_box3d.h"

#include "box3d/box3d.h"
#include "box3d/collision.h"
#include "box3d/math_functions.h"

/* What collides with what. The map, movers and props are everything and meet
 * everything. The box of a player or a monster does not meet a ragdoll's
 * limbs: a living thing walks through a body as it always has, and the body
 * of one that has just died is not in its own box. */
#define PHYSB3_BOXES ((uint64_t)0x2)
#define PHYSB3_LIMBS ((uint64_t)0x4)

b3WorldId PhysB3_WorldId (const physb3_t *world);
#endif
