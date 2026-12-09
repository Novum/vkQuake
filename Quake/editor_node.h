/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Editor document: nodes with hierarchy and attachable components.
 * Entity is an ID. Nothing is mandatory. Hierarchy is a relation. */

#ifndef QUIVER_EDITOR_NODE_H
#define QUIVER_EDITOR_NODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t editor_node_id_t;
#define EDITOR_NODE_NONE 0

/* Component type identifier. */
typedef enum
{
	EDITOR_COMP_NONE = 0,
	EDITOR_COMP_TRANSFORM,
	EDITOR_COMP_INTERACTABLE,
	EDITOR_COMP_PHYSICS_JOINT,
	EDITOR_COMP_MODEL,
	EDITOR_COMP_GEOMETRY,
	EDITOR_COMP_COUNT
} editor_component_type_t;

/* Conventions for the components, shared by the editor, the JSON file and
 * the server (sv_node_loader.c). Lengths are Quake units, angles degrees.
 *
 *  Transform (optional): origin and angles are in the WORLD, not relative to
 *    the parent: hierarchy is a relation between nodes (editor_node_t.parent),
 *    not a transform chain. scale is stored and round-trips but the server
 *    does not use it yet. Default: origin 0, angles 0, scale 1.
 *  Interactable: `type` ("grab", "use", "toggle", ...) is the interaction, JSON
 *    key "kind". Default: "grab", no prompt, strength 1.
 *  PhysicsJoint: `type` is revolute, prismatic or fixed (JSON key "joint").
 *    axis and anchor are in the WORLD: axis is the direction the joint turns
 *    (revolute) or slides (prismatic) about, any length but not zero; the
 *    pivot is origin_of_node + anchor, so anchor is an OFFSET from the node's
 *    Transform origin. limits are {lower, upper} away from the pose the body
 *    starts in, in DEGREES (-180..180) for a revolute joint and in game UNITS
 *    (any ordered pair) for a prismatic one; a fixed joint ignores them.
 *    They are used only if enable_limit is set, and 0/0 means no limit. mass
 *    is kilograms, damping a second's decay of the body's speed (angular for
 *    a revolute joint, linear for a prismatic one); 0 for either means "the
 *    server's default" (50 kg, 1.0). stop_player is off by default: walking
 *    into the body pushes it and does not stop the player. "always" makes it
 *    a wall. "limits" stops the player only when that push would drive a
 *    hinge or a slider past a limit, and pushes it otherwise (a closed door
 *    still opens the way it can swing, and does not let you through the
 *    frame). A fixed joint always stops the player; stop_player is ignored
 *    for one. Default: revolute, axis (0,0,1),
 *    anchor 0, no limit.
 *    All three are made into bodies: a revolute joint is a hinge, a prismatic
 *    one a slider (the body moves along the axis only and does not turn), a
 *    fixed one a weld to the world (it stops the player; a grab takes hold of
 *    it and moves nothing). The grab applies a torque about the axis to a revolute
 *    joint and a force along it to a prismatic one.
 *  Model: `path` is a model to show (precached by the server if the file
 *    exists); mins and maxs are the box of the body, about the node's origin.
 *    A box that is not larger than 0 on every axis is "unsaid".
 *  Geometry: a REFERENCE to brush data that stays in the map, never the data.
 *    `ref` is "worldspawn", a brush model "*N", or the targetname of a brush
 *    or brush group made referencable (one func_wall, or the entity those
 *    brushes already were). The server finds that entity's model.
 * The body's box is, in order: the Model's bounds, the bounds of the model
 * the Model's path names, the Geometry's brush model, a 32-unit cube. */

/* Transform (optional). */
typedef struct
{
	float origin[3];
	float angles[3];
	float scale;
} editor_comp_transform_t;

/* Interactable. */
typedef struct
{
	char type[32];     /* "grab", "use", "toggle", ... */
	char prompt[64];
	float strength;    /* multiplier on player force */
} editor_comp_interactable_t;

/* Physics joint (revolute, prismatic, fixed, ...). */
typedef enum { EDITOR_JOINT_REVOLUTE, EDITOR_JOINT_PRISMATIC, EDITOR_JOINT_FIXED } editor_joint_type_t;
/* How walking into the body stops the player. A fixed joint ignores this. */
typedef enum { EDITOR_STOP_OFF = 0, EDITOR_STOP_ALWAYS = 1, EDITOR_STOP_LIMITS = 2 } editor_stop_mode_t;
typedef struct
{
	editor_joint_type_t type;
	float axis[3];
	float anchor[3];
	float limits[2];
	float damping;
	float mass;
	bool enable_limit;
	editor_stop_mode_t stop_player; /* off: pushed. always: a wall. limits: a wall only into a stop */
} editor_comp_physics_joint_t;

/* Model: what is shown and the box of the body. */
typedef struct
{
	char path[128];
	float mins[3];
	float maxs[3];
} editor_comp_model_t;

/* Geometry: a reference to brush data in the map, never the data. */
typedef struct
{
	char ref[64];
} editor_comp_geometry_t;

/* A component a map's QuiverScript declares (component Spin { ... }), kept
 * beside the built-in ones: a node may have several, so they are not another
 * value of editor_component_type_t (one of each of those). A field's kind is
 * f float, b bool, v vector, e entity (a targetname, or nothing for the
 * world) or s string. The map's script says which exist; a file may still
 * carry one the script does not name yet, and it is kept. */
#define EDITOR_SCRIPT_NAME	 32
#define EDITOR_SCRIPT_TEXT	 128
#define EDITOR_SCRIPT_FIELDS 32
#define EDITOR_SCRIPT_MAX	 32

typedef struct
{
	char  name[EDITOR_SCRIPT_NAME];
	char  kind;
	float number;
	float vector[3];
	char  text[EDITOR_SCRIPT_TEXT];
} editor_script_field_value_t;

typedef struct
{
	char						  name[EDITOR_SCRIPT_NAME];
	editor_script_field_value_t *fields;
	size_t						  num_fields;
} editor_script_instance_t;

/* The component of a type as it is when a file says nothing of it. */
void EditorNode_DefaultComponent (editor_component_type_t type, void *out, size_t size);
size_t EditorNode_ComponentSize (editor_component_type_t type);

/* Generic component storage. */
typedef struct
{
	editor_component_type_t type;
	void *data;
} editor_component_t;

typedef struct editor_node_s
{
	editor_node_id_t id;
	char *name;
	editor_node_id_t parent;
	editor_node_id_t *children;
	size_t num_children;
	editor_component_t		 *components;
	size_t					  num_components;
	editor_script_instance_t *scripts;
	size_t					  num_scripts;
} editor_node_t;

typedef struct
{
	editor_node_t *nodes;
	size_t num_nodes;
	editor_node_id_t next_id;
} editor_document_t;

void EditorNode_Init (editor_document_t *doc);
void EditorNode_Free (editor_document_t *doc);

editor_node_id_t EditorNode_Create (editor_document_t *doc, const char *name, editor_node_id_t parent);
/* Free point entity with only a Transform, placed at origin (or zero). */
editor_node_id_t EditorNode_CreatePoint (editor_document_t *doc, const char *name, const float origin[3], editor_node_id_t parent);
bool EditorNode_Destroy (editor_document_t *doc, editor_node_id_t id);
editor_node_t *EditorNode_Get (editor_document_t *doc, editor_node_id_t id);

bool EditorNode_AddComponent (editor_node_t *node, editor_component_type_t type, const void *data, size_t size);
bool EditorNode_RemoveComponent (editor_node_t *node, editor_component_type_t type);
void *EditorNode_GetComponent (const editor_node_t *node, editor_component_type_t type);

/* A script component, by the name the script declares. Add fails if the node
 * has one of that name already, or the name is not an identifier. SetField
 * makes the field if the component has it not, and refuses a component the
 * node has not got. CopyScripts is a deep copy, for a template. */
editor_script_instance_t	   *EditorNode_FindScript (const editor_node_t *node, const char *name);
bool							EditorNode_AddScript (editor_node_t *node, const char *name);
bool							EditorNode_RemoveScript (editor_node_t *node, const char *name);
bool							EditorNode_SetScriptField (editor_node_t *node, const char *component, const char *field, char kind, float number, const float vector[3], const char *text);
const editor_script_field_value_t *EditorNode_ScriptField (const editor_node_t *node, const char *component, const char *field);
bool							EditorNode_CopyScripts (editor_node_t *to, const editor_node_t *from);

/* Hierarchy helpers. */
bool EditorNode_SetParent (editor_document_t *doc, editor_node_id_t id, editor_node_id_t parent);

/* Serialization (JSON for the editor format, version 2; see editor_node.c
 * for the schema). Parse reads version 1 files, that have only each
 * component's type, and any file with keys missing (they keep their defaults)
 * or unknown (ignored). It fills `doc` (which it initialises: free a used one
 * first) and returns false, leaving `doc` empty, if the text is not a
 * node document. Serialize's `*out` is malloc'd. */
bool EditorNode_Serialize (const editor_document_t *doc, char **out, size_t *out_length);
bool EditorNode_Parse (editor_document_t *doc, const char *text, size_t length);

#endif
