/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Loose things moved by Box3D on the server: a map's prop_movable falls,
 * tumbles, slides and stacks, is pushed by players and carried and shoved by
 * doors and lifts. Include after quakedef.h. See docs/physics.md. */
#ifndef QUIVER_SV_BOX3D_H
#define QUIVER_SV_BOX3D_H

void SV_Box3D_Init (void); /* cvars and commands */
/* The map changed or the server stopped: there is nothing. */
void SV_Box3D_Reset (void);
/* Once a server tick, after everything else has moved. */
void SV_Box3D_Tick (double frametime);
/* A box moved against an entity that Box3D moves. False if it is not one,
 * and the hull is to be asked. */
qboolean SV_Box3D_Clip (edict_t *ent, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, trace_t *trace);
/* A player has walked into `thing`: a player pushes what Box3D moves.
 * Standing on it does not. With Stop Player off this is also how a walk that
 * is let through still shoves the body. */
void SV_Box3D_Touch (edict_t *pusher, edict_t *thing);
/* A door (a node with a hinge or a slider, or a brush one drives) or a loose
 * prop does not stop a walking player, unless Stop Player is Always, or it
 * is When At Limits and this walk would drive the joint past a stop. A push
 * that swings a closed door open still goes through. A fixed joint always
 * stops them: it cannot be pushed, so a locked door is a wall. A floor still
 * holds them: the caller keeps a hit whose normal faces up. Anything else,
 * the world included, stops them. `walker` is the player, `at` the contact
 * or NULL. */
qboolean SV_Box3D_Yields (const edict_t *hit, edict_t *walker, const vec3_t at);
/* The player walked into `thing` and was not stopped by it. `at` is the
 * contact, or NULL. A weld is not pushed. */
void SV_Box3D_WalkInto (edict_t *player, edict_t *thing, const vec3_t at);

/* How hard one pellet of a shotgun pushes, in kilograms times units a second.
 * A blast of them swings a door of ordinary mass open; one nudges it. */
#define SV_BOX3D_PELLET 960.0f
/* A shot landed on `hit` at `at`, having come from `from`. `impulse` is how
 * hard, in kilograms times units a second. A brush a node drives pushes that
 * node; a loose prop pushes itself. A weld does not give. The push is along
 * the shot, so a hinge swings the way the shot was going. */
void SV_Box3D_Shot (edict_t *hit, const vec3_t from, const vec3_t at, float impulse);

/* Box3D's world for this map, made with the map in it if there is none yet;
 * NULL if Box3D is off (sv_box3d 0) or no world can be made. Whoever keeps
 * bodies in it holds it, so that it is stepped while there are no props. */
struct physb3_s *SV_Box3D_World (void);
void			 SV_Box3D_Hold (int bodies);
/* An entity is moved by `body` from now, a loose body made in
 * SV_Box3D_World (): it goes where the body goes, as a prop does, and is
 * forgotten with it. Its movetype becomes MOVETYPE_NONE. */
void SV_Box3D_Adopt (edict_t *ent, int32_t body);
/* The loose body that moves an entity, or -1. */
int32_t SV_Box3D_BodyOf (const edict_t *ent);
#endif
