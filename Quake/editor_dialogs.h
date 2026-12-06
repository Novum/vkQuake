/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's File commands: the Open and Save As dialogs, the prompt about
 * unsaved changes, and the recent maps. Include after quakedef.h. */
#ifndef QUIVER_EDITOR_DIALOGS_H
#define QUIVER_EDITOR_DIALOGS_H

#include "ui_control.h"
#include "editor_actions.h"

#define EDITOR_RECENT_SLOTS 4

/* The editor's controls build the dialogs in their own tree, tell this
 * module when that tree is gone, and call Update once a frame. */
qboolean EditorDialogs_Create (ui_context_t *context);
void	 EditorDialogs_Reset (void);
void	 EditorDialogs_Update (void);

/* New, Open and a recent map replace the document, so each first asks what
 * to do with unsaved changes: save them, discard them, or cancel. Save goes
 * to Save As for a map that has no name yet. Save As asks before replacing
 * another map. */
void EditorDialogs_New (void);
void EditorDialogs_Open (void);
void EditorDialogs_Save (void);
void EditorDialogs_SaveAs (void);
void EditorDialogs_OpenRecent (int slot);
/* The command palette lists the actions available now and narrows them as
 * you type; Enter runs the highlighted one. The shortcuts dialog lists every
 * action with its keys, followed by the pointer and camera controls. */
void EditorDialogs_Palette (void);
void EditorDialogs_Shortcuts (void);
/* The material browser: every material the game can see as a grid of
 * pictures, narrowed by a search. Picking one makes it the current
 * material; Enter, a double click or Use closes the browser on it. */
void EditorDialogs_Materials (void);
/* How the material is laid on the face chosen with the face tool: its
 * shift, scale and rotation as numbers. Enter or Apply puts them on the
 * face, Fit lays one whole picture over it, Reset removes the alignment;
 * the dialog stays open, so the 3D view behind it shows each change. */
void EditorDialogs_Alignment (void);
/* For the renderer's picture callback: the texture to draw for a grid
 * picture, or NULL while it has not been made. Asking is what gets it made. */
void *EditorDialogs_MaterialTexture (int image);
/* How an action reads in those lists, e.g. "Tools: Knife Tool". */
void EditorDialogs_ActionTitle (const editor_action_t *action, char *out, size_t size);
/* Controls that are not actions: what they do, and the input that does it.
 * Returns false past the end. */
qboolean EditorDialogs_DirectInput (size_t index, const char **what, const char **input);
/* The map name in a recent slot, or "" for an empty one. The pointer is
 * stable and its text follows the list. */
const char *EditorDialogs_RecentLabel (int slot);

#endif
