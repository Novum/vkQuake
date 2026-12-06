/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the editor knows about the properties of the entities it places: for
 * each kind, the keys worth showing, what to call them, what they default to
 * and what may be typed for them. An entity's properties are still its
 * key/value pairs, as a map file has them; this is a typed view of those.
 * Independent of the engine. */
#ifndef QUIVER_EDITOR_SCHEMA_H
#define QUIVER_EDITOR_SCHEMA_H

#include "editor_map.h"

typedef enum
{
	EDITOR_PROP_NUMBER,	 /* one finite number within a range */
	EDITOR_PROP_INTEGER, /* a whole number within a range */
	EDITOR_PROP_VECTOR,	 /* three finite numbers */
	EDITOR_PROP_TEXT	 /* anything a map file's quoted value can hold */
} editor_prop_type_t;

#define EDITOR_PROP_ALIASES 2
#define EDITOR_PROP_VALUE_MAX 256 /* a value's text, with its terminator */

typedef struct
{
	const char		  *key;		/* as the map file and the game have it */
	const char		  *label;	/* as the inspector shows it */
	const char		  *fallback; /* what the game takes it to be when the entity does not say; "" for nothing */
	const char		  *hint;	/* a sentence for a tooltip */
	editor_prop_type_t type;
	double			   minimum, maximum; /* for numbers and integers */
	/* Other spellings of the key that maps use and the game also reads. */
	const char *aliases[EDITOR_PROP_ALIASES];
} editor_prop_t;

typedef struct
{
	const char			*title; /* "Light", "Map", ... */
	const editor_prop_t *props;
	size_t				 count;
	/* Keys that are shown some other way, or not for the user to change:
	 * they are left out of the list of an entity's other properties. */
	const char *const *hidden;
	size_t			   num_hidden;
} editor_schema_t;

/* The schema for a kind of entity by its classname: every "light..." is a
 * light. A kind the editor has nothing to say about has a schema with a
 * title and no properties, so that its keys are all "other" ones. */
const editor_schema_t *EditorSchema_ForClass (const char *classname);
/* The property a key belongs to, by its own spelling or an alias; NULL for
 * a key the schema does not describe. */
const editor_prop_t *EditorSchema_Find (const editor_schema_t *schema, const char *key);
bool EditorSchema_Hidden (const editor_schema_t *schema, const char *key);
/* The key a property is written under on this entity: an alias the entity
 * already uses, otherwise the property's own. */
const char *EditorSchema_AuthoredKey (const editor_prop_t *prop, const editor_map_entity_t *entity);
/* What the entity has for a property, or the fallback if it has nothing.
 * authored, if given, says which. */
const char *EditorSchema_Value (const editor_prop_t *prop, const editor_map_entity_t *entity, bool *authored);
/* Turn what was typed into the text a map file keeps: numbers in the
 * shortest form that reads back the same, a vector as three of them. Empty
 * input gives empty output, which means the property is to be removed.
 * prop may be NULL for a key without a schema, which is kept as text. False,
 * with a sentence in error, for what the property cannot be. */
bool EditorSchema_Normalize (const editor_prop_t *prop, const char *input, char out[EDITOR_PROP_VALUE_MAX], char *error, size_t error_size);
/* Whether a name can be a key in a map file: letters, digits and
 * underscores, at most 63 of them. */
bool EditorSchema_ValidKey (const char *key);

#endif
