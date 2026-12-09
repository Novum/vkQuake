/* The node document's JSON: every field of every component written and read
 * back as it was, the hierarchy kept (a parent after its child too), files
 * of version 1 that only name their components' types, files with keys
 * missing or unknown, strings that need escaping, and text that is not a
 * node document. */
#include "editor_node.h"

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

static int Same3 (const float *a, const float *b)
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

static bool ParseText (editor_document_t *doc, const char *text)
{
	return EditorNode_Parse (doc, text, strlen (text));
}

static void TestRoundTrip (void)
{
	editor_document_t a;
	EditorNode_Init (&a);
	const float where[3] = {128.5f, -64.25f, 0.1f};
	const editor_node_id_t room = EditorNode_CreatePoint (&a, "room \"A\"\\\n\tx", where, EDITOR_NODE_NONE);
	const editor_node_id_t door = EditorNode_Create (&a, "door", room); /* no Transform at all: it is optional */
	const editor_node_id_t lever = EditorNode_CreatePoint (&a, "lever", where, door);
	const editor_node_id_t bare = EditorNode_Create (&a, NULL, EDITOR_NODE_NONE);
	CHECK (room && door && lever && bare, "nodes made");

	editor_node_t *n = EditorNode_Get (&a, lever);
	editor_comp_transform_t *xf = EditorNode_GetComponent (n, EDITOR_COMP_TRANSFORM);
	xf->angles[0] = 1.5f, xf->angles[1] = -90.0f, xf->angles[2] = 359.0f;
	xf->scale = 2.25f;
	editor_comp_interactable_t it = {.strength = 3.5f};
	snprintf (it.type, sizeof (it.type), "toggle");
	snprintf (it.prompt, sizeof (it.prompt), "Pull \"hard\"");
	CHECK (EditorNode_AddComponent (n, EDITOR_COMP_INTERACTABLE, &it, sizeof (it)), "interactable added");
	editor_comp_physics_joint_t j = {.type = EDITOR_JOINT_PRISMATIC, .axis = {0.25f, -1, 0.5f}, .anchor = {-16, 0.125f, 48}, .limits = {-30.5f, 95},
		.damping = 0.75f, .mass = 62.5f, .enable_limit = true};
	CHECK (EditorNode_AddComponent (n, EDITOR_COMP_PHYSICS_JOINT, &j, sizeof (j)), "joint added");
	editor_comp_model_t m = {.mins = {-4, -24, -48}, .maxs = {4, 24, 48}};
	snprintf (m.path, sizeof (m.path), "progs/door.mdl");
	CHECK (EditorNode_AddComponent (n, EDITOR_COMP_MODEL, &m, sizeof (m)), "model added");
	editor_comp_geometry_t g = {{0}};
	snprintf (g.ref, sizeof (g.ref), "*3");
	EditorNode_AddComponent (EditorNode_Get (&a, door), EDITOR_COMP_GEOMETRY, &g, sizeof (g));
	editor_comp_physics_joint_t fixed = {.type = EDITOR_JOINT_FIXED, .axis = {0, 0, 1}};
	EditorNode_AddComponent (EditorNode_Get (&a, bare), EDITOR_COMP_PHYSICS_JOINT, &fixed, sizeof (fixed));

	char  *text;
	size_t length;
	CHECK (EditorNode_Serialize (&a, &text, &length) && text && length == strlen (text), "serialized");
	editor_document_t b;
	CHECK (EditorNode_Parse (&b, text, length), "parsed:\n%s", text);

	CHECK (b.num_nodes == a.num_nodes && b.next_id == a.next_id, "%zu nodes, next id %u", b.num_nodes, b.next_id);
	for (size_t i = 0; i < a.num_nodes && i < b.num_nodes; ++i)
	{
		const editor_node_t *x = &a.nodes[i], *y = &b.nodes[i];
		CHECK (x->id == y->id && x->parent == y->parent && x->num_children == y->num_children && x->num_components == y->num_components, "node %zu", i);
		CHECK ((x->name ? x->name : "")[0] == (y->name ? y->name : "")[0] && !strcmp (x->name ? x->name : "", y->name ? y->name : ""), "name %zu '%s' '%s'", i, x->name, y->name);
		for (size_t c = 0; c < x->num_components; ++c)
			CHECK (x->components[c].type == y->components[c].type, "component order %zu.%zu", i, c);
		for (size_t c = 0; c < x->num_children && c < y->num_children; ++c)
			CHECK (x->children[c] == y->children[c], "child %zu.%zu", i, c);
	}
	const editor_node_t *r = EditorNode_Get (&b, room);
	CHECK (r && r->num_children == 1 && r->children[0] == door, "hierarchy kept");
	CHECK (r && !strcmp (r->name, "room \"A\"\\\n\tx"), "name escapes kept");
	CHECK (EditorNode_Get (&b, bare)->name == NULL, "an unnamed node stays unnamed");
	CHECK (!EditorNode_GetComponent (EditorNode_Get (&b, door), EDITOR_COMP_TRANSFORM), "Transform stays optional");

	n = EditorNode_Get (&b, lever);
	const editor_comp_transform_t *xf2 = EditorNode_GetComponent (n, EDITOR_COMP_TRANSFORM);
	CHECK (xf2 && Same3 (xf2->origin, where) && Same3 (xf2->angles, xf->angles) && xf2->scale == 2.25f, "transform");
	const editor_comp_interactable_t *it2 = EditorNode_GetComponent (n, EDITOR_COMP_INTERACTABLE);
	CHECK (it2 && !strcmp (it2->type, "toggle") && !strcmp (it2->prompt, "Pull \"hard\"") && it2->strength == 3.5f, "interactable");
	const editor_comp_physics_joint_t *j2 = EditorNode_GetComponent (n, EDITOR_COMP_PHYSICS_JOINT);
	CHECK (j2 && j2->type == EDITOR_JOINT_PRISMATIC && Same3 (j2->axis, j.axis) && Same3 (j2->anchor, j.anchor) && j2->limits[0] == -30.5f &&
			   j2->limits[1] == 95 && j2->damping == 0.75f && j2->mass == 62.5f && j2->enable_limit,
		"joint");
	const editor_comp_model_t *m2 = EditorNode_GetComponent (n, EDITOR_COMP_MODEL);
	CHECK (m2 && !strcmp (m2->path, m.path) && Same3 (m2->mins, m.mins) && Same3 (m2->maxs, m.maxs), "model");
	const editor_comp_geometry_t *g2 = EditorNode_GetComponent (EditorNode_Get (&b, door), EDITOR_COMP_GEOMETRY);
	CHECK (g2 && !strcmp (g2->ref, "*3"), "geometry");
	const editor_comp_physics_joint_t *f2 = EditorNode_GetComponent (EditorNode_Get (&b, bare), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (f2 && f2->type == EDITOR_JOINT_FIXED && !f2->enable_limit, "a fixed joint with no limit");

	/* And again: what is written is what is read. */
	char  *again;
	size_t again_length;
	CHECK (EditorNode_Serialize (&b, &again, &again_length) && again_length == length && !memcmp (text, again, length), "a second round writes the same text");
	free (again);
	free (text);
	EditorNode_Free (&a);
	EditorNode_Free (&b);
}

static void TestLegacy (void)
{
	/* Version 1: a component is only its type. */
	editor_document_t d;
	CHECK (ParseText (&d, "{\"version\":1,\"nodes\":[{\"id\":4,\"name\":\"old\",\"parent\":0,\"components\":[{\"type\":\"Transform\"},{\"type\":\"Interactable\"},"
						  "{\"type\":\"PhysicsJoint\"},{\"type\":\"Model\"},{\"type\":\"Geometry\"}]}]}"),
		"a type-only file parses");
	CHECK (d.num_nodes == 1 && d.nodes[0].id == 4 && d.next_id == 5 && d.nodes[0].num_components == 5, "one node of five components");
	const editor_node_t *n = &d.nodes[0];
	const editor_comp_transform_t *xf = EditorNode_GetComponent (n, EDITOR_COMP_TRANSFORM);
	CHECK (xf && xf->scale == 1 && Same3 (xf->origin, (float[3]){0, 0, 0}), "transform defaults");
	const editor_comp_interactable_t *it = EditorNode_GetComponent (n, EDITOR_COMP_INTERACTABLE);
	CHECK (it && !strcmp (it->type, "grab") && it->strength == 1, "interactable defaults");
	const editor_comp_physics_joint_t *j = EditorNode_GetComponent (n, EDITOR_COMP_PHYSICS_JOINT);
	CHECK (j && j->type == EDITOR_JOINT_REVOLUTE && Same3 (j->axis, (float[3]){0, 0, 1}) && !j->enable_limit && j->mass == 0, "joint defaults");
	const editor_comp_model_t *m = EditorNode_GetComponent (n, EDITOR_COMP_MODEL);
	CHECK (m && !m->path[0] && Same3 (m->mins, (float[3]){0, 0, 0}), "model defaults");
	EditorNode_Free (&d);
}

static void TestMissingAndUnknown (void)
{
	editor_document_t d;
	/* Keys missing keep defaults; unknown keys, of any shape, are ignored; the
	 * parent comes after its child; limits with no enableLimit are meant. */
	const char *text =
		"{ \"future\": {\"a\": [1, 2, {\"b\": null}], \"c\": \"x\"}, \"nodes\": [\n"
		"  {\"id\": 9, \"name\": \"child\", \"parent\": 2, \"extra\": [true, false], \"components\": [\n"
		"    {\"type\": \"PhysicsJoint\", \"joint\": \"revolute\", \"limits\": [-10, 80], \"axis\": [0, 1, 0], \"stopPlayer\": \"limits\", \"unknown\": {\"k\": [1]}},\n"
		"    {\"type\": \"Mystery\", \"x\": 1},\n"
		"    {\"type\": \"Transform\", \"origin\": [1, 2, 3], \"hologram\": \"yes\"} ]},\n"
		"  {\"id\": 2, \"components\": [ {\"type\": \"Interactable\", \"prompt\": \"Use\"},\n"
		"    {\"type\": \"PhysicsJoint\", \"mass\": 5, \"stopPlayer\": true}, {\"type\": \"Transform\", \"origin\": \"bad\", \"scale\": 3e0} ]},\n"
		"  {\"id\": 9, \"name\": \"same id\", \"parent\": 9},\n"
		"  {\"name\": \"no id\", \"parent\": 77}\n"
		"], \"trailing\": 1 }";
	CHECK (ParseText (&d, text), "a file with missing and unknown keys parses");
	CHECK (d.num_nodes == 4, "%zu nodes", d.num_nodes);
	if (d.num_nodes == 4)
	{
		const editor_node_t *child = &d.nodes[0], *parent = &d.nodes[1];
		CHECK (child->id == 9 && child->parent == 2 && parent->id == 2 && parent->num_children == 1 && parent->children[0] == 9, "a parent after its child");
		CHECK (child->num_components == 2, "an unknown component type is left out (%zu)", child->num_components);
		const editor_comp_physics_joint_t *j = EditorNode_GetComponent (child, EDITOR_COMP_PHYSICS_JOINT);
		CHECK (j && j->limits[0] == -10 && j->limits[1] == 80 && j->enable_limit && Same3 (j->axis, (float[3]){0, 1, 0}) && j->mass == 0 &&
				   j->stop_player == EDITOR_STOP_LIMITS,
			"limits said enable them, stop when at limits");
		const editor_comp_transform_t *xf = EditorNode_GetComponent (child, EDITOR_COMP_TRANSFORM);
		CHECK (xf && Same3 (xf->origin, (float[3]){1, 2, 3}) && xf->scale == 1, "origin said, scale not");
		const editor_comp_interactable_t *it = EditorNode_GetComponent (parent, EDITOR_COMP_INTERACTABLE);
		CHECK (it && !strcmp (it->prompt, "Use") && !strcmp (it->type, "grab") && it->strength == 1, "prompt said, the rest default");
		const editor_comp_physics_joint_t *pj = EditorNode_GetComponent (parent, EDITOR_COMP_PHYSICS_JOINT);
		CHECK (pj && pj->mass == 5 && !pj->enable_limit && pj->limits[0] == 0 && pj->limits[1] == 0 && pj->stop_player == EDITOR_STOP_ALWAYS,
			"mass said, no limit, stop always");
		const editor_comp_transform_t *pxf = EditorNode_GetComponent (parent, EDITOR_COMP_TRANSFORM);
		CHECK (pxf && Same3 (pxf->origin, (float[3]){0, 0, 0}) && pxf->scale == 3, "a value of the wrong kind is left at its default");
		CHECK (d.nodes[2].id != 9 && d.nodes[2].id != 2 && d.nodes[2].parent == 9 && d.nodes[0].num_children == 1, "a repeated id gets another, its parent is the first of that id");
		CHECK (d.nodes[3].id != 0 && d.nodes[3].parent == 0 && !strcmp (d.nodes[3].name, "no id"), "no id gets one, a parent that is not there none");
		CHECK (EditorNode_Get (&d, d.nodes[2].id) == &d.nodes[2] && EditorNode_Get (&d, d.nodes[3].id) == &d.nodes[3], "ids find their nodes");
	}
	EditorNode_Free (&d);

	/* A loop of parents is cut. */
	CHECK (ParseText (&d, "{\"nodes\":[{\"id\":1,\"parent\":2},{\"id\":2,\"parent\":1}]}"), "a loop of parents parses");
	CHECK (d.num_nodes == 2 && !(d.nodes[0].parent == 2 && d.nodes[1].parent == 1), "and is cut");
	EditorNode_Free (&d);
}

static void TestRefused (void)
{
	static const char *const bad[] = {"", "not json", "{", "{\"nodes\":[{\"id\":1,", "{\"nodes\":[{\"components\":[{\"type\":\"Transform\",\"origin\":[1,2}]}]}",
		"{\"other\":1}", "[1,2,3]", "{\"nodes\":{}}"};
	for (size_t i = 0; i < sizeof (bad) / sizeof (bad[0]); ++i)
	{
		editor_document_t d;
		const bool ok = ParseText (&d, bad[i]);
		/* Empty text is an empty document; the rest are refused and leave an empty one. */
		CHECK (ok == (bad[i][0] == 0), "'%s' -> %d", bad[i], ok);
		CHECK (d.num_nodes == 0 && d.nodes == NULL, "nothing is left of '%s'", bad[i]);
		EditorNode_Free (&d);
	}
	/* Deep nesting does not run away. */
	char deep[4096];
	size_t n = 0;
	n += (size_t)snprintf (deep, sizeof (deep), "{\"nodes\":[{\"x\":");
	for (int i = 0; i < 300; ++i)
		deep[n++] = '[';
	for (int i = 0; i < 300; ++i)
		deep[n++] = ']';
	n += (size_t)snprintf (deep + n, sizeof (deep) - n, "}]}");
	editor_document_t d;
	CHECK (!EditorNode_Parse (&d, deep, n), "nesting too deep is refused");
	EditorNode_Free (&d);
	/* Nodes with no serialization trouble: an empty document. */
	EditorNode_Init (&d);
	char  *text;
	size_t length;
	CHECK (EditorNode_Serialize (&d, &text, &length), "an empty document is written");
	editor_document_t e;
	CHECK (EditorNode_Parse (&e, text, length) && e.num_nodes == 0, "and read");
	free (text);
	EditorNode_Free (&e);
	EditorNode_Free (&d);
}

static void TestSetParent (void)
{
	editor_document_t d;
	EditorNode_Init (&d);
	const editor_node_id_t a = EditorNode_Create (&d, "a", EDITOR_NODE_NONE), b = EditorNode_Create (&d, "b", a), c = EditorNode_Create (&d, "c", b);
	CHECK (!EditorNode_SetParent (&d, a, c), "a node is not put under its own child");
	CHECK (!EditorNode_SetParent (&d, a, a), "nor under itself");
	CHECK (!EditorNode_SetParent (&d, c, 99), "nor under what is not there");
	CHECK (EditorNode_SetParent (&d, c, a) && EditorNode_Get (&d, b)->num_children == 0 && EditorNode_Get (&d, a)->num_children == 2, "moved");
	CHECK (EditorNode_SetParent (&d, c, EDITOR_NODE_NONE) && EditorNode_Get (&d, a)->num_children == 1 && EditorNode_Get (&d, c)->parent == 0, "and freed");
	EditorNode_Free (&d);
}

int main (void)
{
	TestRoundTrip ();
	TestLegacy ();
	TestMissingAndUnknown ();
	TestRefused ();
	TestSetParent ();
	if (failures) printf ("%d failures\n", failures);
	else printf ("node documents: all good\n");
	return failures ? 1 : 0;
}
