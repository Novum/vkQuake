/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#ifndef _QUAKE_WORLD_H
#define _QUAKE_WORLD_H

typedef struct
{
	vec3_t normal;
	float  dist;
} plane_t;

typedef struct
{
	qboolean allsolid;	 // if true, plane is not valid
	qboolean startsolid; // if true, the initial point was in a solid area
	qboolean inopen, inwater;
	float	 fraction; // time completed, 1.0 = didn't hit anything
	vec3_t	 endpos;   // final position
	plane_t	 plane;	   // surface normal at impact
	edict_t *ent;	   // entity the surface is on

	int contents; // spike -- the content type(s) that we found.
} trace_t;

#define MOVE_NORMAL		0
#define MOVE_NOMONSTERS 1
#define MOVE_MISSILE	2
/* A walking player's move: a door or a loose body does not stop it, unless
 * that object's Stop Player option is on. A floor still does. Not a shot. */
#define MOVE_YIELD 4

#define MOVE_HITALLCONTENTS (1 << 9)

void SV_ClearWorld (void);
// called after the world model has been loaded, before linking any entities

void SV_UnlinkEdict (edict_t *ent);
// call before removing an entity, and before trying to move one,
// so it doesn't clip against itself
// flags ent->v.modified

void SV_LinkEdict (edict_t *ent, qboolean touch_triggers);
// Needs to be called any time an entity changes origin, mins, maxs, or solid
// flags ent->v.modified
// sets ent->v.absmin and ent->v.absmax
// if touchtriggers, calls prog functions for the intersected triggers

void SV_PushGridEntityLinked (edict_t *ent);
// sv_phys.c: keeps the SV_PushMove spatial grid in sync with entities that move mid-tick

int SV_PointContentsAllBsps (vec3_t p, edict_t *forent); // check all SOLID_BSP ents
int SV_PointContents (vec3_t p);
int SV_TruePointContents (vec3_t p);
// returns the CONTENTS_* value from the world at the given point.
// does not check any entities at all
// the non-true version remaps the water current contents to content_water

edict_t *SV_TestEntityPosition (edict_t *ent);
/* The drawn geometry of a brush model in convex pieces, made the first time
 * it is asked for (box_world.h), or NULL if it cannot be made. */
struct boxw_s *SV_BoxWorldFor (qmodel_t *model);

#define CONTENTMASK_FROMQ1(c) (1u << (-(c)))
#define CONTENTMASK_ANYSOLID  (CONTENTMASK_FROMQ1 (CONTENTS_SOLID) | CONTENTMASK_FROMQ1 (CONTENTS_CLIP))
trace_t SV_ClipMoveToEntity (edict_t *ent, vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, unsigned int hitcontents);
trace_t SV_Move (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *passedict);
// Entities a move should not clip against, as a list rather than a per-edict
// array: nothing to allocate or clear between moves. A big elevator can carry
// hundreds of riders, so `riders` is binary searched and must be sorted
// ascending by pointer. The pusher is held separately because it is not a rider
// and would otherwise need inserting into that order.
typedef struct
{
	edict_t **riders; /* caller owned, sorted ascending, may be NULL */
	int		  num_riders;
	edict_t	 *pusher; /* may be NULL */
} sv_ignore_edicts_t;

trace_t SV_MoveWithEdictIgnoreMask (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *passedict, const sv_ignore_edicts_t *ignore_edicts);
// mins and maxs are reletive

// if the entire move stays in a solid volume, trace.allsolid will be set

// if the starting point is in a solid, it will be allowed to move out
// to an open area

// nomonsters is used for line of sight or edge testing, where mosnters
// shouldn't be considered solid objects

// passedict is explicitly excluded from clipping checks (normally NULL)

int SV_HullPointContents (hull_t *hull, int num, vec3_t p);

qboolean SV_RecursiveHullCheck (hull_t *hull, vec3_t p1, vec3_t p2, trace_t *trace, unsigned int hitcontents);
byte	*SV_FatPVS (vec3_t org, qmodel_t *worldmodel);
qboolean SV_EdictInPVS (edict_t *test, byte *pvs);
qboolean SV_BoxInPVS (vec3_t mins, vec3_t maxs, byte *pvs, qmodel_t *worldmodel);

enum
{
	rht_solid,
	rht_empty,
	rht_impact
};
struct rhtctx_s
{
	unsigned int hitcontents;
	vec3_t		 start, end;
	mclipnode_t *clipnodes;
	mplane_t	*planes;
};

int Q1BSP_RecursiveHullTrace (struct rhtctx_s *ctx, int num, float p1f, float p2f, vec3_t p1, vec3_t p2, trace_t *trace);

#endif /* _QUAKE_WORLD_H */
