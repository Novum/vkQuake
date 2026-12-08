/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Faceposer: a voice line's words, phonemes and face curves, edited in the game over the face that says them,
 * as Source's Faceposer has it. `faceposer <entity> <sound>`. Include after quakedef.h. See docs/faceposer.md. */
#ifndef QUIVER_FACEPOSER_H
#define QUIVER_FACEPOSER_H

void	 Faceposer_Init (void);
qboolean Faceposer_IsActive (void);
/* Each frame on the main thread: the pointer, playback, a re-bake running. */
void	 Faceposer_Frame (void);
/* The panel, in the pass the interface is drawn in, over the world drawn as ever. */
void	 Faceposer_Draw (cb_context_t *cbx);
/* After the view is set up for a frame: the camera on the face, when it is on. */
void	 Faceposer_View (void);
/* A key or mouse button while it is up; true if it was taken (the console's and screenshot's keys are not). */
qboolean Faceposer_KeyEvent (int key, qboolean down);
qboolean Faceposer_WantsText (void);
void	 Faceposer_TextInput (const char *utf8);
/* Where the pointer is, in pixels, from each mouse event as it comes: a press and a drag go where they happened, not
 * where the pointer is by the time the events are read. */
void	 Faceposer_MouseAt (int x, int y);

#endif
