/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What is selected in the editor: an ordered set of volumes (sectors, or
 * brushes in a legacy map) and point entities. The last item is the primary
 * one, which single-item commands and the inspector act on. Independent of
 * the documents; indices are whatever the session uses. */
#ifndef QUIVER_EDITOR_SELECTION_H
#define QUIVER_EDITOR_SELECTION_H

#include <stdbool.h>

#define EDITOR_SELECTION_MAX 4096

typedef enum { EDITOR_ITEM_VOLUME, EDITOR_ITEM_POINT } editor_item_kind_t;
typedef struct
{
	editor_item_kind_t kind;
	int				   index;
} editor_item_t;
typedef struct
{
	editor_item_t items[EDITOR_SELECTION_MAX];
	int			  count;
} editor_selection_t;

void EditorSelection_Clear (editor_selection_t *selection);
bool EditorSelection_Contains (const editor_selection_t *selection, editor_item_t item);
/* Adds the item as primary; one already selected becomes primary. Fails for
 * a negative index or a full set. */
bool EditorSelection_Add (editor_selection_t *selection, editor_item_t item);
bool EditorSelection_Remove (editor_selection_t *selection, editor_item_t item);
/* Selects an unselected item as primary, or deselects a selected one.
 * Returns whether it is selected afterwards. */
bool EditorSelection_Toggle (editor_selection_t *selection, editor_item_t item);
/* Replaces the selection, keeping the order given; a repeated item keeps
 * its last position. Invalid items are skipped. */
void EditorSelection_Set (editor_selection_t *selection, const editor_item_t *items, int count);
bool EditorSelection_Primary (const editor_selection_t *selection, editor_item_t *item);
/* The indices of one kind, ascending. Returns how many there are; at most
 * capacity are written. */
int EditorSelection_Indices (const editor_selection_t *selection, editor_item_kind_t kind, int *indices, int capacity);

#endif
