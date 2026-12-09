/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Called from SV_SpawnServer after entities are loaded. */
#include "quakedef.h"
#include "sv_node_loader.h"
#include "sv_node_source.h"

void SV_NodeLoader_TryLoadMap (void)
{
	/* Nothing of the last map's document is kept into this one. */
	SV_NodeLoader_Clear ();
	/* The editor's playtest is built under a temporary name and has no file:
	 * the editor gives the nodes it has in memory. Any other map drops that. */
	size_t		length;
	const char *override = SvNodeSource_ForMap (sv.name, &length);
	if (override)
	{
		SV_NodeLoader_Load (override, length);
		return;
	}
	char path[MAX_OSPATH];
	q_snprintf (path, sizeof (path), "%s/maps/%s.nodes.json", com_gamedir, sv.name);
	FILE *f = fopen (path, "rb");
	if (!f) return;
	fseek (f, 0, SEEK_END);
	long len = ftell (f);
	fseek (f, 0, SEEK_SET);
	if (len <= 0 || len > 4 * 1024 * 1024) { fclose (f); return; }
	char *json = malloc ((size_t)len + 1);
	if (!json) { fclose (f); return; }
	size_t got = fread (json, 1, (size_t)len, f);
	json[got] = 0;
	fclose (f);
	if (got > 0)
		SV_NodeLoader_Load (json, got);
	free (json);
}

