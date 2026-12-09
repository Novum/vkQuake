/* SPDX-License-Identifier: GPL-2.0-or-later */
/* See sv_node_source.h. */
#include "sv_node_source.h"

#include <stdlib.h>
#include <string.h>

static char	  *override_name;
static char	  *override_text;
static size_t  override_length;

void SvNodeSource_ClearOverride (void)
{
	free (override_name);
	free (override_text);
	override_name = override_text = NULL;
	override_length = 0;
}

bool SvNodeSource_SetOverride (const char *map_name, const char *json, size_t length)
{
	SvNodeSource_ClearOverride ();
	if (!map_name || !*map_name || !json || !length) return true;
	char *name = malloc (strlen (map_name) + 1);
	char *text = malloc (length + 1);
	if (!name || !text)
	{
		free (name);
		free (text);
		return false;
	}
	strcpy (name, map_name);
	memcpy (text, json, length);
	text[length] = 0;
	override_name = name;
	override_text = text;
	override_length = length;
	return true;
}

const char *SvNodeSource_ForMap (const char *map_name, size_t *length)
{
	if (!override_name) return NULL;
	if (map_name && !strcmp (map_name, override_name))
	{
		if (length) *length = override_length;
		return override_text;
	}
	SvNodeSource_ClearOverride ();
	return NULL;
}
