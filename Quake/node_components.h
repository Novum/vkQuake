/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The node components as the engine's ECS keeps them on the server's
 * entities. One table, read by the engine (sv_ecs.c declares them, the node
 * loader and the grab fill and read them) and by the QuiverScript compiler
 * (Tools/quiverscript.c), which lets a script name them without declaring
 * them. It has no engine dependency.
 *
 * A component's data is 32-bit words, as for one declared by game code
 * (docs/ecs.md): the layout has a letter for each field, f for a float (or a
 * bool), v for a vector (three words), e for an entity and s for a string
 * (one word each). The structures below are those words in order.
 *
 * The names begin with "Node", which keeps them clear of anything the
 * standard game code calls a variable or field: a component's name is a
 * global variable of the compiled game code. What the editor and
 * maps/<map>.nodes.json call Transform, Interactable, PhysicsJoint, Model and
 * Geometry are NodeTransform, NodeInteractable, NodeJoint, NodeModel and
 * NodeGeometry here; NodeBody is the engine's own record of the Box3D body
 * and joint made for an entity that has a NodeInteractable and a NodeJoint.
 * The meaning of each field is in editor_node.h and docs/node_integration.md. */
#ifndef QUIVER_NODE_COMPONENTS_H
#define QUIVER_NODE_COMPONENTS_H

#include <stdint.h>

typedef struct
{
	const char *name;
	const char *layout;
	const char *fields; /* the fields' names, in order, divided by spaces */
} node_component_def_t;

enum
{
	NODE_COMP_TRANSFORM,
	NODE_COMP_INTERACTABLE,
	NODE_COMP_JOINT,
	NODE_COMP_MODEL,
	NODE_COMP_GEOMETRY,
	NODE_COMP_BODY,
	NODE_COMP_COUNT
};

static const node_component_def_t node_component_defs[NODE_COMP_COUNT] = {
	{"NodeTransform", "vvf", "origin angles scale"},
	{"NodeInteractable", "ssf", "kind prompt strength"},
	{"NodeJoint", "fvvffffff", "joint axis anchor lower upper limited mass damping stop"},
	{"NodeModel", "svv", "path mins maxs"},
	{"NodeGeometry", "s", "ref"},
	{"NodeBody", "ffvvvv", "body state pivot axis mins maxs"},
};

/* NodeJoint.joint */
#define NODE_JOINT_REVOLUTE	 0
#define NODE_JOINT_PRISMATIC 1
#define NODE_JOINT_FIXED	 2

/* NodeJoint.stop: how walking into the body stops the player. */
#define NODE_STOP_OFF	 0 /* pushed, and does not stop the player */
#define NODE_STOP_ALWAYS 1 /* a wall */
#define NODE_STOP_LIMITS 2 /* a wall only when the push would drive it past a limit */

/* NodeBody.state */
#define NODE_BODY_WAITING 0 /* described: no body yet, or it was lost and is made again */
#define NODE_BODY_BOUND	  1 /* moved by Box3D body number `body` */
#define NODE_BODY_FAILED  2 /* could not be made: not tried again */

typedef int32_t node_string_t; /* a string of the server's game code, as an entity's string field holds it */

typedef struct
{
	float origin[3], angles[3]; /* where the node was placed, in the world; the entity's own origin is where it is now */
	float scale;
} node_transform_t;

typedef struct
{
	node_string_t kind, prompt;
	float		  strength;
} node_interactable_t;

typedef struct
{
	float joint;	   /* NODE_JOINT_* */
	float axis[3];	   /* in the world */
	float anchor[3];   /* the pivot's offset from the node's origin */
	float lower, upper; /* degrees for a revolute joint, units for a prismatic one */
	float limited;	   /* the limits are used */
	float mass, damping; /* 0: the server's default */
	float stop;		   /* NODE_STOP_*: 0 pushed, 1 always a wall, 2 a wall only into a limit. A fixed joint always stops */
} node_joint_t;

typedef struct
{
	node_string_t path;
	float		  mins[3], maxs[3];
} node_model_t;

typedef struct
{
	node_string_t ref;
} node_geometry_t;

typedef struct
{
	float body;	   /* the Box3D body, when state is NODE_BODY_BOUND */
	float state;   /* NODE_BODY_* */
	float pivot[3]; /* in the world */
	float axis[3];	/* in the world, unit length */
	float mins[3], maxs[3]; /* the body's box about the entity's origin */
} node_body_t;

#endif
