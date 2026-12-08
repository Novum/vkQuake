/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QUIVER_SV_NODE_LOADER_H
#define QUIVER_SV_NODE_LOADER_H

void SV_NodeLoader_Load (const char *json, size_t length);
void SV_NodeLoader_TryLoadMap (void);
void SV_NodeLoader_Clear (void);

#endif

