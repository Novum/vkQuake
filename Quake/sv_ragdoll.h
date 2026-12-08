/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Ragdolls as the server has them: a body for an entity whose model has a
 * skeleton, of Box3D's rigid parts or of the engine's own particles,
 * simulated each tick, that the entity then goes about with. Include after
 * quakedef.h. See docs/physics.md. */
#ifndef QUIVER_SV_RAGDOLL_H
#define QUIVER_SV_RAGDOLL_H

/* What game code declares to make an entity a ragdoll, alive or dead:
 *
 *   component Ragdoll { vector push; float state; }
 *
 * push: a speed to throw the body at, in units a second; the engine takes it
 * and sets it back to nothing. state: written by the engine each tick, one of
 * the values below. Taking the component away gives the entity back to its
 * animation. With sv_ragdolls 1, a monster that dies is made a ragdoll
 * without game code asking. */
#define SV_RAGDOLL_COMPONENT "Ragdoll"
#define SV_RAGDOLL_LAYOUT	 "vf"
enum
{
	SV_RAGDOLL_MOVING = 0,
	SV_RAGDOLL_RESTING = 1,
	SV_RAGDOLL_NONE = 2 /* the entity's model has no skeleton, or there are as many bodies as may be */
};

void SV_Ragdoll_Init (void); /* cvars and commands */
/* The map changed or the server stopped: there are no bodies. */
void SV_Ragdoll_Reset (void);
/* Once a server tick, after the game code's systems. */
void SV_Ragdoll_Tick (double frametime);
/* The joints of an entity's body as they are after the last tick, to skin
 * its model with, or NULL if it has none; `before`, if not NULL, is given
 * them as they were after the tick before that. What draws a body between
 * two ticks draws it between the two, as it does everything else that
 * moves: a body on a lift is then still against the lift. */
const jointpose_t *SV_Ragdoll_Pose (int entity, int *numjoints, const jointpose_t **before);
/* Box3D has stepped its world: its bodies' poses are read, and their
 * entities go with them. */
void SV_Ragdoll_Box3DStepped (void);
/* Box3D's world is going: the bodies in it are given up, and made again of
 * particles where they lay. */
void SV_Ragdoll_LoseBox3D (void);

#endif
