/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_actions.h"
#include <stdio.h>
#include <string.h>

#define EDITOR_ACTIONS_MAX 256

static editor_action_t actions[EDITOR_ACTIONS_MAX];
static size_t		   action_count;

static const editor_action_t *shortcut_owner (int key, unsigned modifiers)
{
	for (size_t i = 0; i < action_count; ++i)
		for (int s = 0; s < EDITOR_ACTION_MAX_SHORTCUTS; ++s)
			if (actions[i].shortcuts[s].key == key && actions[i].shortcuts[s].modifiers == modifiers)
				return &actions[i];
	return NULL;
}

bool EditorActions_Register (const editor_action_t *action)
{
	if (!action || !action->id || !*action->id || !action->label || !action->run)
		return false;
	editor_action_t *existing = (editor_action_t *)EditorActions_Find (action->id);
	for (int s = 0; s < EDITOR_ACTION_MAX_SHORTCUTS; ++s)
	{
		const editor_shortcut_t *shortcut = &action->shortcuts[s];
		if (!shortcut->key)
			continue;
		if (shortcut->key < 0 || (shortcut->modifiers & ~(EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT)))
			return false;
		for (int other = 0; other < s; ++other)
			if (action->shortcuts[other].key == shortcut->key && action->shortcuts[other].modifiers == shortcut->modifiers)
				return false;
		const editor_action_t *owner = shortcut_owner (shortcut->key, shortcut->modifiers);
		if (owner && owner != existing)
			return false;
	}
	if (!existing)
	{
		if (action_count == EDITOR_ACTIONS_MAX)
			return false;
		existing = &actions[action_count++];
	}
	*existing = *action;
	return true;
}

void EditorActions_Clear (void)
{
	action_count = 0;
}

size_t EditorActions_Count (void)
{
	return action_count;
}

const editor_action_t *EditorActions_Get (size_t index)
{
	return index < action_count ? &actions[index] : NULL;
}

const editor_action_t *EditorActions_Find (const char *id)
{
	if (!id)
		return NULL;
	for (size_t i = 0; i < action_count; ++i)
		if (!strcmp (actions[i].id, id))
			return &actions[i];
	return NULL;
}

const editor_action_t *EditorActions_ForKey (int key, unsigned modifiers)
{
	if (key <= 0)
		return NULL;
	modifiers &= EDITOR_ACTION_CTRL | EDITOR_ACTION_SHIFT;
	const editor_action_t *exact = shortcut_owner (key, modifiers);
	if (exact || !(modifiers & EDITOR_ACTION_SHIFT))
		return exact;
	return shortcut_owner (key, modifiers & ~EDITOR_ACTION_SHIFT);
}

bool EditorActions_Enabled (const editor_action_t *action)
{
	return action && (!action->enabled || action->enabled (action->user));
}

bool EditorActions_Checked (const editor_action_t *action)
{
	return action && action->checked && action->checked (action->user);
}

bool EditorActions_Run (const editor_action_t *action)
{
	if (!EditorActions_Enabled (action))
		return false;
	action->run (action->user);
	return true;
}

size_t EditorActions_FormatShortcut (const editor_action_t *action, int index, const char *(*key_name) (int key), char *out, size_t size)
{
	if (out && size)
		*out = 0;
	if (!action || !out || !size || index < 0 || index >= EDITOR_ACTION_MAX_SHORTCUTS || !action->shortcuts[index].key)
		return 0;
	const editor_shortcut_t *shortcut = &action->shortcuts[index];
	const char				*name = key_name ? key_name (shortcut->key) : NULL;
	char					 printable[2] = {0, 0};
	if (!name)
	{
		if (shortcut->key <= 32 || shortcut->key >= 127)
			return 0;
		printable[0] = shortcut->key >= 'a' && shortcut->key <= 'z' ? (char)(shortcut->key - 'a' + 'A') : (char)shortcut->key;
		name = printable;
	}
	int length = snprintf (
		out, size, "%s%s%s", shortcut->modifiers & EDITOR_ACTION_CTRL ? "Ctrl+" : "", shortcut->modifiers & EDITOR_ACTION_SHIFT ? "Shift+" : "", name);
	if (length < 0 || (size_t)length >= size)
	{
		*out = 0;
		return 0;
	}
	return (size_t)length;
}
