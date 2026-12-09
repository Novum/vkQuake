/* The editor's shared node document: one document for the editor, the
 * inspector and the save path; points placed and made grabbable with the
 * components' defaults, selected by id or name, marked changed and unchanged,
 * read from and written to nodes.json text, and shown as the panel's lines. */
#include "editor_node_inspector.h"
#include "editor_node_ui.h"
#include "editor_node_fields.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...)                                    \
	do                                                      \
	{                                                       \
		if (!(cond))                                        \
		{                                                   \
			++failures;                                     \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__);    \
			printf (__VA_ARGS__);                           \
			printf ("\n");                                  \
		}                                                   \
	} while (0)

static char lines[EDITOR_NODE_LINES][EDITOR_NODE_LINE_SIZE];

static bool Shows (size_t count, const char *text)
{
	for (size_t i = 0; i < count; ++i)
		if (strstr (lines[i], text)) return true;
	return false;
}

static void TestShared (void)
{
	EditorNodeUI_Init ();
	editor_document_t *doc = EditorNodeUI_Document ();
	CHECK (doc && doc == EditorNodeUI_Document (), "one document");
	CHECK (doc->num_nodes == 0 && !EditorNodeUI_Dirty (), "empty and unchanged");
	CHECK (EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES) == 0, "no nodes, no panel");
	CHECK (!EditorNodeInspector_AddInteractable () && !EditorNodeInspector_AddJoint (), "nothing selected, nothing added");

	const float at[3] = {10, 20, 30};
	const editor_node_id_t door = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	CHECK (door && doc->num_nodes == 1 && EditorNodeInspector_Selected () == door, "placed in the shared document, and selected");
	CHECK (EditorNodeUI_Dirty (), "placing changes it");
	CHECK (EditorNodeUI_Document () == doc && EditorNodeInspector_Selected () == door, "asking for the document keeps the selection");

	EditorNodeUI_MarkSaved ();
	CHECK (!EditorNodeUI_Dirty (), "saved");
	CHECK (EditorNodeInspector_AddInteractable () && EditorNodeUI_Dirty (), "an Interactable is added and the document is changed");
	const editor_comp_interactable_t *it = EditorNode_GetComponent (EditorNode_Get (doc, door), EDITOR_COMP_INTERACTABLE);
	CHECK (it && !strcmp (it->type, "grab") && it->strength == 1, "with the defaults");
	EditorNodeUI_MarkSaved ();
	CHECK (!EditorNodeInspector_AddInteractable () && !EditorNodeUI_Dirty (), "not twice, and a refusal changes nothing");
	CHECK (EditorNodeInspector_AddJoint () && EditorNodeUI_Dirty (), "a joint is added");
	const editor_comp_physics_joint_t *j = EditorNode_GetComponent (EditorNode_Get (doc, door), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (j && j->type == EDITOR_JOINT_REVOLUTE && j->axis[2] == 1 && !j->enable_limit, "with the defaults");

	size_t count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	CHECK (count >= 5 && Shows (count, "NODES 1 *") && Shows (count, "> [1] door") && Shows (count, "Transform  10 20 30") && Shows (count, "Interactable") &&
			   Shows (count, "PhysicsJoint  revolute"),
		"the panel shows the node and its components (%zu lines)", count);

	/* A node made grabbable at once; a second is refused. */
	const editor_node_id_t lever = EditorNodeUI_PlacePoint ("lever", NULL, door);
	CHECK (lever && doc->nodes[1].parent == door && doc->nodes[0].num_children == 1, "a child node is a relation");
	CHECK (EditorNodeUI_MakeGrabbable (lever, EDITOR_JOINT_PRISMATIC), "made grabbable");
	CHECK (!EditorNodeUI_MakeGrabbable (lever, EDITOR_JOINT_REVOLUTE), "not twice");
	CHECK (!EditorNodeUI_MakeGrabbable (99, EDITOR_JOINT_REVOLUTE), "not a node that is not there");
	j = EditorNode_GetComponent (EditorNode_Get (doc, lever), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (j && j->type == EDITOR_JOINT_PRISMATIC, "of the type asked");

	/* Selection by id and by name. */
	CHECK (EditorNodeInspector_SelectByText ("1") && EditorNodeInspector_Selected () == door, "by id");
	CHECK (EditorNodeInspector_SelectByText ("lever") && EditorNodeInspector_Selected () == lever, "by name");
	CHECK (!EditorNodeInspector_SelectByText ("nothing") && EditorNodeInspector_Selected () == lever, "no such node keeps the selection");
	CHECK (!EditorNodeInspector_SelectByName ("") && !EditorNodeInspector_SelectByName (NULL), "an empty name selects nothing");
	EditorNodeInspector_Select (77);
	CHECK (EditorNodeInspector_Selected () == EDITOR_NODE_NONE, "a node that is not there is not selected");
	count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	CHECK (Shows (count, "NODES 2") && !Shows (count, "Transform"), "nothing selected, only the list");

	/* What is written is what is read, into the same document. */
	char  *text;
	size_t length;
	CHECK (EditorNodeUI_GetText (&text, &length), "written");
	EditorNodeInspector_SelectByName ("lever");
	CHECK (EditorNodeUI_SetText (text, length), "read");
	CHECK (doc == EditorNodeUI_Document () && doc->num_nodes == 2 && !EditorNodeUI_Dirty () && EditorNodeInspector_Selected () == EDITOR_NODE_NONE,
		"into the shared document, unchanged, nothing selected");
	CHECK (EditorNode_GetComponent (EditorNode_Get (doc, lever), EDITOR_COMP_PHYSICS_JOINT) != NULL, "components came back");
	EditorNodeUI_MarkDirty ();
	CHECK (!EditorNodeUI_SetText ("{\"nodes\":[{", 11) && doc->num_nodes == 2 && EditorNodeUI_Dirty (), "text that is not a document replaces nothing");
	free (text);

	/* A map change empties it. */
	EditorNodeUI_Clear ();
	CHECK (doc->num_nodes == 0 && !EditorNodeUI_Dirty () && EditorNodeInspector_Selected () == EDITOR_NODE_NONE, "cleared");
	CHECK (EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES) == 0, "and the panel is gone");
}

static void TestPanelWindow (void)
{
	EditorNodeUI_Clear ();
	char name[16];
	for (int i = 0; i < 40; ++i)
	{
		snprintf (name, sizeof (name), "n%d", i);
		EditorNodeUI_PlacePoint (name, NULL, EDITOR_NODE_NONE);
	}
	size_t count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	CHECK (count <= EDITOR_NODE_LINES && Shows (count, "NODES 40") && Shows (count, "> [40] n39"), "many nodes show a window about the selected one");
	EditorNodeInspector_SelectByName ("n20");
	count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	CHECK (Shows (count, "> [21] n20") && Shows (count, "[19] n18") && Shows (count, "[23] n22") && !Shows (count, "n39"), "centred on the selection");
	/* Short buffers are filled, not overrun. */
	char two[2][EDITOR_NODE_LINE_SIZE];
	CHECK (EditorNodeInspector_Lines (two, 2) == 2, "at most `max` lines");
	EditorNodeUI_Clear ();
}

static void TestOwnDocument (void)
{
	/* The inspector works on any document it is given, and on none. */
	editor_document_t mine;
	EditorNode_Init (&mine);
	EditorNodeInspector_SetDocument (&mine);
	CHECK (EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES) == 0 && !EditorNodeInspector_AddJoint (), "an empty document of its own");
	EditorNodeInspector_SetDocument (NULL);
	CHECK (EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES) == 0 && EditorNodeInspector_Selected () == EDITOR_NODE_NONE && !EditorNodeInspector_SelectByName ("x"),
		"no document: nothing, and no crash");
	EditorNode_Free (&mine);
	EditorNodeUI_Init ();
}

/* Node moves in the undo history, in order with the map's steps. */
static float OriginX (editor_node_id_t id)
{
	const editor_comp_transform_t *xf = EditorNode_GetComponent (EditorNode_Get (EditorNodeUI_Document (), id), EDITOR_COMP_TRANSFORM);
	return xf ? xf->origin[0] : -9999;
}
static void TestHistory (void)
{
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	editor_node_id_t node = EDITOR_NODE_NONE;
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE && EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "empty");
	const float		 at[3] = {0, 0, 0};
	editor_node_id_t a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	editor_node_id_t b = EditorNodeUI_PlacePoint ("b", at, EDITOR_NODE_NONE);
	EditorNodeUI_HistoryClear (); /* placing is a step of its own, tested below */
	EditorNodeUI_MarkSaved ();
	float to[3] = {0, 0, 0};

	/* one move is one step, undone and redone, with the nodes marked changed */
	to[0] = 16;
	CHECK (EditorNodeUI_MoveOrigin (a, to) && OriginX (a) == 16 && EditorNodeUI_Dirty (), "moved");
	CHECK (EditorNodeUI_MoveOrigin (a, to) && EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == a && OriginX (a) == 0,
		"moving to where it is records nothing: one undo is the whole move");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "and that was the only step");
	EditorNodeUI_MarkSaved ();
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE && node == a && OriginX (a) == 16 && EditorNodeUI_Dirty (), "redone, changed");
	EditorNodeUI_MarkSaved ();
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && OriginX (a) == 0 && EditorNodeUI_Dirty (), "undone again, changed");

	/* in the order made among map steps: move a, map, move b, map */
	EditorNodeUI_Clear ();
	a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	b = EditorNodeUI_PlacePoint ("b", at, EDITOR_NODE_NONE);
	EditorNodeUI_HistoryClear ();
	to[0] = 8; EditorNodeUI_MoveOrigin (a, to);
	EditorNodeUI_HistoryMapStep ();
	to[0] = 24; EditorNodeUI_MoveOrigin (b, to);
	EditorNodeUI_HistoryMapStep ();
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_MAP, "last: a map step, for the editor");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == b && OriginX (b) == 0 && OriginX (a) == 8, "then b's move");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE && node == b && OriginX (b) == 24, "redo b's move first");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_MAP, "then the map's");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "nothing more to redo");
	/* back to the start */
	EditorNodeUI_HistoryPop (false, &node); EditorNodeUI_HistoryPop (false, &node);
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_MAP && EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == a && OriginX (a) == 0 &&
		EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "all the way back");

	/* a new step forgets what could be redone, of either kind */
	to[0] = 40; EditorNodeUI_MoveOrigin (a, to);
	EditorNodeUI_HistoryPop (false, &node);
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE, "redo is there");
	EditorNodeUI_HistoryPop (false, &node);
	EditorNodeUI_HistoryMapStep ();
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "a map step clears redo");
	EditorNodeUI_HistoryPop (false, &node);
	to[0] = 48; EditorNodeUI_MoveOrigin (a, to);
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "a move clears redo");

	/* a node without a Transform cannot be moved or recorded */
	editor_node_id_t bare = EditorNode_Create (EditorNodeUI_Document (), "bare", EDITOR_NODE_NONE);
	EditorNodeUI_Clear ();
	a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	bare = EditorNode_Create (EditorNodeUI_Document (), "bare", EDITOR_NODE_NONE);
	EditorNodeUI_HistoryClear ();
	CHECK (!EditorNodeUI_MoveOrigin (bare, to) && EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "no Transform, no step");

	/* only the newest EDITOR_NODE_HISTORY steps are kept, the rest of the log in step */
	EditorNodeUI_Clear ();
	a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	for (int i = 1; i <= EDITOR_NODE_HISTORY + 8; ++i) { to[0] = (float)i; EditorNodeUI_MoveOrigin (a, to); }
	int undone = 0;
	while (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE) ++undone;
	CHECK (undone == EDITOR_NODE_HISTORY && OriginX (a) == 8, "the newest %d: %d, at %g", EDITOR_NODE_HISTORY, undone, OriginX (a));
	while (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE) {}
	CHECK (OriginX (a) == EDITOR_NODE_HISTORY + 8, "and redone");

	/* a new document forgets it all */
	to[0] = 1; EditorNodeUI_MoveOrigin (a, to);
	EditorNodeUI_HistoryMapStep ();
	EditorNodeUI_Clear ();
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "cleared with the document");
	a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	to[0] = 2; EditorNodeUI_MoveOrigin (a, to);
	char *text; size_t length;
	CHECK (EditorNodeUI_GetText (&text, &length), "text");
	CHECK (EditorNodeUI_SetText (text, length) && EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "or read from text");
	free (text);
}

/* Each kind of node change is one undo step, in order with map steps:
 * placing a node, making it grabbable, adding a component from the panel,
 * setting a field, setting the parent. Undo and redo select the node and mark
 * the nodes changed; a refused or empty change is no step. */
static size_t NodeCount (void) { return EditorNodeUI_Document ()->num_nodes; }
static bool HasComponent (editor_node_id_t id, editor_component_type_t type)
{
	editor_node_t *node = EditorNode_Get (EditorNodeUI_Document (), id);
	return node && EditorNode_GetComponent (node, type);
}
static void TestStepKinds (void)
{
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	editor_node_id_t node = EDITOR_NODE_NONE;
	char			 error[160], note[96], value[64];
	const float		 at[3] = {0, 0, 0};

	/* placing */
	editor_node_id_t door = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	editor_node_id_t frame = EditorNodeUI_PlacePoint ("frame", at, EDITOR_NODE_NONE);
	EditorNodeUI_MarkSaved ();
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == EDITOR_NODE_NONE && NodeCount () == 1, "frame unplaced");
	CHECK (EditorNodeInspector_Selected () == EDITOR_NODE_NONE && EditorNodeUI_Dirty (), "nothing selected, changed");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE && node == frame && NodeCount () == 2 && EditorNodeInspector_Selected () == frame,
		"frame placed again, the same id, selected");

	/* a map step between */
	EditorNodeUI_HistoryMapStep ();

	/* made grabbable, and components added from the panel */
	CHECK (EditorNodeUI_MakeGrabbable (door, EDITOR_JOINT_REVOLUTE), "grabbable");
	EditorNodeInspector_Select (frame);
	CHECK (EditorNodeInspector_AddInteractable (), "interactable from the panel");
	CHECK (!EditorNodeInspector_AddInteractable (), "twice is refused");
	CHECK (EditorNodeInspector_AddJoint (), "joint from the panel");

	/* fields and the parent */
	CHECK (EditorNodeUI_SetField (door, "joint.axis", "1 0 0", error, sizeof (error), note, sizeof (note)), "axis");
	CHECK (EditorNodeUI_SetField (door, "parent", "frame", error, sizeof (error), note, sizeof (note)), "parent");
	CHECK (!EditorNodeUI_SetField (frame, "parent", "door", error, sizeof (error), note, sizeof (note)) && strstr (error, "loop"), "loop refused: %s", error);
	CHECK (!EditorNodeUI_SetField (door, "joint.mass", "-1", error, sizeof (error), note, sizeof (note)), "refused");
	CHECK (EditorNodeUI_SetField (door, "joint.mass", "0", error, sizeof (error), note, sizeof (note)), "the same value: no change");

	/* undo, newest first: parent, axis, joint, interactable, grabbable, map */
	EditorNodeUI_MarkSaved ();
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == door && EditorNode_Get (EditorNodeUI_Document (), door)->parent == 0,
		"parent undone");
	CHECK (EditorNodeUI_Dirty () && EditorNodeInspector_Selected () == door, "changed, door selected");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && EditorNodeFields_Get (EditorNodeUI_Document (), door, "joint.axis", value, sizeof (value)) &&
			   !strcmp (value, "0 0 1"),
		"axis undone: %s", value);
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == frame && !HasComponent (frame, EDITOR_COMP_PHYSICS_JOINT) &&
			   HasComponent (frame, EDITOR_COMP_INTERACTABLE),
		"panel joint undone");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && !HasComponent (frame, EDITOR_COMP_INTERACTABLE), "panel interactable undone");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && !HasComponent (door, EDITOR_COMP_INTERACTABLE) &&
			   !HasComponent (door, EDITOR_COMP_PHYSICS_JOINT),
		"grabbable undone in one step");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_MAP, "then the map's step");
	/* and all redone */
	for (int i = 0; i < 6; ++i) EditorNodeUI_HistoryPop (true, &node);
	CHECK (HasComponent (door, EDITOR_COMP_INTERACTABLE) && HasComponent (frame, EDITOR_COMP_PHYSICS_JOINT) &&
			   EditorNode_Get (EditorNodeUI_Document (), door)->parent == frame,
		"redone");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "nothing more");

	/* a move and a whole step together, then a new step clears redo */
	float to[3] = {64, 0, 0};
	EditorNodeUI_MoveOrigin (door, to);
	EditorNodeUI_SetField (door, "name", "gate", error, sizeof (error), note, sizeof (note));
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && EditorNodeInspector_SelectByName ("door"), "rename undone");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && EditorNodeFields_Get (EditorNodeUI_Document (), door, "origin", value, sizeof (value)) &&
			   !strcmp (value, "0 0 0"),
		"move undone");
	EditorNodeUI_SetField (door, "joint.damping", "2", error, sizeof (error), note, sizeof (note));
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NONE, "redo cleared");

	/* the cap: only the newest EDITOR_NODE_HISTORY whole steps */
	for (int i = 1; i <= EDITOR_NODE_HISTORY + 4; ++i)
	{
		snprintf (value, sizeof (value), "%d", i);
		EditorNodeUI_SetField (door, "joint.mass", value, error, sizeof (error), note, sizeof (note));
	}
	int undone = 0;
	while (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE) ++undone;
	CHECK (undone == EDITOR_NODE_HISTORY && EditorNodeFields_Get (EditorNodeUI_Document (), door, "joint.mass", value, sizeof (value)) && !strcmp (value, "4"),
		"%d undone, mass %s", undone, value);
	EditorNodeUI_Clear ();
}

/* Deleting a node and removing a component, each one undo step. A deleted
 * node's children take its parent; undoing brings the node back with its id
 * and everything it had. */
static bool IsChildOf (editor_node_id_t child, editor_node_id_t parent)
{
	editor_node_t *node = EditorNode_Get (EditorNodeUI_Document (), child);
	return node && node->parent == parent;
}
static void TestDeleteRemove (void)
{
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	editor_node_id_t node = EDITOR_NODE_NONE;
	char			 error[160], value[64];
	const float		 at[3] = {8, 0, 0};
	/* a - b - c, and a - d */
	editor_node_id_t a = EditorNodeUI_PlacePoint ("a", at, EDITOR_NODE_NONE);
	editor_node_id_t b = EditorNodeUI_PlacePoint ("b", at, a);
	editor_node_id_t c = EditorNodeUI_PlacePoint ("c", at, b);
	editor_node_id_t d = EditorNodeUI_PlacePoint ("d", at, a);
	EditorNodeUI_MakeGrabbable (b, EDITOR_JOINT_REVOLUTE);
	EditorNodeUI_SetField (b, "joint.axis", "0 1 0", error, sizeof (error), NULL, 0);
	EditorNodeUI_HistoryClear ();
	EditorNodeInspector_Select (c);
	editor_node_t *parent = EditorNode_Get (EditorNodeUI_Document (), a);
	const size_t  listed_before = parent->num_children;

	CHECK (EditorNodeUI_DeleteNode (b) && !EditorNode_Get (EditorNodeUI_Document (), b) && NodeCount () == 3, "b deleted");
	CHECK (IsChildOf (c, a) && IsChildOf (d, a), "b's child went up to a");
	parent = EditorNode_Get (EditorNodeUI_Document (), a);
	bool lists_c = false, lists_b = false;
	for (size_t i = 0; i < parent->num_children; ++i) { lists_c |= parent->children[i] == c; lists_b |= parent->children[i] == b; }
	CHECK (lists_c && !lists_b, "a lists c, not b");
	(void)listed_before;
	CHECK (EditorNodeInspector_Selected () == c, "another node stays selected");
	CHECK (!EditorNodeUI_DeleteNode (b) && !EditorNodeUI_DeleteNode (9999), "no such node: nothing done");

	/* undo: b back, same id, grabbable, axis, child */
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == b && EditorNode_Get (EditorNodeUI_Document (), b), "b back, selected");
	CHECK (HasComponent (b, EDITOR_COMP_INTERACTABLE) && HasComponent (b, EDITOR_COMP_PHYSICS_JOINT) && IsChildOf (b, a) && IsChildOf (c, b) &&
			   EditorNodeFields_Get (EditorNodeUI_Document (), b, "joint.axis", value, sizeof (value)) && !strcmp (value, "0 1 0"),
		"as it was");
	parent = EditorNode_Get (EditorNodeUI_Document (), a);
	CHECK (parent->num_children == listed_before, "a's list as it was");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "one step");
	CHECK (EditorNodeUI_HistoryPop (true, &node) == EDITOR_HISTORY_NODE && !EditorNode_Get (EditorNodeUI_Document (), b) && IsChildOf (c, a), "redone");
	EditorNodeUI_HistoryPop (false, &node);

	/* deleting a root: its children become roots */
	editor_node_id_t e = EditorNodeUI_PlacePoint ("e", at, b);
	EditorNodeUI_HistoryClear ();
	CHECK (EditorNodeUI_DeleteNode (a) && IsChildOf (b, EDITOR_NODE_NONE) && IsChildOf (d, EDITOR_NODE_NONE) && IsChildOf (e, b), "root deleted");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && IsChildOf (b, a) && IsChildOf (d, a), "root back");

	/* components */
	EditorNodeInspector_Select (b);
	CHECK (EditorNodeUI_RemoveComponent (b, EDITOR_COMP_INTERACTABLE) && !HasComponent (b, EDITOR_COMP_INTERACTABLE) && HasComponent (b, EDITOR_COMP_PHYSICS_JOINT),
		"interactable removed");
	CHECK (!EditorNodeUI_RemoveComponent (b, EDITOR_COMP_INTERACTABLE) && !EditorNodeUI_RemoveComponent (9999, EDITOR_COMP_MODEL), "not there: nothing done");
	CHECK (EditorNodeUI_RemoveComponent (b, EDITOR_COMP_PHYSICS_JOINT) && !HasComponent (b, EDITOR_COMP_PHYSICS_JOINT), "joint removed");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && node == b && HasComponent (b, EDITOR_COMP_PHYSICS_JOINT) &&
			   !HasComponent (b, EDITOR_COMP_INTERACTABLE),
		"joint back");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && HasComponent (b, EDITOR_COMP_INTERACTABLE), "interactable back");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NONE, "nothing more");
	CHECK (EditorNodeUI_RemoveComponent (b, EDITOR_COMP_TRANSFORM) && !HasComponent (b, EDITOR_COMP_TRANSFORM), "transform removed: no marker");
	CHECK (EditorNodeUI_HistoryPop (false, &node) == EDITOR_HISTORY_NODE && HasComponent (b, EDITOR_COMP_TRANSFORM), "transform back");
	EditorNodeUI_Clear ();
}

int main (void)
{
	TestShared ();
	TestPanelWindow ();
	TestOwnDocument ();
	TestHistory ();
	TestStepKinds ();
	TestDeleteRemove ();
	EditorNodeUI_Shutdown ();
	CHECK (!EditorNodeUI_Dirty (), "shut down");
	if (failures) printf ("%d failures\n", failures);
	else printf ("shared node document: all good\n");
	return failures ? 1 : 0;
}
