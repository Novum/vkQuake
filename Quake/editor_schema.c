/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_schema.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ANY -1e30, 1e30
#define COUNT(a) (sizeof (a) / sizeof ((a)[0]))

/* A light, as the light compiler and the engine's own lighting both read it. */
static const editor_prop_t light_props[] = {
	{"light", "Intensity", "300", "How bright the light is. 300 is the usual; a negative number takes light away.", EDITOR_PROP_NUMBER, -1000000, 1000000, {"_light"}},
	{"wait", "Falloff", "1", "How quickly the light fades with distance: 2 fades in half the distance, 0.5 in twice.", EDITOR_PROP_NUMBER, 0.001, 1000, {"_wait"}},
	{"delay", "Attenuation", "0", "How the light fades: 0 evenly, 1 by 1/distance, 2 by 1/distance squared, 3 not at all, 4 as local ambient light, 5 by 1/distance squared without the bright centre.", EDITOR_PROP_INTEGER, 0, 5, {"_delay"}},
	{"_falloff", "Reach", "", "With even attenuation, the distance in units at which the light ends. Empty leaves that to the intensity.", EDITOR_PROP_NUMBER, 1, 1000000, {"falloff"}},
	{"style", "Style", "0", "0 is steady. 1 to 11 are the game's flickers and pulses.", EDITOR_PROP_INTEGER, 0, 254, {NULL}},
	{"mangle", "Spot direction", "", "Makes the light a spotlight pointing this way: yaw, pitch (negative is down) and roll, in degrees.", EDITOR_PROP_VECTOR, ANY, {"_mangle"}},
	{"target", "Spot target", "", "Makes the light a spotlight aimed at the entity with this name.", EDITOR_PROP_TEXT, 0, 0, {NULL}},
	{"angle", "Spot cone", "40", "The width of a spotlight's cone, in degrees.", EDITOR_PROP_NUMBER, 1, 360, {NULL}},
	{"_softangle", "Spot inner cone", "0", "Inside this angle a spotlight is at full strength, fading from there to the cone's edge. 0 is a hard edge.", EDITOR_PROP_NUMBER, 0, 360, {"softangle"}},
	{"_anglescale", "Angle scale", "", "How much a surface's angle to the light dims it, from 0 (not at all) to 1. Empty uses the map's.", EDITOR_PROP_NUMBER, 0, 1, {"anglescale"}},
	{"_light_size", "Size", "", "How large the light is as a source of shadows: its radius in units, up to 64. Larger gives softer shadows, 0 hard ones. Empty uses r_radiance_shadow_radius. Shows with r_radiance_soft_shadows 1.", EDITOR_PROP_NUMBER, 0, 64, {"light_size", "_deviance"}},
	{"targetname", "Name", "", "A name for the game code to switch the light by.", EDITOR_PROP_TEXT, 0, 0, {NULL}},
	{"origin", "Position", "0 0 0", "Where the light is.", EDITOR_PROP_VECTOR, ANY, {NULL}},
};
static const char *const light_hidden[] = {"classname", "_color", "color"};

/* The map itself: the worldspawn entity. */
static const editor_prop_t world_props[] = {
	{"message", "Level name", "", "Shown when the level starts and in saved games.", EDITOR_PROP_TEXT, 0, 0, {NULL}},
	{"light", "Ambient light", "0", "The least light anywhere in the map.", EDITOR_PROP_NUMBER, 0, 1000000, {"_minlight"}},
	{"_sunlight", "Sunlight", "0", "The brightness of the sun, which shines in through sky. 0 is no sun.", EDITOR_PROP_NUMBER, 0, 1000000, {"sunlight"}},
	{"_sunlight_color", "Sun colour", "255 255 255", "Red, green and blue, each 0 to 255.", EDITOR_PROP_VECTOR, 0, 255, {"sunlight_color"}},
	{"_sunlight_penumbra", "Sun size", "", "How wide the sun is in the sky, in degrees, up to 30. Wider gives softer shadows, 0 hard ones. Empty uses r_radiance_shadow_sun_angle, which is half of this. Shows with r_radiance_soft_shadows 1.", EDITOR_PROP_NUMBER, 0, 30, {"sunlight_penumbra"}},
	{"_sun_mangle", "Sun direction", "0 -90 0", "The way the sunlight travels: yaw, pitch (-90 is straight down) and roll, in degrees.", EDITOR_PROP_VECTOR, ANY, {"_sunlight_mangle"}},
	{"_sunlight2", "Sky light above", "0", "Light from the whole sky above, as on an overcast day.", EDITOR_PROP_NUMBER, 0, 1000000, {"sunlight2"}},
	{"_sunlight2_color", "Sky colour above", "255 255 255", "Red, green and blue, each 0 to 255.", EDITOR_PROP_VECTOR, 0, 255, {"sunlight2_color"}},
	{"_sunlight3", "Sky light below", "0", "Light from below the horizon, as if thrown back by the ground.", EDITOR_PROP_NUMBER, 0, 1000000, {"sunlight3"}},
	{"_sunlight3_color", "Sky colour below", "255 255 255", "Red, green and blue, each 0 to 255.", EDITOR_PROP_VECTOR, 0, 255, {"sunlight3_color"}},
	{"sky", "Sky box", "", "The name of the sky's pictures, without the side's suffix.", EDITOR_PROP_TEXT, 0, 0, {"skyname"}},
	{"fog", "Fog", "", "Density, then red, green and blue from 0 to 1: for example 0.05 0.3 0.3 0.3.", EDITOR_PROP_TEXT, 0, 0, {NULL}},
};
static const char *const world_hidden[] = {"classname", "wad", "_wad", "_quiver_script"};

static const editor_prop_t start_props[] = {
	{"origin", "Position", "0 0 0", "Where the player begins.", EDITOR_PROP_VECTOR, ANY, {NULL}},
	{"angle", "Facing", "0", "The way the player looks at first, in degrees around the vertical: 0 is east, 90 north.", EDITOR_PROP_NUMBER, -360, 360, {NULL}},
};
static const char *const start_hidden[] = {"classname"};

/* A static model's own properties have fields of their own in the inspector. */
static const char *const model_hidden[] = {"classname", "model", "origin", "angles", "modelscale", "skin", "collision", "automap", "automap_color"};
static const char *const other_hidden[] = {"classname"};

static const editor_schema_t light_schema = {"Light", light_props, COUNT (light_props), light_hidden, COUNT (light_hidden)};
static const editor_schema_t world_schema = {"Map", world_props, COUNT (world_props), world_hidden, COUNT (world_hidden)};
static const editor_schema_t start_schema = {"Player start", start_props, COUNT (start_props), start_hidden, COUNT (start_hidden)};
static const editor_schema_t model_schema = {"Static model", NULL, 0, model_hidden, COUNT (model_hidden)};
static const editor_schema_t character_schema = {"Character", NULL, 0, model_hidden, COUNT (model_hidden)};
static const editor_schema_t other_schema = {"Entity", NULL, 0, other_hidden, COUNT (other_hidden)};

const editor_schema_t *EditorSchema_ForClass (const char *classname)
{
	if (!classname) return &other_schema;
	if (!strcmp (classname, "worldspawn")) return &world_schema;
	if (!strncmp (classname, "light", 5)) return &light_schema;
	if (!strcmp (classname, "info_player_start")) return &start_schema;
	if (!strcmp (classname, "quiver_static_model")) return &model_schema;
	if (!strcmp (classname, "quiver_character")) return &character_schema;
	return &other_schema;
}

const editor_prop_t *EditorSchema_Find (const editor_schema_t *schema, const char *key)
{
	if (!schema || !key) return NULL;
	for (size_t i = 0; i < schema->count; ++i)
	{
		const editor_prop_t *prop = &schema->props[i];
		if (!strcmp (prop->key, key)) return prop;
		for (int a = 0; a < EDITOR_PROP_ALIASES; ++a)
			if (prop->aliases[a] && !strcmp (prop->aliases[a], key)) return prop;
	}
	return NULL;
}

bool EditorSchema_Hidden (const editor_schema_t *schema, const char *key)
{
	if (!schema || !key) return false;
	for (size_t i = 0; i < schema->num_hidden; ++i)
		if (!strcmp (schema->hidden[i], key)) return true;
	return false;
}

const char *EditorSchema_AuthoredKey (const editor_prop_t *prop, const editor_map_entity_t *entity)
{
	if (EditorMap_GetProperty (entity, prop->key)) return prop->key;
	for (int a = 0; a < EDITOR_PROP_ALIASES; ++a)
		if (prop->aliases[a] && EditorMap_GetProperty (entity, prop->aliases[a])) return prop->aliases[a];
	return prop->key;
}

const char *EditorSchema_Value (const editor_prop_t *prop, const editor_map_entity_t *entity, bool *authored)
{
	const char *value = EditorMap_GetProperty (entity, EditorSchema_AuthoredKey (prop, entity));
	if (authored) *authored = value != NULL;
	return value ? value : prop->fallback;
}

bool EditorSchema_ValidKey (const char *key)
{
	if (!key || !*key) return false;
	size_t length = 0;
	for (; key[length]; ++length)
		if (!(isalnum ((unsigned char)key[length]) || key[length] == '_')) return false;
	return length < 64;
}

static bool fail (char *error, size_t error_size, const char *label, const char *what)
{
	if (error && error_size) snprintf (error, error_size, "%s %s", label, what);
	return false;
}

/* A number written so that it reads back the same and no longer than that. */
static size_t write_number (char *out, size_t size, double value)
{
	if (value == 0) value = 0; /* not a negative nothing */
	for (int digits = 1; digits <= 17; ++digits)
	{
		const int n = snprintf (out, size, "%.*g", digits, value);
		if (n < 0 || (size_t)n >= size) return 0;
		/* Plain digits where that is possible: 300, not 3e+02. */
		const bool plain = !strchr (out, 'e') || fabs (value) >= 1e15 || (value != 0 && fabs (value) < 1e-4);
		if (plain && strtod (out, NULL) == value) return (size_t)n;
	}
	return 0;
}

/* Numbers divided by spaces or commas; all of the text must be numbers. */
static int read_numbers (const char *text, double *values, int capacity)
{
	int count = 0;
	for (;;)
	{
		while (*text == ' ' || *text == '\t' || *text == ',') ++text;
		if (!*text) return count;
		char *end;
		errno = 0;
		const double value = strtod (text, &end);
		if (end == text || errno || !isfinite (value) || count == capacity) return -1;
		/* What follows a number is looked at next time round: "12abc" fails there. */
		values[count++] = value;
		text = end;
	}
}

bool EditorSchema_Normalize (const editor_prop_t *prop, const char *input, char out[EDITOR_PROP_VALUE_MAX], char *error, size_t error_size)
{
	const char *label = prop ? prop->label : "A property";
	if (!input || !out) return fail (error, error_size, label, "has no value");
	while (*input == ' ' || *input == '\t') ++input;
	size_t length = strlen (input);
	while (length && (input[length - 1] == ' ' || input[length - 1] == '\t')) --length;
	out[0] = 0;
	if (!length) return true;
	if (length >= EDITOR_PROP_VALUE_MAX) return fail (error, error_size, label, "is too long");
	char text[EDITOR_PROP_VALUE_MAX];
	memcpy (text, input, length);
	text[length] = 0;
	if (!prop || prop->type == EDITOR_PROP_TEXT)
	{
		/* A map file's value is between double quotes on one line. */
		for (const char *c = text; *c; ++c)
			if (*c == '"' || *c == '\n' || *c == '\r' || (unsigned char)*c < 32)
				return fail (error, error_size, label, "cannot have quotes or line breaks in it");
		memcpy (out, text, length + 1);
		return true;
	}
	double	  values[3];
	const int wanted = prop->type == EDITOR_PROP_VECTOR ? 3 : 1;
	if (read_numbers (text, values, 3) != wanted)
		return fail (error, error_size, label, prop->type == EDITOR_PROP_VECTOR ? "is three numbers" : "is a number");
	char   written[EDITOR_PROP_VALUE_MAX];
	size_t used = 0;
	for (int i = 0; i < wanted; ++i)
	{
		if (values[i] < prop->minimum || values[i] > prop->maximum)
		{
			char what[96];
			snprintf (what, sizeof (what), "must be between %g and %g", prop->minimum, prop->maximum);
			return fail (error, error_size, label, what);
		}
		if (prop->type == EDITOR_PROP_INTEGER && values[i] != floor (values[i]))
			return fail (error, error_size, label, "is a whole number");
		if (i) written[used++] = ' ';
		const size_t n = write_number (written + used, sizeof (written) - used, values[i]);
		if (!n) return fail (error, error_size, label, "is too long");
		used += n;
	}
	/* Nothing is given until all of it is good. */
	memcpy (out, written, used + 1);
	return true;
}
