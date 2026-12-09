/* The node fields the editor lets one type: each read as text and set from
 * text, the checks that refuse a value (changing nothing, saying why), the
 * component a field brings with it, and a round trip through the file. */
#include "editor_node_fields.h"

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

static editor_document_t doc;
static editor_node_id_t	 door, frame;
static char				 error[160], note[96], value[256];

static bool Set (const char *key, const char *text) { return EditorNodeFields_Set (&doc, door, key, text, error, sizeof (error), note, sizeof (note)); }
static const char *Get (const char *key)
{
	if (!EditorNodeFields_Get (&doc, door, key, value, sizeof (value))) return NULL;
	return value;
}
static bool Is (const char *key, const char *expected)
{
	const char *got = Get (key);
	if (got && !strcmp (got, expected)) return true;
	printf ("  %s is \"%s\", not \"%s\"\n", key, got ? got : "(none)", expected);
	return false;
}
/* Refused, with a reason containing `why`, and the field as it was. */
static bool Refused (const char *key, const char *text, const char *why)
{
	char before[256] = "";
	const bool had = EditorNodeFields_Get (&doc, door, key, before, sizeof (before));
	if (Set (key, text)) { printf ("  %s \"%s\" was taken\n", key, text); return false; }
	char after[256] = "";
	const bool has = EditorNodeFields_Get (&doc, door, key, after, sizeof (after));
	if (had != has || strcmp (before, after)) { printf ("  %s changed though refused\n", key); return false; }
	if (!strstr (error, why)) { printf ("  %s: reason \"%s\" lacks \"%s\"\n", key, error, why); return false; }
	return true;
}
static const editor_comp_physics_joint_t *Joint (void)
{
	return EditorNode_GetComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT);
}

static void TestTable (void)
{
	CHECK (EditorNodeFields_Count () == 19, "fields: %zu", EditorNodeFields_Count ());
	for (size_t i = 0; i < EditorNodeFields_Count (); ++i)
	{
		const editor_node_field_t *f = EditorNodeFields_At (i);
		CHECK (f && f->key && f->label && f->hint && EditorNodeFields_Find (f->key) == f, "field %zu", i);
	}
	CHECK (!EditorNodeFields_At (EditorNodeFields_Count ()), "past the end");
	CHECK (EditorNodeFields_Find ("origin") == EditorNodeFields_Find ("transform.origin"), "origin short");
	CHECK (EditorNodeFields_Find ("angles") == EditorNodeFields_Find ("transform.angles"), "angles short");
	CHECK (!EditorNodeFields_Find ("joint.nope") && !EditorNodeFields_Find (NULL), "unknown");
}

static void TestNode (void)
{
	CHECK (Is ("name", "door") && Is ("parent", "none"), "own fields");
	CHECK (Set ("name", "  door2 ") && Is ("name", "door2"), "renamed, trimmed");
	CHECK (Refused ("name", "two words", "one word"), "a name is a word");
	CHECK (Refused ("name", "", "one word"), "not empty");
	CHECK (Refused ("name", "frame", "already called frame"), "unique");
	CHECK (Set ("name", "door2"), "its own name again");
	CHECK (Set ("parent", "frame") && Is ("parent", "frame") && EditorNode_Get (&doc, door)->parent == frame, "parent by name");
	char id[16];
	snprintf (id, sizeof (id), "%u", (unsigned)frame);
	CHECK (Set ("parent", "none") && Is ("parent", "none") && Set ("parent", id) && Is ("parent", "frame"), "none, and by id");
	CHECK (Refused ("parent", "nobody", "no node nobody"), "unknown parent");
	CHECK (Refused ("parent", "door2", "its own parent"), "self");
	/* frame under door would make a loop: door is under frame */
	CHECK (!EditorNodeFields_Set (&doc, frame, "parent", "door2", error, sizeof (error), NULL, 0) && strstr (error, "loop") &&
			   EditorNode_Get (&doc, frame)->parent == EDITOR_NODE_NONE,
		"loop refused: %s", error);
	/* a parent with no name is shown by id */
	editor_node_id_t bare = EditorNode_Create (&doc, NULL, EDITOR_NODE_NONE);
	snprintf (id, sizeof (id), "%u", (unsigned)bare);
	CHECK (Set ("parent", id) && Is ("parent", id), "unnamed parent by id");
	CHECK (Set ("parent", "frame"), "back under frame");
}

static void TestTransform (void)
{
	CHECK (Is ("transform.origin", "16 0 0") && Is ("origin", "16 0 0") && Is ("angles", "0 0 0"), "read");
	CHECK (Set ("origin", "1.5 -2 3e2") && Is ("transform.origin", "1.5 -2 300"), "numbers, any form");
	CHECK (Set ("transform.angles", "0,90,0") && Is ("angles", "0 90 0"), "commas too");
	CHECK (Refused ("origin", "1 2", "three numbers"), "too few");
	CHECK (Refused ("origin", "1 2 3 4", "three numbers"), "too many");
	CHECK (Refused ("origin", "1 x 3", "three numbers"), "not a number");
	CHECK (Refused ("origin", "1 nan 3", "three numbers"), "not finite");
	CHECK (Refused ("origin", "1 inf 3", "three numbers"), "not finite");
}

static void TestInteractable (void)
{
	CHECK (!Get ("interactable.kind"), "none yet");
	CHECK (Set ("interactable.prompt", "Open the door") && !strcmp (note, "Interactable added"), "added: %s", note);
	CHECK (Is ("interactable.prompt", "Open the door") && Is ("interactable.kind", "grab") && Is ("interactable.strength", "1"), "with defaults");
	CHECK (Set ("interactable.kind", "use") && Is ("interactable.kind", "use"), "kind");
	CHECK (Refused ("interactable.kind", "push pull", "one word"), "kind a word");
	CHECK (Refused ("interactable.prompt", "say \"hi\"", "no quotes"), "no quotes");
	CHECK (Set ("interactable.prompt", "") && Is ("interactable.prompt", ""), "empty prompt");
	CHECK (Set ("interactable.strength", "2.5") && Is ("interactable.strength", "2.5"), "strength");
	CHECK (Refused ("interactable.strength", "-1", "0 or more"), "strength >= 0");
}

static void TestJoint (void)
{
	CHECK (Set ("joint.type", "revolute") && !strcmp (note, "PhysicsJoint added"), "added");
	CHECK (Is ("joint.axis", "0 0 1") && Is ("joint.anchor", "0 0 0") && Is ("joint.limits", "0 0") && Is ("joint.enable_limit", "0"), "defaults");
	CHECK (Set ("joint.type", "prismatic") && Is ("joint.type", "prismatic") && Set ("joint.type", "fixed") && Set ("joint.type", "revolute"), "types");
	CHECK (Refused ("joint.type", "ball", "revolute, prismatic or fixed"), "unknown type");
	CHECK (Set ("joint.axis", "0 0 1") && !*note, "unit axis: no note");
	CHECK (Set ("joint.axis", "3 0 4") && strstr (note, "unit") && Is ("joint.axis", "0.600000024 0 0.800000012"), "normalised: %s", Get ("joint.axis"));
	CHECK (Refused ("joint.axis", "0 0 0", "cannot be zero"), "zero axis");
	CHECK (Refused ("joint.axis", "0 0 1e-9", "cannot be zero"), "nearly zero");
	CHECK (Set ("joint.anchor", "-32 0 0") && Is ("joint.anchor", "-32 0 0"), "anchor");
	/* limits: ordered, in range; a range turns them on, 0 0 off */
	CHECK (Set ("joint.limits", "-100 0") && Is ("joint.limits", "-100 0") && Is ("joint.enable_limit", "1") && strstr (note, "turned on"), "limits on");
	CHECK (Refused ("joint.limits", "10 -10", "above upper"), "ordered");
	CHECK (Refused ("joint.limits", "-200 0", "-180 to 180"), "in range");
	CHECK (Refused ("joint.limits", "5", "two numbers"), "two");
	CHECK (Set ("joint.enable_limit", "off") && Is ("joint.enable_limit", "0") && Is ("joint.limits", "-100 0"), "off, limits kept");
	CHECK (Set ("joint.enable_limit", "yes") && Joint ()->enable_limit, "on");
	CHECK (Refused ("joint.enable_limit", "maybe", "1 or 0"), "a bool");
	CHECK (Set ("joint.limits", "0 0") && Is ("joint.enable_limit", "0") && strstr (note, "turned off"), "0 0 turns off");
	CHECK (Refused ("joint.enable_limit", "1", "range first"), "no range, no limit");
	CHECK (Set ("joint.mass", "20") && Joint ()->mass == 20 && Set ("joint.mass", "0") && Is ("joint.mass", "0"), "mass, 0 default");
	CHECK (Refused ("joint.mass", "-5", "0 or more"), "mass >= 0");
	CHECK (Set ("joint.damping", "0.5") && Is ("joint.damping", "0.5"), "damping");
	CHECK (Is ("joint.stop_player", "off"), "stop player defaults off");
	CHECK (Set ("joint.stop_player", "always") && Joint ()->stop_player == EDITOR_STOP_ALWAYS && Is ("joint.stop_player", "always"), "stop player always");
	CHECK (Set ("joint.stop_player", "1") && Joint ()->stop_player == EDITOR_STOP_ALWAYS, "1 is always");
	CHECK (Set ("joint.stop_player", "limits") && Joint ()->stop_player == EDITOR_STOP_LIMITS && Is ("joint.stop_player", "limits"), "stop player at limits");
	CHECK (Set ("joint.stop_player", "off") && Joint ()->stop_player == EDITOR_STOP_OFF && Is ("joint.stop_player", "off"), "stop player off");
	CHECK (Refused ("joint.stop_player", "maybe", "off, limits or always"), "stop player a mode");

	/* limits are read by joint type: degrees (-180..180) for a hinge, units (any, ordered) for a slider */
	CHECK (Set ("joint.limits", "-90 90") && Set ("joint.type", "prismatic"), "a hinge's limits, then a slider");
	CHECK (Set ("joint.limits", "-500 2000") && Is ("joint.limits", "-500 2000") && Is ("joint.enable_limit", "1"), "a slider's limits in units go past 180");
	CHECK (Refused ("joint.limits", "40 -40", "above upper"), "a slider's limits are ordered");
	CHECK (Refused ("joint.limits", "0 x", "units"), "and say units");
	CHECK (Set ("joint.limits", "-1e6 1e6") && Set ("joint.limits", "0.5 320.5") && Is ("joint.limits", "0.5 320.5"), "fractions of a unit");
	CHECK (Refused ("joint.type", "revolute", "beyond -180 to 180"), "back to a hinge, limits too wide: refused");
	CHECK (Is ("joint.type", "prismatic"), "and the type stays");
	CHECK (Set ("joint.limits", "-45 45") && Set ("joint.type", "revolute") && Is ("joint.limits", "-45 45"), "within range, a hinge again");
	CHECK (Refused ("joint.limits", "-100 500", "-180 to 180 degrees"), "a hinge's limits stay in degrees");
	CHECK (Set ("joint.type", "fixed") && Set ("joint.limits", "-500 500") && Set ("joint.type", "prismatic"), "a fixed joint takes any ordered limits (it ignores them)");
	CHECK (Refused ("joint.type", "revolute", "beyond"), "a wide range does not go to a hinge from a slider either");
	CHECK (Refused ("joint.damping", "-0.1", "0 or more"), "damping >= 0");
	CHECK (Refused ("joint.mass", "", "a number"), "empty");
}

static void TestModelGeometry (void)
{
	CHECK (Set ("model.path", "progs/door.mdl") && Is ("model.path", "progs/door.mdl") && !strcmp (note, "Model added"), "model");
	CHECK (Refused ("model.path", "two paths", "one path"), "one path");
	CHECK (Set ("model.mins", "-4 -32 0") && Set ("model.maxs", "4 32 96") && Is ("model.mins", "-4 -32 0") && Is ("model.maxs", "4 32 96"), "box");
	CHECK (Refused ("model.mins", "8 0 0", "mins must not be above maxs"), "mins above maxs");
	CHECK (Refused ("model.maxs", "4 32 -1", "mins must not be above maxs"), "maxs below mins");
	CHECK (Set ("model.maxs", "0 0 0") && Set ("model.mins", "8 8 8"), "an unsaid side is not compared");
	CHECK (Set ("model.path", "") && Is ("model.path", ""), "no model");
	CHECK (Set ("geometry.ref", "*3") && Is ("geometry.ref", "*3") && Set ("geometry.ref", "worldspawn") && Set ("geometry.ref", "crate"), "ref");
	CHECK (Refused ("geometry.ref", "*", "worldspawn") && Refused ("geometry.ref", "*x", "worldspawn") && Refused ("geometry.ref", "two words", "brush name") &&
			   Refused ("geometry.ref", "1crate", "brush name"),
		"refs");
}

static void TestMisc (void)
{
	CHECK (!EditorNodeFields_Set (&doc, 9999, "name", "x", error, sizeof (error), NULL, 0) && strstr (error, "No such node"), "no node");
	CHECK (!Set ("joint.nope", "1") && strstr (error, "No node field"), "no field");
	CHECK (!EditorNodeFields_Get (&doc, door, "joint.nope", value, sizeof (value)) && !value[0], "get unknown");
	CHECK (!EditorNodeFields_Get (&doc, frame, "joint.axis", value, sizeof (value)), "no component, no value");
	CHECK (EditorNodeFields_Has (&doc, frame, EditorNodeFields_Find ("name")) && !EditorNodeFields_Has (&doc, frame, EditorNodeFields_Find ("joint.axis")),
		"has");
	char long_text[400];
	memset (long_text, 'a', sizeof (long_text) - 1);
	long_text[sizeof (long_text) - 1] = 0;
	CHECK (!Set ("interactable.prompt", long_text) && strstr (error, "too long"), "too long");
	/* what was set is what the file keeps */
	char  *text;
	size_t length;
	CHECK (EditorNode_Serialize (&doc, &text, &length), "write");
	editor_document_t back;
	CHECK (EditorNode_Parse (&back, text, length), "read");
	const char *keys[] = {"name", "parent", "origin", "angles", "interactable.kind", "interactable.prompt", "interactable.strength", "joint.type",
		"joint.axis", "joint.anchor", "joint.limits", "joint.enable_limit", "joint.mass", "joint.damping", "joint.stop_player", "model.path", "model.mins", "model.maxs",
		"geometry.ref"};
	for (size_t i = 0; i < sizeof (keys) / sizeof (keys[0]); ++i)
	{
		char a[256], b[256];
		CHECK (EditorNodeFields_Get (&doc, door, keys[i], a, sizeof (a)) && EditorNodeFields_Get (&back, door, keys[i], b, sizeof (b)) && !strcmp (a, b),
			"%s round trip: %s / %s", keys[i], a, b);
	}
	EditorNode_Free (&back);
	free (text);
}

int main (void)
{
	EditorNode_Init (&doc);
	const float at[3] = {16, 0, 0};
	door = EditorNode_CreatePoint (&doc, "door", at, EDITOR_NODE_NONE);
	frame = EditorNode_CreatePoint (&doc, "frame", NULL, EDITOR_NODE_NONE);
	TestTable ();
	TestNode ();
	TestTransform ();
	TestInteractable ();
	TestJoint ();
	TestModelGeometry ();
	TestMisc ();
	EditorNode_Free (&doc);
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("node fields: ok\n");
	return failures ? 1 : 0;
}
