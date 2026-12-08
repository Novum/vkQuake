/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Minimal inspector surface for the node document.
 * Call from the existing editor UI when a node is selected. */
#include "quakedef.h"
#include "editor_node.h"

static editor_document_t *insp_doc;
static editor_node_id_t insp_selected;

void EditorNodeInspector_SetDocument (editor_document_t *doc)
{
	insp_doc = doc;
}

void EditorNodeInspector_Select (editor_node_id_t id)
{
	insp_selected = id;
}

void EditorNodeInspector_Draw (void)
{
	if (!insp_doc) return;
	Con_Printf ("--- Node Inspector ---\n");
	for (size_t i = 0; i < insp_doc->num_nodes; ++i)
	{
		editor_node_t *n = &insp_doc->nodes[i];
		const char *mark = (n->id == insp_selected) ? ">" : " ";
		Con_Printf ("%s [%u] %s\n", mark, n->id, n->name ? n->name : "(unnamed)");
		if (n->id == insp_selected)
		{
			for (size_t c = 0; c < n->num_components; ++c)
			{
				const char *tname = "?";
				switch (n->components[c].type)
				{
				case EDITOR_COMP_TRANSFORM: tname = "Transform"; break;
				case EDITOR_COMP_INTERACTABLE: tname = "Interactable"; break;
				case EDITOR_COMP_PHYSICS_JOINT: tname = "PhysicsJoint"; break;
				default: break;
				}
				Con_Printf ("    - %s\n", tname);
			}
		}
	}
}

/* Quick actions for the selected node. */
void EditorNodeInspector_AddInteractable (void)
{
	if (!insp_doc || insp_selected == EDITOR_NODE_NONE) return;
	editor_node_t *n = EditorNode_Get (insp_doc, insp_selected);
	if (!n) return;
	editor_comp_interactable_t it = { .type = "grab", .strength = 1.0f };
	q_strlcpy (it.prompt, "Use", sizeof (it.prompt));
	EditorNode_AddComponent (n, EDITOR_COMP_INTERACTABLE, &it, sizeof (it));
}

void EditorNodeInspector_AddJoint (void)
{
	if (!insp_doc || insp_selected == EDITOR_NODE_NONE) return;
	editor_node_t *n = EditorNode_Get (insp_doc, insp_selected);
	if (!n) return;
	editor_comp_physics_joint_t j = { .type = EDITOR_JOINT_REVOLUTE, .mass = 50.0f };
	j.axis[2] = 1.0f;
	EditorNode_AddComponent (n, EDITOR_COMP_PHYSICS_JOINT, &j, sizeof (j));
}

