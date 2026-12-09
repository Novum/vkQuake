/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's shared node document. See editor_node_ui.h. */
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#include <string.h>

static editor_document_t node_doc;
static bool				 node_ready, node_dirty;

typedef struct
{
	editor_node_id_t id;
	float			 before[3], after[3];
} node_move_t;
/* The undo and redo logs hold the order of the steps, oldest first; a node
 * step's detail is in the move stack of the same side. Each has room for as
 * many steps as the map's history, so a map step in the log always has its
 * snapshot in the editor. */
typedef struct
{
	unsigned char kind[EDITOR_NODE_HISTORY];
	int			  count;
} node_log_t;
static node_log_t  node_undo_log, node_redo_log;
static node_move_t node_undo_moves[EDITOR_NODE_HISTORY], node_redo_moves[EDITOR_NODE_HISTORY];
static int		   node_undo_move_count, node_redo_move_count;

static void NodeLog_Push (node_log_t *log, editor_history_kind_t kind)
{
	if (log->count == EDITOR_NODE_HISTORY)
	{
		memmove (&log->kind[0], &log->kind[1], EDITOR_NODE_HISTORY - 1);
		--log->count;
	}
	log->kind[log->count++] = (unsigned char)kind;
}
static void NodeMoves_Push (node_move_t *moves, int *count, const node_move_t *move)
{
	if (*count == EDITOR_NODE_HISTORY)
	{
		memmove (&moves[0], &moves[1], (EDITOR_NODE_HISTORY - 1) * sizeof (*moves));
		--*count;
	}
	moves[(*count)++] = *move;
}
void EditorNodeUI_HistoryClear (void)
{
	node_undo_log.count = node_redo_log.count = 0;
	node_undo_move_count = node_redo_move_count = 0;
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

bool EditorNodeUI_MoveOrigin (editor_node_id_t id, const float origin[3])
{
	EditorNodeUI_Init ();
	const editor_node_t			  *node = EditorNode_Get (&node_doc, id);
	const editor_comp_transform_t *xf = node && origin ? EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) : NULL;
	if (!xf) return false;
	node_move_t move = {.id = id};
	memcpy (move.before, xf->origin, sizeof (move.before));
	memcpy (move.after, origin, sizeof (move.after));
	if (!memcmp (move.before, move.after, sizeof (move.before))) return true;
	EditorNodeUI_SetOrigin (id, origin);
	node_redo_log.count = node_redo_move_count = 0;
	NodeLog_Push (&node_undo_log, EDITOR_HISTORY_NODE);
	NodeMoves_Push (node_undo_moves, &node_undo_move_count, &move);
	return true;
}

void EditorNodeUI_HistoryMapStep (void)
{
	node_redo_log.count = node_redo_move_count = 0;
	NodeLog_Push (&node_undo_log, EDITOR_HISTORY_MAP);
}

editor_history_kind_t EditorNodeUI_HistoryPop (bool redo, editor_node_id_t *node)
{
	EditorNodeUI_Init ();
	node_log_t	*from = redo ? &node_redo_log : &node_undo_log, *to = redo ? &node_undo_log : &node_redo_log;
	node_move_t *from_moves = redo ? node_redo_moves : node_undo_moves, *to_moves = redo ? node_undo_moves : node_redo_moves;
	int			*from_count = redo ? &node_redo_move_count : &node_undo_move_count, *to_count = redo ? &node_undo_move_count : &node_redo_move_count;
	if (!from->count) return EDITOR_HISTORY_NONE;
	if (from->kind[from->count - 1] == EDITOR_HISTORY_NODE && !*from_count)
	{
		--from->count; /* a node step with no move: cannot be, but never go below zero */
		return EDITOR_HISTORY_NONE;
	}
	const editor_history_kind_t kind = (editor_history_kind_t)from->kind[--from->count];
	NodeLog_Push (to, kind);
	if (kind != EDITOR_HISTORY_NODE) return kind;
	/* the moves of the two sides pair with their logs' node steps, newest first */
	const node_move_t move = from_moves[--*from_count];
	NodeMoves_Push (to_moves, to_count, &move);
	EditorNodeUI_SetOrigin (move.id, redo ? move.after : move.before);
	if (node) *node = move.id;
	return kind;
}
