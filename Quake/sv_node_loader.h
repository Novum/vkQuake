/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A map's node document (maps/<map>.nodes.json) made into entities when the
 * map starts. Include after quakedef.h. */
#ifndef QUIVER_SV_NODE_LOADER_H
#define QUIVER_SV_NODE_LOADER_H

#include "editor_node.h"

void SV_NodeLoader_Load (const char *json, size_t length);
void SV_NodeLoader_TryLoadMap (void);
void SV_NodeLoader_Clear (void);

/* Once a server tick, from SV_Box3D_Tick: gives each node entity with an
 * Interactable and a PhysicsJoint the Box3D body and joint its components
 * ask for, once there is a Box3D world to make them in. Does nothing if
 * Box3D is off. */
void SV_NodeLoader_Bind (void);

/* A brush a node's Geometry names (not worldspawn) is part of that node.
 * It is not a loose prop of its own: Box3D must not take it, and
 * SV_NodeLoader_DriveBrushes moves it with the node after the bodies move. */
qboolean SV_NodeLoader_Drives (const edict_t *ent);
/* The node a driven brush belongs to, or NULL. */
edict_t *SV_NodeLoader_Driver (const edict_t *brush);
void	 SV_NodeLoader_DriveBrushes (void);

/* The joint of a node entity bound to a body, of any type: its type, the
 * world-space pivot (a point on its axis) and the unit axis (what a revolute
 * joint turns about and a prismatic one slides along; a fixed one's is
 * unused). False for any other entity. */
qboolean SV_NodeLoader_Joint (const edict_t *ent, editor_joint_type_t *type, vec3_t pivot, vec3_t axis);

/* A node with a joint. `*stops` is whether walking into it stops the player:
 * Stop Player is on, or the joint is fixed (a weld cannot be pushed, so a
 * locked door is a wall). False, and `*stops` untouched, if `ent` is not one. */
qboolean SV_NodeLoader_StopPlayer (const edict_t *ent, qboolean *stops);

/* How far an interactable's prompt is drawn, in units. */
#define SV_NODE_PROMPT_REACH 1024.0f
#define SV_NODE_PROMPTS		 16

/* One interactable the eye can see. `at` is a point above it, `center` is
 * the middle of what is drawn; the prompt is the text, or the kind when the
 * prompt was left empty. */
typedef struct
{
	vec3_t at, center;
	float  distance;
	char   text[64];
} sv_node_prompt_t;

/* Interactables in sight of `eye`, not hidden behind a wall, within
 * SV_NODE_PROMPT_REACH. Nearest first, at most `max` (and SV_NODE_PROMPTS).
 * `ignore` is an entity number the trace does not hit (the player), or 0. */
int SV_NodeLoader_Prompts (const vec3_t eye, int ignore, sv_node_prompt_t *out, int max);

/* Drawn over those, for the player of a listen server. */
void CL_Prompt_Draw (struct cb_context_s *cbx);

#endif
