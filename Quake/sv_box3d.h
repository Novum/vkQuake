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
/* `pusher` has walked into `thing`: a player pushes what Box3D moves. */
void SV_Box3D_Touch (edict_t *pusher, edict_t *thing);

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
