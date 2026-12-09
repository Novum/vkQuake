/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The ECS as server game code sees it: components known by name, and systems,
 * which are QuakeC functions the engine calls once a tick for every entity
 * that has the components they ask for. Include after quakedef.h. */
#ifndef QUIVER_SV_ECS_H
#define QUIVER_SV_ECS_H

#include "ecs.h"

#define SV_ECS_NAME_MAX		 32 /* a component's or a system's name, with its terminator */
#define SV_ECS_MAX_SYSTEMS	 64
#define SV_ECS_MAX_NATIVE	 16
#define SV_ECS_QUERY_MAX	 8 /* components a system may ask for, and as many it may refuse */
#define SV_ECS_MAX_COMPONENTS 32 /* components game code may declare, besides the engine's node components */
#define SV_ECS_FIELDS_MAX	 32 /* fields in one of them */

void SV_ECS_Init (void);
/* New game code has been loaded: forget what the last knew, then let this
 * one say what it has, by its optional quiver_ecs_register function. Call
 * with the server's VM current, before the map's entities are spawned. */
void SV_ECS_ProgsLoaded (void);
/* Run every system once, in the order they were registered. The server's VM
 * must be current. time is passed to each call. */
void SV_ECS_Tick (double time);
/* A component the engine keeps for itself, made known to game code by name
 * so that systems can ask for it. Publish it again whenever it is registered
 * in a new world; id is its number there. */
void SV_ECS_PublishNative (const char *name, ecs_component_t id);
/* Whether any registered system asks for or refuses a component of this name. */
qboolean SV_ECS_ComponentWanted (const char *name);
/* The mean time per tick of the systems that ask for a component of this
 * name, in milliseconds, and the time passed to the last tick. */
double SV_ECS_ComponentSystemsMeanMs (const char *name);
double SV_ECS_LastTickTime (void);

/* A component game code declared, for a system of the engine's own that
 * works on it: true when one of this name exists with exactly this layout
 * (the letters f, v and e, as ecs_component takes them), and id is then its
 * number in the server's world. Its data is the layout's 32-bit words in
 * order: one for a float or an entity, three for a vector. */
qboolean SV_ECS_ScriptComponent (const char *name, const char *layout, ecs_component_t *id);

/* The engine's node components (node_components.h) are declared as game code's are, after game code has said what
 * it has, and are kept, saved and listed with them; game code may declare them too, with the same layout, to have
 * their numbers. which is a NODE_COMP_ number; id is the component's number in the server's world. */
qboolean SV_ECS_NodeComponent (int which, ecs_component_t *id);
/* A declared component (game code's or a node component), by its name: its layout and its fields' names (empty
 * strings when game code did not name them). False for no such component. */
qboolean SV_ECS_Describe (const char *name, const char **layout, const char *fields[SV_ECS_FIELDS_MAX]);
/* Gives an entity, by its number, a declared component, if it has not got it, with its fields zero. Its words, or
 * NULL for no such component or an entity not in use. */
uint32_t *SV_ECS_Give (uint32_t slot, const char *name);
/* The bit of a component, declared or the engine's own, in the server's world now; zero for none of that name. */
uint64_t SV_ECS_Mask (const char *name);
/* A string with this text for a string field, as one read from a file is: it lasts as long as the level. */
int SV_ECS_NewString (const char *text);
/* The text of a string field (what SV_ECS_NewString stored). Empty for none, or for a number that is no longer a string. */
const char *SV_ECS_String (uint32_t word);

/* Components game code has declared keep their data in the ECS world, which
 * a load builds anew. A saved game carries the data as lines of text: write
 * is given each line, with its newline; a load clears what an earlier one
 * read, gives back each line it finds (the text after the "ecs.c" that
 * begins it), and says when the world has been rebuilt and the entities are
 * in place, which is when the data goes back on them. */
void SV_ECS_WriteSave (void (*write) (void *context, const char *line), void *context);
void SV_ECS_ClearSave (void);
void SV_ECS_ReadSave (const char *line);
void SV_ECS_WorldRebuilt (void);

/* A component game code has asked to be kept (persist_component) goes with a player from one level into the next.
 * What an entity takes is written as a line of text for each such component it has, without a newline, and a line
 * gives it back to an entity of the next level; the entities its fields named are the world there. */
void	 SV_ECS_WriteCarried (uint32_t slot, void (*write) (void *context, const char *line), void *context);
qboolean SV_ECS_ReadCarried (uint32_t slot, const char *line);

/* Builtins, for the server's VM only. */
void PF_ecs_system (void);
void PF_ecs_component (void);
void PF_persist_component (void);
void PF_ecs_add (void);
void PF_ecs_remove (void);
void PF_ecs_has (void);
void PF_ecs_get (void);	  /* one word: a float, an entity or a string */
void PF_ecs_set (void);
void PF_ecs_get_v (void); /* three words: a vector */
void PF_ecs_set_v (void);

#endif
