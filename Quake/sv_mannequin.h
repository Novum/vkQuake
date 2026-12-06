/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The mannequin as the server has it: one free body on the world's floor,
 * stepped each tick or by a trainer over the bridge, and drawn by the
 * renderer. Include after quakedef.h. See docs/mannequin.md. */
#ifndef QUIVER_SV_MANNEQUIN_H
#define QUIVER_SV_MANNEQUIN_H

void	 SV_Mannequin_Init (void); /* cvars and commands */
void	 SV_Mannequin_Reset (void); /* the map changed or the server stopped */
void	 SV_Mannequin_Tick (double frametime); /* once a tick, after the game's systems */
/* For whoever draws it: whether there is a mannequin, and its joints. */
qboolean SV_Mannequin_Active (void);
int		 SV_Mannequin_JointCount (void);
int		 SV_Mannequin_JointParent (int joint);
void	 SV_Mannequin_JointPosition (int joint, vec3_t out);

#endif
