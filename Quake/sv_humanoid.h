/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The articulated humanoid as the server has it: a free body standing on a
 * floor, stepped each tick or by a trainer over the bridge, and drawn by the
 * renderer. Include after quakedef.h. See docs/mannequin.md. */
#ifndef QUIVER_SV_HUMANOID_H
#define QUIVER_SV_HUMANOID_H

void	 SV_Humanoid_Init (void); /* cvars and commands */
void	 SV_Humanoid_Reset (void); /* the map changed or the server stopped */
void	 SV_Humanoid_Tick (double frametime); /* once a tick, after the game's systems */
/* For whoever draws it: whether there is a humanoid, and its links. */
qboolean SV_Humanoid_Active (void);
int		 SV_Humanoid_LinkCount (void);
int		 SV_Humanoid_LinkParent (int link);
void	 SV_Humanoid_LinkPosition (int link, vec3_t out);

#endif
