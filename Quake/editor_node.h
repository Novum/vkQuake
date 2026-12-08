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
typedef struct
{
	editor_joint_type_t type;
	float axis[3];
	float anchor[3];
	float limits[2];
	float damping;
	float mass;
} editor_comp_physics_joint_t;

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
	editor_component_t *components;
	size_t num_components;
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

/* Hierarchy helpers. */
bool EditorNode_SetParent (editor_document_t *doc, editor_node_id_t id, editor_node_id_t parent);

/* Serialization (JSON for the editor format). */
bool EditorNode_Serialize (const editor_document_t *doc, char **out, size_t *out_length);
bool EditorNode_Parse (editor_document_t *doc, const char *text, size_t length);

#endif
