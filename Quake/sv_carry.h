/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What goes with the game from one level into the next: the story's numbers,
 * the variables game code has asked to keep, and the components it has asked
 * to keep on its players. Include after quakedef.h.
 *
 * It is noted down as a level is left by changelevel, and is what the next
 * level begins with. It is kept while that level lasts, as the players'
 * spawn parameters are, so that a level begun again (restart) begins as it
 * did the first time; a saved game holds it too. A new game (map) begins
 * with nothing.
 *
 * Game code asks through builtins, which QuiverScript writes the calls to
 * for a `persist` variable or component (docs/quiverscript.md):
 *   - its function quiver_persist_save, if it has one, is called as a level
 *     is left, and gives each value to keep with persist_put_f, _v or _s;
 *   - as it is loaded for the next level it takes each back with
 *     persist_get_f, _v or _s, which give what was kept, or what they are
 *     handed if nothing was;
 *   - persist_component marks a component to stay on players. */
#ifndef QUIVER_SV_CARRY_H
#define QUIVER_SV_CARRY_H

void SV_Carry_Init (void);
/* A new game: nothing came with it. */
void SV_Carry_Clear (void);
/* A level is being left for another. The server's VM must be current, and its players still in it. */
void SV_Carry_Take (void);
/* A level is being set up, before its game code says what it has. One that is not being restored from a saved game
 * begins with the story as it was carried in. */
void SV_Carry_LevelBegins (qboolean restoring);
/* Someone has connected to a place a player was carried into the level in: nothing of that player's is theirs. */
void SV_Carry_PlayerIsNew (int client);
/* A player is about to be put in the level, before the game code is told of them: they are given the components
 * they came with. client counts from 0. The server's VM must be current. */
void SV_Carry_PlayerEnters (int client, edict_t *player);
/* A saved game keeps what its level was entered with, a line for each thing; a load clears, then gives each line
 * back (the text after the "carry.l" that begins it). */
void SV_Carry_WriteSave (void (*write) (void *context, const char *line), void *context);
void SV_Carry_ReadSave (const char *line);

/* Builtins, for the server's VM only. */
void PF_persist_get_f (void);
void PF_persist_get_v (void);
void PF_persist_get_s (void);
void PF_persist_put_f (void);
void PF_persist_put_v (void);
void PF_persist_put_s (void);

#endif
