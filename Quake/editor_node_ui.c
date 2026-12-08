/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Minimal UI stub for the node hierarchy and component list. */
#include "quakedef.h"
#include "editor_node.h"

static editor_document_t node_doc;

void EditorNodeUI_Init (void)
{
	EditorNode_Init (&node_doc);
}

void EditorNodeUI_DrawHierarchy (void)
{
	Con_Printf ("Nodes: %zu\n", node_doc.num_nodes);
	for (size_t i = 0; i < node_doc.num_nodes; ++i)
	{
		editor_node_t *n = &node_doc.nodes[i];
		Con_Printf ("  [%u] %s (parent %u, %zu comps)\n",
			n->id, n->name ? n->name : "(unnamed)", n->parent, n->num_components);
	}
}

/* Place a free point entity anywhere (not tied to worldspawn). */
editor_node_id_t EditorNodeUI_PlacePoint (const char *name, const float origin[3], editor_node_id_t parent)
{
	return EditorNode_CreatePoint (&node_doc, name, origin, parent);
}

/* Attach an Interactable + PhysicsJoint to any node. */
bool EditorNodeUI_MakeGrabbable (editor_node_id_t id, editor_joint_type_t joint_type)
{
	editor_node_t *node = EditorNode_Get (&node_doc, id);
	if (!node) return false;
	editor_comp_interactable_t inter = { .type = "grab", .strength = 1.0f };
	q_strlcpy (inter.prompt, "Open", sizeof (inter.prompt));
	EditorNode_AddComponent (node, EDITOR_COMP_INTERACTABLE, &inter, sizeof (inter));
	editor_comp_physics_joint_t joint = { .type = joint_type, .mass = 60.0f, .damping = 0.2f };
	joint.axis[2] = 1.0f;
	return EditorNode_AddComponent (node, EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
}
