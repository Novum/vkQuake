/* SPDX-License-Identifier: GPL-2.0-or-later */
/* How the server's players hold themselves: crouched or standing, how much
 * wind they have left to run on, and how far they lean. Include after
 * quakedef.h. See docs/stance.md. */
#ifndef QUIVER_SV_STANCE_H
#define QUIVER_SV_STANCE_H

/* What a client's move carries besides attack and jump, in the same byte. */
#define SV_STANCE_CROUCH 8
#define SV_STANCE_RUN	 16

/* What game code declares to have an entity that is no player collide as
 * the box it is, and not as the nearest size of box the map was cut for:
 *
 *   component ExactBox { float on; }
 */
#define SV_EXACT_BOX_COMPONENT "ExactBox"
#define SV_EXACT_BOX_LAYOUT	   "f"

void SV_Stance_Init (void);
/* Once a tick, before anything moves. */
void SV_Stance_Frame (void);
/* What a client's move said, and what its "lean" command said. */
void SV_Stance_Buttons (client_t *client, int bits);
void SV_Stance_LeanCommand (client_t *client, const char *command);
/* A client's turn: stands it up or sits it down as it asks and as there is
 * room, spends or restores its wind, and leans it. */
void SV_Stance_Think (client_t *client, edict_t *ent, float frametime);
/* The fastest the client may go now, or 0 for the old rule alone. */
float SV_Stance_MaxSpeed (const client_t *client);
/* Whether an entity is moved as the box it is. */
qboolean SV_Stance_ExactBox (const edict_t *ent);
/* A player's shots come from where it leans to and from as low as it
 * crouches: its entity is put there while its own game code runs, and put
 * back after. */
void SV_Stance_Shift (edict_t *ent, qboolean there);
/* For the screen of whoever is playing on this machine: how far the eye is
 * from where it would be, and how far the player leans, -1 to 1 each way.
 * False for an entity that is no client of this server. */
qboolean SV_Stance_View (int entity, vec3_t offset, float lean[2]);
/* 1 fresh, 0 spent. */
float SV_Stance_Wind (int entity);
#endif
