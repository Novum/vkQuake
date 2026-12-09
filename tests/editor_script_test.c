/* Components a map's QuiverScript declares, as the node editor sees them:
 * the declarations read from the script's text, a node given one, its fields
 * typed and refused, a file written and read back with and without the
 * script known, and fields the file stored under another kind retagged once
 * the script is. */
#include "editor_node_fields.h"
#include "editor_script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...)                                 \
	do                                                   \
	{                                                    \
		if (!(cond))                                     \
		{                                                \
			++failures;                                  \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf (__VA_ARGS__);                        \
			printf ("\n");                               \
		}                                                \
	} while (0)

static const char *SCRIPT =
	"// a comment mentioning component NotThis\n"
	"component Spin {\n"
	"    float turns;\n"
	"    vector axis;\n"
	"    bool fast;\n"
	"    entity partner;\n"
	"    string note;\n"
	"}\n"
	"persist component Purse { float coins; }\n"
	"void quiver_map_start() {\n"
	"    /* component Hidden { float no; } */\n"
	"    string talk = \"component Spoken { float no; }\";\n"
	"}\n"
	"component Frozen { }\n";

static void TestParse (void)
{
	editor_script_registry_t reg;
	CHECK (EditorScript_Parse (&reg, SCRIPT, strlen (SCRIPT)), "parsed");
	CHECK (!reg.error[0], "no error: %s", reg.error);
	CHECK (reg.count == 3, "three components, not the ones in a function or a string: %d", reg.count);
	CHECK (!strcmp (reg.items[0].name, "Spin") && !reg.items[0].persist && reg.items[0].nfields == 5, "Spin");
	CHECK (reg.items[0].fields[0].kind == 'f' && !strcmp (reg.items[0].fields[0].name, "turns"), "turns");
	CHECK (reg.items[0].fields[1].kind == 'v' && reg.items[0].fields[2].kind == 'b', "axis, fast");
	CHECK (reg.items[0].fields[3].kind == 'e' && reg.items[0].fields[4].kind == 's', "partner, note");
	CHECK (!strcmp (reg.items[1].name, "Purse") && reg.items[1].persist && reg.items[1].nfields == 1, "Purse is kept between levels");
	CHECK (!strcmp (reg.items[2].name, "Frozen") && reg.items[2].nfields == 0, "a tag");

	const char *bad = "component Transform { float x; }\ncomponent Later { float y; }\n";
	CHECK (EditorScript_Parse (&reg, bad, strlen (bad)), "a bad script still reads");
	CHECK (reg.error[0] && strstr (reg.error, "node component"), "declaring a node component: %s", reg.error);
	CHECK (reg.count == 1 && !strcmp (reg.items[0].name, "Later"), "the component after the error is kept");

	const char *twice = "component Spin { float a; }\ncomponent Spin { float b; }\n";
	EditorScript_Parse (&reg, twice, strlen (twice));
	CHECK (reg.count == 1 && strstr (reg.error, "same name"), "not twice: %s", reg.error);

	const char *field = "component Spin { float type; }\n";
	EditorScript_Parse (&reg, field, strlen (field));
	CHECK (reg.count == 0 && strstr (reg.error, "type"), "a field cannot be named type: %s", reg.error);
	CHECK (!EditorScript_Parse (NULL, SCRIPT, strlen (SCRIPT)), "no registry");
	CHECK (EditorScript_Parse (&reg, "", 0) && reg.count == 0 && !reg.error[0], "an empty script");
}

static void TestNode (void)
{
	editor_script_registry_t reg;
	EditorScript_Parse (&reg, SCRIPT, strlen (SCRIPT));
	EditorScript_Set (&reg);
	CHECK (EditorScript_Find ("Spin") && EditorScript_Find ("Spin")->nfields == 5, "the registry");
	CHECK (EditorScript_Generation () > 0, "a generation");

	editor_document_t doc;
	EditorNode_Init (&doc);
	const float at[3] = {8, 0, 0};
	const editor_node_id_t door = EditorNode_CreatePoint (&doc, "door", at, EDITOR_NODE_NONE);
	const editor_node_id_t lever = EditorNode_CreatePoint (&doc, "lever", at, EDITOR_NODE_NONE);
	editor_node_t		  *node = EditorNode_Get (&doc, door);
	CHECK (EditorScript_AddToNode (node, "Spin"), "Spin added");
	CHECK (!EditorScript_AddToNode (node, "Spin"), "not twice");
	CHECK (!EditorScript_AddToNode (node, "NoSuch"), "not one the script lacks");
	const editor_script_field_value_t *turns = EditorNode_ScriptField (node, "Spin", "turns");
	const editor_script_field_value_t *axis = EditorNode_ScriptField (node, "Spin", "axis");
	const editor_script_field_value_t *fast = EditorNode_ScriptField (node, "Spin", "fast");
	CHECK (turns && turns->kind == 'f' && turns->number == 0, "turns starts at 0");
	CHECK (axis && axis->kind == 'v' && axis->vector[0] == 0 && axis->vector[2] == 0, "axis starts at 0");
	CHECK (fast && fast->kind == 'b' && fast->number == 0, "fast starts off");

	char error[160] = "", note[96] = "", value[64];
	CHECK (EditorNodeFields_Set (&doc, door, "qs.Spin.turns", "2.5", error, sizeof (error), note, sizeof (note)), "turns set: %s", error);
	CHECK (EditorNodeFields_Get (&doc, door, "qs.Spin.turns", value, sizeof (value)) && !strcmp (value, "2.5"), "turns read: %s", value);
	CHECK (EditorNodeFields_Set (&doc, door, "qs.Spin.axis", "0 0 1", error, sizeof (error), note, sizeof (note)), "axis: %s", error);
	CHECK (EditorNodeFields_Set (&doc, door, "qs.Spin.fast", "yes", error, sizeof (error), note, sizeof (note)), "fast: %s", error);
	CHECK (EditorNodeFields_Get (&doc, door, "qs.Spin.fast", value, sizeof (value)) && !strcmp (value, "1"), "fast is 1: %s", value);
	CHECK (EditorNodeFields_Set (&doc, door, "qs.Spin.partner", "lever", error, sizeof (error), note, sizeof (note)), "partner: %s", error);
	CHECK (EditorNodeFields_Set (&doc, door, "qs.Spin.note", "creaks", error, sizeof (error), note, sizeof (note)), "note: %s", error);
	CHECK (!EditorNodeFields_Set (&doc, door, "qs.Spin.turns", "nope", error, sizeof (error), note, sizeof (note)) && strstr (error, "number"), "not a number: %s", error);
	CHECK (EditorNodeFields_Get (&doc, door, "qs.Spin.turns", value, sizeof (value)) && !strcmp (value, "2.5"), "refused leaves it");
	CHECK (!EditorNodeFields_Set (&doc, door, "qs.Spin.partner", "two words", error, sizeof (error), note, sizeof (note)), "a targetname is one word");
	CHECK (!EditorNodeFields_Set (&doc, door, "qs.Spin.missing", "1", error, sizeof (error), note, sizeof (note)) && strstr (error, "no field"), "no such field: %s", error);
	CHECK (!EditorNodeFields_Set (&doc, door, "qs.Absent.x", "1", error, sizeof (error), note, sizeof (note)) && strstr (error, "does not declare"), "no such component: %s", error);
	/* A field of a component the node has not got adds the component. */
	CHECK (EditorNodeFields_Set (&doc, lever, "qs.Purse.coins", "4", error, sizeof (error), note, sizeof (note)) && strstr (note, "Purse"), "Purse added by its field: %s", note);
	CHECK (EditorNode_FindScript (EditorNode_Get (&doc, lever), "Purse"), "lever has Purse");

	char  *text = NULL;
	size_t length = 0;
	CHECK (EditorNode_Serialize (&doc, &text, &length), "written");
	CHECK (text && strstr (text, "\"type\":\"Spin\"") && strstr (text, "\"fast\":true") && strstr (text, "\"partner\":\"lever\""), "bool and entity written:\n%s", text ? text : "");
	editor_document_t back;
	CHECK (EditorNode_Parse (&back, text, length), "read back");
	const editor_node_t				  *again = EditorNode_Get (&back, door);
	const editor_script_field_value_t *again_fast = EditorNode_ScriptField (again, "Spin", "fast");
	const editor_script_field_value_t *again_partner = EditorNode_ScriptField (again, "Spin", "partner");
	const editor_script_field_value_t *again_turns = EditorNode_ScriptField (again, "Spin", "turns");
	CHECK (again_turns && again_turns->number == 2.5f && again_fast && again_fast->kind == 'b' && again_fast->number == 1, "read as the script says");
	CHECK (again_partner && again_partner->kind == 'e' && !strcmp (again_partner->text, "lever"), "partner: %s", again_partner ? again_partner->text : "");
	CHECK (EditorNode_FindScript (EditorNode_Get (&back, lever), "Purse"), "Purse came back");

	editor_node_t copy;
	memset (&copy, 0, sizeof (copy));
	CHECK (EditorNode_CopyScripts (&copy, node), "copied");
	CHECK (EditorNode_FindScript (&copy, "Spin") && EditorNode_ScriptField (&copy, "Spin", "turns")->number == 2.5f, "the copy has the value");
	CHECK (EditorNode_RemoveScript (&copy, "Spin") && !EditorNode_FindScript (&copy, "Spin"), "removed");

	EditorNode_Free (&back);
	EditorNode_Free (&doc);
	free (text);
	free (copy.scripts);
}

/* A file read before the script is known keeps what it said. Once the script
 * is known, a 1 that was a bool and a name that was an entity are retagged,
 * and a field the file left out appears at its default. */
static void TestAlign (void)
{
	EditorScript_Clear ();
	const char *json =
		"{\"version\":2,\"nodes\":[{\"id\":1,\"name\":\"door\",\"parent\":0,\"components\":["
		"{\"type\":\"Transform\",\"origin\":[1,2,3]},"
		"{\"type\":\"Spin\",\"turns\":4,\"fast\":1,\"partner\":\"lever\",\"spare\":9}]}]}";
	editor_document_t doc;
	CHECK (EditorNode_Parse (&doc, json, strlen (json)), "without a script");
	const editor_script_field_value_t *fast = EditorNode_ScriptField (&doc.nodes[0], "Spin", "fast");
	const editor_script_field_value_t *partner = EditorNode_ScriptField (&doc.nodes[0], "Spin", "partner");
	CHECK (fast && fast->kind == 'f' && partner && partner->kind == 's', "a number and a string, until the script says otherwise");
	CHECK (EditorNode_ScriptField (&doc.nodes[0], "Spin", "spare") && !EditorNode_ScriptField (&doc.nodes[0], "Spin", "axis"), "an unknown field kept, axis not invented");

	editor_script_registry_t reg;
	EditorScript_Parse (&reg, SCRIPT, strlen (SCRIPT));
	EditorScript_Set (&reg);
	EditorScript_Align (&doc);
	fast = EditorNode_ScriptField (&doc.nodes[0], "Spin", "fast");
	partner = EditorNode_ScriptField (&doc.nodes[0], "Spin", "partner");
	const editor_script_field_value_t *axis = EditorNode_ScriptField (&doc.nodes[0], "Spin", "axis");
	const editor_script_field_value_t *turns = EditorNode_ScriptField (&doc.nodes[0], "Spin", "turns");
	CHECK (fast && fast->kind == 'b' && fast->number == 1, "fast is a bool");
	CHECK (partner && partner->kind == 'e' && !strcmp (partner->text, "lever"), "partner is an entity");
	CHECK (axis && axis->kind == 'v' && axis->vector[0] == 0, "axis filled in");
	CHECK (turns && turns->number == 4, "turns kept");
	CHECK (EditorNode_ScriptField (&doc.nodes[0], "Spin", "spare"), "a field the script does not name is not dropped");
	EditorNode_Free (&doc);
	EditorScript_Clear ();
}

int main (void)
{
	TestParse ();
	TestNode ();
	TestAlign ();
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("script components: ok\n");
	return failures ? 1 : 0;
}
