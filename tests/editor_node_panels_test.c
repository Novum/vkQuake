/* The node document's Hierarchy and Inspector, driven headless through the
 * retained controls: creating nodes, the Add Component menu and its presets,
 * typed, chosen, checked and scrubbed edits through the fields' checks, one
 * undo step each, and reparenting by dragging a row. */
#include "editor_node_panels.h"
#include "editor_script.h"
#include "editor_node_inspector.h"
#include "editor_node_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void Con_Printf (const char *fmt, ...) { (void)fmt; }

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

static ui_context_t *ctx;
static char			 status[256], drawn[64][64];
static int			 drawn_count;

static void Rect (void *u, ui_rect_t r, ui_rect_t c, ui_color_t col) { (void)u; (void)r; (void)c; (void)col; }
static void Text (void *u, float x, float y, const char *t, ui_rect_t c, ui_color_t col)
{
	(void)u; (void)x; (void)y; (void)c; (void)col;
	if (drawn_count < 64) snprintf (drawn[drawn_count++], 64, "%s", t);
}
static float Width (void *u, const char *t, size_t n) { (void)u; (void)t; return 7.0f * (float)n; }
static float HostWidth (void *u, const char *t) { (void)u; return 7.0f * (float)strlen (t); }
static float HostLine (void *u) { (void)u; return 12; }
static void	 HostStatus (void *u, const char *t) { (void)u; snprintf (status, sizeof (status), "%s", t); }
static bool	 HostPlace (void *u, float o[3]) { (void)u; o[0] = 64; o[1] = 32; o[2] = 0; return true; }
static int	 host_selected_calls;
static void	 HostSelected (void *u, editor_node_id_t id) { (void)u; (void)id; ++host_selected_calls; }
static size_t HostModels (void *u, char paths[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)u;
	if (max < 2) return 0;
	snprintf (paths[0], EDITOR_NODE_PANELS_PATH, "progs/door.mdl");
	snprintf (paths[1], EDITOR_NODE_PANELS_PATH, "progs/drawer.mdl");
	return 2;
}
static size_t HostTemplates (void *u, char names[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)u;
	if (max < 1) return 0;
	snprintf (names[0], EDITOR_NODE_PANELS_PATH, "door_hinged");
	return 1;
}
static size_t HostBrushRefs (void *u, char names[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)u;
	if (max < 2) return 0;
	snprintf (names[0], EDITOR_NODE_PANELS_PATH, "worldspawn");
	snprintf (names[1], EDITOR_NODE_PANELS_PATH, "crate");
	return 2;
}
static char				placed_template[64];
static editor_node_id_t HostPlaceTemplate (void *u, const char *name, const float o[3])
{
	(void)u;
	snprintf (placed_template, sizeof (placed_template), "%s", name);
	return EditorNodeUI_PlacePoint ("from_template", o, EDITOR_NODE_NONE);
}

static bool Drew (const char *text)
{
	for (int i = 0; i < drawn_count; ++i)
		if (!strcmp (drawn[i], text)) return true;
	return false;
}
static void Frame (void)
{
	EditorNodePanels_Update ();
	UI_Layout (ctx, 1280, 720);
	drawn_count = 0;
	UI_Draw (ctx);
}
static void Centre (ui_control_t *c, float *x, float *y)
{
	const ui_rect_t r = UI_GetRect (c);
	*x = r.x + r.width * 0.5f;
	*y = r.y + r.height * 0.5f;
}
static bool Click (ui_control_t *c, int button)
{
	if (!c) return false;
	float x, y;
	Centre (c, &x, &y);
	UI_MouseMove (ctx, x, y);
	UI_MouseButton (ctx, button, true, x, y);
	UI_MouseButton (ctx, button, false, x, y);
	return true;
}
static bool ChooseItem (const char *label)
{
	Frame ();
	ui_control_t *item = EditorNodePanels_MenuItem (label);
	if (!item) return false;
	Click (item, 1);
	Frame ();
	return true;
}
/* Type into a field: click it, replace its text, then Enter (or not). */
static bool Type (const char *key, int part, const char *text, bool enter)
{
	ui_control_t *edit = EditorNodePanels_FieldEdit (key, part);
	if (!edit) return false;
	Click (edit, 1);
	UI_SetText (edit, text);
	if (enter) UI_Key (ctx, UI_KEY_ENTER, true, false), UI_Key (ctx, UI_KEY_ENTER, false, false);
	Frame ();
	return true;
}
static const char *Shows (const char *key, int part)
{
	ui_control_t *edit = EditorNodePanels_FieldEdit (key, part);
	return edit ? UI_GetText (edit) : "(none)";
}
static editor_node_t *Node (editor_node_id_t id) { return EditorNode_Get (EditorNodeUI_Document (), id); }
static bool			  CardsAre (const char *expected)
{
	const char *titles[8];
	char		joined[256] = "";
	const size_t n = EditorNodePanels_Cards (titles, 8);
	for (size_t i = 0; i < n; ++i)
	{
		if (i) strcat (joined, ",");
		strcat (joined, titles[i]);
	}
	if (strcmp (joined, expected)) printf ("  cards: %s\n", joined);
	return !strcmp (joined, expected);
}
static int Undo (void)
{
	editor_node_id_t node;
	return (int)EditorNodeUI_HistoryPop (false, &node);
}

int main (void)
{
	ui_renderer_t renderer = {Rect, Text, Width, NULL};
	ui_theme_t	  theme = UI_DefaultTheme ();
	theme.line_height = 12;
	ctx = UI_Create (&theme, &renderer, NULL);
	ui_control_t *hierarchy = UI_Add (UI_Root (ctx), UI_PANEL, ""), *inspector = UI_Add (UI_Root (ctx), UI_PANEL, "");
	UI_SetRect (hierarchy, (ui_edges_t){0, 0, 0, 1}, (ui_edges_t){0, 24, 220, -22});
	UI_SetRect (inspector, (ui_edges_t){1, 0, 1, 1}, (ui_edges_t){-300, 24, 0, -22});
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	editor_node_panels_host_t host = {NULL, Rect, Text, HostWidth, HostLine, HostStatus, HostPlace, HostSelected, HostModels, HostTemplates, HostPlaceTemplate, NULL};
	host.brush_refs = HostBrushRefs;
	CHECK (EditorNodePanels_Create (hierarchy, inspector, &host), "panels made");
	Frame ();
	CHECK (Drew ("Hierarchy") && Drew ("Inspector") && Drew ("No node selected."), "empty panels");
	CHECK (CardsAre (""), "no cards without a node");

	/* + opens the menu; Create Node places one in view, with a Transform, selected */
	CHECK (Click (EditorNodePanels_Button ("create"), 1), "the + button");
	Frame ();
	CHECK (EditorNodePanels_MenuItem ("Template: door_hinged") != NULL, "templates listed in the create menu");
	CHECK (ChooseItem ("Create Node"), "Create Node chosen");
	const editor_node_id_t door = EditorNodeInspector_Selected ();
	CHECK (door != EDITOR_NODE_NONE && Node (door) && !strcmp (Node (door)->name, "node_1"), "a node made and selected");
	const editor_comp_transform_t *xf = Node (door) ? EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM) : NULL;
	CHECK (xf && xf->origin[0] == 64 && xf->origin[1] == 32, "placed where the host says");
	CHECK (EditorNodePanels_Row (door) != NULL && Drew ("node_1"), "shown in the Hierarchy");
	CHECK (CardsAre ("Node,Transform"), "Node and Transform cards");
	CHECK (!strcmp (Shows ("transform.origin", 0), "64") && !strcmp (Shows ("transform.origin", 1), "32") && !strcmp (Shows ("name", 0), "node_1"), "values shown");

	/* Add Component: Model, then the Hinge preset (Interactable + PhysicsJoint revolute), one step each */
	CHECK (Click (EditorNodePanels_Button ("add_component"), 1), "Add Component");
	Frame ();
	CHECK (EditorNodePanels_MenuItem ("Transform") && !UI_IsEnabled (EditorNodePanels_MenuItem ("Transform")), "a component it has is not offered");
	CHECK (ChooseItem ("Model"), "Model chosen");
	CHECK (CardsAre ("Node,Transform,Model"), "a Model card");
	Click (EditorNodePanels_Button ("add_component"), 1);
	CHECK (ChooseItem ("Hinge"), "Hinge chosen");
	CHECK (CardsAre ("Node,Transform,Model,Interactable,Hinge Joint"), "the Hinge preset: Interactable and a joint titled Hinge Joint");
	const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (Node (door), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (joint && joint->type == EDITOR_JOINT_REVOLUTE && EditorNode_GetComponent (Node (door), EDITOR_COMP_INTERACTABLE), "a revolute PhysicsJoint, no Hinge type");
	CHECK (Undo () == EDITOR_HISTORY_NODE, "the preset is one step");
	Frame ();
	CHECK (CardsAre ("Node,Transform,Model"), "undone together");
	CHECK (EditorNodePanels_AddComponent ("Hinge") && !EditorNodePanels_AddComponent ("Hinge"), "again by name, and not twice");
	CHECK (!EditorNodePanels_AddComponent ("Model") && strstr (status, "already"), "a second Model refused: %s", status);
	CHECK (!EditorNodePanels_AddComponent ("Wheel"), "an unknown entry");
	Frame ();

	/* a typed value: Enter commits it, one step */
	CHECK (Type ("transform.origin", 0, "128", true), "typed X");
	xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
	CHECK (xf->origin[0] == 128 && xf->origin[1] == 32 && !strcmp (status, "transform.origin set"), "X set alone: %g %g", xf->origin[0], xf->origin[1]);
	CHECK (Undo () == EDITOR_HISTORY_NODE, "one step");
	Frame ();
	xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
	CHECK (xf->origin[0] == 64 && !strcmp (Shows ("transform.origin", 0), "64"), "undone, and shown");
	/* leaving the field commits; Escape gives it up */
	CHECK (Type ("transform.origin", 1, "48", false), "typed Y");
	Click (EditorNodePanels_Row (door), 1);
	Frame ();
	xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
	CHECK (xf->origin[1] == 48, "committed on leaving: %g", xf->origin[1]);
	CHECK (Type ("transform.origin", 2, "999", false), "typed Z");
	CHECK (EditorNodePanels_CancelEdit (), "Escape");
	UI_Focus (ctx, NULL);
	Frame ();
	xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
	CHECK (xf->origin[2] == 0 && !strcmp (Shows ("transform.origin", 2), "0"), "given up: %g, shows %s", xf->origin[2], Shows ("transform.origin", 2));
	/* refused: the reason, nothing changed */
	CHECK (Type ("joint.mass", 0, "-1", true), "typed a mass");
	joint = EditorNode_GetComponent (Node (door), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (joint->mass == 0 && strstr (status, "0 or more"), "refused: %s", status);
	UI_Focus (ctx, NULL);
	Frame ();
	/* a name */
	CHECK (Type ("name", 0, "door", true) && !strcmp (Node (door)->name, "door"), "renamed");
	CHECK (Type ("name", 0, "two words", true) && !strcmp (Node (door)->name, "door"), "a bad name refused");
	UI_Focus (ctx, NULL);
	Frame ();

	/* a dropdown: the joint's type; the card's title follows */
	CHECK (Click (EditorNodePanels_Dropdown ("joint.type"), 1), "joint type dropdown");
	CHECK (ChooseItem ("prismatic"), "prismatic chosen");
	CHECK (CardsAre ("Node,Transform,Model,Interactable,Slider Joint"), "now a Slider Joint");
	CHECK (Click (EditorNodePanels_Dropdown ("interactable.kind"), 1) && ChooseItem ("use"), "kind chosen");
	CHECK (!strcmp (((editor_comp_interactable_t *)EditorNode_GetComponent (Node (door), EDITOR_COMP_INTERACTABLE))->type, "use"), "kind set");

	/* a checkbox: refused without a range, then a range turns it on */
	CHECK (Click (EditorNodePanels_Checkbox ("joint.enable_limit"), 1), "Use Limits");
	Frame ();
	CHECK (!UI_IsChecked (EditorNodePanels_Checkbox ("joint.enable_limit")) && strstr (status, "range first"), "refused: %s", status);
	CHECK (Type ("joint.limits", 1, "40", true), "limit max typed");
	joint = EditorNode_GetComponent (Node (door), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (joint->limits[1] == 40 && joint->enable_limit && UI_IsChecked (EditorNodePanels_Checkbox ("joint.enable_limit")), "a range: limits on, box checked");
	CHECK (Click (EditorNodePanels_Checkbox ("joint.enable_limit"), 1), "unchecked");
	Frame ();
	joint = EditorNode_GetComponent (Node (door), EDITOR_COMP_PHYSICS_JOINT);
	CHECK (!joint->enable_limit && joint->limits[1] == 40, "limits off, kept");

	/* a scrub: a drag along a number's handle, one step for the whole drag */
	{
		ui_control_t *handle = EditorNodePanels_ScrubHandle ("transform.origin", 0);
		float		  x, y;
		CHECK (handle != NULL, "an X handle");
		Centre (handle, &x, &y);
		xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
		const float start = xf->origin[0];
		UI_MouseMove (ctx, x, y);
		UI_MouseButton (ctx, 1, true, x, y);
		for (int i = 1; i <= 10; ++i) { UI_MouseMove (ctx, x + 3 * i, y); EditorNodePanels_Update (); }
		CHECK (EditorNodePanels_Scrubbing (), "scrubbing");
		UI_MouseButton (ctx, 1, false, x + 30, y);
		Frame ();
		xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
		CHECK (xf->origin[0] == start + 30 && !strcmp (Shows ("transform.origin", 0), "94"), "scrubbed by 30: %g", xf->origin[0]);
		CHECK (Undo () == EDITOR_HISTORY_NODE, "one step");
		xf = EditorNode_GetComponent (Node (door), EDITOR_COMP_TRANSFORM);
		CHECK (xf->origin[0] == start, "the whole drag undone: %g", xf->origin[0]);
		Frame ();
	}

	/* a model picked from the list */
	CHECK (Click (EditorNodePanels_Button ("pick_model"), 1) && ChooseItem ("progs/door.mdl"), "a model picked");
	CHECK (!strcmp (((editor_comp_model_t *)EditorNode_GetComponent (Node (door), EDITOR_COMP_MODEL))->path, "progs/door.mdl"), "model path set");

	/* a brush ref chosen from the map's brushes and groups */
	CHECK (Click (EditorNodePanels_Button ("add_component"), 1) && ChooseItem ("Geometry"), "geometry added");
	CHECK (Click (EditorNodePanels_Dropdown ("geometry.ref"), 1) && ChooseItem ("crate"), "brush ref chosen");
	CHECK (!strcmp (((editor_comp_geometry_t *)EditorNode_GetComponent (Node (door), EDITOR_COMP_GEOMETRY))->ref, "crate"), "ref is crate");
	CHECK (Click (EditorNodePanels_Button ("remove:Geometry"), 1), "remove Geometry");
	Frame ();

	/* removing a component with its x */
	CHECK (Click (EditorNodePanels_Button ("remove:Model"), 1), "remove Model");
	Frame ();
	CHECK (CardsAre ("Node,Transform,Interactable,Slider Joint") && !EditorNode_GetComponent (Node (door), EDITOR_COMP_MODEL), "Model gone");
	/* a fold */
	CHECK (Click (EditorNodePanels_Button ("fold:Transform"), 1), "fold Transform");
	Frame ();
	CHECK (!EditorNodePanels_FieldEdit ("transform.origin", 0), "folded: no fields");
	Click (EditorNodePanels_Button ("fold:Transform"), 1);
	Frame ();
	CHECK (EditorNodePanels_FieldEdit ("transform.origin", 0) != NULL, "open again");

	/* the Hierarchy: another node, dragged onto the first is its child; onto nothing, at the top */
	const editor_node_id_t handle = EditorNodePanels_CreateNode (true, EDITOR_NODE_NONE);
	Frame ();
	CHECK (handle && EditorNodeInspector_Selected () == handle && CardsAre ("Node,Transform"), "a second node, selected");
	{
		float x0, y0, x1, y1;
		Centre (EditorNodePanels_Row (handle), &x0, &y0);
		Centre (EditorNodePanels_Row (door), &x1, &y1);
		UI_MouseMove (ctx, x0, y0);
		UI_MouseButton (ctx, 1, true, x0, y0);
		UI_MouseMove (ctx, x0, (y0 + y1) * 0.5f);
		UI_MouseMove (ctx, x1, y1);
		UI_MouseButton (ctx, 1, false, x1, y1);
		Frame ();
		CHECK (Node (handle)->parent == door, "dropped on the door: its child");
		CHECK (Undo () == EDITOR_HISTORY_NODE && Node (handle)->parent == EDITOR_NODE_NONE, "one step");
		EditorNodeUI_HistoryPop (true, NULL);
		Frame ();
		Centre (EditorNodePanels_Row (handle), &x0, &y0);
		UI_MouseMove (ctx, x0, y0);
		UI_MouseButton (ctx, 1, true, x0, y0);
		UI_MouseMove (ctx, x0, y0 + 100);
		UI_MouseMove (ctx, x0, 600);
		UI_MouseButton (ctx, 1, false, x0, 600);
		Frame ();
		CHECK (Node (handle)->parent == EDITOR_NODE_NONE, "dropped on nothing: at the top");
	}
	/* the parent dropdown */
	EditorNodeInspector_Select (handle);
	Frame ();
	CHECK (Click (EditorNodePanels_Dropdown ("parent"), 1) && ChooseItem ("door"), "parent chosen");
	CHECK (Node (handle)->parent == door, "parent set by the dropdown");
	/* a click on a row selects; on nothing, none */
	host_selected_calls = 0;
	Click (EditorNodePanels_Row (door), 1);
	Frame ();
	CHECK (EditorNodeInspector_Selected () == door && host_selected_calls == 1, "a row selects, and tells the host");
	/* right click: the context menu; Create Child Node, then Delete */
	Click (EditorNodePanels_Row (door), 2);
	CHECK (ChooseItem ("Create Child Node"), "child made");
	const editor_node_id_t child = EditorNodeInspector_Selected ();
	CHECK (child != door && Node (child) && Node (child)->parent == door, "under the door");
	Click (EditorNodePanels_Row (child), 2);
	CHECK (ChooseItem ("Delete") && !Node (child) && EditorNodeInspector_Selected () == EDITOR_NODE_NONE, "deleted");
	Frame ();
	CHECK (CardsAre ("") && !EditorNodePanels_Row (child), "gone from both panels");
	/* a template placed from the menu */
	Click (EditorNodePanels_Button ("create"), 1);
	CHECK (ChooseItem ("Template: door_hinged") && !strcmp (placed_template, "door_hinged"), "template placed");
	CHECK (EditorNodeInspector_Selected () != EDITOR_NODE_NONE && !strcmp (Node (EditorNodeInspector_Selected ())->name, "from_template"), "and selected");

	/* A component the map's script declares: offered, edited, removed, undone. */
	{
		editor_script_registry_t reg;
		const char			  *qs = "component Spin { float turns; vector axis; bool fast; }\n";
		CHECK (EditorScript_Parse (&reg, qs, strlen (qs)) && reg.count == 1 && !reg.error[0], "script: %s", reg.error);
		EditorScript_Set (&reg);
		EditorNodeInspector_Select (handle);
		Frame ();
		CHECK (Click (EditorNodePanels_Button ("add_component"), 1), "Add Component");
		CHECK (EditorNodePanels_MenuItem ("Spin") != NULL, "Spin is offered");
		CHECK (ChooseItem ("Spin"), "Spin chosen");
		CHECK (CardsAre ("Node,Transform,Spin"), "a Spin card");
		const editor_script_field_value_t *turns = EditorNode_ScriptField (Node (handle), "Spin", "turns");
		CHECK (turns && turns->kind == 'f' && turns->number == 0, "turns starts at 0");
		CHECK (Type ("qs.Spin.turns", 0, "3.5", true), "typed turns");
		turns = EditorNode_ScriptField (Node (handle), "Spin", "turns");
		CHECK (turns && turns->number == 3.5f, "turns set: %g", turns ? turns->number : -1);
		CHECK (Click (EditorNodePanels_Button ("remove:Spin"), 1), "remove Spin");
		Frame ();
		CHECK (!EditorNode_FindScript (Node (handle), "Spin"), "Spin gone");
		CHECK (Undo () == EDITOR_HISTORY_NODE && EditorNode_FindScript (Node (handle), "Spin"), "removing it is one step");
		turns = EditorNode_ScriptField (Node (handle), "Spin", "turns");
		CHECK (turns && turns->number == 3.5f, "and the value comes back");
		EditorScript_Clear ();
	}

	EditorNodePanels_Destroy ();
	UI_Destroy (ctx);
	EditorNodeUI_Shutdown ();
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("node panels: ok\n");
	return failures ? 1 : 0;
}
