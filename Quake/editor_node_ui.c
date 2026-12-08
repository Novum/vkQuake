/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Minimal UI stub for the node hierarchy and component list.
 * Hooks into the existing editor later. */
#include "quakedef.h"
#include "editor_node.h"

static editor_document_t node_doc;

void EditorNodeUI_Init (void)
{
	EditorNode_Init (&node_doc);
}

void EditorNodeUI_DrawHierarchy (void)
{
	/* Placeholder: print hierarchy to console for now. */
	Con_Printf ("Nodes: %zu\n", node_doc.num_nodes);
	for (size_t i = 0; i < node_doc.num_nodes; ++i)
	{
		editor_node_t *n = &node_doc.nodes[i];
		Con_Printf ("  [%u] %s (parent %u, %zu comps)\n",
			n->id, n->name ? n->name : "(unnamed)", n->parent, n->num_components);
	}
}

editor_node_id_t EditorNodeUI_Create (const char *name, editor_node_id_t parent)
{
	return EditorNode_Create (&node_doc, name, parent);
}

bool EditorNodeUI_AddPhysicsJoint (editor_node_id_t id, editor_joint_type_t type)
{
	editor_node_t *node = EditorNode_Get (&node_doc, id);
	if (!node) return false;
	editor_comp_physics_joint_t joint = { .type = type, .mass = 50.0f };
	return EditorNode_AddComponent (node, EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
}
