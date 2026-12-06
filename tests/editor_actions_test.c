/* The editor action registry: registration rules, shortcut lookup and gating. */
#include "editor_actions.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int	runs[8];
static bool gate = true, toggle;
static void run (void *user) { ++runs[(int)(size_t)user]; }
static bool enabled (void *user) { (void)user; return gate; }
static bool checked (void *user) { (void)user; return toggle; }
static const char *key_name (int key) { return key == 200 ? "Del" : key == 9 ? "Tab" : NULL; }

static editor_action_t make (const char *id, int key, unsigned modifiers, int slot)
{
	editor_action_t action = {.id = id, .label = "Label", .menu = "Menu", .shortcuts = {{key, modifiers}}, .run = run, .user = (void *)(size_t)slot};
	return action;
}

static void registration (void)
{
	EditorActions_Clear ();
	assert (EditorActions_Count () == 0 && !EditorActions_Get (0) && !EditorActions_Find ("a") && !EditorActions_Find (NULL));
	editor_action_t a = make ("a", 's', EDITOR_ACTION_CTRL, 0), b = make ("b", 'z', EDITOR_ACTION_CTRL, 1);
	assert (EditorActions_Register (&a) && EditorActions_Register (&b) && EditorActions_Count () == 2);
	assert (EditorActions_Get (0)->id == a.id && EditorActions_Get (1)->id == b.id && !EditorActions_Get (2));
	assert (EditorActions_Find ("b") == EditorActions_Get (1));

	/* Rejected: no identifier, label or callback; unknown modifier bits; a
	 * shortcut another action owns; the same shortcut twice in one action. */
	editor_action_t bad = make ("", 'q', 0, 2);
	assert (!EditorActions_Register (NULL) && !EditorActions_Register (&bad));
	bad = make ("c", 'q', 0, 2); bad.label = NULL;
	assert (!EditorActions_Register (&bad));
	bad = make ("c", 'q', 0, 2); bad.run = NULL;
	assert (!EditorActions_Register (&bad));
	bad = make ("c", 'q', 4, 2);
	assert (!EditorActions_Register (&bad));
	bad = make ("c", 's', EDITOR_ACTION_CTRL, 2);
	assert (!EditorActions_Register (&bad));
	bad = make ("c", 'q', 0, 2); bad.shortcuts[1] = bad.shortcuts[0];
	assert (!EditorActions_Register (&bad));
	bad = make ("c", 'q', 0, 2); bad.shortcuts[1] = (editor_shortcut_t){'z', EDITOR_ACTION_CTRL};
	assert (!EditorActions_Register (&bad));
	assert (EditorActions_Count () == 2 && !EditorActions_Find ("c"));

	/* The same key with different modifiers is a different shortcut. */
	editor_action_t c = make ("c", 's', 0, 2);
	assert (EditorActions_Register (&c) && EditorActions_Count () == 3);

	/* Registering an identifier again replaces it in place, and it may keep
	 * or change its own shortcuts but not take another action's. */
	a.label = "Renamed";
	assert (EditorActions_Register (&a) && EditorActions_Count () == 3 && !strcmp (EditorActions_Get (0)->label, "Renamed"));
	a.shortcuts[0] = (editor_shortcut_t){'w', EDITOR_ACTION_CTRL};
	assert (EditorActions_Register (&a) && EditorActions_ForKey ('w', EDITOR_ACTION_CTRL) == EditorActions_Get (0));
	assert (!EditorActions_ForKey ('s', EDITOR_ACTION_CTRL)); /* the old shortcut is released */
	a.shortcuts[0] = (editor_shortcut_t){'z', EDITOR_ACTION_CTRL};
	assert (!EditorActions_Register (&a) && EditorActions_ForKey ('w', EDITOR_ACTION_CTRL) == EditorActions_Get (0));

	/* The table is bounded. */
	EditorActions_Clear ();
	static char ids[300][8];
	int			accepted = 0;
	for (int i = 0; i < 300; ++i)
	{
		snprintf (ids[i], sizeof (ids[i]), "id%d", i);
		editor_action_t action = make (ids[i], 0, 0, 0);
		accepted += EditorActions_Register (&action);
	}
	assert (accepted == 256 && EditorActions_Count () == 256);
	EditorActions_Clear ();
}

static void lookup (void)
{
	EditorActions_Clear ();
	editor_action_t save = make ("save", 's', EDITOR_ACTION_CTRL, 0), undo = make ("undo", 'z', EDITOR_ACTION_CTRL, 1);
	editor_action_t redo = make ("redo", 'y', EDITOR_ACTION_CTRL, 2), face = make ("face", 'f', 0, 3);
	editor_action_t back = make ("back", '[', 0, 4), shrink = make ("shrink", '[', EDITOR_ACTION_SHIFT, 5);
	redo.shortcuts[1] = (editor_shortcut_t){'z', EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT};
	assert (EditorActions_Register (&save) && EditorActions_Register (&undo) && EditorActions_Register (&redo));
	assert (EditorActions_Register (&face) && EditorActions_Register (&back) && EditorActions_Register (&shrink));
	const editor_action_t *a_save = EditorActions_Find ("save"), *a_undo = EditorActions_Find ("undo"), *a_redo = EditorActions_Find ("redo");
	const editor_action_t *a_face = EditorActions_Find ("face"), *a_back = EditorActions_Find ("back"), *a_shrink = EditorActions_Find ("shrink");

	/* Ctrl is strict in both directions. */
	assert (EditorActions_ForKey ('s', EDITOR_ACTION_CTRL) == a_save && !EditorActions_ForKey ('s', 0));
	assert (EditorActions_ForKey ('f', 0) == a_face && !EditorActions_ForKey ('f', EDITOR_ACTION_CTRL));
	/* Shift selects a Shift binding when one exists for the key... */
	assert (EditorActions_ForKey ('z', EDITOR_ACTION_CTRL) == a_undo);
	assert (EditorActions_ForKey ('z', EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT) == a_redo);
	assert (EditorActions_ForKey ('y', EDITOR_ACTION_CTRL) == a_redo);
	assert (EditorActions_ForKey ('[', 0) == a_back && EditorActions_ForKey ('[', EDITOR_ACTION_SHIFT) == a_shrink);
	/* ...and otherwise does not block a binding made without it. */
	assert (EditorActions_ForKey ('f', EDITOR_ACTION_SHIFT) == a_face);
	assert (EditorActions_ForKey ('s', EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT) == a_save);
	assert (!EditorActions_ForKey ('f', EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT));
	/* Unbound keys, unused slots and unknown modifier bits. */
	assert (!EditorActions_ForKey ('q', 0) && !EditorActions_ForKey (0, 0) && !EditorActions_ForKey (-5, 0));
	assert (EditorActions_ForKey ('f', 64) == a_face);

	/* Running respects the gate; checked is false unless the action toggles. */
	editor_action_t gated = make ("gated", 'g', 0, 6);
	gated.enabled = enabled; gated.checked = checked;
	assert (EditorActions_Register (&gated));
	const editor_action_t *a_gated = EditorActions_Find ("gated");
	assert (EditorActions_Enabled (a_face) && !EditorActions_Checked (a_face) && EditorActions_Run (a_face) && runs[3] == 1);
	assert (EditorActions_Enabled (a_gated) && EditorActions_Run (a_gated) && runs[6] == 1);
	gate = false;
	assert (!EditorActions_Enabled (a_gated) && !EditorActions_Run (a_gated) && runs[6] == 1);
	assert (EditorActions_ForKey ('g', 0) == a_gated); /* lookup does not hide a disabled action */
	gate = true; toggle = true;
	assert (EditorActions_Checked (a_gated));
	assert (!EditorActions_Enabled (NULL) && !EditorActions_Checked (NULL) && !EditorActions_Run (NULL));
	EditorActions_Clear ();
}

static void formatting (void)
{
	EditorActions_Clear ();
	editor_action_t redo = make ("redo", 'y', EDITOR_ACTION_CTRL, 0), del = make ("delete", 200, 0, 1), odd = make ("odd", 300, 0, 2);
	redo.shortcuts[1] = (editor_shortcut_t){'z', EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT};
	editor_action_t bracket = make ("bracket", ']', EDITOR_ACTION_SHIFT, 3), none = make ("none", 0, 0, 4);
	assert (EditorActions_Register (&redo) && EditorActions_Register (&del) && EditorActions_Register (&odd));
	assert (EditorActions_Register (&bracket) && EditorActions_Register (&none));
	char text[32];
	assert (EditorActions_FormatShortcut (EditorActions_Find ("redo"), 0, key_name, text, sizeof (text)) == 6 && !strcmp (text, "Ctrl+Y"));
	assert (EditorActions_FormatShortcut (EditorActions_Find ("redo"), 1, key_name, text, sizeof (text)) && !strcmp (text, "Ctrl+Shift+Z"));
	assert (EditorActions_FormatShortcut (EditorActions_Find ("delete"), 0, key_name, text, sizeof (text)) && !strcmp (text, "Del"));
	assert (EditorActions_FormatShortcut (EditorActions_Find ("bracket"), 0, NULL, text, sizeof (text)) && !strcmp (text, "Shift+]"));
	/* An unused slot, a key nobody can name, a bad index and a short buffer. */
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("none"), 0, key_name, text, sizeof (text)) && !*text);
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("delete"), 1, key_name, text, sizeof (text)) && !*text);
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("odd"), 0, key_name, text, sizeof (text)) && !*text);
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("delete"), 0, NULL, text, sizeof (text)) && !*text);
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("redo"), 2, key_name, text, sizeof (text)));
	assert (!EditorActions_FormatShortcut (EditorActions_Find ("redo"), 1, key_name, text, 8) && !*text);
	assert (!EditorActions_FormatShortcut (NULL, 0, key_name, text, sizeof (text)));
	EditorActions_Clear ();
}

int main (void)
{
	registration ();
	lookup ();
	formatting ();
	puts ("editor action registry tests passed");
	return 0;
}
