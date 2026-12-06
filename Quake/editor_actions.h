/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's commands as data: each action has an identifier, a label, a
 * menu, default shortcuts and callbacks. Keyboard dispatch reads this table,
 * and so will menus, toolbars and the command palette. Independent of the
 * engine; key codes are whatever the caller's input layer uses. */
#ifndef QUIVER_EDITOR_ACTIONS_H
#define QUIVER_EDITOR_ACTIONS_H

#include <stdbool.h>
#include <stddef.h>

#define EDITOR_ACTION_CTRL			1u
#define EDITOR_ACTION_SHIFT			2u
#define EDITOR_ACTION_MAX_SHORTCUTS 2

typedef struct
{
	int		 key; /* zero for an unused slot */
	unsigned modifiers;
} editor_shortcut_t;

typedef struct
{
	const char		 *id;	 /* stable, unique, e.g. "file.save" */
	const char		 *label; /* shown to the user, e.g. "Save"; may change, and "" hides the action from menus */
	const char		 *menu;	 /* top-level menu it belongs to, or NULL to keep it out of menus */
	editor_shortcut_t shortcuts[EDITOR_ACTION_MAX_SHORTCUTS];
	/* NULL enabled means always available; NULL checked means not a toggle. */
	bool (*enabled) (void *user);
	bool (*checked) (void *user);
	void (*run) (void *user);
	void *user;
} editor_action_t;

/* Strings are not copied and must outlive the registration. Registering an
 * identifier again replaces it in place, keeping its position. Fails for a
 * missing identifier, a NULL label or run callback, a full table, or a shortcut that
 * another action already has. */
bool				   EditorActions_Register (const editor_action_t *action);
void				   EditorActions_Clear (void);
size_t				   EditorActions_Count (void);
const editor_action_t *EditorActions_Get (size_t index); /* registration order */
const editor_action_t *EditorActions_Find (const char *id);

/* Ctrl must match exactly. Shift must match when some action binds the key
 * with Shift; otherwise an action bound without Shift also answers while
 * Shift is held, so a modifier used for another purpose does not block it. */
const editor_action_t *EditorActions_ForKey (int key, unsigned modifiers);

bool EditorActions_Enabled (const editor_action_t *action);
bool EditorActions_Checked (const editor_action_t *action);
/* Runs an enabled action and returns true; a disabled one is left alone. */
bool EditorActions_Run (const editor_action_t *action);

/* Writes e.g. "Ctrl+Shift+Z" for shortcut slot index and returns its length,
 * or 0 for an unused slot. Printable keys are shown in upper case; key_name,
 * which may be NULL, names the others and may return NULL. */
size_t EditorActions_FormatShortcut (const editor_action_t *action, int index, const char *(*key_name) (int key), char *out, size_t size);

#endif
