/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The model editor: a screen of its own for looking at any model the game has, turning it about, going through its
 * frames and skins, and, for a character built from parts (character.h), choosing its parts and colours and
 * building it. Include after quakedef.h. See docs/model-editor.md. */
#ifndef QUIVER_MODEL_EDITOR_H
#define QUIVER_MODEL_EDITOR_H

void	 ModelEditor_Init (void);
qboolean ModelEditor_IsActive (void);
/* Each frame on the main thread: the pointer, the model made ready to draw, an animation moved on. */
void ModelEditor_Frame (void);
/* The screen, in the pass the interface is drawn in. Nothing is loaded here. */
void ModelEditor_Draw (cb_context_t *cbx);
/* A key or mouse button while the screen is up. True if it was taken: a key bound to the console or to a
 * screenshot is not, so that both still work. */
qboolean ModelEditor_KeyEvent (int key, qboolean down);
/* Whether typing is going into one of its text fields, and what was typed. */
qboolean ModelEditor_WantsText (void);
void	 ModelEditor_TextInput (const char *utf8);

#endif
