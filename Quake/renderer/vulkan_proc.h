/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers
Copyright (C) 2016 Axel Gneiting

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

#ifndef VKQUAKE_R_PROC_H
#define VKQUAKE_R_PROC_H

#include <vulkan/vulkan_core.h>

PFN_vkVoidFunction R_GetInstanceProc (const char *name);
PFN_vkVoidFunction R_GetDeviceProc (const char *name);

#define R_INSTANCE_PROC(name) ((PFN_##name)R_GetInstanceProc (#name))
#define R_DEVICE_PROC(name)	  ((PFN_##name)R_GetDeviceProc (#name))

#endif
