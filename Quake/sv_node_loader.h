/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A map's node document (maps/<map>.nodes.json) made into entities when the
 * map starts. Include after quakedef.h. */
#ifndef QUIVER_SV_NODE_LOADER_H
#define QUIVER_SV_NODE_LOADER_H

void SV_NodeLoader_Load (const char *json, size_t length);
void SV_NodeLoader_TryLoadMap (void);
void SV_NodeLoader_Clear (void);

/* Once a server tick, from SV_Box3D_Tick: gives each node entity with an
 * Interactable and a PhysicsJoint the Box3D body and joint its components
 * ask for, once there is a Box3D world to make them in. Does nothing if
 * Box3D is off. */
void SV_NodeLoader_Bind (void);

/* The world-space hinge of a node entity bound to a revolute body: a point on
 * its axis and the unit axis. False for any other entity. */
qboolean SV_NodeLoader_Hinge (const edict_t *ent, vec3_t pivot, vec3_t axis);

#endif
