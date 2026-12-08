/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Characters on the server: an entity whose model was built from a .chr (character.h) can be told a pose, an
 * animation or an expression by name. Include after quakedef.h. See docs/characters.md. */
#ifndef QUIVER_SV_CHARACTER_H
#define QUIVER_SV_CHARACTER_H

#include "character.h"

void SV_Character_Init (void);
/* A level is being set up: nobody is moving, and what was read of the characters' files is read again when asked for. */
void SV_Character_Reset (void);
/* Each tick: entities that are in an animation are given its frame. */
void SV_Character_Tick (void);
/* Tells an entity a pose, an animation or an expression by name. False if its model is no character, or the
 * character has nothing of that name. */
qboolean SV_Character_Tell (edict_t *entity, const char *name);
/* Several at once, as a dialogue file has them: names divided by commas or blanks. */
void SV_Character_TellAll (edict_t *entity, const char *names);
/* Animations under way are in a saved game, a line each; a load gives each back (the text after "chr.m"). */
void SV_Character_WriteSave (void (*write) (void *context, const char *line), void *context);
void SV_Character_ReadSave (const char *line);
/* The engine's files, for whatever builds or reads a character: reading from the game's folders, writing into the
 * game's own. */
const character_files_t *SV_Character_Files (void);

/* A map's "quiver_character" (docs/characters.md): a model placed as an entity of the game, where a
 * "quiver_static_model" is compiled into the map. Called for a map entity the game code has no spawn function for;
 * false if it is not one. One that cannot be made is freed, and the console says why. */
qboolean SV_Character_Spawn (edict_t *self);

/* Builtins, for the server's VM only. */
void PF_character_tell (void);
void PF_character_name (void);

#endif
