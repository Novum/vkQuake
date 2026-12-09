/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Where a map's node document comes from when it starts: normally the file
 * maps/<map>.nodes.json, but the editor's playtest builds the map under a
 * temporary name, and the nodes it should show are those in the editor's
 * memory, saved or not. The editor sets an override for that name; the server
 * asks which source to use. No engine dependencies, so a test can link it.
 *
 * The override is for one map name. It is used each time that map starts
 * (a restart of the playtest sees it again), and is dropped when any other
 * map starts, when the editor clears it, or when a new one is set. */
#ifndef QUIVER_SV_NODE_SOURCE_H
#define QUIVER_SV_NODE_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

/* Keeps a copy of `json` for the map `map_name`, replacing any override. A
 * NULL or empty name or text just clears it. False (and nothing set) if out
 * of memory. */
bool SvNodeSource_SetOverride (const char *map_name, const char *json, size_t length);
void SvNodeSource_ClearOverride (void);

/* For the map `map_name` starting: the override's text and length if it is
 * for that name (the pointer is valid until the override changes); else NULL,
 * and a standing override for another name is dropped. */
const char *SvNodeSource_ForMap (const char *map_name, size_t *length);

#endif
