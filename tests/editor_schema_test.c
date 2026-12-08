/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_schema.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool normal (const editor_prop_t *prop, const char *input, const char *expected)
{
	char out[EDITOR_PROP_VALUE_MAX] = "untouched", error[128] = "";
	const bool ok = EditorSchema_Normalize (prop, input, out, error, sizeof (error));
	if (ok != (expected != NULL)) return false;
	if (!ok) return *error && !*out; /* a refusal says why and gives nothing */
	return !strcmp (out, expected) && !*error;
}

static void test_kinds (void)
{
	const editor_schema_t *light = EditorSchema_ForClass ("light"), *world = EditorSchema_ForClass ("worldspawn");
	const editor_schema_t *start = EditorSchema_ForClass ("info_player_start"), *model = EditorSchema_ForClass ("quiver_static_model");
	const editor_schema_t *other = EditorSchema_ForClass ("monster_ogre");
	assert (!strcmp (light->title, "Light") && !strcmp (world->title, "Map") && !strcmp (start->title, "Player start") && !strcmp (model->title, "Static model"));
	/* Every light is a light: the torches and the globe as well. */
	assert (EditorSchema_ForClass ("light_torch_small_walltorch") == light && EditorSchema_ForClass ("light_globe") == light && EditorSchema_ForClass ("light_spot") == light);
	assert (EditorSchema_ForClass ("lighting") == light && EditorSchema_ForClass ("ligh") == other && EditorSchema_ForClass ("") == other && EditorSchema_ForClass (NULL) == other);
	assert (!other->count && !model->count && other != model);
	/* A model placed as an entity of the game has the same fields of its own. */
	const editor_schema_t *character = EditorSchema_ForClass ("quiver_character");
	assert (!strcmp (character->title, "Character") && character != model && character != other && !character->count);
	assert (EditorSchema_Hidden (character, "model") && EditorSchema_Hidden (character, "modelscale") && !EditorSchema_Hidden (character, "targetname"));
	/* The property the request was about, and its neighbours. */
	const editor_prop_t *intensity = EditorSchema_Find (light, "light");
	assert (intensity && !strcmp (intensity->label, "Intensity") && !strcmp (intensity->fallback, "300") && intensity->type == EDITOR_PROP_NUMBER);
	assert (EditorSchema_Find (light, "_light") == intensity && EditorSchema_Find (light, "wait") && EditorSchema_Find (light, "delay") && EditorSchema_Find (light, "style"));
	assert (EditorSchema_Find (light, "mangle") && EditorSchema_Find (light, "angle") && EditorSchema_Find (light, "_softangle") == EditorSchema_Find (light, "softangle"));
	/* A light's size as a source of shadows, by its own name and the light compiler's. */
	const editor_prop_t *size = EditorSchema_Find (light, "_light_size");
	assert (size && size == EditorSchema_Find (light, "light_size") && size == EditorSchema_Find (light, "_deviance"));
	assert (size->type == EDITOR_PROP_NUMBER && size->minimum == 0 && size->maximum == 64 && !size->fallback[0]);
	assert (EditorSchema_Find (light, "origin") && EditorSchema_Find (light, "targetname") && !EditorSchema_Find (light, "_color") && !EditorSchema_Find (light, "ligh") && !EditorSchema_Find (light, ""));
	assert (!EditorSchema_Find (light, NULL) && !EditorSchema_Find (NULL, "light") && !EditorSchema_Find (other, "light"));
	/* The same key means different things on different kinds. */
	assert (EditorSchema_Find (world, "light") && !strcmp (EditorSchema_Find (world, "light")->label, "Ambient light") && EditorSchema_Find (world, "light") != intensity);
	assert (EditorSchema_Find (world, "_sunlight") && EditorSchema_Find (world, "_sun_mangle") && EditorSchema_Find (world, "sky") && EditorSchema_Find (world, "fog") && EditorSchema_Find (world, "message"));
	assert (EditorSchema_Find (start, "angle") && !strcmp (EditorSchema_Find (start, "angle")->label, "Facing") && EditorSchema_Find (start, "origin"));
	/* What is shown some other way is not listed again. */
	assert (EditorSchema_Hidden (light, "classname") && EditorSchema_Hidden (light, "_color") && EditorSchema_Hidden (light, "color") && !EditorSchema_Hidden (light, "light"));
	assert (EditorSchema_Hidden (world, "wad") && EditorSchema_Hidden (world, "_quiver_script") && !EditorSchema_Hidden (world, "message"));
	assert (EditorSchema_Hidden (model, "model") && EditorSchema_Hidden (model, "angles") && EditorSchema_Hidden (model, "collision") && !EditorSchema_Hidden (model, "targetname"));
	assert (EditorSchema_Hidden (other, "classname") && !EditorSchema_Hidden (other, "health") && !EditorSchema_Hidden (NULL, "classname") && !EditorSchema_Hidden (light, NULL));
	/* Every property has a key a map file can hold, a label, a hint and a default that is itself acceptable. */
	const editor_schema_t *all[] = {light, world, start};
	for (size_t s = 0; s < 3; ++s)
		for (size_t i = 0; i < all[s]->count; ++i)
		{
			const editor_prop_t *prop = &all[s]->props[i];
			char out[EDITOR_PROP_VALUE_MAX], error[128];
			assert (EditorSchema_ValidKey (prop->key) && *prop->label && *prop->hint && prop->fallback);
			assert (EditorSchema_Normalize (prop, prop->fallback, out, error, sizeof (error)) && !strcmp (out, prop->fallback));
			assert (EditorSchema_Find (all[s], prop->key) == prop && !EditorSchema_Hidden (all[s], prop->key));
			for (size_t j = 0; j < i; ++j) assert (strcmp (all[s]->props[j].key, prop->key) && strcmp (all[s]->props[j].label, prop->label));
			for (int a = 0; a < EDITOR_PROP_ALIASES; ++a)
				if (prop->aliases[a]) assert (EditorSchema_ValidKey (prop->aliases[a]) && EditorSchema_Find (all[s], prop->aliases[a]) == prop);
		}
}

static void test_values (void)
{
	const editor_schema_t *light = EditorSchema_ForClass ("light");
	const editor_prop_t *intensity = EditorSchema_Find (light, "light"), *soft = EditorSchema_Find (light, "_softangle");
	editor_map_t map = {0};
	size_t index;
	assert (EditorMap_AddEntity (&map, "light", &index));
	editor_map_entity_t *entity = &map.entities[index];
	bool authored = true;
	/* Nothing said: the game's default, under the property's own key. */
	assert (!strcmp (EditorSchema_Value (intensity, entity, &authored), "300") && !authored);
	assert (!strcmp (EditorSchema_AuthoredKey (intensity, entity), "light"));
	assert (EditorMap_SetProperty (entity, "light", "450"));
	assert (!strcmp (EditorSchema_Value (intensity, entity, &authored), "450") && authored && !strcmp (EditorSchema_Value (intensity, entity, NULL), "450"));
	/* A map that spells it the other way is read, and written, that way. */
	assert (EditorMap_SetProperty (entity, "softangle", "12"));
	assert (!strcmp (EditorSchema_Value (soft, entity, &authored), "12") && authored && !strcmp (EditorSchema_AuthoredKey (soft, entity), "softangle"));
	/* Its own spelling wins if both are there. */
	assert (EditorMap_SetProperty (entity, "_softangle", "20"));
	assert (!strcmp (EditorSchema_Value (soft, entity, NULL), "20") && !strcmp (EditorSchema_AuthoredKey (soft, entity), "_softangle"));
	/* Removing a property leaves the others as they were, in their order. */
	assert (EditorMap_SetProperty (entity, "wait", "2") && entity->num_properties == 5);
	assert (EditorMap_RemoveProperty (entity, "light") && entity->num_properties == 4 && !EditorMap_GetProperty (entity, "light"));
	assert (!strcmp (entity->properties[0].key, "classname") && !strcmp (entity->properties[1].key, "softangle") && !strcmp (entity->properties[2].key, "_softangle") &&
		!strcmp (entity->properties[3].key, "wait") && !strcmp (entity->properties[3].value, "2"));
	assert (!EditorMap_RemoveProperty (entity, "light") && !EditorMap_RemoveProperty (entity, NULL) && !EditorMap_RemoveProperty (NULL, "wait") && entity->num_properties == 4);
	assert (EditorMap_RemoveProperty (entity, "wait") && EditorMap_RemoveProperty (entity, "classname") && entity->num_properties == 2 && !strcmp (entity->properties[0].key, "softangle"));
	assert (!strcmp (EditorSchema_Value (intensity, entity, &authored), "300") && !authored);
	EditorMap_Free (&map);
}

static void test_normalize (void)
{
	const editor_schema_t *light = EditorSchema_ForClass ("light"), *world = EditorSchema_ForClass ("worldspawn");
	const editor_prop_t *intensity = EditorSchema_Find (light, "light"), *delay = EditorSchema_Find (light, "delay"), *wait = EditorSchema_Find (light, "wait");
	const editor_prop_t *mangle = EditorSchema_Find (light, "mangle"), *name = EditorSchema_Find (light, "targetname"), *sun = EditorSchema_Find (world, "_sunlight_color");
	/* Numbers: as short as reads back the same. */
	assert (normal (intensity, "300", "300") && normal (intensity, " 450 ", "450") && normal (intensity, "450.0", "450") && normal (intensity, "1e3", "1000"));
	assert (normal (intensity, "0.1", "0.1") && normal (intensity, "-200", "-200") && normal (intensity, "+7.50", "7.5") && normal (intensity, "0.30000000000000004", "0.30000000000000004"));
	assert (normal (intensity, "-0", "0") && normal (intensity, "1000000", "1000000") && normal (intensity, "-1000000", "-1000000"));
	assert (normal (intensity, "1000001", NULL) && normal (intensity, "-1000000.5", NULL) && normal (intensity, "bright", NULL) && normal (intensity, "300 400", NULL));
	assert (normal (intensity, "300x", NULL) && normal (intensity, "nan", NULL) && normal (intensity, "inf", NULL) && normal (intensity, "1e999", NULL) && normal (intensity, "--3", NULL));
	assert (normal (wait, "0.001", "0.001") && normal (wait, "0.0009", NULL) && normal (wait, "0", NULL) && normal (wait, "1000", "1000") && normal (wait, "1000.5", NULL));
	/* Nothing typed is the property removed, whatever its kind. */
	assert (normal (intensity, "", "") && normal (intensity, "   ", "") && normal (mangle, "", "") && normal (name, " \t", "") && normal (NULL, "", ""));
	/* Whole numbers. */
	assert (normal (delay, "0", "0") && normal (delay, "5", "5") && normal (delay, "2.0", "2") && normal (delay, "6", NULL) && normal (delay, "-1", NULL) && normal (delay, "2.5", NULL));
	/* Three numbers, by spaces or commas. */
	assert (normal (mangle, "90 -45 0", "90 -45 0") && normal (mangle, "90,-45,0", "90 -45 0") && normal (mangle, " 90.0 ,  -45.50   0 ", "90 -45.5 0"));
	assert (normal (mangle, "90 -45", NULL) && normal (mangle, "90 -45 0 1", NULL) && normal (mangle, "90 down 0", NULL) && normal (mangle, "90", NULL));
	assert (normal (sun, "255 128 0", "255 128 0") && normal (sun, "255 128 256", NULL) && normal (sun, "-1 0 0", NULL));
	/* Text: what a quoted value on one line can hold. */
	assert (normal (name, "lamp_1", "lamp_1") && normal (name, "  the east lamp ", "the east lamp") && normal (name, "say \"hi\"", NULL) && normal (name, "two\nlines", NULL) && normal (name, "tab\tbed", NULL));
	char longest[300];
	memset (longest, 'n', sizeof (longest)); longest[255] = 0; assert (normal (name, longest, longest));
	longest[255] = 'n'; longest[256] = 0; assert (normal (name, longest, NULL));
	/* A key the editor knows nothing about is text. */
	assert (normal (NULL, "anything 1 2", "anything 1 2") && normal (NULL, "q\"uote", NULL));
	/* The reason names the property as the inspector does. */
	char out[EDITOR_PROP_VALUE_MAX], error[128];
	assert (!EditorSchema_Normalize (intensity, "bright", out, error, sizeof (error)) && !strcmp (error, "Intensity is a number"));
	assert (!EditorSchema_Normalize (delay, "9", out, error, sizeof (error)) && !strcmp (error, "Attenuation must be between 0 and 5"));
	assert (!EditorSchema_Normalize (delay, "1.5", out, error, sizeof (error)) && !strcmp (error, "Attenuation is a whole number"));
	assert (!EditorSchema_Normalize (mangle, "1 2", out, error, sizeof (error)) && !strcmp (error, "Spot direction is three numbers"));
	assert (!EditorSchema_Normalize (NULL, "a\"b", out, error, sizeof (error)) && !strcmp (error, "A property cannot have quotes or line breaks in it"));
	assert (!EditorSchema_Normalize (intensity, "bright", out, NULL, 0) && !EditorSchema_Normalize (intensity, NULL, out, error, sizeof (error)) && !EditorSchema_Normalize (intensity, "1", NULL, error, sizeof (error)));
	/* Keys. */
	assert (EditorSchema_ValidKey ("light") && EditorSchema_ValidKey ("_sunlight2") && EditorSchema_ValidKey ("A9_") && !EditorSchema_ValidKey ("") && !EditorSchema_ValidKey (NULL));
	assert (!EditorSchema_ValidKey ("two words") && !EditorSchema_ValidKey ("qu\"ote") && !EditorSchema_ValidKey ("dash-ed") && !EditorSchema_ValidKey ("caf\xc3\xa9"));
	memset (longest, 'k', 63); longest[63] = 0; assert (EditorSchema_ValidKey (longest));
	longest[63] = 'k'; longest[64] = 0; assert (!EditorSchema_ValidKey (longest));
}

int main (void)
{
	test_kinds ();
	test_values ();
	test_normalize ();
	puts ("editor schema tests passed");
	return 0;
}
