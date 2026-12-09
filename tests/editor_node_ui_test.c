/* The editor's shared node document: one document for the editor, the
 * inspector and the save path; points placed and made grabbable with the
 * components' defaults, selected by id or name, marked changed and unchanged,
 * read from and written to nodes.json text, and shown as the panel's lines. */
#include "editor_node_inspector.h"
#include "editor_node_ui.h"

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

int main (void)
{
	TestShared ();
	TestPanelWindow ();
	TestOwnDocument ();
	EditorNodeUI_Shutdown ();
	CHECK (!EditorNodeUI_Dirty (), "shut down");
	if (failures) printf ("%d failures\n", failures);
	else printf ("shared node document: all good\n");
	return failures ? 1 : 0;
}
