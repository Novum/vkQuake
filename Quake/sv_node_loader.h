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
void	 SV_NodeLoader_DriveBrushes (void);

/* The joint of a node entity bound to a body, of any type: its type, the
 * world-space pivot (a point on its axis) and the unit axis (what a revolute
 * joint turns about and a prismatic one slides along; a fixed one's is
 * unused). False for any other entity. */
qboolean SV_NodeLoader_Joint (const edict_t *ent, editor_joint_type_t *type, vec3_t pivot, vec3_t axis);

#endif
