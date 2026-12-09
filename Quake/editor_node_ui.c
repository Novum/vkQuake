/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's shared node document. See editor_node_ui.h. */
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#include "editor_node_fields.h"
#include "editor_node_template.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static editor_document_t node_doc;
static bool				 node_ready, node_dirty;

/* A node step of the undo history: a move (a node's origin before and
 * after, cheap) or any other change (the whole document's text before and
 * after; the document is small). Undo and redo select the node of the step. */
typedef struct
{
	bool			 whole; /* the document's text, else a move */
	editor_node_id_t id;	/* moved, or selected after the change */
	float			 before[3], after[3];
	char			*text_before, *text_after;
} node_step_t;
/* The undo and redo logs hold the order of the steps of both kinds, map and
 * node, oldest first; a node step's detail is in the step stack of the same
 * side. Each has room for as many steps as the map's history, so a map step
 * in the log always has its snapshot in the editor. */
typedef struct
{
	unsigned char kind[EDITOR_NODE_HISTORY];
	int			  count;
} node_log_t;
static node_log_t  node_undo_log, node_redo_log;
static node_step_t node_undo_steps[EDITOR_NODE_HISTORY], node_redo_steps[EDITOR_NODE_HISTORY];
static int		   node_undo_step_count, node_redo_step_count;

static void NodeStep_Free (node_step_t *step)
{
	free (step->text_before);
	free (step->text_after);
	memset (step, 0, sizeof (*step));
}
static void NodeLog_Push (node_log_t *log, editor_history_kind_t kind)
{
	if (log->count == EDITOR_NODE_HISTORY)
	{
		memmove (&log->kind[0], &log->kind[1], EDITOR_NODE_HISTORY - 1);
		--log->count;
	}
	log->kind[log->count++] = (unsigned char)kind;
}
/* Takes the step (its texts too). */
static void NodeSteps_Push (node_step_t *steps, int *count, node_step_t *step)
{
	if (*count == EDITOR_NODE_HISTORY)
	{
		NodeStep_Free (&steps[0]);
		memmove (&steps[0], &steps[1], (EDITOR_NODE_HISTORY - 1) * sizeof (*steps));
		--*count;
	}
	steps[(*count)++] = *step;
	memset (step, 0, sizeof (*step));
}
static void NodeSteps_Clear (node_step_t *steps, int *count)
{
	while (*count) NodeStep_Free (&steps[--*count]);
}
void EditorNodeUI_HistoryClear (void)
{
	node_undo_log.count = node_redo_log.count = 0;
	NodeSteps_Clear (node_undo_steps, &node_undo_step_count);
	NodeSteps_Clear (node_redo_steps, &node_redo_step_count);
}
/* A new step: nothing can be redone any more. */
static bool NodeUI_EndStep (char *before, editor_node_id_t shown);
static void NodeHistory_Record (node_step_t *step)
{
	node_redo_log.count = 0;
	NodeSteps_Clear (node_redo_steps, &node_redo_step_count);
	NodeLog_Push (&node_undo_log, EDITOR_HISTORY_NODE);
	NodeSteps_Push (node_undo_steps, &node_undo_step_count, step);
}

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
	EditorNodeUI_HistoryClear ();
}

editor_document_t *EditorNodeUI_Document (void)
{
	EditorNodeUI_Init ();
	return &node_doc;
}

bool EditorNodeUI_IsDocument (const editor_document_t *doc) { return node_ready && doc == &node_doc; }

void EditorNodeUI_Clear (void)
{
	EditorNodeUI_Init ();
	EditorNode_Free (&node_doc);
	EditorNode_Init (&node_doc);
	node_dirty = false;
	EditorNodeUI_HistoryClear ();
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
	EditorNodeUI_HistoryClear ();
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

void EditorNodeUI_UniqueName (char *out, size_t size)
{
	EditorNodeUI_Init ();
	for (unsigned n = (unsigned)node_doc.num_nodes + 1;; ++n)
	{
		snprintf (out, size, "node_%u", n);
		bool used = false;
		for (size_t i = 0; i < node_doc.num_nodes && !used; ++i) used = node_doc.nodes[i].name && !strcmp (node_doc.nodes[i].name, out);
		if (!used) return;
	}
}

editor_node_id_t EditorNodeUI_PlaceTemplate (const char *name, const char *text, size_t length, const float origin[3], editor_node_id_t parent)
{
	EditorNodeUI_Init ();
	char				  *before = EditorNodeUI_BeginStep ();
	const editor_node_id_t id = EditorNodeTemplate_Place (&node_doc, name, text, length, origin, parent);
	if (id != EDITOR_NODE_NONE) EditorNodeInspector_Select (id);
	EditorNodeUI_EndStep (before);
	return id;
}

editor_node_id_t EditorNodeUI_PlacePoint (const char *name, const float origin[3], editor_node_id_t parent)
{
	EditorNodeUI_Init ();
	char				  *before = EditorNodeUI_BeginStep ();
	const editor_node_id_t id = EditorNode_CreatePoint (&node_doc, name, origin, parent);
	if (id != EDITOR_NODE_NONE) EditorNodeInspector_Select (id);
	EditorNodeUI_EndStep (before);
	return id;
}

bool EditorNodeUI_MakeGrabbable (editor_node_id_t id, editor_joint_type_t joint_type)
{
	EditorNodeUI_Init ();
	char *before = EditorNodeUI_BeginStep ();
	const bool made = EditorNodeUI_AddGrabbable (id, joint_type);
	NodeUI_EndStep (before, id);
	return made;
}

bool EditorNodeUI_AddGrabbable (editor_node_id_t id, editor_joint_type_t joint_type)
{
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

bool EditorNodeUI_MoveOrigin (editor_node_id_t id, const float origin[3])
{
	EditorNodeUI_Init ();
	const editor_node_t			  *node = EditorNode_Get (&node_doc, id);
	const editor_comp_transform_t *xf = node && origin ? EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) : NULL;
	if (!xf) return false;
	node_step_t step = {.id = id};
	memcpy (step.before, xf->origin, sizeof (step.before));
	memcpy (step.after, origin, sizeof (step.after));
	if (!memcmp (step.before, step.after, sizeof (step.before))) return true;
	EditorNodeUI_SetOrigin (id, origin);
	NodeHistory_Record (&step);
	return true;
}

char *EditorNodeUI_BeginStep (void)
{
	char  *text = NULL;
	size_t length;
	EditorNodeUI_Init ();
	return EditorNode_Serialize (&node_doc, &text, &length) ? text : NULL;
}

/* A whole step whose undo and redo show the node `shown`. */
static bool NodeUI_EndStep (char *before, editor_node_id_t shown)
{
	char  *after = NULL;
	size_t length;
	if (!before || !EditorNode_Serialize (&node_doc, &after, &length) || !strcmp (before, after))
	{
		free (before);
		free (after);
		return false;
	}
	node_dirty = true;
	node_step_t step = {.whole = true, .id = shown, .text_before = before, .text_after = after};
	NodeHistory_Record (&step);
	return true;
}

/* undo and redo show the node selected when the change was made */
bool EditorNodeUI_EndStep (char *before) { return NodeUI_EndStep (before, EditorNodeInspector_Selected ()); }

bool EditorNodeUI_SetField (editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size, char *note, size_t note_size)
{
	char *before = EditorNodeUI_BeginStep ();
	const bool ok = EditorNodeFields_Set (&node_doc, id, key, text, error, error_size, note, note_size);
	NodeUI_EndStep (before, id);
	return ok;
}

/* The document as a step's text has it, keeping the history. */
static bool NodeUI_Restore (const char *text)
{
	editor_document_t next;
	if (!text || !EditorNode_Parse (&next, text, strlen (text)))
	{
		EditorNode_Free (&next);
		return false;
	}
	EditorNode_Free (&node_doc);
	node_doc = next;
	return true;
}

void EditorNodeUI_HistoryMapStep (void)
{
	node_redo_log.count = 0;
	NodeSteps_Clear (node_redo_steps, &node_redo_step_count);
	NodeLog_Push (&node_undo_log, EDITOR_HISTORY_MAP);
}

editor_history_kind_t EditorNodeUI_HistoryPop (bool redo, editor_node_id_t *node)
{
	EditorNodeUI_Init ();
	node_log_t	*from = redo ? &node_redo_log : &node_undo_log, *to = redo ? &node_undo_log : &node_redo_log;
	node_step_t *from_steps = redo ? node_redo_steps : node_undo_steps, *to_steps = redo ? node_undo_steps : node_redo_steps;
	int			*from_count = redo ? &node_redo_step_count : &node_undo_step_count, *to_count = redo ? &node_undo_step_count : &node_redo_step_count;
	if (!from->count) return EDITOR_HISTORY_NONE;
	if (from->kind[from->count - 1] == EDITOR_HISTORY_NODE && !*from_count)
	{
		--from->count; /* a node step with no detail: cannot be, but never go below zero */
		return EDITOR_HISTORY_NONE;
	}
	const editor_history_kind_t kind = (editor_history_kind_t)from->kind[--from->count];
	NodeLog_Push (to, kind);
	if (kind != EDITOR_HISTORY_NODE) return kind;
	/* the steps of the two sides pair with their logs' node steps, newest first */
	node_step_t step = from_steps[--*from_count];
	memset (&from_steps[*from_count], 0, sizeof (step));
	editor_node_id_t shown = step.id;
	if (step.whole) NodeUI_Restore (redo ? step.text_after : step.text_before);
	else EditorNodeUI_SetOrigin (step.id, redo ? step.after : step.before);
	node_dirty = true;
	if (!EditorNode_Get (&node_doc, shown)) shown = EDITOR_NODE_NONE; /* an undone creation */
	EditorNodeInspector_Select (shown);
	NodeSteps_Push (to_steps, to_count, &step);
	if (node) *node = shown;
	return kind;
}

bool EditorNodeUI_DeleteNode (editor_node_id_t id)
{
	char *before = EditorNodeUI_BeginStep ();
	if (!EditorNode_Destroy (&node_doc, id))
	{
		free (before);
		return false;
	}
	if (EditorNodeInspector_Selected () == id) EditorNodeInspector_Select (EDITOR_NODE_NONE);
	NodeUI_EndStep (before, id);
	return true;
}

bool EditorNodeUI_RemoveComponent (editor_node_id_t id, editor_component_type_t type)
{
	EditorNodeUI_Init ();
	editor_node_t *node = EditorNode_Get (&node_doc, id);
	if (!node || !EditorNode_GetComponent (node, type)) return false;
	char *before = EditorNodeUI_BeginStep ();
	EditorNode_RemoveComponent (node, type);
	NodeUI_EndStep (before, id);
	return true;
}

bool EditorNodeUI_RemoveScript (editor_node_id_t id, const char *name)
{
	EditorNodeUI_Init ();
	editor_node_t *node = EditorNode_Get (&node_doc, id);
	if (!node || !EditorNode_FindScript (node, name)) return false;
	char *before = EditorNodeUI_BeginStep ();
	EditorNode_RemoveScript (node, name);
	NodeUI_EndStep (before, id);
	return true;
}
