/* The editor's selection set: order, primary item, toggling and limits. */
#include "editor_selection.h"
#include <assert.h>
#include <stdio.h>

static editor_item_t volume (int index) { return (editor_item_t){EDITOR_ITEM_VOLUME, index}; }
static editor_item_t point (int index) { return (editor_item_t){EDITOR_ITEM_POINT, index}; }
static bool primary_is (const editor_selection_t *s, editor_item_t want)
{
	editor_item_t got;
	return EditorSelection_Primary (s, &got) && got.kind == want.kind && got.index == want.index;
}

int main (void)
{
	static editor_selection_t s;
	editor_item_t item;
	int indices[8];

	EditorSelection_Clear (&s);
	assert (s.count == 0 && !EditorSelection_Primary (&s, &item) && !EditorSelection_Contains (&s, volume (0)));
	assert (!EditorSelection_Remove (&s, volume (0)) && EditorSelection_Indices (&s, EDITOR_ITEM_VOLUME, indices, 8) == 0);

	/* The item added last is primary. A volume and a point with the same
	 * index are different items. */
	assert (EditorSelection_Add (&s, volume (3)) && EditorSelection_Add (&s, point (3)) && EditorSelection_Add (&s, volume (1)));
	assert (s.count == 3 && primary_is (&s, volume (1)) && EditorSelection_Contains (&s, point (3)) && !EditorSelection_Contains (&s, point (1)));
	/* Adding a selected item makes it primary without duplicating it. */
	assert (EditorSelection_Add (&s, volume (3)) && s.count == 3 && primary_is (&s, volume (3)));
	assert (s.items[0].kind == EDITOR_ITEM_POINT && s.items[1].index == 1);
	/* Invalid items are refused. */
	assert (!EditorSelection_Add (&s, volume (-1)) && !EditorSelection_Add (&s, (editor_item_t){(editor_item_kind_t)7, 0}) && s.count == 3);
	assert (!EditorSelection_Add (NULL, volume (0)) && !EditorSelection_Contains (NULL, volume (0)));

	/* Indices come back ascending, per kind, with the full count even when
	 * the buffer is short. */
	assert (EditorSelection_Add (&s, volume (9)) && EditorSelection_Add (&s, volume (0)));
	assert (EditorSelection_Indices (&s, EDITOR_ITEM_VOLUME, indices, 8) == 4 && indices[0] == 0 && indices[1] == 1 && indices[2] == 3 && indices[3] == 9);
	assert (EditorSelection_Indices (&s, EDITOR_ITEM_POINT, indices, 8) == 1 && indices[0] == 3);
	assert (EditorSelection_Indices (&s, EDITOR_ITEM_VOLUME, indices, 2) == 4 && EditorSelection_Indices (&s, EDITOR_ITEM_VOLUME, NULL, 0) == 4);

	/* Toggle deselects a selected item and selects another as primary. */
	assert (!EditorSelection_Toggle (&s, volume (0)) && s.count == 4 && primary_is (&s, volume (9)));
	assert (EditorSelection_Toggle (&s, point (5)) && s.count == 5 && primary_is (&s, point (5)));
	assert (EditorSelection_Remove (&s, point (5)) && !EditorSelection_Remove (&s, point (5)) && primary_is (&s, volume (9)));

	/* Set replaces everything; a repeat keeps its last position, bad items are skipped. */
	const editor_item_t replacement[] = {volume (4), point (2), volume (-3), volume (4), point (7)};
	EditorSelection_Set (&s, replacement, 5);
	assert (s.count == 3 && s.items[0].kind == EDITOR_ITEM_POINT && s.items[0].index == 2 && s.items[1].index == 4 && primary_is (&s, point (7)));
	EditorSelection_Set (&s, NULL, 3);
	assert (s.count == 0);
	EditorSelection_Set (&s, replacement, 0);
	assert (s.count == 0);

	/* The set is bounded; a full one still lets a member become primary. */
	for (int i = 0; i < EDITOR_SELECTION_MAX; ++i) assert (EditorSelection_Add (&s, volume (i)));
	assert (s.count == EDITOR_SELECTION_MAX && !EditorSelection_Add (&s, point (0)) && !EditorSelection_Toggle (&s, point (0)));
	assert (EditorSelection_Add (&s, volume (0)) && s.count == EDITOR_SELECTION_MAX && primary_is (&s, volume (0)));
	EditorSelection_Clear (&s);
	assert (s.count == 0);
	puts ("editor selection tests passed");
	return 0;
}
