/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_selection.h"
#include <stdlib.h>
#include <string.h>

static bool valid (editor_item_t item)
{
	return item.index >= 0 && (item.kind == EDITOR_ITEM_VOLUME || item.kind == EDITOR_ITEM_POINT);
}
static int find (const editor_selection_t *selection, editor_item_t item)
{
	for (int i = 0; i < selection->count; ++i)
		if (selection->items[i].kind == item.kind && selection->items[i].index == item.index)
			return i;
	return -1;
}
static void remove_at (editor_selection_t *selection, int position)
{
	memmove (&selection->items[position], &selection->items[position + 1], (size_t)(selection->count - position - 1) * sizeof (selection->items[0]));
	--selection->count;
}

void EditorSelection_Clear (editor_selection_t *selection)
{
	if (selection)
		selection->count = 0;
}

bool EditorSelection_Contains (const editor_selection_t *selection, editor_item_t item)
{
	return selection && find (selection, item) >= 0;
}

bool EditorSelection_Add (editor_selection_t *selection, editor_item_t item)
{
	if (!selection || !valid (item))
		return false;
	int position = find (selection, item);
	if (position >= 0)
		remove_at (selection, position);
	else if (selection->count == EDITOR_SELECTION_MAX)
		return false;
	selection->items[selection->count++] = item;
	return true;
}

bool EditorSelection_Remove (editor_selection_t *selection, editor_item_t item)
{
	int position = selection ? find (selection, item) : -1;
	if (position < 0)
		return false;
	remove_at (selection, position);
	return true;
}

bool EditorSelection_Toggle (editor_selection_t *selection, editor_item_t item)
{
	if (EditorSelection_Remove (selection, item))
		return false;
	return EditorSelection_Add (selection, item);
}

void EditorSelection_Set (editor_selection_t *selection, const editor_item_t *items, int count)
{
	if (!selection)
		return;
	selection->count = 0;
	for (int i = 0; items && i < count; ++i)
		EditorSelection_Add (selection, items[i]);
}

bool EditorSelection_Primary (const editor_selection_t *selection, editor_item_t *item)
{
	if (!selection || !selection->count)
		return false;
	if (item)
		*item = selection->items[selection->count - 1];
	return true;
}

static int ascending (const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return x < y ? -1 : x > y;
}

int EditorSelection_Indices (const editor_selection_t *selection, editor_item_kind_t kind, int *indices, int capacity)
{
	int found = 0, written = 0;
	if (!selection)
		return 0;
	for (int i = 0; i < selection->count; ++i)
		if (selection->items[i].kind == kind)
		{
			if (indices && written < capacity)
				indices[written++] = selection->items[i].index;
			++found;
		}
	if (indices && written > 1)
		qsort (indices, (size_t)written, sizeof (*indices), ascending);
	return found;
}
