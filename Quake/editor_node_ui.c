/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's shared node document. See editor_node_ui.h. */
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#include <string.h>

static editor_document_t node_doc;
static bool				 node_ready, node_dirty;

void EditorNodeUI_Init (void)
{
	if (!node_ready)
	{
		EditorNode_Init (&node_doc);
		node_ready = true;
		node_dirty = false;
	}
	EditorNodeInspector_SetDocument (&node_doc);
}

void EditorNodeUI_Shutdown (void)
{
	EditorNodeInspector_SetDocument (NULL);
	if (node_ready) EditorNode_Free (&node_doc);
	node_ready = false;
	node_dirty = false;
}

editor_document_t *EditorNodeUI_Document (void)
{
	EditorNodeUI_Init ();
	return &node_doc;
}

void EditorNodeUI_Clear (void)
{
	EditorNodeUI_Init ();
	EditorNode_Free (&node_doc);
	EditorNode_Init (&node_doc);
	node_dirty = false;
	EditorNodeInspector_Select (EDITOR_NODE_NONE);
}

bool EditorNodeUI_SetText (const char *json, size_t length)
{
	EditorNodeUI_Init ();
	editor_document_t next;
	if (!EditorNode_Parse (&next, json, length))
	{
		EditorNode_Free (&next);
		return false;
	}
	EditorNode_Free (&node_doc);
	node_doc = next;
	node_dirty = false;
	EditorNodeInspector_Select (EDITOR_NODE_NONE);
	return true;
}

bool EditorNodeUI_GetText (char **out, size_t *length)
{
	EditorNodeUI_Init ();
	return EditorNode_Serialize (&node_doc, out, length);
}

bool EditorNodeUI_Dirty (void) { return node_ready && node_dirty; }
void EditorNodeUI_MarkDirty (void) { node_dirty = true; }
void EditorNodeUI_MarkSaved (void) { node_dirty = false; }

editor_node_id_t EditorNodeUI_PlacePoint (const char *name, const float origin[3], editor_node_id_t parent)
{
	EditorNodeUI_Init ();
	const editor_node_id_t id = EditorNode_CreatePoint (&node_doc, name, origin, parent);
	if (id == EDITOR_NODE_NONE) return id;
	node_dirty = true;
	EditorNodeInspector_Select (id);
	return id;
}

bool EditorNodeUI_MakeGrabbable (editor_node_id_t id, editor_joint_type_t joint_type)
{
	EditorNodeUI_Init ();
	editor_node_t *node = EditorNode_Get (&node_doc, id);
	if (!node || EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE) || EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT)) return false;
	editor_comp_interactable_t inter;
	EditorNode_DefaultComponent (EDITOR_COMP_INTERACTABLE, &inter, sizeof (inter));
	editor_comp_physics_joint_t joint;
	EditorNode_DefaultComponent (EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
	joint.type = joint_type;
	if (!EditorNode_AddComponent (node, EDITOR_COMP_INTERACTABLE, &inter, sizeof (inter))) return false;
	if (!EditorNode_AddComponent (node, EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint)))
	{
		EditorNode_RemoveComponent (node, EDITOR_COMP_INTERACTABLE);
		return false;
	}
	node_dirty = true;
	return true;
}

bool EditorNodeUI_SetOrigin (editor_node_id_t id, const float origin[3])
{
	EditorNodeUI_Init ();
	editor_node_t			*node = EditorNode_Get (&node_doc, id);
	editor_comp_transform_t *xf = node && origin ? EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) : NULL;
	if (!xf) return false;
	if (memcmp (xf->origin, origin, sizeof (xf->origin)))
	{
		memcpy (xf->origin, origin, sizeof (xf->origin));
		node_dirty = true;
	}
	return true;
}
