/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#ifndef VKQUAKE_MODEL_LOAD_H
#define VKQUAKE_MODEL_LOAD_H

#include "core/q_stdinc.h"

typedef struct qmodel_s	  qmodel_t;
typedef struct aliashdr_s aliashdr_t;

void		Mod_LoadSpriteModel (qmodel_t *mod, void *buffer);
void		Mod_FreeModelLists (qmodel_t *mod);
const char *Mod_LoadBrushModel (qmodel_t *mod, const char *loadname, void *buffer);
qboolean	Mod_CanReuseBrushModels (void);
void		Mod_ClearBrushDependencies (void);
void		Mod_LoadAliasModel (qmodel_t *mod, void *buffer);
qboolean	Mod_LoadMD5MeshModel (qmodel_t *mod, const void *buffer);
void		Mod_LoadMD3Model (qmodel_t *mod, const void *buffer);

qmodel_t *Mod_FindName (const char *name);
byte	 *Mod_DecompressVis (const byte *in, int numvisleafs);
void	  Mod_CalcAliasBounds (qmodel_t *mod, aliashdr_t *a, int numvertexes, byte *vertexes);

#endif
