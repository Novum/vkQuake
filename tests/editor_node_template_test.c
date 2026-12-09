/* Node templates: names, placing a template's file as a copy (fresh ids and
 * names, origins moved, the relation kept, one undo step), saving a node and
 * the nodes under it as one, and the starter templates the engine's pak
 * ships, which are ordinary node documents (what the server loads). The
 * starter files' folder is the first argument. */
#include "editor_node_template.h"
#include "editor_node_ui.h"
#include "editor_node_inspector.h"

#include <math.h>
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

static bool Near3 (const float *a, float x, float y, float z) { return fabsf (a[0] - x) < 1e-4f && fabsf (a[1] - y) < 1e-4f && fabsf (a[2] - z) < 1e-4f; }
static char *ReadFile (const char *folder, const char *name, size_t *length)
{
	char path[1024];
	snprintf (path, sizeof (path), "%s/%s.node.json", folder, name);
	FILE *file = fopen (path, "rb");
	if (!file) return NULL;
	fseek (file, 0, SEEK_END);
	const long size = ftell (file);
	fseek (file, 0, SEEK_SET);
	char *text = malloc ((size_t)size + 1);
	if (text && fread (text, 1, (size_t)size, file) != (size_t)size) { free (text); text = NULL; }
	fclose (file);
	if (text) { text[size] = 0; *length = (size_t)size; }
	return text;
}
static editor_node_t *Named (editor_document_t *doc, const char *name)
{
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].name && !strcmp (doc->nodes[i].name, name)) return &doc->nodes[i];
	return NULL;
}

static void TestNames (void)
{
	CHECK (EditorNodeTemplate_ValidName ("door_hinged") && EditorNodeTemplate_ValidName ("Crate-2"), "valid names");
	CHECK (!EditorNodeTemplate_ValidName ("") && !EditorNodeTemplate_ValidName ("a/b") && !EditorNodeTemplate_ValidName ("a b") &&
		!EditorNodeTemplate_ValidName ("../x") && !EditorNodeTemplate_ValidName (NULL), "invalid names");
	char out[64];
	EditorNodeTemplate_CleanName ("hinged door/1", out, sizeof (out));
	CHECK (!strcmp (out, "hinged_door_1"), "cleaned: %s", out);
	EditorNodeTemplate_CleanName ("", out, sizeof (out));
	CHECK (!strcmp (out, "template"), "empty: %s", out);
}

static void TestStarters (const char *folder)
{
	static const char *const names[] = {"door_hinged", "drawer_slider"};
	for (int t = 0; t < 2; ++t)
	{
		size_t length = 0;
		char  *text = ReadFile (folder, names[t], &length);
		CHECK (text != NULL, "%s readable", names[t]);
		if (!text) continue;
		/* an ordinary node document: what the server's loader parses */
		editor_document_t parsed;
		CHECK (EditorNode_Parse (&parsed, text, length) && parsed.num_nodes == 1, "%s parses as a node document", names[t]);
		EditorNode_Free (&parsed);

		editor_document_t doc;
		EditorNode_Init (&doc);
		const float			   at[3] = {64, 32, 16};
		const editor_node_id_t id = EditorNodeTemplate_Place (&doc, names[t], text, length, at, EDITOR_NODE_NONE);
		editor_node_t		  *node = EditorNode_Get (&doc, id);
		CHECK (node && !strcmp (node->name, names[t]), "%s placed and named after it", names[t]);
		const editor_comp_transform_t	  *xf = node ? EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) : NULL;
		const editor_comp_physics_joint_t *joint = node ? EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT) : NULL;
		CHECK (xf && Near3 (xf->origin, 64, 32, 16), "%s at the place", names[t]);
		CHECK (joint && node && EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE) && EditorNode_GetComponent (node, EDITOR_COMP_MODEL),
			"%s grabbable, with a body", names[t]);
		if (joint && t == 0) CHECK (joint->type == EDITOR_JOINT_REVOLUTE && joint->enable_limit && joint->limits[0] == -100, "a hinged door");
		if (joint && t == 1) CHECK (joint->type == EDITOR_JOINT_PRISMATIC && joint->enable_limit && joint->limits[1] == 24 && Near3 (joint->axis, 1, 0, 0), "a drawer");
		/* again: a copy of its own, with a fresh name */
		const editor_node_id_t again = EditorNodeTemplate_Place (&doc, names[t], text, length, at, EDITOR_NODE_NONE);
		char				   second[64];
		snprintf (second, sizeof (second), "%s_2", names[t]);
		CHECK (again != EDITOR_NODE_NONE && again != id && Named (&doc, second), "%s placed twice", names[t]);
		/* the document with them is a node document too */
		char  *saved = NULL;
		size_t saved_length = 0;
		CHECK (EditorNode_Serialize (&doc, &saved, &saved_length) && EditorNode_Parse (&parsed, saved, saved_length) && parsed.num_nodes == 2,
			"%s instances save and load as plain nodes", names[t]);
		EditorNode_Free (&parsed);
		free (saved);
		EditorNode_Free (&doc);
		free (text);
	}
}

/* A node with a child saved as a template, and placed somewhere else. */
static void TestWriteAndPlace (void)
{
	editor_document_t doc;
	EditorNode_Init (&doc);
	const float			   frame_at[3] = {100, 0, 50}, leaf_at[3] = {108, 4, 50};
	const editor_node_id_t frame = EditorNode_CreatePoint (&doc, "frame", frame_at, EDITOR_NODE_NONE);
	const editor_node_id_t leaf = EditorNode_CreatePoint (&doc, "leaf", leaf_at, frame);
	const editor_node_id_t other = EditorNode_CreatePoint (&doc, "other", frame_at, EDITOR_NODE_NONE);
	(void)other;
	unsigned char data[512];
	EditorNode_DefaultComponent (EDITOR_COMP_PHYSICS_JOINT, data, sizeof (data));
	((editor_comp_physics_joint_t *)data)->mass = 12;
	CHECK (EditorNode_AddComponent (EditorNode_Get (&doc, leaf), EDITOR_COMP_PHYSICS_JOINT, data, EditorNode_ComponentSize (EDITOR_COMP_PHYSICS_JOINT)),
		"a joint");
	char  *text = NULL;
	size_t length = 0;
	CHECK (EditorNodeTemplate_Write (&doc, frame, "gate", &text, &length), "written");
	char  *none = NULL;
	size_t none_length = 0;
	CHECK (!EditorNodeTemplate_Write (&doc, 999, "x", &none, &none_length) && !none, "no such node");
	editor_document_t parsed;
	CHECK (text && EditorNode_Parse (&parsed, text, length) && parsed.num_nodes == 2, "the node and its child, not the other");
	if (parsed.num_nodes == 2)
	{
		const editor_node_t *root = Named (&parsed, "gate"), *child = Named (&parsed, "leaf");
		CHECK (root && child && child->parent == root->id && root->parent == EDITOR_NODE_NONE, "the relation, the root renamed");
		const editor_comp_transform_t *rx = root ? EditorNode_GetComponent (root, EDITOR_COMP_TRANSFORM) : NULL;
		const editor_comp_transform_t *cx = child ? EditorNode_GetComponent (child, EDITOR_COMP_TRANSFORM) : NULL;
		CHECK (rx && cx && Near3 (rx->origin, 0, 0, 0) && Near3 (cx->origin, 8, 4, 0), "origins relative to the root");
	}
	EditorNode_Free (&parsed);

	/* placed under a parent somewhere else: the child follows, ids fresh */
	const float			   to[3] = {0, 200, 10};
	const editor_node_id_t root = EditorNodeTemplate_Place (&doc, "gate", text, length, to, frame);
	const editor_node_t	*placed = EditorNode_Get (&doc, root);
	CHECK (placed && !strcmp (placed->name, "gate") && placed->parent == frame && placed->num_children == 1, "placed under the frame");
	const editor_node_t *copy = placed && placed->num_children ? EditorNode_Get (&doc, placed->children[0]) : NULL;
	CHECK (copy && !strcmp (copy->name, "leaf_2") && copy->id != leaf, "the child copied with a fresh name and id");
	const editor_comp_transform_t	  *cx = copy ? EditorNode_GetComponent (copy, EDITOR_COMP_TRANSFORM) : NULL;
	const editor_comp_physics_joint_t *cj = copy ? EditorNode_GetComponent (copy, EDITOR_COMP_PHYSICS_JOINT) : NULL;
	CHECK (cx && Near3 (cx->origin, 8, 204, 10) && cj && cj->mass == 12, "moved by the place; components kept");
	/* nothing is changed by what is not a template */
	const size_t before = doc.num_nodes;
	CHECK (EditorNodeTemplate_Place (&doc, "bad", "{\"nope\": 1}", 11, to, EDITOR_NODE_NONE) == EDITOR_NODE_NONE && doc.num_nodes == before, "not a template");
	CHECK (EditorNodeTemplate_Place (&doc, "bad", "{\"version\": 2, \"nodes\": []}", 27, to, EDITOR_NODE_NONE) == EDITOR_NODE_NONE && doc.num_nodes == before,
		"an empty template");
	CHECK (EditorNodeTemplate_Place (&doc, "gate", text, length, to, 999) == EDITOR_NODE_NONE && doc.num_nodes == before, "no such parent");
	free (text);
	EditorNode_Free (&doc);
}

/* In the editor's document: one undo step, the root selected. */
static void TestUndo (const char *folder)
{
	size_t length = 0;
	char  *text = ReadFile (folder, "door_hinged", &length);
	if (!text) return;
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	EditorNodeUI_HistoryClear ();
	const float			   at[3] = {0, 0, 0};
	const editor_node_id_t id = EditorNodeUI_PlaceTemplate ("door_hinged", text, length, at, EDITOR_NODE_NONE);
	CHECK (id != EDITOR_NODE_NONE && EditorNodeInspector_Selected () == id && EditorNodeUI_Dirty (), "placed, selected, changed");
	editor_node_id_t undone = EDITOR_NODE_NONE;
	CHECK (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NODE && EditorNodeUI_Document ()->num_nodes == 0, "one undo step");
	CHECK (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NONE, "only one");
	CHECK (EditorNodeUI_PlaceTemplate ("x", "junk", 4, at, EDITOR_NODE_NONE) == EDITOR_NODE_NONE &&
		EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NONE, "a refused template is no step");
	free (text);
}

int main (int argc, char **argv)
{
	const char *folder = argc > 1 ? argv[1] : "Misc/vq_pak/templates";
	TestNames ();
	TestStarters (folder);
	TestWriteAndPlace ();
	TestUndo (folder);
	if (failures) { printf ("%d failure(s)\n", failures); return 1; }
	printf ("node templates: ok\n");
	return 0;
}
