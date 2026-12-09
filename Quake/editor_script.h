/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The components a map's QuiverScript declares, known to the editor while the
 * map is open so Add Component and the Inspector can offer them. Parsed from
 * the .qs text (the same declarations the compiler reads), not from the
 * compiled progs: the editor has the source, and the game has not been built.
 * Nothing here depends on the engine. The one registry is the map's script;
 * a test sets it the same way the editor does. */
#ifndef QUIVER_EDITOR_SCRIPT_H
#define QUIVER_EDITOR_SCRIPT_H

#include "editor_node.h"

typedef struct
{
	char name[EDITOR_SCRIPT_NAME];
	char kind; /* f float, b bool, v vector, e entity, s string */
} editor_script_field_t;

typedef struct
{
	char				   name[EDITOR_SCRIPT_NAME];
	editor_script_field_t  fields[EDITOR_SCRIPT_FIELDS];
	int					   nfields;
	bool				   persist; /* persist component: a player keeps it across levels */
} editor_script_component_t;

typedef struct
{
	editor_script_component_t items[EDITOR_SCRIPT_MAX];
	int						  count;
	char					  path[256];
	char					  error[160]; /* the first thing the script could not say, or empty */
} editor_script_registry_t;

/* Fills `out` (cleared first) from a script's text. False if `out` is NULL.
 * A script that does not parse whole still keeps the components read before
 * the error, and says why in `out->error`. */
bool EditorScript_Parse (editor_script_registry_t *out, const char *text, size_t length);

/* The map's script. Set replaces it (NULL clears it) and bumps the
 * generation, which is how a panel knows to rebuild. */
void							 EditorScript_Clear (void);
void							 EditorScript_Set (const editor_script_registry_t *reg);
const editor_script_registry_t	*EditorScript_Registry (void);
unsigned						 EditorScript_Generation (void);
const editor_script_component_t *EditorScript_Find (const char *name);

/* Gives the node that component, with every field at its default (0, false,
 * or nothing). False if the script does not declare it or the node has it. */
bool EditorScript_AddToNode (editor_node_t *node, const char *name);
/* A node file can be read before the script is. Once the script is known,
 * each of its components on a node gains the fields the script declares and
 * the node did not say (at their defaults), and a value stored under the
 * other kind a file can write (1 for a bool, a name for an entity) is retagged. */
void EditorScript_Align (editor_document_t *doc);

#endif
