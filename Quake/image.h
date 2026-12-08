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

#ifndef GL_IMAGE_H
#define GL_IMAGE_H

// image.h -- image reading / writing
enum srcformat;

byte	*Image_LoadImage (const char *name, int *width, int *height, enum srcformat *fmt, unsigned int min_path_id);
// The bytes of the png, tga or jpg Image_LoadImage would load for 'name', undecoded; NULL for none or another kind of file
byte	*Image_ReadImageFile (const char *name, unsigned int min_path_id, size_t *size);
/* The file Image_LoadImage would read for 'name', with its extension: false when there is none. */
qboolean Image_FindFile (const char *name, unsigned int min_path_id, char *file, size_t size);
byte	*Image_DecodeImageFile (const byte *file, size_t size, int *width, int *height); // to RGBA
qboolean Image_IsSupportedExtension (const char *ext);
void	 Image_GetLMPSize (const char *name, int *width, int *height);

qboolean Image_WriteTGA (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown);
qboolean Image_WritePNG (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown);
qboolean Image_WriteJPG (const char *name, byte *data, int width, int height, int bpp, int quality, qboolean upsidedown);

#endif /* GL_IMAGE_H */
