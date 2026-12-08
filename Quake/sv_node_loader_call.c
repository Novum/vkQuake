/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Drop this call into SV_SpawnServer after ED_LoadFromFile:
 *
 *   if (!restoring) SV_NodeLoader_TryLoadMap ();
 *
 * And add #include "sv_node_loader.h" at the top of sv_main.c.
 */
#include "sv_node_loader.h"

void SV_NodeLoader_FromSpawnServer (qboolean restoring)
{
	if (!restoring)
		SV_NodeLoader_TryLoadMap ();
}

