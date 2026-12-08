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

// gl_texmgr.c -- fitzquake's texture manager. manages texture images

#include "quakedef.h"
#include "openpbr.h"
#include "gl_heap.h"
#include "texture_stream.h"
#include "texture_codec.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4505)
#endif

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_STATIC
// STB_IMAGERESIZE config:
// plug our Mem_Alloc in stb_image_resize:
// use comma operator to evaluate c, to avoid "unused parameter" warnings
#define STBIR_MALLOC(sz, c) ((void)(c), Mem_AllocNonZero (sz))
#define STBIR_FREE(p, c)	((void)(c), Mem_Free (p))
#include "stb_image_resize2.h"

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

static cvar_t gl_max_size = {"gl_max_size", "0", CVAR_NONE};
static cvar_t gl_picmip = {"gl_picmip", "0", CVAR_NONE};

extern cvar_t vid_filter;
extern cvar_t vid_anisotropic;

#define MAX_MIPS 16
static int			numgltextures;
static gltexture_t *active_gltextures, *free_gltextures;
gltexture_t		   *notexture, *nulltexture, *whitetexture, *greytexture, *greylightmap, *bluenoisetexture;

unsigned int d_8to24table[256];
unsigned int d_8to24table_fbright[256];
unsigned int d_8to24table_fbright_fence[256];
unsigned int d_8to24table_nobright[256];
unsigned int d_8to24table_nobright_fence[256];
unsigned int d_8to24table_conchars[256];

// Heap
#define TEXTURE_HEAP_MEMORY_SIZE_MB 64
#define TEXTURE_HEAP_PAGE_SIZE		16384
// A 2048x2048 chain is 22 MB: two fit a 64 MB segment and leave a third of it empty, five fit 128 MB
#define STREAM_HEAP_MEMORY_SIZE_MB	128

static glheap_t	 *texmgr_heap;
static SDL_Mutex *texmgr_mutex;

// Streaming: the textures of image files, see TEXTURE STREAMING below
// Not saved with the settings: it is for comparing against loading without, and a 0 left in a config would bring that back unnoticed
static cvar_t r_texture_streaming = {"r_texture_stream", "1", CVAR_NONE};
static cvar_t r_texture_budget_mb = {"r_texture_budget_mb", "0", CVAR_NONE};
static cvar_t r_texture_stream_bias = {"r_texture_stream_bias", "0", CVAR_ARCHIVE}; // mips more (or, negative, fewer) than the size a texture is drawn at asks for
static cvar_t r_texture_stream_log = {"r_texture_stream_log", "0", CVAR_NONE}; // seconds between lines on the console, 0 for none
// Block compression of the streamed textures that have mips, and the files their mips are kept in once made. Neither
// is saved with the settings, for the same reason: an image loaded with another value is another image.
static cvar_t r_texture_compress = {"r_texture_compress", "1", CVAR_NONE};
static cvar_t r_texture_cache = {"r_texture_cache", "1", CVAR_NONE};
static cvar_t r_texture_cache_mb = {"r_texture_cache_mb", "8192", CVAR_ARCHIVE}; // the files of least recent use go when there is more, 0 for no limit

static glheap_t		 *stream_heap;
static uint32_t		  stream_memory_type;
static SDL_Condition *stream_cond; // with texmgr_mutex: an image another thread was loading is ready

static unsigned		TexMgr_DetectAlpha (const byte *pixel_data, int num_pixels);
static void			TexMgr_Detach (gltexture_t *glt);
static qboolean		TexMgr_StreamReclaim (void);
static void			TexMgr_StreamShutdown (void);
static void			TexMgr_StreamInfo_f (void);
static void			TexMgr_CacheClear_f (void);
static atomic_uint32_t texmgr_content_serial;

static byte bluenoise_data[4096] = {
	0x27, 0x62, 0x08, 0x4C, 0xDE, 0xBA, 0x05, 0xEF, 0x2A, 0xA1, 0xF7, 0x4A, 0x5F, 0x29, 0xE8, 0x34, 0xA9, 0xCB, 0x40, 0x60, 0xD5, 0x87, 0x70, 0xD0, 0x61, 0x8A,
	0xDF, 0xB2, 0xD8, 0xFA, 0x07, 0x74, 0x31, 0x56, 0x1A, 0x4B, 0xAA, 0x36, 0xD4, 0x16, 0x95, 0x2F, 0x68, 0x8E, 0x77, 0x25, 0x49, 0xE3, 0x12, 0x6C, 0x9F, 0xD7,
	0x7D, 0xE9, 0xB5, 0x63, 0x26, 0x76, 0x3A, 0x89, 0x47, 0xFA, 0x1D, 0x85, 0xE9, 0x9F, 0xD2, 0x7A, 0x1E, 0xA3, 0x56, 0xC4, 0xDB, 0x16, 0x0A, 0xE1, 0xBC, 0x88,
	0x73, 0xC4, 0x13, 0x24, 0xED, 0xB7, 0x98, 0x28, 0x1B, 0xB4, 0x3B, 0x10, 0x96, 0x19, 0x38, 0x50, 0x89, 0xD1, 0x99, 0xDD, 0x7C, 0x26, 0x71, 0xE1, 0x64, 0xAF,
	0x3F, 0xD0, 0x53, 0x1D, 0xFE, 0xC1, 0x98, 0xCB, 0x7B, 0x51, 0xFA, 0x5F, 0x16, 0x4C, 0x2F, 0xD9, 0x8F, 0xA3, 0xF0, 0xD2, 0x2A, 0x6E, 0x97, 0x4F, 0xB3, 0x6C,
	0x30, 0x90, 0xF3, 0x40, 0x73, 0x34, 0x91, 0x65, 0x81, 0x9A, 0x39, 0xAE, 0x02, 0x54, 0x80, 0x9F, 0x6D, 0x10, 0x39, 0xF4, 0x7F, 0x50, 0xFB, 0xCA, 0x46, 0x76,
	0xA5, 0xBE, 0x66, 0x0F, 0x43, 0xA5, 0xC4, 0x8E, 0xF2, 0xBE, 0x0B, 0xFB, 0x78, 0x9E, 0x09, 0xD8, 0xA6, 0x0E, 0x62, 0xEA, 0x3D, 0xBC, 0x26, 0xD0, 0x97, 0xC4,
	0x71, 0xFE, 0x43, 0xBA, 0x18, 0x5B, 0xAD, 0xE2, 0xC8, 0x0D, 0xD7, 0x18, 0xC0, 0x5A, 0xE3, 0x0D, 0xCA, 0xAA, 0x46, 0xB6, 0xEB, 0x51, 0x1F, 0xFE, 0xD5, 0x41,
	0xF2, 0xDC, 0x8D, 0x4D, 0xAB, 0xDA, 0xC5, 0x08, 0x69, 0xAB, 0xE1, 0x59, 0xF0, 0x22, 0xE4, 0xB4, 0xF7, 0x15, 0x69, 0x05, 0x3D, 0x54, 0x82, 0x20, 0x4C, 0xBA,
	0xEE, 0x6E, 0x44, 0x33, 0x8B, 0x18, 0xAE, 0x09, 0x87, 0x35, 0xA9, 0x0D, 0x85, 0x58, 0x01, 0xE4, 0x69, 0x83, 0x08, 0x33, 0x7C, 0x3D, 0x8A, 0xFC, 0x45, 0xAB,
	0x28, 0x67, 0x87, 0xFB, 0x21, 0xD6, 0x31, 0x70, 0xCC, 0x5D, 0x90, 0xA6, 0x61, 0x30, 0x06, 0xC0, 0x5C, 0x74, 0x2E, 0x8C, 0x9B, 0x25, 0x81, 0x31, 0x05, 0x92,
	0x4A, 0x7F, 0x34, 0x5A, 0xE7, 0xD3, 0xA1, 0x2C, 0x93, 0xC8, 0xE7, 0x29, 0x5B, 0x81, 0xB3, 0xCD, 0xF3, 0x74, 0x59, 0xDB, 0xF2, 0x47, 0x69, 0xEE, 0x24, 0xB0,
	0x99, 0x35, 0xCC, 0x4E, 0xBF, 0x9D, 0xF2, 0x57, 0xA4, 0x74, 0x00, 0x7E, 0x97, 0xD0, 0x13, 0x55, 0x7B, 0x04, 0xC2, 0xA2, 0x12, 0x7D, 0x2A, 0x18, 0xBA, 0x76,
	0xD0, 0xFC, 0x1F, 0xA2, 0xEE, 0x41, 0xE6, 0x16, 0xC2, 0xB3, 0x6C, 0xD6, 0x9F, 0xCA, 0x26, 0xAF, 0x85, 0x49, 0xB9, 0x6F, 0xD9, 0xA7, 0x12, 0x8A, 0x38, 0x99,
	0x04, 0xDF, 0x4E, 0xA1, 0x1E, 0x95, 0xC7, 0x77, 0xB8, 0xDD, 0x3E, 0xD4, 0x77, 0x1E, 0xF4, 0x91, 0xDA, 0x11, 0x64, 0x24, 0xCB, 0x37, 0xDA, 0xBC, 0xF0, 0x4B,
	0xB4, 0xDD, 0x9E, 0x8C, 0x61, 0xEF, 0x3E, 0xB4, 0xE3, 0x4B, 0xE9, 0x9B, 0x3B, 0x86, 0x49, 0x14, 0x65, 0xBA, 0x55, 0xD4, 0x61, 0xF9, 0x88, 0x3F, 0x19, 0x60,
	0x71, 0xF1, 0x98, 0x1E, 0x0E, 0xF8, 0x5E, 0x43, 0x68, 0xE1, 0xC3, 0xF9, 0x21, 0x67, 0x2C, 0xBB, 0x42, 0x64, 0x2A, 0x04, 0x55, 0x17, 0xA0, 0x64, 0xC5, 0x49,
	0xA8, 0x28, 0x71, 0x42, 0xB7, 0xEB, 0x95, 0x52, 0x12, 0x61, 0x32, 0x1C, 0x6F, 0x3B, 0x29, 0xF6, 0x45, 0x0B, 0xDC, 0x96, 0x6B, 0xC7, 0x0D, 0x23, 0x6A, 0xB5,
	0xE2, 0x93, 0xCF, 0x7C, 0x02, 0x36, 0xA1, 0x4C, 0x0D, 0xEC, 0xBD, 0xDE, 0x02, 0x3A, 0xD0, 0x56, 0xE0, 0x7E, 0x34, 0x02, 0xB5, 0x75, 0x15, 0x55, 0xAC, 0x7C,
	0xC9, 0x88, 0xFC, 0xA7, 0xE9, 0x83, 0x92, 0xFA, 0x2F, 0x88, 0xEC, 0x14, 0x80, 0x5E, 0xFA, 0xAB, 0x85, 0x1A, 0xE3, 0x70, 0xB0, 0xE9, 0x8E, 0xA2, 0xC5, 0xE5,
	0x5B, 0xAC, 0x75, 0xBC, 0x85, 0x33, 0x57, 0xF9, 0x8B, 0xAE, 0x54, 0xF0, 0x0B, 0x35, 0xAA, 0x26, 0xF6, 0x8F, 0x75, 0xCE, 0x29, 0x7B, 0x54, 0xA7, 0x8A, 0xB6,
	0x78, 0x2A, 0xAA, 0xC5, 0x9C, 0xEC, 0xD1, 0xA2, 0x46, 0xD5, 0x92, 0x3C, 0xE5, 0x19, 0x0C, 0xD2, 0x38, 0xB3, 0xCE, 0x4B, 0xBF, 0x58, 0x06, 0xB6, 0xE0, 0x3A,
	0x0C, 0xC7, 0x2E, 0x49, 0x07, 0xC0, 0x81, 0x21, 0x43, 0xF8, 0x7A, 0x0F, 0x94, 0x1A, 0xCE, 0x4F, 0x21, 0xA9, 0x15, 0x78, 0x40, 0xDA, 0x2D, 0x7E, 0xC1, 0x71,
	0x5A, 0xDE, 0xB1, 0x43, 0xEA, 0x1C, 0xAD, 0x95, 0x33, 0xFE, 0x48, 0x14, 0x66, 0xF4, 0x41, 0x8B, 0x1B, 0x50, 0x26, 0x83, 0x2F, 0xEE, 0x0F, 0x5D, 0x9F, 0x70,
	0x4A, 0x7B, 0x5A, 0x21, 0x10, 0x73, 0xE2, 0x25, 0x6E, 0x8F, 0xD0, 0x9E, 0x79, 0x57, 0xD5, 0x68, 0xFF, 0x38, 0xD1, 0xA8, 0x56, 0x03, 0x65, 0xD3, 0xB6, 0x37,
	0xEA, 0x66, 0xF5, 0xD6, 0xC2, 0x9E, 0x00, 0xCA, 0x60, 0x1C, 0xD4, 0x9A, 0x4A, 0x85, 0x11, 0x6C, 0xBC, 0x57, 0xE2, 0xC5, 0x6E, 0x20, 0xCB, 0xE4, 0x94, 0xBE,
	0x08, 0x5C, 0x73, 0xFC, 0x91, 0x61, 0xC1, 0x6D, 0xB8, 0xF5, 0x33, 0xDA, 0xC0, 0x94, 0xE3, 0x68, 0xA4, 0x3E, 0x97, 0xAF, 0xF4, 0x32, 0x4F, 0x1F, 0xBD, 0xEF,
	0x8B, 0xA1, 0x1B, 0x5D, 0x97, 0x2D, 0xE0, 0xC2, 0x8A, 0x4B, 0x27, 0x81, 0x9D, 0x05, 0x90, 0x2C, 0x5F, 0x48, 0xEF, 0x92, 0xA5, 0xFA, 0x3E, 0x06, 0xEC, 0x20,
	0xC9, 0x30, 0x99, 0x09, 0x3E, 0x63, 0x0E, 0xA1, 0x80, 0x30, 0x51, 0xD5, 0x24, 0xE8, 0xB0, 0xC8, 0x3F, 0x19, 0xE4, 0x07, 0x89, 0x25, 0x52, 0xA9, 0x00, 0x2D,
	0xB9, 0xF7, 0xD3, 0x80, 0x0A, 0xCA, 0x44, 0xA5, 0x68, 0xE7, 0x02, 0x3E, 0x26, 0xB3, 0x7D, 0x47, 0xED, 0x73, 0x15, 0xAE, 0x3C, 0xDC, 0xFC, 0x59, 0xC7, 0x42,
	0x70, 0xAD, 0x80, 0xDF, 0x24, 0x6F, 0x4E, 0x86, 0xB0, 0x66, 0xBD, 0xA3, 0xFC, 0x5F, 0xDB, 0x7F, 0xF5, 0x8B, 0xD6, 0xEC, 0x5C, 0x11, 0xA6, 0x84, 0x6C, 0x9D,
	0x32, 0x11, 0xD8, 0xA9, 0x97, 0x49, 0xAF, 0xCE, 0x81, 0x65, 0xEF, 0x89, 0x44, 0x16, 0x54, 0x30, 0xEB, 0x5F, 0x7B, 0x11, 0xD8, 0x84, 0x99, 0x72, 0x51, 0xE0,
	0x93, 0xC8, 0x09, 0x65, 0xF5, 0x7F, 0x9A, 0x0A, 0x6D, 0xA6, 0x16, 0xD8, 0xE7, 0x0E, 0x38, 0xB5, 0x13, 0xBE, 0x33, 0x0E, 0xE6, 0x2A, 0x53, 0x78, 0x8E, 0x46,
	0xA9, 0x26, 0xB6, 0x4D, 0x36, 0xB0, 0x72, 0xC0, 0xF8, 0x3B, 0xB6, 0x4B, 0xE0, 0x64, 0x7E, 0x53, 0xF7, 0x37, 0x76, 0xE0, 0x12, 0x3E, 0xCA, 0x20, 0x76, 0x9D,
	0xB0, 0xDD, 0x8A, 0x1E, 0xC3, 0xFD, 0x2B, 0x5B, 0xB8, 0xF7, 0xCF, 0x0F, 0x2B, 0xB8, 0xA1, 0xD6, 0x4D, 0x32, 0xBE, 0x20, 0xE9, 0xB4, 0x31, 0x7D, 0xBD, 0x4D,
	0xFF, 0x8D, 0x58, 0xEB, 0xD2, 0x7A, 0xC7, 0x96, 0xE0, 0x19, 0x39, 0x01, 0xCE, 0x6F, 0x1B, 0xC4, 0x06, 0x98, 0x25, 0x44, 0xDC, 0x01, 0x1D, 0xF2, 0x8A, 0x09,
	0xBA, 0x2A, 0x6B, 0xC5, 0x1E, 0x59, 0xFF, 0x97, 0xB3, 0xE5, 0x5E, 0xC5, 0x05, 0x6C, 0x4C, 0xB9, 0x3A, 0x91, 0xAC, 0x49, 0x17, 0x33, 0xA4, 0x6B, 0xE7, 0x86,
	0x3B, 0x22, 0x90, 0xCD, 0x5F, 0x78, 0x43, 0x91, 0x53, 0x63, 0x23, 0x9C, 0xCA, 0x75, 0xA7, 0x3F, 0x9B, 0x5D, 0x1F, 0x41, 0x6B, 0xD5, 0xBA, 0xF1, 0x52, 0xE7,
	0x9F, 0x77, 0xFB, 0x55, 0xE9, 0x91, 0x7C, 0x60, 0x98, 0xC3, 0x74, 0x42, 0xCF, 0xA1, 0xED, 0x03, 0x8E, 0xA3, 0x2E, 0x6E, 0x09, 0x4E, 0x35, 0xFA, 0x92, 0x27,
	0xF0, 0xA0, 0x74, 0x04, 0xD2, 0xE4, 0x8C, 0xC4, 0x5F, 0x42, 0x1D, 0x75, 0xFB, 0x58, 0xB2, 0x17, 0xF1, 0xA1, 0xC7, 0x0B, 0xDB, 0x87, 0xF1, 0x07, 0x67, 0x2A,
	0x1A, 0xDB, 0x03, 0xB7, 0x8A, 0xF9, 0xAE, 0x0F, 0x7F, 0x94, 0x64, 0x2F, 0x89, 0x3E, 0xD0, 0x18, 0x69, 0xC9, 0x2E, 0xAF, 0xD3, 0x55, 0x25, 0x93, 0xE6, 0x1A,
	0x84, 0x60, 0xD9, 0xBB, 0x48, 0xD3, 0x87, 0xA7, 0xD9, 0x7D, 0x40, 0xD2, 0x62, 0x0F, 0xE0, 0x55, 0x69, 0x21, 0x77, 0x0B, 0xEE, 0xD8, 0xAB, 0x07, 0xC2, 0xDF,
	0x71, 0x02, 0xE3, 0x50, 0x2A, 0xFA, 0xBA, 0x3B, 0xAC, 0xD1, 0x45, 0x84, 0xF7, 0x50, 0x6E, 0xEF, 0x2F, 0x4B, 0x9D, 0x5B, 0x25, 0xC7, 0xAF, 0x0C, 0xDD, 0x5E,
	0xA9, 0x81, 0xB8, 0x0C, 0x4E, 0xF0, 0x13, 0x38, 0xFD, 0xAE, 0x5B, 0x32, 0x4D, 0xB1, 0x3A, 0xF3, 0x7A, 0x18, 0xC0, 0x66, 0x23, 0x12, 0xBC, 0xAB, 0x84, 0x33,
	0xC8, 0xA6, 0x40, 0xF3, 0xB3, 0x9C, 0x82, 0x52, 0x91, 0x63, 0x34, 0x48, 0xA7, 0x8B, 0x3D, 0x65, 0x80, 0x1C, 0x6E, 0x95, 0x14, 0x59, 0xE5, 0xC1, 0x91, 0xAF,
	0xCB, 0x81, 0x0B, 0xDA, 0x74, 0xED, 0x36, 0x44, 0xFE, 0x1C, 0xBE, 0x4A, 0x28, 0xD9, 0x38, 0xE4, 0xA3, 0x71, 0x85, 0x9F, 0x6B, 0x0B, 0xDB, 0x78, 0xC9, 0x9B,
	0x24, 0x0D, 0x57, 0xE7, 0x2B, 0xF2, 0xA0, 0x5A, 0xEA, 0x4A, 0x19, 0xFB, 0x95, 0x29, 0x87, 0xC0, 0x4E, 0x38, 0x26, 0xCC, 0x13, 0xF3, 0x9B, 0x80, 0x26, 0xD0,
	0xB6, 0x9A, 0xD4, 0xA8, 0x4A, 0xEE, 0x2D, 0x7A, 0xA3, 0x37, 0x22, 0x11, 0x61, 0x3B, 0xA5, 0xC0, 0x17, 0xCC, 0x86, 0xA4, 0x6A, 0x79, 0x8F, 0xF4, 0x04, 0x99,
	0x63, 0x8B, 0x43, 0x20, 0xE0, 0xCC, 0x49, 0xBB, 0x8A, 0x18, 0xF8, 0x6E, 0xE4, 0x82, 0x98, 0xAE, 0x3F, 0x90, 0x77, 0xCC, 0x08, 0x6F, 0xB7, 0x5C, 0x79, 0xE6,
	0x17, 0x62, 0x06, 0xFC, 0x6F, 0xB6, 0x2E, 0xD3, 0xE7, 0x19, 0x6A, 0xF4, 0x0D, 0x31, 0xE8, 0x05, 0x5E, 0xC8, 0xDD, 0xB5, 0x04, 0x6B, 0xD9, 0x48, 0xE8, 0x95,
	0x27, 0x55, 0x66, 0xE3, 0x05, 0x51, 0xD3, 0xE4, 0x35, 0xB3, 0x70, 0xED, 0x12, 0xC5, 0xFA, 0xB2, 0x03, 0x62, 0x28, 0xED, 0x3F, 0xA7, 0x07, 0xB9, 0x45, 0xD0,
	0x64, 0xC7, 0x03, 0x4E, 0xDE, 0x37, 0x8B, 0x9B, 0xD8, 0x1F, 0x3A, 0xB0, 0xCD, 0xD9, 0x7E, 0xA4, 0xE1, 0x44, 0x5C, 0x78, 0x4F, 0xAE, 0xC7, 0x59, 0x46, 0x76,
	0xBE, 0x88, 0x38, 0x73, 0x1E, 0x8D, 0x51, 0xF4, 0x9B, 0xB8, 0x78, 0xD1, 0xFB, 0xB0, 0x8F, 0x2E, 0xB9, 0x95, 0x10, 0x26, 0x59, 0x9E, 0xCD, 0x52, 0x7D, 0x2D,
	0x59, 0x75, 0x36, 0xC1, 0x92, 0x7C, 0xD4, 0x57, 0x67, 0x2C, 0x8D, 0x11, 0x34, 0xFC, 0x70, 0xBB, 0x1C, 0xF8, 0x2A, 0x43, 0xC2, 0xF3, 0x50, 0x6C, 0x0E, 0x97,
	0x57, 0x1D, 0xC4, 0x8B, 0xA0, 0xBE, 0x0C, 0x3A, 0x86, 0xD9, 0x96, 0x22, 0xF8, 0x50, 0xAE, 0x9D, 0xFD, 0x41, 0xC3, 0x82, 0x2B, 0x58, 0x1B, 0x01, 0x6D, 0x45,
	0x1E, 0x7B, 0xF6, 0x3D, 0xAC, 0xC4, 0x83, 0x14, 0x40, 0x23, 0xBC, 0xAA, 0xD7, 0x9B, 0xF1, 0x4F, 0xAC, 0x1A, 0x33, 0x96, 0xDE, 0xF2, 0x50, 0xAB, 0xE2, 0x22,
	0x81, 0xA4, 0x58, 0xAF, 0x7B, 0x65, 0xA8, 0x03, 0x8D, 0xA0, 0xEE, 0x46, 0x32, 0xEA, 0x69, 0x01, 0x25, 0xDE, 0x93, 0xFE, 0x2C, 0x13, 0xA6, 0x61, 0xDE, 0x15,
	0xCF, 0x29, 0x0A, 0x61, 0xD2, 0x0E, 0xEB, 0xAB, 0x8C, 0xBD, 0x34, 0xE5, 0x9F, 0xD8, 0x5C, 0x6E, 0xEE, 0x49, 0x67, 0xF7, 0xD6, 0x8C, 0xE5, 0x48, 0x09, 0x1C,
	0x82, 0xCE, 0x0E, 0xF9, 0x70, 0xC6, 0x1F, 0xA1, 0x79, 0xC2, 0x5C, 0x9C, 0x44, 0xD7, 0x0A, 0xC8, 0xEC, 0x14, 0xE0, 0x7F, 0x2E, 0xC6, 0x20, 0xBA, 0x88, 0xAD,
	0x3F, 0xF7, 0xB4, 0x49, 0x62, 0xC3, 0x6F, 0xE6, 0xB8, 0x7B, 0x3F, 0x92, 0x6A, 0xBC, 0xE7, 0x7B, 0xA5, 0x36, 0x67, 0xDF, 0x3F, 0xF1, 0x81, 0xC6, 0x4F, 0x08,
	0xCB, 0x19, 0x8A, 0xDD, 0x00, 0xB5, 0xA4, 0x18, 0x72, 0x64, 0x90, 0xE9, 0x3D, 0x6A, 0x5B, 0xE2, 0xB5, 0x48, 0x83, 0x02, 0xD2, 0x3C, 0x16, 0x89, 0xEF, 0x2F,
	0x6B, 0x94, 0x4B, 0x27, 0x59, 0xD0, 0x3E, 0xFE, 0x63, 0x78, 0xD6, 0x14, 0xCD, 0x72, 0x35, 0x1B, 0xAA, 0x7E, 0x04, 0x54, 0x33, 0xC9, 0x09, 0xF1, 0x83, 0x55,
	0x45, 0x95, 0x19, 0xBF, 0x4D, 0x75, 0x23, 0xA3, 0x60, 0x14, 0x96, 0xB4, 0x38, 0xA7, 0x29, 0x9B, 0x7A, 0x30, 0x5F, 0x3B, 0xFD, 0xCB, 0x2E, 0xB9, 0xA7, 0x23,
	0x89, 0x9A, 0x0A, 0x38, 0xEA, 0x63, 0x28, 0xF6, 0xB2, 0x66, 0x0E, 0xBD, 0xE4, 0x3C, 0x87, 0xB9, 0x9A, 0x71, 0xB1, 0x53, 0x06, 0xE3, 0x29, 0x5D, 0x9A, 0x82,
	0xED, 0xD1, 0xE2, 0x40, 0x8C, 0xF3, 0x99, 0x4A, 0xAB, 0x21, 0xD4, 0x31, 0xB3, 0xDB, 0x26, 0xFA, 0x90, 0xCD, 0x09, 0x54, 0xD2, 0x2C, 0x6A, 0xFD, 0x76, 0xE9,
	0x56, 0xBF, 0x44, 0xEB, 0xC5, 0x85, 0x0F, 0x9C, 0x56, 0xD9, 0x4B, 0xF5, 0xC2, 0x2C, 0x54, 0xAA, 0x8E, 0xBC, 0x4D, 0x96, 0x75, 0xCA, 0x51, 0x9F, 0x78, 0x1F,
	0xD3, 0xF7, 0x0E, 0xE8, 0x1A, 0x86, 0xA8, 0x93, 0x4A, 0xF4, 0x09, 0x53, 0x90, 0x0E, 0x5A, 0xA0, 0x24, 0xCD, 0x18, 0x6D, 0xE8, 0x5C, 0x9F, 0x01, 0xF4, 0x6F,
	0x5E, 0x82, 0x10, 0xB7, 0x99, 0xF6, 0xB0, 0xDD, 0x8D, 0x1F, 0x4A, 0x85, 0x0B, 0xD3, 0x1D, 0x93, 0x51, 0xDE, 0x27, 0xAE, 0x7C, 0x02, 0x6F, 0x15, 0xD1, 0x79,
	0xDD, 0xFD, 0x6E, 0xD6, 0x12, 0xE5, 0x35, 0xDB, 0x26, 0xFD, 0x5D, 0x01, 0xAB, 0x64, 0x32, 0x47, 0xC0, 0xDE, 0x39, 0xCA, 0x6D, 0xA2, 0xB6, 0xC6, 0x67, 0x79,
	0x30, 0xF8, 0xB5, 0x60, 0xD9, 0x81, 0xBF, 0x3B, 0x75, 0x8A, 0x16, 0xCA, 0x3C, 0xA9, 0xD8, 0x44, 0x6D, 0x35, 0x7A, 0x05, 0x40, 0xC3, 0xE2, 0xB7, 0x66, 0xF9,
	0x71, 0xA7, 0x06, 0x67, 0xF3, 0xBF, 0x40, 0xEC, 0x96, 0x37, 0xA2, 0x61, 0x43, 0x14, 0x22, 0xA3, 0x5A, 0x86, 0x07, 0xA8, 0x45, 0x8E, 0xB6, 0xC9, 0x4E, 0x7C,
	0xA2, 0x8E, 0x68, 0x27, 0x7B, 0x0C, 0xE9, 0x31, 0x42, 0x21, 0xA6, 0xDC, 0xC0, 0x15, 0x73, 0x44, 0xA5, 0x0D, 0x28, 0xFD, 0xB0, 0xC4, 0x4C, 0x9A, 0xED, 0x57,
	0x2C, 0xE6, 0x1E, 0x88, 0x4D, 0xEF, 0xA4, 0x5F, 0x30, 0x16, 0x9C, 0x3D, 0x2C, 0xCD, 0xB5, 0x47, 0x76, 0x1A, 0x8C, 0x5E, 0xE0, 0xB3, 0x84, 0x07, 0xB8, 0xC8,
	0x7E, 0x30, 0x41, 0xF8, 0x70, 0xC3, 0x1A, 0x7F, 0x38, 0xE9, 0x2A, 0xDB, 0xEF, 0x06, 0xCF, 0xFA, 0x5B, 0xBD, 0x1C, 0xD3, 0x86, 0xFD, 0x02, 0x94, 0x3D, 0x52,
	0x88, 0xEF, 0x35, 0x95, 0x53, 0xDC, 0x11, 0x63, 0xE1, 0x1F, 0x7E, 0x08, 0xC0, 0x64, 0xA0, 0xCB, 0xB9, 0x10, 0x94, 0xD1, 0x7F, 0xAC, 0xDA, 0x88, 0x5D, 0xF1,
	0x8F, 0x35, 0xD6, 0xA4, 0x30, 0xC4, 0x20, 0x4F, 0xF7, 0x29, 0xEB, 0x90, 0x66, 0xAD, 0xCD, 0xB7, 0x98, 0x64, 0xEE, 0xD7, 0x12, 0x6C, 0x97, 0x1C, 0x56, 0x3D,
	0xB5, 0x9A, 0x4E, 0xAA, 0x8F, 0x74, 0x5F, 0x4B, 0x29, 0xD4, 0xEA, 0xB1, 0x08, 0xC7, 0xE3, 0xB8, 0x6A, 0x86, 0x41, 0x2D, 0xA7, 0x6C, 0x37, 0xAF, 0x8C, 0xFE,
	0x17, 0xDC, 0x5A, 0x71, 0x24, 0xE6, 0x53, 0x03, 0x46, 0xC8, 0x10, 0x20, 0x7E, 0xE6, 0x09, 0x54, 0xFA, 0x6B, 0x0B, 0xD5, 0x73, 0x5A, 0x9C, 0x48, 0xDE, 0xF2,
	0x0F, 0x20, 0x4C, 0x2E, 0x57, 0x9E, 0xB0, 0x44, 0x85, 0xBE, 0xA8, 0x74, 0x15, 0x84, 0x22, 0x40, 0xF0, 0x0E, 0xE1, 0xBC, 0x7D, 0x59, 0x6B, 0x9D, 0x2D, 0x64,
	0x1D, 0x79, 0x05, 0x9E, 0xCB, 0xEA, 0x91, 0xBC, 0xF4, 0xD0, 0x74, 0x4F, 0x3D, 0x81, 0x2F, 0xF8, 0xC0, 0x3A, 0x69, 0xF6, 0x74, 0xEA, 0xB1, 0x52, 0x9E, 0xB9,
	0x62, 0xCA, 0x7A, 0xAD, 0x91, 0x3D, 0xA6, 0xCC, 0x1C, 0x37, 0x01, 0x55, 0x79, 0x8C, 0xE6, 0xD1, 0x04, 0x76, 0xF9, 0xC8, 0x08, 0x62, 0xF6, 0xD6, 0x32, 0xEA,
	0xDC, 0x6C, 0xC7, 0x9E, 0x38, 0xAE, 0x8D, 0x11, 0x21, 0xCE, 0x7F, 0xFB, 0xA9, 0x48, 0xD4, 0xF4, 0x5C, 0x1A, 0x52, 0x04, 0x47, 0x27, 0x13, 0x96, 0xB4, 0x01,
	0xA7, 0x46, 0x8F, 0x18, 0x9B, 0xBC, 0x23, 0x91, 0x37, 0x6D, 0xDB, 0x41, 0x13, 0x98, 0x27, 0x46, 0xE9, 0xBD, 0x0F, 0xE3, 0x88, 0xC3, 0x6D, 0xA0, 0xD7, 0x3C,
	0xAA, 0x84, 0xBC, 0x36, 0x22, 0x52, 0xE2, 0x28, 0x91, 0x4A, 0xC3, 0x5E, 0x01, 0xB2, 0x2A, 0x54, 0x1A, 0xF6, 0x45, 0xC1, 0xF0, 0x4C, 0x93, 0x3C, 0x5A, 0xC0,
	0x25, 0x37, 0xB1, 0x72, 0x83, 0xD6, 0x9D, 0xE0, 0x5C, 0xEE, 0xC3, 0xE4, 0x62, 0xCD, 0x77, 0xB1, 0xD7, 0x31, 0x60, 0xA5, 0xC4, 0x06, 0xFF, 0x2C, 0x87, 0xEF,
	0xD8, 0x17, 0x83, 0x32, 0x67, 0x4D, 0x7B, 0xB2, 0xFE, 0x1A, 0xBB, 0x28, 0x67, 0x15, 0xF2, 0x93, 0x69, 0xAB, 0xD1, 0x3B, 0x6F, 0x0B, 0xA2, 0x7C, 0x96, 0xFB,
	0x86, 0x63, 0xCE, 0x70, 0xA5, 0x32, 0xDE, 0xAD, 0x0C, 0xDA, 0x15, 0xE9, 0x7D, 0x97, 0x0E, 0xC6, 0xFB, 0x39, 0x66, 0x7D, 0xAA, 0x31, 0x6E, 0x20, 0x86, 0x11,
	0xED, 0x4E, 0x08, 0x84, 0xE2, 0x14, 0x7C, 0x48, 0xCD, 0xAB, 0x73, 0xBF, 0x50, 0xB4, 0x5D, 0xFB, 0x97, 0x25, 0xEC, 0x2F, 0x5E, 0x94, 0x4F, 0xED, 0xC9, 0x47,
	0x5A, 0xDC, 0x7E, 0x13, 0x9D, 0x88, 0xE6, 0xBA, 0x25, 0xD2, 0x36, 0x47, 0xD8, 0x09, 0x93, 0xE6, 0x5D, 0x05, 0x78, 0x61, 0xBB, 0x6F, 0x89, 0xA2, 0x4E, 0x68,
	0xE1, 0x2E, 0xA5, 0x1E, 0xB7, 0x0A, 0xCA, 0x42, 0x91, 0x53, 0xD9, 0x2C, 0x9F, 0x5D, 0xFB, 0x41, 0xCF, 0x55, 0xF2, 0x8C, 0x63, 0x1F, 0x59, 0x39, 0x01, 0xA0,
	0x71, 0xC6, 0x07, 0xD6, 0xA3, 0x14, 0x42, 0xDD, 0x81, 0x70, 0x0C, 0xA0, 0xB4, 0x2C, 0xC6, 0x4C, 0xFF, 0x5C, 0x1B, 0xAE, 0xF5, 0x53, 0x13, 0x74, 0xA8, 0xBB,
	0x3D, 0x25, 0xFE, 0x9C, 0x87, 0x39, 0x20, 0xCC, 0x30, 0xF8, 0x02, 0xBB, 0x88, 0x46, 0x5A, 0x8F, 0xE8, 0x4F, 0xF7, 0x15, 0xA4, 0xF3, 0xB7, 0x3B, 0xC2, 0x23,
	0x72, 0xAC, 0x97, 0x29, 0xB4, 0x18, 0x9C, 0xEB, 0xDF, 0x92, 0xF3, 0x24, 0xDC, 0x3E, 0xAE, 0x56, 0x73, 0xCE, 0xBF, 0x05, 0xA9, 0x34, 0x8E, 0xFA, 0x1D, 0x40,
	0xE8, 0x0A, 0xBE, 0x31, 0x45, 0x7A, 0x66, 0x8E, 0xC8, 0xEB, 0x1E, 0xE1, 0x7E, 0xB3, 0xD5, 0x49, 0xC5, 0xF3, 0x55, 0xE5, 0xB3, 0x41, 0x60, 0xD1, 0xEF, 0x13,
	0xDA, 0x70, 0xC2, 0x2B, 0x87, 0x75, 0xCF, 0x0C, 0x65, 0x7C, 0xE9, 0x8D, 0xC9, 0x0F, 0x65, 0xE7, 0x3C, 0x75, 0xC3, 0x30, 0x0C, 0x7D, 0xCE, 0x65, 0x8B, 0x19,
	0x7F, 0xF5, 0x36, 0x8D, 0x62, 0xF7, 0x23, 0xE3, 0xD0, 0x60, 0x76, 0x89, 0x98, 0x64, 0x72, 0xA5, 0xCF, 0x0F, 0xDF, 0x3C, 0xA1, 0x5A, 0x2F, 0x68, 0x4F, 0x12,
	0x6C, 0x2B, 0x17, 0xA7, 0x94, 0x09, 0x76, 0x99, 0x1B, 0xA8, 0x26, 0x79, 0xB2, 0x06, 0x3E, 0x9A, 0x60, 0xDF, 0x36, 0x4C, 0x99, 0xB0, 0x04, 0x47, 0xDE, 0x33,
	0x80, 0xBE, 0x03, 0xD9, 0x51, 0xA8, 0x41, 0xB8, 0x4B, 0xA6, 0x2E, 0xE8, 0x48, 0xBA, 0x0C, 0x9E, 0x4D, 0x7C, 0xB4, 0x3F, 0x54, 0xC1, 0x02, 0xD6, 0xAF, 0x24,
	0xDA, 0x82, 0xEC, 0x95, 0x29, 0xBF, 0x04, 0x83, 0xF8, 0x99, 0xCD, 0x8F, 0xEC, 0xAF, 0xE0, 0x7D, 0x67, 0x27, 0x4C, 0xD6, 0x84, 0x3A, 0xC9, 0x4E, 0x9F, 0xFC,
	0xD0, 0x1D, 0xAF, 0xBC, 0x25, 0x84, 0xFE, 0x1B, 0x55, 0x6B, 0xA4, 0x1E, 0xF6, 0x4C, 0x93, 0x6B, 0xFC, 0x84, 0xC9, 0x6D, 0x17, 0xF9, 0x58, 0xC0, 0x95, 0x6B,
	0x28, 0xE7, 0xD3, 0x17, 0x6A, 0x9A, 0x12, 0xA6, 0xED, 0x33, 0x52, 0xF5, 0x3E, 0x06, 0x56, 0xB2, 0x4D, 0xEF, 0x70, 0xB8, 0x44, 0x0A, 0xC1, 0x37, 0x76, 0x01,
	0x53, 0x3F, 0xCA, 0xFC, 0xB8, 0xE3, 0x6D, 0xF6, 0x5B, 0x91, 0x31, 0x67, 0x80, 0x54, 0xF2, 0x02, 0x6C, 0xE3, 0xC8, 0x2D, 0xD7, 0xBB, 0xEE, 0x9A, 0x5B, 0xCF,
	0xAE, 0x2C, 0x1A, 0x5F, 0x24, 0x99, 0xDF, 0x07, 0x77, 0xD1, 0x10, 0xDE, 0x5C, 0xAF, 0x32, 0xC5, 0x8B, 0xF2, 0x2D, 0x83, 0x46, 0x6A, 0xCC, 0x17, 0x90, 0xC2,
	0x2F, 0x6A, 0x16, 0x88, 0xD8, 0x24, 0xAD, 0xE7, 0x1C, 0x5F, 0xF9, 0x9E, 0xBC, 0xD8, 0x0F, 0x89, 0xA4, 0x30, 0x0A, 0x17, 0xC1, 0xEB, 0x1F, 0xDE, 0x0F, 0x46,
	0xA3, 0x8E, 0x3C, 0x5B, 0xA8, 0x92, 0x79, 0x39, 0x85, 0x14, 0x41, 0x77, 0x0D, 0xE5, 0xA0, 0xD4, 0xF1, 0x3A, 0x89, 0xB1, 0x33, 0xA0, 0x21, 0x86, 0xEF, 0x76,
	0x01, 0x47, 0xD8, 0x5A, 0xBD, 0xDC, 0x21, 0x79, 0xA1, 0xB8, 0x5E, 0xE1, 0x9D, 0xFC, 0xCB, 0xA6, 0x35, 0x62, 0x7A, 0x52, 0xA4, 0x86, 0x45, 0x23, 0x90, 0x32,
	0x63, 0x1C, 0x58, 0x47, 0x97, 0xAD, 0x7D, 0x42, 0xB5, 0x8C, 0xC8, 0xE8, 0x77, 0xD5, 0xBF, 0x12, 0x45, 0xEB, 0x07, 0x62, 0xC8, 0x27, 0xDA, 0xB8, 0x8A, 0x37,
	0x49, 0xBA, 0x10, 0x73, 0x4F, 0xEC, 0x63, 0x42, 0xB5, 0x50, 0x39, 0xA6, 0x94, 0xFB, 0x1F, 0x72, 0x07, 0xB0, 0x95, 0xFD, 0x09, 0x85, 0x47, 0x72, 0x20, 0x7E,
	0x40, 0x58, 0x0C, 0xF6, 0x8E, 0xDC, 0x2D, 0xCF, 0x5A, 0xE1, 0x6F, 0xF3, 0xB2, 0x7F, 0xED, 0xBD, 0xD2, 0x64, 0xDA, 0x03, 0x70, 0xA5, 0x38, 0x62, 0x23, 0x30,
	0xF9, 0x9C, 0x72, 0x22, 0xB1, 0x4F, 0xF9, 0xA6, 0x6E, 0xF0, 0x63, 0xC7, 0x7B, 0x8F, 0x58, 0xAB, 0x27, 0xC2, 0xD8, 0x7D, 0xFE, 0xCB, 0x19, 0xC2, 0x60, 0x80,
	0x3D, 0xA4, 0x4E, 0xEA, 0x61, 0x3C, 0xD4, 0x2A, 0xF3, 0xC8, 0xAF, 0x00, 0xE6, 0x96, 0xD1, 0xC0, 0x19, 0x3E, 0xB4, 0x10, 0x81, 0xAC, 0x07, 0x4B, 0x98, 0xC7,
	0x3C, 0x75, 0x23, 0x8A, 0x50, 0x2B, 0xF1, 0x57, 0x14, 0xB9, 0x95, 0x09, 0x80, 0x51, 0xDC, 0xC1, 0x8C, 0xD4, 0x10, 0x94, 0x32, 0x08, 0x51, 0x20, 0xF8, 0x00,
	0xE7, 0xCC, 0x9B, 0x1B, 0x05, 0x93, 0x58, 0x0C, 0x6D, 0xDB, 0x29, 0xB9, 0xE4, 0xCF, 0x8A, 0x31, 0x15, 0xBE, 0x55, 0xA7, 0x0E, 0x38, 0x50, 0x65, 0xBB, 0x2B,
	0x6F, 0x4A, 0x9C, 0x67, 0xF0, 0xC3, 0x1D, 0x39, 0xCE, 0xE8, 0x29, 0x16, 0xDD, 0x08, 0xF9, 0x36, 0xE3, 0x98, 0xC5, 0x84, 0xD7, 0xF5, 0x4C, 0xCC, 0xA9, 0x65,
	0x16, 0xF3, 0x2D, 0x42, 0x7C, 0x58, 0xB4, 0xE1, 0x9D, 0xD3, 0xAF, 0x2F, 0x66, 0x44, 0x7F, 0xF5, 0x6A, 0x2F, 0xE2, 0x9E, 0x88, 0xF1, 0x4D, 0x0A, 0x9B, 0x13,
	0x69, 0xC5, 0x76, 0xE1, 0x8E, 0x69, 0xE5, 0x99, 0xD7, 0x8A, 0xF5, 0x11, 0x82, 0xB0, 0xE5, 0x03, 0x74, 0x94, 0xFE, 0x62, 0x8B, 0x79, 0x56, 0xA9, 0x6B, 0xA0,
	0x5D, 0xB6, 0xA8, 0x0F, 0x46, 0x21, 0x75, 0xAD, 0x6A, 0x3E, 0xE9, 0xB7, 0x37, 0x84, 0x6B, 0x9E, 0xE6, 0xC6, 0x3B, 0x18, 0x80, 0x40, 0x6F, 0x97, 0x15, 0xDD,
	0x35, 0xA6, 0x4B, 0xB1, 0xBE, 0x3E, 0x1E, 0xAC, 0x34, 0x79, 0x5C, 0xED, 0x26, 0xF5, 0xAB, 0x45, 0x22, 0x80, 0xB7, 0x18, 0x75, 0x31, 0xA8, 0x43, 0xDD, 0x22,
	0x58, 0x33, 0xD6, 0x4E, 0xB9, 0x9E, 0x0B, 0xC1, 0x41, 0xF6, 0x90, 0x48, 0xCC, 0x1B, 0x7A, 0x69, 0xFF, 0x9D, 0x34, 0x0C, 0xDF, 0x8D, 0x28, 0x06, 0x5C, 0xCF,
	0xAC, 0x02, 0x1F, 0x66, 0xFB, 0x8E, 0xBF, 0x5B, 0xEA, 0xC5, 0x87, 0xB6, 0x57, 0xD3, 0x8A, 0x10, 0x74, 0xF7, 0x62, 0xD4, 0x92, 0xC9, 0xB6, 0x3B, 0x82, 0x52,
	0x99, 0x11, 0xCF, 0xF1, 0x3F, 0x5B, 0xED, 0x20, 0xCD, 0x60, 0x90, 0xFA, 0xC6, 0x7E, 0xA9, 0x28, 0x6F, 0xD2, 0x34, 0xE5, 0xB3, 0x11, 0xD4, 0x2D, 0x83, 0xEB,
	0x3F, 0xBB, 0xCE, 0x51, 0xE7, 0x5D, 0x1D, 0xA3, 0x79, 0xFD, 0x98, 0x47, 0xED, 0xBB, 0x50, 0xD7, 0x74, 0x2B, 0xA8, 0x06, 0x22, 0x4D, 0xFC, 0x0C, 0x71, 0x1E,
	0xEE, 0xC6, 0x27, 0x53, 0x83, 0x03, 0xE8, 0x70, 0x1B, 0xA7, 0xD6, 0x02, 0xBB, 0x36, 0x60, 0x94, 0x05, 0xC4, 0xA1, 0x4B, 0xBD, 0x07, 0x77, 0x3A, 0x9F, 0x12,
	0xEA, 0x44, 0xF4, 0x17, 0x5E, 0x83, 0x21, 0x72, 0x5F, 0xBE, 0x03, 0x54, 0x8C, 0x28, 0x0A, 0x92, 0xB2, 0xC2, 0x82, 0xD2, 0x50, 0xBE, 0xDA, 0x19, 0x77, 0x2A,
	0x8B, 0xA3, 0x0B, 0x46, 0xEE, 0xDB, 0x7C, 0x39, 0xA2, 0x2C, 0xE4, 0x98, 0x61, 0x39, 0xD1, 0x9C, 0xB4, 0x42, 0x2A, 0x56, 0xFD, 0x47, 0x8F, 0x67, 0xE0, 0xF8,
	0x71, 0xB2, 0x2C, 0x7C, 0xDF, 0x68, 0x96, 0xD7, 0x17, 0x51, 0xB8, 0x65, 0x89, 0x06, 0x96, 0xAE, 0xDD, 0x4C, 0xA3, 0xF0, 0x3A, 0x9C, 0xF8, 0xAD, 0xE2, 0xD5,
	0x63, 0x78, 0x3C, 0x2B, 0xF6, 0x43, 0x11, 0x6E, 0x34, 0x90, 0x59, 0xC7, 0x39, 0xF5, 0x5E, 0xD0, 0x92, 0x69, 0xB2, 0xCD, 0x5E, 0xBE, 0x80, 0x41, 0xAA, 0x08,
	0x7A, 0xE5, 0x16, 0xC1, 0xA2, 0xDA, 0x10, 0xC3, 0x2E, 0x7B, 0x1E, 0x9E, 0x49, 0xD8, 0x54, 0xFE, 0x0D, 0x35, 0x82, 0xF4, 0xAD, 0xE6, 0x2B, 0xDC, 0xC9, 0x56,
	0xBF, 0x7A, 0x2A, 0x8F, 0xC6, 0x0D, 0xDA, 0x77, 0x23, 0x6C, 0x36, 0x9F, 0x17, 0xF0, 0xDB, 0x00, 0x8F, 0x64, 0xB1, 0x25, 0xA6, 0xF3, 0x10, 0xAD, 0xE0, 0x7B,
	0x14, 0xB7, 0x32, 0x52, 0x10, 0xF4, 0x8D, 0x03, 0xD9, 0x51, 0xB9, 0xF9, 0x8E, 0x49, 0x6B, 0xF5, 0x7C, 0x89, 0x63, 0x9C, 0xEF, 0x57, 0xC9, 0x0B, 0x87, 0x23,
	0xAA, 0x8F, 0x45, 0xB5, 0x1C, 0x58, 0x6E, 0x43, 0x93, 0x1E, 0x73, 0x36, 0xF0, 0x1C, 0x40, 0xE8, 0x68, 0x54, 0xB1, 0x89, 0x4A, 0x12, 0xC6, 0x59, 0x83, 0xAB,
	0x4D, 0x71, 0xA0, 0xEB, 0xC7, 0xE1, 0x80, 0x42, 0xD1, 0x6C, 0x4B, 0x23, 0x9B, 0xC4, 0x84, 0x1D, 0x9D, 0x43, 0x70, 0x24, 0xEF, 0x69, 0x13, 0x2E, 0xDC, 0x21,
	0x5D, 0x35, 0x0B, 0xB2, 0x3A, 0x22, 0xE2, 0xA9, 0x40, 0xB6, 0xEB, 0xCE, 0x13, 0x6B, 0xC6, 0xEC, 0x27, 0x9D, 0xCC, 0x01, 0x7F, 0xFB, 0xB1, 0x48, 0x6A, 0xA5,
	0xCD, 0x02, 0x98, 0x31, 0x19, 0xCE, 0xE8, 0x96, 0xB7, 0xFB, 0x42, 0x23, 0xCB, 0xB9, 0x14, 0x56, 0x39, 0x0B, 0x96, 0x60, 0xBA, 0x03, 0x89, 0xEA, 0x66, 0x40,
	0xFE, 0xDD, 0x77, 0xE7, 0xAD, 0x36, 0x94, 0xC9, 0xA2, 0x73, 0xC3, 0xAD, 0x99, 0xCB, 0xEA, 0x4F, 0xBC, 0x72, 0x06, 0x83, 0x69, 0x2B, 0x5B, 0x76, 0x3B, 0xE2,
	0xA2, 0x5F, 0xD5, 0x88, 0x37, 0xC1, 0xA3, 0x5E, 0xD3, 0x0A, 0xE1, 0x87, 0x59, 0xFD, 0x7D, 0xC1, 0xF2, 0x3D, 0x61, 0x7B, 0x2D, 0x05, 0xD4, 0x68, 0x94, 0x32,
	0xDF, 0x87, 0x78, 0x4B, 0xF7, 0x1D, 0xE4, 0x9E, 0x35, 0xB0, 0xD5, 0x58, 0x05, 0xA8, 0x2B, 0xBF, 0x5A, 0xD5, 0x4A, 0x1D, 0x87, 0x3B, 0x54, 0x09, 0xE1, 0x6E,
	0x1B, 0x91, 0xD7, 0x46, 0xCC, 0xFA, 0x16, 0xC2, 0x9B, 0xF2, 0x85, 0x2E, 0x08, 0x73, 0x49, 0xF9, 0x0F, 0xE9, 0x4D, 0x30, 0x17, 0x9A, 0x50, 0x33, 0xBA, 0x25,
	0xAB, 0x49, 0x6E, 0xA1, 0x0A, 0xDB, 0x51, 0x8C, 0xA3, 0xF1, 0x1A, 0x5F, 0xFC, 0x27, 0xD7, 0xC1, 0xAA, 0x2C, 0x55, 0x7D, 0xF9, 0x16, 0x28, 0x95, 0x6C, 0xCF,
	0x4C, 0x15, 0x82, 0x0D, 0xB7, 0xFC, 0x5E, 0xD1, 0xF0, 0x81, 0x44, 0x2D, 0xA5, 0x7F, 0xF2, 0x30, 0x98, 0x52, 0x8E, 0xDE, 0x47, 0x1D, 0xB3, 0x56, 0xBD, 0x96,
	0x18, 0xB0, 0x7A, 0x68, 0xB8, 0x8D, 0xEE, 0x78, 0xC6, 0x0D, 0xDB, 0x62, 0x11, 0xE2, 0x90, 0x28, 0xBD, 0xAC, 0xEC, 0x71, 0x35, 0xBD, 0x7E, 0x43, 0xAD, 0x9C,
	0x04, 0x65, 0x8D, 0x72, 0xCC, 0x3F, 0xBF, 0x4F, 0x76, 0xF0, 0xB9, 0x39, 0x8F, 0xF7, 0x67, 0x9A, 0xE5, 0x79, 0x01, 0xB2, 0x27, 0x95, 0xBA, 0xFD, 0x59, 0x04,
	0x65, 0xAC, 0x11, 0xB9, 0x37, 0x70, 0xA7, 0x00, 0xD7, 0xF6, 0x3F, 0xCB, 0xE3, 0x2B, 0x56, 0xDB, 0x22, 0xCE, 0x41, 0xAC, 0xF7, 0x93, 0x73, 0x3C, 0x85, 0xCF,
	0x1A, 0xF8, 0x5B, 0x44, 0x1F, 0xCA, 0x0D, 0x4E, 0xE5, 0x10, 0xC9, 0x52, 0xB7, 0x34, 0xF0, 0x12, 0xDC, 0x08, 0x8B, 0xA3, 0xCA, 0x0D, 0x86, 0x20, 0xA4, 0xDF,
	0xC6, 0x3F, 0x21, 0xA9, 0x33, 0xDF, 0x65, 0x14, 0x74, 0xD3, 0x3D, 0xC6, 0x24, 0xE2, 0x79, 0x5D, 0xEC, 0x26, 0xC8, 0x61, 0x8D, 0x7B, 0x21, 0x66, 0x8B, 0xA5,
	0x3A, 0x85, 0x9D, 0x04, 0x60, 0x29, 0x1C, 0x48, 0xB3, 0xF1, 0xA0, 0x53, 0x78, 0x37, 0xD5, 0x80, 0x9B, 0x64, 0xB4, 0x88, 0xD5, 0x6A, 0x90, 0x75, 0x1F, 0xE6,
	0x47, 0x9A, 0xB1, 0x6A, 0x5E, 0xE0, 0x2F, 0x45, 0xE5, 0x63, 0x53, 0x04, 0x2E, 0x72, 0x57, 0x8D, 0x48, 0x9C, 0xCA, 0x50, 0x8B, 0x0D, 0xE8, 0xB5, 0x89, 0x43,
	0x9F, 0xD4, 0x0A, 0x82, 0xFD, 0x4D, 0x34, 0xA0, 0xEA, 0x50, 0x06, 0xF1, 0xC0, 0x13, 0xFD, 0x6F, 0xE3, 0x83, 0xBF, 0x68, 0xD5, 0x04, 0x2B, 0xC4, 0xB5, 0x68,
	0x92, 0x01, 0xDF, 0xFC, 0x3C, 0x22, 0xA1, 0x2D, 0xF4, 0x3D, 0xD0, 0x85, 0x59, 0xC7, 0x25, 0x38, 0xF5, 0x1D, 0xAE, 0x97, 0x72, 0xBD, 0xD3, 0x7F, 0xB3, 0xEE,
	0xD7, 0xC2, 0xF6, 0x6D, 0x1A, 0xF0, 0xAA, 0x34, 0x9B, 0x6C, 0x51, 0xF9, 0x1C, 0xC3, 0x3C, 0xAF, 0x99, 0x13, 0xD0, 0xB0, 0x10, 0xBA, 0x72, 0xD2, 0x5D, 0x48,
	0xB2, 0xCB, 0x52, 0xA2, 0xEC, 0x31, 0x57, 0x9A, 0xE4, 0x45, 0x0F, 0xA6, 0xEB, 0x19, 0x30, 0x56, 0x77, 0xEE, 0xC3, 0x5B, 0x07, 0xDD, 0xA5, 0x69, 0x15, 0xFF,
	0x78, 0x92, 0xD2, 0x81, 0x58, 0xEC, 0x16, 0x34, 0xF4, 0x12, 0x4A, 0x9D, 0x19, 0x08, 0x7E, 0x2B, 0x40, 0xBD, 0xDA, 0x5F, 0x80, 0x18, 0xCF, 0x2E, 0x71, 0x91,
	0x55, 0x66, 0xE4, 0x77, 0x29, 0x6A, 0xDE, 0x42, 0x32, 0x98, 0x20, 0x7E, 0x2F, 0x90, 0x39, 0x0A, 0xAA, 0x8C, 0x18, 0x7F, 0x6D, 0xFF, 0x24, 0xD2, 0x4F, 0xC0,
	0xB2, 0x8D, 0xA8, 0x0B, 0x46, 0x82, 0xB5, 0x1B, 0x93, 0x2F, 0xBF, 0xAA, 0x43, 0x0E, 0xBB, 0x4C, 0x00, 0xC5, 0xA1, 0x42, 0x92, 0xAC, 0x68, 0x86, 0x3A, 0x61,
	0xB6, 0xE7, 0xA2, 0x73, 0x22, 0x4A, 0x02, 0xED, 0xA2, 0xBB, 0x07, 0xF2, 0xD9, 0x1F, 0x45, 0xC1, 0xF3, 0x57, 0x92, 0x82, 0xF8, 0xAC, 0xE0, 0x68, 0xEB, 0x15,
	0xD9, 0x75, 0x41, 0xF6, 0xCB, 0xB1, 0x36, 0x94, 0x60, 0x87, 0x7A, 0x3E, 0x6D, 0xCD, 0x1B, 0xD9, 0x97, 0x67, 0xFA, 0x4E, 0x7A, 0xE4, 0x03, 0x53, 0xE8, 0xA0,
	0x2D, 0xF1, 0x6D, 0x28, 0x7D, 0x5D, 0xC9, 0x24, 0xE6, 0xBB, 0xFE, 0xCE, 0x93, 0x0E, 0x57, 0x86, 0xF5, 0xC5, 0xB1, 0xDF, 0x3B, 0x5C, 0x84, 0xA9, 0x31, 0xB6,
	0x8C, 0x03, 0x3A, 0xA4, 0x1B, 0xCC, 0x0C, 0x53, 0xC4, 0x05, 0x9F, 0xB7, 0x5C, 0xC4,
};

/*
================================================================================

	COMMANDS

================================================================================
*/

/*
===============
TexMgr_SetFilterModes
===============
*/
static void TexMgr_WriteDescriptor (VkDescriptorSet descriptor_set, VkImageView image_view, unsigned flags)
{
	ZEROED_STRUCT (VkDescriptorImageInfo, image_info);
	image_info.imageView = image_view;
	image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	qboolean enable_anisotropy = vid_anisotropic.value && (!(flags & TEXPREF_NOPICMIP) || (flags & TEXPREF_WARPIMAGE));

	VkSampler point_sampler = enable_anisotropy ? vulkan_globals.point_aniso_sampler_lod_bias : vulkan_globals.point_sampler_lod_bias;
	VkSampler linear_sampler = enable_anisotropy ? vulkan_globals.linear_aniso_sampler_lod_bias : vulkan_globals.linear_sampler_lod_bias;

	if (flags & TEXPREF_NEAREST)
		image_info.sampler = point_sampler;
	else if (flags & TEXPREF_LINEAR)
		image_info.sampler = linear_sampler;
	else
		image_info.sampler = (vid_filter.value == 1) ? point_sampler : linear_sampler;

	ZEROED_STRUCT (VkWriteDescriptorSet, texture_write);
	texture_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	texture_write.dstSet = descriptor_set;
	texture_write.dstBinding = 0;
	texture_write.dstArrayElement = 0;
	texture_write.descriptorCount = 1;
	texture_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	texture_write.pImageInfo = &image_info;

	vkUpdateDescriptorSets (vulkan_globals.device, 1, &texture_write, 0, NULL);
}

static qboolean TexMgr_SharedIsResident (const gltexture_t *glt);

static void TexMgr_SetFilterModes (gltexture_t *glt)
{
	// A shared texture with nothing of its own on the GPU shows notexture's set: that one is not this texture's to write
	if (glt->shared && !TexMgr_SharedIsResident (glt))
		return;
	TexMgr_WriteDescriptor (glt->descriptor_set, glt->image_view, glt->flags);
}

/*
===============
TexMgr_UpdateTextureDescriptorSets
===============
*/
void TexMgr_UpdateTextureDescriptorSets (void)
{
	gltexture_t *glt;

	SDL_LockMutex (texmgr_mutex);

	for (glt = active_gltextures; glt; glt = glt->next)
		TexMgr_SetFilterModes (glt);

	SDL_UnlockMutex (texmgr_mutex);
	OpenPBR_RefreshDescriptors ();
}

/*
===============
TexMgr_AssignOpenPBR
===============
*/
void TexMgr_AssignOpenPBR (void)
{
	SDL_LockMutex (texmgr_mutex);
	/* Loading a material's maps pushes new textures onto the head of the list. */
	for (gltexture_t *glt = active_gltextures; glt; glt = glt->next)
		if (!glt->openpbr)
			OpenPBR_AssignTexture (glt);
	SDL_UnlockMutex (texmgr_mutex);
}

/*
===============
TexMgr_Imagelist_Completion_f -- tab completion for imagelist
===============
*/
static void TexMgr_Imagelist_Completion_f (const char *partial)
{
	gltexture_t *glt;

	SDL_LockMutex (texmgr_mutex);

	for (glt = active_gltextures; glt; glt = glt->next)
		Con_AddToTabList (glt->name, partial, NULL);

	SDL_UnlockMutex (texmgr_mutex);
}

/*
===============
TexMgr_Imagelist_f -- report loaded textures
===============
*/
static void TexMgr_Imagelist_f (void)
{
	float		 texels = 0;
	int			 count = 0;
	gltexture_t *glt;
	const char	*filter = NULL;

	if (Cmd_Argc () >= 2)
		filter = Cmd_Argv (1);

	char displayed_name[TEXMGR_NAME_MAX];

	SDL_LockMutex (texmgr_mutex);

	int active_gltextures_count = 0;

	Q_UNUSED (active_gltextures_count);

	for (glt = active_gltextures; glt; glt = glt->next)
	{
		active_gltextures_count++;

		if (filter)
		{
			if (!q_strcasestr (glt->name, filter))
				continue;
			COM_TintSubstring (glt->name, filter, displayed_name, sizeof (displayed_name));
		}
		else
		{
			q_strlcpy (displayed_name, glt->name, sizeof (displayed_name));
		}

		float current_texels = 0.0;

		if (glt->flags & TEXPREF_MIPMAP)
			current_texels = glt->width * glt->height * 4.0f / 3.0f;
		else
			current_texels = (glt->width * glt->height);
		if (glt->source_format == SRC_RGBA_CUBEMAP)
		{
			Con_SafePrintf ("   %4i CUBE  %s\n", glt->width, displayed_name);
			current_texels *= 6.0f;
		}
		else
			Con_SafePrintf ("   %4i x%4i %s\n", glt->width, glt->height, displayed_name);

		texels += current_texels;

		count++;
	}

	assert (active_gltextures_count == numgltextures);

	SDL_UnlockMutex (texmgr_mutex);

	if (filter)
	{
		if (texels < 100000)
		{
			Con_Printf ("%i/%i textures containing '%s': %.1lf pixels %1.1lf bytes\n", count, numgltextures, filter, texels, texels * 4);
		}
		else
			Con_Printf (
				"%i/%i textures containing '%s': %.1lf mpixels %1.1lf megabytes\n", count, numgltextures, filter, texels * 1e-6, (texels * 4) / 0x100000);
	}
	else
	{
		if (texels < 100000)
		{
			Con_Printf ("%i textures %.1lf pixels %1.1lf bytes\n", numgltextures, texels, texels * 4);
		}
		else
			Con_Printf ("%i textures %.1lf mpixels %1.1lf megabytes\n", numgltextures, texels * 1e-6, (texels * 4) / 0x100000);
	}
}

/*
================================================================================

	TEXTURE MANAGER

================================================================================
*/

/*
================
TexMgr_FindTexture
================
*/
gltexture_t *TexMgr_FindTexture (qmodel_t *owner, const char *name)
{
	SDL_LockMutex (texmgr_mutex);
	gltexture_t *glt = NULL;

	if (name)
	{
		for (glt = active_gltextures; glt; glt = glt->next)
		{
			if (glt->owner == owner && !strcmp (glt->name, name))
				goto unlock_mutex;
		}
	}

unlock_mutex:
	SDL_UnlockMutex (texmgr_mutex);
	return glt;
}

/*
================
TexMgr_NewTexture
================
*/
gltexture_t *TexMgr_NewTexture (void)
{
	SDL_LockMutex (texmgr_mutex);
	gltexture_t *glt;

	glt = free_gltextures;
	free_gltextures = glt->next;
	glt->next = active_gltextures;
	active_gltextures = glt;
	glt->shared = NULL;
	glt->shared_next = NULL;

	numgltextures++;
	SDL_UnlockMutex (texmgr_mutex);
	return glt;
}

static void GL_DeleteTexture (gltexture_t *texture);

/*
================
TexMgr_FreeTexture
================
*/
void TexMgr_FreeTexture (gltexture_t *kill)
{
	SDL_LockMutex (texmgr_mutex);
	gltexture_t *glt;

	if (kill == NULL)
	{
		Con_Printf ("TexMgr_FreeTexture: NULL texture\n");
		goto unlock_mutex;
	}

	if (active_gltextures == kill)
	{
		active_gltextures = kill->next;
		kill->next = free_gltextures;
		free_gltextures = kill;

		GL_DeleteTexture (kill);
		numgltextures--;
		goto unlock_mutex;
	}

	for (glt = active_gltextures; glt; glt = glt->next)
	{
		if (glt->next == kill)
		{
			glt->next = kill->next;
			kill->next = free_gltextures;
			free_gltextures = kill;

			GL_DeleteTexture (kill);
			numgltextures--;
			goto unlock_mutex;
		}
	}

	Con_Printf ("TexMgr_FreeTexture: not found\n");
unlock_mutex:
	SDL_UnlockMutex (texmgr_mutex);
}

/*
================
TexMgr_FreeTextures

compares each bit in "flags" to the one in glt->flags only if that bit is active in "mask"
================
*/
void TexMgr_FreeTextures (unsigned int flags, unsigned int mask)
{
	gltexture_t *glt, *next;

	// OK to lock texmgr_mutex here while TexMgr_FreeTexture() also uses texmgr_mutex
	// internally because SDL mutexes are re-entrant.
	SDL_LockMutex (texmgr_mutex);

	for (glt = active_gltextures; glt; glt = next)
	{
		next = glt->next;
		if ((glt->flags & mask) == (flags & mask))
			TexMgr_FreeTexture (glt);
	}

	SDL_UnlockMutex (texmgr_mutex);
}

/*
================
TexMgr_FreeTexturesForOwner
================
*/
void TexMgr_FreeTexturesForOwner (qmodel_t *owner)
{
	assert_always (owner);

	gltexture_t *glt, *next;

	// OK to lock texmgr_mutex here while TexMgr_FreeTexture() also uses texmgr_mutex
	// internally because SDL mutexes are re-entrant.
	SDL_LockMutex (texmgr_mutex);

	for (glt = active_gltextures; glt; glt = next)
	{
		next = glt->next;
		if (glt && glt->owner == owner)
			TexMgr_FreeTexture (glt);
	}
	SDL_UnlockMutex (texmgr_mutex);
}

/*
================
TexMgr_ChangeOwner
================
*/
void TexMgr_ChangeOwner (qmodel_t *from, qmodel_t *to)
{
	if (!from || !to)
		return;
	SDL_LockMutex (texmgr_mutex);
	for (gltexture_t *glt = active_gltextures; glt; glt = glt->next)
		if (glt->owner == from)
		{
			glt->owner = to;
			glt->path_id = to->path_id;
		}
	SDL_UnlockMutex (texmgr_mutex);
}

/*
================
TexMgr_DeleteTextureObjects
================
*/
void TexMgr_DeleteTextureObjects (void)
{
	TexMgr_StreamShutdown ();
	SDL_LockMutex (texmgr_mutex);
	gltexture_t *glt;

	for (glt = active_gltextures; glt; glt = glt->next)
		GL_DeleteTexture (glt);
	SDL_UnlockMutex (texmgr_mutex);
}

/*
================================================================================

	INIT

================================================================================
*/

/*
================
TexMgr_InitHeap
================
*/
void TexMgr_InitHeap ()
{
	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = VK_FORMAT_R8G8B8A8_UNORM;
	image_create_info.extent.width = 1;
	image_create_info.extent.height = 1;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = 1;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
							  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VkImage	 dummy_image;
	VkResult err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &dummy_image);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImage failed with code %i", (int)err);

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, dummy_image, &memory_requirements);
	const uint32_t memory_type_index = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	const VkDeviceSize heap_memory_size = TEXTURE_HEAP_MEMORY_SIZE_MB * (VkDeviceSize)1024 * (VkDeviceSize)1024;
	texmgr_heap = GL_HeapCreate (heap_memory_size, TEXTURE_HEAP_PAGE_SIZE, memory_type_index, VULKAN_MEMORY_TYPE_DEVICE, false, "Texture Heap");
	// The textures of image files have a heap of their own: it is the one that is kept within the budget, and their
	// coming and going would leave holes between the textures that stay.
	stream_heap = GL_HeapCreate (
		STREAM_HEAP_MEMORY_SIZE_MB * (VkDeviceSize)1024 * (VkDeviceSize)1024, TEXTURE_HEAP_PAGE_SIZE, memory_type_index, VULKAN_MEMORY_TYPE_DEVICE, false,
		"Streamed Texture Heap");
	stream_memory_type = memory_type_index;

	vkDestroyImage (vulkan_globals.device, dummy_image, NULL);
}

/*
=================
TexMgr_LoadPalette -- johnfitz -- was VID_SetPalette, moved here, renamed, rewritten
=================
*/
void TexMgr_LoadPalette (void)
{
	byte *src, *dst;
	int	  i;
	FILE *f;

	COM_FOpenFile ("gfx/palette.lmp", &f, NULL);
	if (!f)
		Sys_Error ("Couldn't load gfx/palette.lmp");

	byte pal[768];
	if (fread (pal, 1, 768, f) != 768)
		Sys_Error ("Couldn't load gfx/palette.lmp");
	fclose (f);

	// standard palette, 255 is transparent
	dst = (byte *)d_8to24table;
	src = pal;
	for (i = 0; i < 256; i++)
	{
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = 255;
	}
	((byte *)&d_8to24table[255])[3] = 0;

	// fullbright palette, 0-223 are black (for additive blending)
	src = pal + 224 * 3;
	dst = (byte *)&d_8to24table_fbright[224];
	for (i = 224; i < 256; i++)
	{
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = 255;
	}
	for (i = 0; i < 224; i++)
	{
		dst = (byte *)&d_8to24table_fbright[i];
		dst[3] = 255;
		dst[2] = dst[1] = dst[0] = 0;
	}

	// nobright palette, 224-255 are black (for additive blending)
	dst = (byte *)d_8to24table_nobright;
	src = pal;
	for (i = 0; i < 256; i++)
	{
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = *src++;
		*dst++ = 255;
	}
	for (i = 224; i < 256; i++)
	{
		dst = (byte *)&d_8to24table_nobright[i];
		dst[3] = 255;
		dst[2] = dst[1] = dst[0] = 0;
	}

	// fullbright palette, for fence textures
	memcpy (d_8to24table_fbright_fence, d_8to24table_fbright, 256 * 4);
	d_8to24table_fbright_fence[255] = 0; // Alpha of zero.

	// nobright palette, for fence textures
	memcpy (d_8to24table_nobright_fence, d_8to24table_nobright, 256 * 4);
	d_8to24table_nobright_fence[255] = 0; // Alpha of zero.

	// conchars palette, 0 and 255 are transparent
	memcpy (d_8to24table_conchars, d_8to24table, 256 * 4);
	((byte *)&d_8to24table_conchars[0])[3] = 0;
}

/*
=================
TexMgr_LoadMiptexPalette -- convert a 24bit color palette to 32bit
=================
*/
static void TexMgr_LoadMiptexPalette (byte *in, byte *out, int numcolors, unsigned flags)
{
	extern cvar_t gl_fullbrights;
	int			  i, numnobright;

	if (numcolors == 0)
		return;

	if (!(flags & (TEXPREF_FULLBRIGHT | TEXPREF_NOBRIGHT)))
	{
		for (i = 0; i < numcolors; i++)
		{
			*out++ = *in++;
			*out++ = *in++;
			*out++ = *in++;
			*out++ = 255;
		}
	}
	else
	{
		numnobright = q_min (224, numcolors);
		if (flags & TEXPREF_NOBRIGHT)
		{
			// nobright palette
			if (!gl_fullbrights.value)
				numnobright = numcolors;
			for (i = 0; i < numnobright; i++)
			{
				*out++ = *in++;
				*out++ = *in++;
				*out++ = *in++;
				*out++ = 255;
			}
			// 224-255 are black (for additive blending)
			for (i = numnobright; i < numcolors; i++)
			{
				*out++ = 0;
				*out++ = 0;
				*out++ = 0;
				*out++ = 255;
			}
		}
		else
		{
			// fullbright palette
			// 0-223 are black (for additive blending)
			for (i = 0; i < numnobright; i++)
			{
				*out++ = 0;
				*out++ = 0;
				*out++ = 0;
				*out++ = 255;
			}
			in += numnobright * 3;
			for (i = numnobright; i < numcolors; i++)
			{
				*out++ = *in++;
				*out++ = *in++;
				*out++ = *in++;
				*out++ = 255;
			}
		}
	}

	// 255 is transparent
	if (flags & TEXPREF_ALPHA)
		out[-1] = 0;
}

/*
================
TexMgr_NewGame
================
*/
void TexMgr_NewGame (void)
{
	TexMgr_FreeTextures (0, TEXPREF_PERSIST); // deletes all textures where TEXPREF_PERSIST is unset
	TexMgr_LoadPalette ();
}

/*
================
TexMgr_Init

must be called before any texture loading
================
*/
void TexMgr_Init (void)
{
	int				  i;
	static byte		  notexture_data[16] = {159, 91, 83, 255, 0, 0, 0, 255, 0, 0, 0, 255, 159, 91, 83, 255};					// black and pink checker
	static byte		  nulltexture_data[16] = {127, 191, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 127, 191, 255, 255};				// black and blue checker
	static byte		  whitetexture_data[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}; // white
	static byte		  greytexture_data[16] = {127, 127, 127, 255, 127, 127, 127, 255, 127, 127, 127, 255, 127, 127, 127, 255};	// 50% grey
	extern texture_t *r_notexture_mip, *r_notexture_mip2;

	cmd_function_t *cmd;

	texmgr_mutex = SDL_CreateMutex ();

	// init texture list
	free_gltextures = (gltexture_t *)Mem_Alloc (MAX_GLTEXTURES * sizeof (gltexture_t));
	active_gltextures = NULL;
	for (i = 0; i < MAX_GLTEXTURES - 1; i++)
		free_gltextures[i].next = &free_gltextures[i + 1];
	free_gltextures[i].next = NULL;
	numgltextures = 0;

	// palette
	TexMgr_LoadPalette ();

	Cvar_RegisterVariable (&gl_max_size);
	Cvar_RegisterVariable (&gl_picmip);
	Cvar_RegisterVariable (&r_texture_streaming);
	Cvar_RegisterVariable (&r_texture_budget_mb);
	Cvar_RegisterVariable (&r_texture_stream_log);
	Cvar_RegisterVariable (&r_texture_stream_bias);
	Cvar_RegisterVariable (&r_texture_compress);
	Cvar_RegisterVariable (&r_texture_cache);
	Cvar_RegisterVariable (&r_texture_cache_mb);
	Cmd_AddCommand ("texstream", &TexMgr_StreamInfo_f);
	Cmd_AddCommand ("texcache_clear", &TexMgr_CacheClear_f);
	TexCodec_Init ();
	stream_cond = SDL_CreateCondition ();

	cmd = Cmd_AddCommand ("imagelist", &TexMgr_Imagelist_f);

	if (cmd)
		cmd->completion = TexMgr_Imagelist_Completion_f;

	// load notexture images
	notexture = TexMgr_LoadImage (
		NULL, "notexture", 2, 2, SRC_RGBA, notexture_data, "", (src_offset_t)notexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);
	nulltexture = TexMgr_LoadImage (
		NULL, "nulltexture", 2, 2, SRC_RGBA, nulltexture_data, "", (src_offset_t)nulltexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);
	whitetexture = TexMgr_LoadImage (
		NULL, "whitetexture", 2, 2, SRC_RGBA, whitetexture_data, "", (src_offset_t)whitetexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);
	greytexture = TexMgr_LoadImage (
		NULL, "greytexture", 2, 2, SRC_RGBA, greytexture_data, "", (src_offset_t)greytexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);
	greylightmap = TexMgr_LoadImage (
		NULL, "greytexture", 2, 2, SRC_LIGHTMAP, greytexture_data, "", (src_offset_t)greytexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);

	TEMP_ALLOC (byte, bluenoise_rgba, sizeof (bluenoise_data) * 4);
	for (i = 0; i < sizeof (bluenoise_data); ++i)
		for (int j = 0; j < 3; ++j)
			bluenoise_rgba[i * 4 + j] = bluenoise_data[i];
	bluenoisetexture = TexMgr_LoadImage (
		NULL, "bluenoise", 64, 64, SRC_RGBA, bluenoise_rgba, "", (src_offset_t)greytexture_data, TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP);
	TEMP_FREE (bluenoise_rgba);

	// have to assign these here becuase Mod_Init is called before TexMgr_Init
	r_notexture_mip->gltexture = r_notexture_mip2->gltexture = notexture;
	OpenPBR_InitTextures ();
}

/*
================================================================================

	IMAGE LOADING

================================================================================
*/

/*
================
TexMgr_Downsample
================
*/
static unsigned *TexMgr_Downsample (unsigned *data, int in_width, int in_height, int out_width, int out_height)
{
	const int out_size_bytes = out_width * out_height * 4;

	assert ((out_width >= 1) && (out_width <= in_width));
	assert ((out_height >= 1) && (out_height <= in_height));

	TEMP_ALLOC (byte, image_resize_buffer, out_size_bytes);
	stbir_resize_uint8_linear ((byte *)data, in_width, in_height, 0, image_resize_buffer, out_width, out_height, 0, STBIR_4CHANNEL);
	memcpy (data, image_resize_buffer, out_size_bytes);
	TEMP_FREE (image_resize_buffer);

	return data;
}

/*
===============
TexMgr_AlphaEdgeFix

eliminate pink edges on sprites, etc.
operates in place on 32bit data
===============
*/
static void TexMgr_AlphaEdgeFix (byte *data, int width, int height)
{
	int	  i, j, n = 0, b, c[3] = {0, 0, 0}, lastrow, thisrow, nextrow, lastpix, thispix, nextpix;
	byte *dest = data;

	for (i = 0; i < height; i++)
	{
		lastrow = width * 4 * ((i == 0) ? height - 1 : i - 1);
		thisrow = width * 4 * i;
		nextrow = width * 4 * ((i == height - 1) ? 0 : i + 1);

		for (j = 0; j < width; j++, dest += 4)
		{
			if (dest[3]) // not transparent
				continue;

			lastpix = 4 * ((j == 0) ? width - 1 : j - 1);
			thispix = 4 * j;
			nextpix = 4 * ((j == width - 1) ? 0 : j + 1);

			b = lastrow + lastpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = thisrow + lastpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = nextrow + lastpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = lastrow + thispix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = nextrow + thispix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = lastrow + nextpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = thisrow + nextpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}
			b = nextrow + nextpix;
			if (data[b + 3])
			{
				c[0] += data[b];
				c[1] += data[b + 1];
				c[2] += data[b + 2];
				n++;
			}

			// average all non-transparent neighbors
			if (n)
			{
				dest[0] = (byte)(c[0] / n);
				dest[1] = (byte)(c[1] / n);
				dest[2] = (byte)(c[2] / n);

				n = c[0] = c[1] = c[2] = 0;
			}
		}
	}
}

/*
================
TexMgr_8to32
================
*/
static void TexMgr_8to32 (byte *in, unsigned *out, int pixels, unsigned int *usepal)
{
	for (int i = 0; i < pixels; i++)
		*out++ = usepal[*in++];
}

/*
================
TexMgr_DeriveNumMips
================
*/
static int TexMgr_DeriveNumMips (int width, int height)
{
	int num_mips = 0;
	while (width >= 1 && height >= 1)
	{
		width /= 2;
		height /= 2;
		num_mips += 1;
	}
	return num_mips;
}

/*
================
TexMgr_DeriveStagingSize
================
*/
static int TexMgr_DeriveStagingSize (int width, int height)
{
	int size = 0;
	while (width >= 1 && height >= 1)
	{
		size += width * height * 4;
		width /= 2;
		height /= 2;
	}
	return size;
}

/*
================
TexMgr_PreMultiply32
================
*/
static void TexMgr_PreMultiply32 (byte *in, size_t width, size_t height)
{
	size_t pixels = width * height;
	while (pixels-- > 0)
	{
		in[0] = ((int)in[0] * (int)in[3]) >> 8;
		in[1] = ((int)in[1] * (int)in[3]) >> 8;
		in[2] = ((int)in[2] * (int)in[3]) >> 8;
		in += 4;
	}
}

/*
================
TexMgr_DetectAlpha -- the flags of pixels that are not all opaque
================
*/
static unsigned TexMgr_DetectAlpha (const byte *pixel_data, int num_pixels)
{
	/* A mask is a cutout: models draw it alpha-tested with their opaque
	 * surfaces instead of blending it. Filtering and mip generation can leave
	 * a few intermediate alpha values around the edges of an otherwise binary
	 * mask (chain-link fences, foliage), so a small fraction is still a mask.
	 * Textures with substantial semi-transparency stay blended. */
	unsigned masked = 0, semi = 0;
	for (int i = 0; i < num_pixels; i++)
	{
		const byte alpha = pixel_data[i * 4 + 3];
		if (alpha == 255) continue;
		++masked;
		if (alpha != 0) ++semi;
	}
	if (!masked) return 0;
	const unsigned flags = TEXPREF_ALPHA | TEXPREF_ALPHAPIXELS;
	return (semi * 4u <= masked) ? (flags | TEXPREF_ALPHACUTOUT) : flags;
}

/*
================
TexMgr_LoadImage32 -- handles 32bit source data
================
*/
/* The alpha the world's alpha test keeps (world_common.inc: 0.666). */
#define TEXMGR_ALPHA_TEST_KEEP 170
float TexMgr_AlphaCoverage (const byte *data, int count, float scale)
{
	int passed = 0;
	for (int i = 0; i < count; i++)
		passed += data[i * 4 + 3] * scale >= TEXMGR_ALPHA_TEST_KEEP;
	return count ? (float)passed / count : 0.0f;
}
/* Averaging alpha into smaller mips lets thin opaque parts (a fence's wires)
 * fall under the alpha test, so they break up into dots far away. Scale a
 * mip's alpha so as many of its texels pass as of the full picture's
 * (coverage-preserving mipmaps, I. Castano 2010). */
void TexMgr_KeepAlphaCoverage (byte *data, int width, int height, float coverage)
{
	const int count = width * height;
	if (!(coverage > 0.0f && coverage < 1.0f) || count < 1)
		return;
	float low = 0.0f, high = 32.0f;
	for (int i = 0; i < 16; i++)
	{
		const float middle = 0.5f * (low + high);
		if (TexMgr_AlphaCoverage (data, count, middle) < coverage)
			low = middle;
		else
			high = middle;
	}
	for (int i = 0; i < count; i++)
		data[i * 4 + 3] = (byte)q_min (255.0f, data[i * 4 + 3] * high + 0.5f);
}

static void TexMgr_LoadImage32 (gltexture_t *glt, unsigned *data)
{
	GL_DeleteTexture (glt);

	// do this before any rescaling
	if (glt->flags & TEXPREF_PREMULTIPLY)
		TexMgr_PreMultiply32 ((byte *)data, glt->width, glt->height);

	// mipmap down
	int picmip = (glt->flags & TEXPREF_NOPICMIP) ? 0 : q_max ((int)gl_picmip.value, 0);
	int mipwidth = q_max (glt->width >> picmip, 1);
	int mipheight = q_max (glt->height >> picmip, 1);

	const qboolean is_cube = glt->source_format == SRC_RGBA_CUBEMAP;
	int maxsize = (int)(is_cube ? vulkan_globals.device_properties.limits.maxImageDimensionCube : vulkan_globals.device_properties.limits.maxImageDimension2D);
	if (!(glt->flags & TEXPREF_NOPICMIP) && gl_max_size.value)
		maxsize = q_min (q_max ((int)gl_max_size.value, 1), maxsize);
	if ((mipwidth > maxsize) || (mipheight > maxsize))
	{
		if (mipwidth >= mipheight)
		{
			mipheight = q_max ((mipheight * maxsize) / mipwidth, 1);
			mipwidth = maxsize;
		}
		else
		{
			mipwidth = q_max ((mipwidth * maxsize) / mipheight, 1);
			mipheight = maxsize;
		}
	}
	// has alpha detection :
	if (data && glt->source_format == SRC_RGBA && !(glt->flags & TEXPREF_ALPHAPIXELS))
		glt->flags |= TexMgr_DetectAlpha ((const byte *)data, glt->width * glt->height);
	// downsizing according to gl_picmip / gl_max_size: (debug only)
	// don't attempt to downsize below 1x1
	if (((int)glt->width != mipwidth || (int)glt->height != mipheight) && (mipwidth >= 1) && (mipheight >= 1))
	{
		if (is_cube)
			for (int i = 0; i < 6; i++)
				TexMgr_Downsample ((unsigned int *)((byte **)data)[i], glt->width, glt->height, mipwidth, mipheight);
		else
			TexMgr_Downsample (data, glt->width, glt->height, mipwidth, mipheight);
		glt->width = mipwidth;
		glt->height = mipheight;
		if (glt->flags & TEXPREF_ALPHA)
			TexMgr_AlphaEdgeFix ((byte *)data, glt->width, glt->height);
	}
	int num_mips = (glt->flags & TEXPREF_MIPMAP) ? TexMgr_DeriveNumMips (glt->width, glt->height) : 1;

	SDL_LockMutex (texmgr_mutex);
	const qboolean warp_image = (glt->flags & TEXPREF_WARPIMAGE);
	if (warp_image)
		num_mips = WARPIMAGEMIPS;

	// Check for sanity. This should never be reached.
	if (num_mips > MAX_MIPS)
		Sys_Error ("Texture has over %d mips", MAX_MIPS);

	const qboolean lightmap = glt->source_format == SRC_LIGHTMAP;
	const qboolean surface_indices = glt->source_format == SRC_SURF_INDICES;
	const qboolean ten_bit = lightmap && vulkan_globals.color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;

	VkResult err;

	const VkFormat format = surface_indices ? VK_FORMAT_R32_UINT : ten_bit ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R8G8B8A8_UNORM;

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = format;
	image_create_info.extent.width = glt->width;
	image_create_info.extent.height = glt->height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = num_mips;
	image_create_info.arrayLayers = is_cube ? 6 : 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	if (warp_image)
		image_create_info.usage =
			(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
			 VK_IMAGE_USAGE_STORAGE_BIT);
	else if (lightmap)
		image_create_info.usage = (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
	else
		image_create_info.usage = (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);

	image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (is_cube)
		image_create_info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

	err = vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &glt->image);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImage failed with code %i", (int)err);
	GL_SetObjectName ((uint64_t)glt->image, VK_OBJECT_TYPE_IMAGE, va ("%s image", glt->name));

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, glt->image, &memory_requirements);

	glt->allocation = GL_HeapTryAllocate (texmgr_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_tex_allocations);
	// No memory for it: the streamed textures give up their large mips, and it is tried once more
	if (!glt->allocation && TexMgr_StreamReclaim ())
		glt->allocation = GL_HeapTryAllocate (texmgr_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_tex_allocations);
	if (!glt->allocation)
		Sys_Error (
			"Out of GPU memory: no %" PRIu64 " bytes for texture %s (%u x %u), which cannot be loaded smaller", (uint64_t)memory_requirements.size, glt->name,
			glt->width, glt->height);
	err = vkBindImageMemory (vulkan_globals.device, glt->image, GL_HeapGetAllocationMemory (glt->allocation), GL_HeapGetAllocationOffset (glt->allocation));
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindImageMemory failed with code %i", (int)err);

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.image = glt->image;
	image_view_create_info.viewType = is_cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.format = format;
	image_view_create_info.components.r = VK_COMPONENT_SWIZZLE_R;
	image_view_create_info.components.g = VK_COMPONENT_SWIZZLE_G;
	image_view_create_info.components.b = VK_COMPONENT_SWIZZLE_B;
	image_view_create_info.components.a = VK_COMPONENT_SWIZZLE_A;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = num_mips;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = is_cube ? 6 : 1;

	err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &glt->image_view);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateImageView failed with code %i", (int)err);
	GL_SetObjectName ((uint64_t)glt->image_view, VK_OBJECT_TYPE_IMAGE_VIEW, va ("%s image view", glt->name));

	// Allocate and update descriptor for this texture
	glt->descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.single_texture_set_layout);
	GL_SetObjectName ((uint64_t)glt->descriptor_set, VK_OBJECT_TYPE_DESCRIPTOR_SET, va ("%s desc set", glt->name));

	TexMgr_SetFilterModes (glt);

	if (warp_image || lightmap)
	{
		image_view_create_info.subresourceRange.levelCount = 1;
		err = vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &glt->target_image_view);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateImageView failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)glt->target_image_view, VK_OBJECT_TYPE_IMAGE_VIEW, va ("%s target image view", glt->name));
	}
	else
	{
		glt->target_image_view = VK_NULL_HANDLE;
	}

	// Don't upload data for warp image, will be updated by rendering
	if (warp_image)
	{
		ZEROED_STRUCT (VkFramebufferCreateInfo, framebuffer_create_info);
		framebuffer_create_info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		framebuffer_create_info.renderPass = vulkan_globals.warp_render_pass;
		framebuffer_create_info.attachmentCount = 1;
		framebuffer_create_info.pAttachments = &glt->target_image_view;
		framebuffer_create_info.width = glt->width;
		framebuffer_create_info.height = glt->height;
		framebuffer_create_info.layers = 1;
		err = vkCreateFramebuffer (vulkan_globals.device, &framebuffer_create_info, NULL, &glt->frame_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateFramebuffer failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)glt->frame_buffer, VK_OBJECT_TYPE_FRAMEBUFFER, va ("%s framebuffer", glt->name));
	}

	if (warp_image)
	{
		// Allocate and update descriptor for this texture
		glt->storage_descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.single_texture_cs_write_set_layout);
		GL_SetObjectName ((uint64_t)glt->storage_descriptor_set, VK_OBJECT_TYPE_DESCRIPTOR_SET, va ("%s storage desc set", glt->name));

		ZEROED_STRUCT (VkDescriptorImageInfo, output_image_info);
		output_image_info.imageView = glt->target_image_view;
		output_image_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		ZEROED_STRUCT (VkWriteDescriptorSet, storage_image_write);
		storage_image_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		storage_image_write.dstBinding = 0;
		storage_image_write.dstArrayElement = 0;
		storage_image_write.descriptorCount = 1;
		storage_image_write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		storage_image_write.dstSet = glt->storage_descriptor_set;
		storage_image_write.pImageInfo = &output_image_info;

		vkUpdateDescriptorSets (vulkan_globals.device, 1, &storage_image_write, 0, NULL);
	}
	else
	{
		glt->storage_descriptor_set = VK_NULL_HANDLE;
	}

	SDL_UnlockMutex (texmgr_mutex);

	// Don't upload data for warp image, will be updated by rendering
	if (warp_image)
		return;

	glt->frame_buffer = VK_NULL_HANDLE;

	// Upload
	ZEROED_STRUCT_ARRAY (VkBufferImageCopy, regions, MAX_MIPS);

	int staging_size = (glt->flags & TEXPREF_MIPMAP) ? TexMgr_DeriveStagingSize (mipwidth, mipheight) : (mipwidth * mipheight * 4);
	if (is_cube)
		staging_size *= 6;

	VkBuffer		staging_buffer;
	VkCommandBuffer command_buffer;
	int				staging_offset;
	unsigned char  *staging_memory = R_StagingAllocate (staging_size, 4, &command_buffer, &staging_buffer, &staging_offset);

	int num_regions = 0;

	if (glt->flags & TEXPREF_MIPMAP)
	{
		int mip_offset = 0;
		mipwidth = glt->width;
		mipheight = glt->height;

		while (mipwidth >= 1 && mipheight >= 1)
		{
			regions[num_regions].bufferOffset = staging_offset + mip_offset;
			regions[num_regions].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			regions[num_regions].imageSubresource.layerCount = 1;
			regions[num_regions].imageSubresource.mipLevel = num_regions;
			regions[num_regions].imageExtent.width = mipwidth;
			regions[num_regions].imageExtent.height = mipheight;
			regions[num_regions].imageExtent.depth = 1;

			mip_offset += mipwidth * mipheight * 4;
			num_regions += 1;

			mipwidth /= 2;
			mipheight /= 2;
		}
	}
	else if (is_cube)
	{
		for (int i = 0; i < 6; i++)
		{
			regions[i].bufferOffset = staging_offset + (i * mipwidth * mipheight * 4);
			regions[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			regions[i].imageSubresource.layerCount = 1;
			regions[i].imageSubresource.baseArrayLayer = i;
			regions[i].imageSubresource.mipLevel = 0;
			regions[i].imageExtent.width = mipwidth;
			regions[i].imageExtent.height = mipheight;
			regions[i].imageExtent.depth = 1;
		}
	}
	else
	{
		regions[0].bufferOffset = staging_offset;
		regions[0].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		regions[0].imageSubresource.layerCount = 1;
		regions[0].imageSubresource.mipLevel = 0;
		regions[0].imageExtent.width = mipwidth;
		regions[0].imageExtent.height = mipheight;
		regions[0].imageExtent.depth = 1;
	}

	ZEROED_STRUCT (VkImageMemoryBarrier, image_memory_barrier);
	image_memory_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	image_memory_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	image_memory_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	image_memory_barrier.image = glt->image;
	image_memory_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_memory_barrier.subresourceRange.baseMipLevel = 0;
	image_memory_barrier.subresourceRange.levelCount = num_mips;
	image_memory_barrier.subresourceRange.baseArrayLayer = 0;
	image_memory_barrier.subresourceRange.layerCount = is_cube ? 6 : 1;

	image_memory_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	image_memory_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	image_memory_barrier.srcAccessMask = 0;
	image_memory_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &image_memory_barrier);

	vkCmdCopyBufferToImage (command_buffer, staging_buffer, glt->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, num_mips * (is_cube ? 6 : 1), regions);

	image_memory_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	image_memory_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	image_memory_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	image_memory_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &image_memory_barrier);

	R_StagingBeginCopy ();
	if (glt->flags & TEXPREF_MIPMAP)
	{
		int mip_offset = 0;
		mipwidth = glt->width;
		mipheight = glt->height;

		memcpy (staging_memory, data, mipwidth * mipheight * 4);
		const float coverage = (glt->flags & TEXPREF_ALPHATEST) ? TexMgr_AlphaCoverage (staging_memory, mipwidth * mipheight, 1.0f) : 0.0f;
		while (mipwidth >= 1 && mipheight >= 1)
		{
			const byte *previous_mip = staging_memory + mip_offset;
			mip_offset += mipwidth * mipheight * 4;
			num_regions += 1;

			if (mipwidth > 1 && mipheight > 1)
			{
				stbir_resize_uint8_linear (previous_mip, mipwidth, mipheight, 0, staging_memory + mip_offset, mipwidth / 2, mipheight / 2, 0, STBIR_4CHANNEL);
				TexMgr_KeepAlphaCoverage (staging_memory + mip_offset, mipwidth / 2, mipheight / 2, coverage);
			}

			mipwidth /= 2;
			mipheight /= 2;
		}
	}
	else if (is_cube)
	{
		const int reorder[] = {3, 1, 4, 5, 0, 2};
		staging_size /= 6;
		for (int i = 0; i < 6; i++)
			memcpy (staging_memory + i * staging_size, ((byte **)data)[reorder[i]], staging_size);
	}
	else
	{
		if (!ten_bit)
			memcpy (staging_memory, data, staging_size);
		else
			for (byte *p = (byte *)data; p < (byte *)data + staging_size; p += 4, staging_memory += 4)
				*(unsigned *)staging_memory = p[0] | p[1] << 10 | p[2] << 20;
	}
	R_StagingEndCopy ();
}

/*
================
TexMgr_LoadImage8 -- handles 8bit source data, then passes it to LoadImage32
================
*/
static void TexMgr_LoadImage8 (gltexture_t *glt, byte *data, unsigned int *usepal)
{
	GL_DeleteTexture (glt);

	extern cvar_t gl_fullbrights;
	int			  i;

	// HACK HACK HACK -- taken from tomazquake
	if (strstr (glt->name, "shot1sid") && glt->width == 32 && glt->height == 32 && CRC_Block (data, 1024) == 65393)
	{
		// This texture in b_shell1.bsp has some of the first 32 pixels painted white.
		// They are invisible in software, but look really ugly in GL. So we just copy
		// 32 pixels from the bottom to make it look nice.
		memcpy (data, data + 32 * 31, 32);
	}

	// detect false alpha cases
	if (glt->flags & TEXPREF_ALPHA && !(glt->flags & TEXPREF_CONCHARS))
	{
		for (i = 0; i < (int)(glt->width * glt->height); i++)
			if (data[i] == 255) // transparent index
				break;
		if (i == (int)(glt->width * glt->height))
			glt->flags -= TEXPREF_ALPHA;
	}

	// choose palette and padbyte
	if (!usepal)
	{
		if (glt->flags & TEXPREF_FULLBRIGHT)
		{
			if (glt->flags & TEXPREF_ALPHA)
				usepal = d_8to24table_fbright_fence;
			else
				usepal = d_8to24table_fbright;
		}
		else if (glt->flags & TEXPREF_NOBRIGHT && gl_fullbrights.value)
		{
			if (glt->flags & TEXPREF_ALPHA)
				usepal = d_8to24table_nobright_fence;
			else
				usepal = d_8to24table_nobright;
		}
		else if (glt->flags & TEXPREF_CONCHARS)
		{
			usepal = d_8to24table_conchars;
		}
		else
		{
			usepal = d_8to24table;
		}
	}

	// convert to 32bit
	TEMP_ALLOC (unsigned, converted, glt->width * glt->height);
	TexMgr_8to32 (data, converted, glt->width * glt->height, usepal);

	// fix edges
	if (glt->flags & TEXPREF_ALPHA)
		TexMgr_AlphaEdgeFix ((byte *)converted, glt->width, glt->height);

	// upload it
	TexMgr_LoadImage32 (glt, (unsigned *)converted);

	TEMP_FREE (converted);
}

/*
================
TexMgr_LoadLightmap -- handles lightmap data
================
*/
static void TexMgr_LoadLightmap (gltexture_t *glt, byte *data)
{
	TexMgr_LoadImage32 (glt, (unsigned *)data);
}

/*
================
TexMgr_LoadImage8Valve
================
*/
static void TexMgr_LoadImage8Valve (gltexture_t *glt, byte *data)
{
	byte		  *in;
	unsigned short colors;

	in = data + glt->source_width * glt->source_height / 64 * 85;

	memcpy (&colors, in, 2);
	colors = LittleShort (colors);

	TEMP_ALLOC (byte, usepal, colors * 4);
	TexMgr_LoadMiptexPalette (in + 2, usepal, colors, glt->flags);
	TexMgr_LoadImage8 (glt, data, (unsigned *)usepal);
	TEMP_FREE (usepal);
}

/*
================
TexMgr_LoadImage -- the one entry point for loading all textures
================
*/
gltexture_t *TexMgr_LoadImage (
	qmodel_t *owner, const char *name, int width, int height, enum srcformat format, byte *data, const char *source_file, src_offset_t source_offset,
	unsigned flags)
{
	unsigned short crc = 0;
	gltexture_t	  *glt;

	if (isDedicated)
		return NULL;

	// cache check
	if (flags & TEXPREF_OVERWRITE)
		switch (format)
		{
		case SRC_INDEXED:
		case SRC_INDEXED_PALETTE:
			crc = CRC_Block (data, width * height);
			break;
		case SRC_LIGHTMAP:
			crc = CRC_Block (data, width * height * LIGHTMAP_BYTES);
			break;
		case SRC_RGBA:
			crc = CRC_Block (data, width * height * 4);
			break;
		default: /* not reachable but avoids compiler warnings */
			crc = 0;
		}
	if ((flags & TEXPREF_OVERWRITE) && (glt = TexMgr_FindTexture (owner, name)))
	{
		if (glt->source_crc == crc)
			return glt;
	}
	else
	{
		glt = TexMgr_NewTexture ();
		glt->openpbr = 0;
	}

	// copy data
	glt->owner = owner;
	q_strlcpy (glt->name, name, sizeof (glt->name));
	glt->path_id = (glt->owner ? glt->owner->path_id : 0);
	glt->width = width;
	glt->height = height;
	glt->flags = flags;
	glt->shirt = -1;
	glt->pants = -1;
	q_strlcpy (glt->source_file, source_file, sizeof (glt->source_file));
	glt->source_offset = source_offset;
	glt->source_format = format;
	glt->source_width = width;
	glt->source_height = height;
	glt->source_crc = crc;
	glt->content_id = Atomic_IncrementUInt32 (&texmgr_content_serial);

	// upload it
	switch (glt->source_format)
	{
	case SRC_INDEXED:
		TexMgr_LoadImage8 (glt, data, NULL);
		break;
	case SRC_LIGHTMAP:
		TexMgr_LoadLightmap (glt, data);
		break;
	case SRC_RGBA:
	case SRC_SURF_INDICES:
	case SRC_RGBA_CUBEMAP:
		TexMgr_LoadImage32 (glt, (unsigned *)data);
		break;
	case SRC_INDEXED_PALETTE:
		TexMgr_LoadImage8Valve (glt, data);
		break;
	}

	if (!glt->openpbr)
		OpenPBR_AssignTexture (glt);
	return glt;
}

/*
================================================================================

	COLORMAPPING AND TEXTURE RELOADING

================================================================================
*/

/*
================
TexMgr_ReloadImage -- reloads a texture, and colormaps it if needed
================
*/
void TexMgr_ReloadImage (gltexture_t *glt, int shirt, int pants)
{
	byte  translation[256];
	byte *src, *dst, *data = NULL, *allocated = NULL, *translated = NULL;
	int	  size, i;

	// The pixels of an image file do not depend on anything that is reloaded for
	if (glt->shared)
		return;
	glt->content_id = Atomic_IncrementUInt32 (&texmgr_content_serial);
	//
	// get source data
	//

	if (glt->source_file[0] && glt->source_offset)
	{
		// lump inside file
		FILE *f;
		COM_FOpenFile (glt->source_file, &f, NULL);
		if (!f)
			goto invalid;
		Sys_fseek (f, glt->source_offset, SEEK_CUR);
		size = glt->source_width * glt->source_height;
		/* should be SRC_INDEXED, but no harm being paranoid:  */
		if (glt->source_format == SRC_RGBA)
		{
			size *= 4;
		}
		else if (glt->source_format == SRC_LIGHTMAP)
		{
			size *= LIGHTMAP_BYTES;
		}
		allocated = data = (byte *)Mem_Alloc (size);
		if (fread (data, 1, size, f) != size)
			goto invalid;
		fclose (f);
	}
	else if (glt->source_file[0] && !glt->source_offset)
	{
		allocated = data =
			Image_LoadImage (glt->source_file, (int *)&glt->source_width, (int *)&glt->source_height, &glt->source_format, glt->path_id); // simple file
	}
	else if (!glt->source_file[0] && glt->source_offset)
	{
		data = (byte *)glt->source_offset; // image in memory
	}
	if (!data)
	{
	invalid:
		Con_Printf ("TexMgr_ReloadImage: invalid source for %s\n", glt->name);
		return;
	}

	glt->width = glt->source_width;
	glt->height = glt->source_height;
	//
	// apply shirt and pants colors
	//
	// if shirt and pants are -1,-1, use existing shirt and pants colors
	// if existing shirt and pants colors are -1,-1, don't bother colormapping
	if (shirt > -1 && pants > -1)
	{
		if (glt->source_format == SRC_INDEXED)
		{
			glt->shirt = shirt;
			glt->pants = pants;
		}
		else
			Con_Printf ("TexMgr_ReloadImage: can't colormap a non SRC_INDEXED texture: %s\n", glt->name);
	}
	if (glt->shirt > -1 && glt->pants > -1)
	{
		// create new translation table
		for (i = 0; i < 256; i++)
			translation[i] = i;

		shirt = glt->shirt * 16;
		if (shirt < 128)
		{
			for (i = 0; i < 16; i++)
				translation[TOP_RANGE + i] = shirt + i;
		}
		else
		{
			for (i = 0; i < 16; i++)
				translation[TOP_RANGE + i] = shirt + 15 - i;
		}

		pants = glt->pants * 16;
		if (pants < 128)
		{
			for (i = 0; i < 16; i++)
				translation[BOTTOM_RANGE + i] = pants + i;
		}
		else
		{
			for (i = 0; i < 16; i++)
				translation[BOTTOM_RANGE + i] = pants + 15 - i;
		}

		// translate texture
		size = glt->width * glt->height;
		dst = translated = (byte *)Mem_Alloc (size);
		src = data;

		for (i = 0; i < size; i++)
			*dst++ = translation[*src++];

		data = translated;
	}
	//
	// upload it
	//
	switch (glt->source_format)
	{
	case SRC_INDEXED:
		TexMgr_LoadImage8 (glt, data, NULL);
		break;
	case SRC_LIGHTMAP:
		TexMgr_LoadLightmap (glt, data);
		break;
	case SRC_RGBA:
	case SRC_SURF_INDICES:
	case SRC_RGBA_CUBEMAP:
		TexMgr_LoadImage32 (glt, (unsigned *)data);
		break;
	case SRC_INDEXED_PALETTE:
		TexMgr_LoadImage8Valve (glt, data);
		break;
	}

	Mem_Free (translated);
	Mem_Free (allocated);
}

/*
================
TexMgr_ReloadNobrightImages -- reloads all texture that were loaded with the nobright palette.  called when gl_fullbrights changes
================
*/
void TexMgr_ReloadNobrightImages (void)
{
	gltexture_t *glt;

	SDL_LockMutex (texmgr_mutex);

	for (glt = active_gltextures; glt; glt = glt->next)
		if (glt->flags & TEXPREF_NOBRIGHT)
			TexMgr_ReloadImage (glt, -1, -1);

	SDL_UnlockMutex (texmgr_mutex);
}

/*
================================================================================

	TEXTURE BINDING / TEXTURE UNIT SWITCHING

================================================================================
*/

typedef struct
{
	VkImage				image;
	VkImageView			target_image_view;
	VkImageView			image_view;
	VkFramebuffer		frame_buffer;
	VkDescriptorSet		descriptor_set;
	VkDescriptorSet		storage_descriptor_set;
	glheapallocation_t *allocation;
	glheap_t		   *heap;
} texture_garbage_t;

static int				 current_garbage_index;
static int				 num_garbage_textures[2];
static texture_garbage_t texture_garbage[MAX_GLTEXTURES][2];

/*
================
TexMgr_CollectGarbage
================
*/
void TexMgr_CollectGarbage (void)
{
	SDL_LockMutex (texmgr_mutex);

	int				   num;
	int				   i;
	texture_garbage_t *garbage;

	current_garbage_index = (current_garbage_index + 1) % 2;
	num = num_garbage_textures[current_garbage_index];
	for (i = 0; i < num; ++i)
	{
		garbage = &texture_garbage[i][current_garbage_index];
		if (garbage->frame_buffer != VK_NULL_HANDLE)
			vkDestroyFramebuffer (vulkan_globals.device, garbage->frame_buffer, NULL);
		if (garbage->target_image_view)
			vkDestroyImageView (vulkan_globals.device, garbage->target_image_view, NULL);
		vkDestroyImageView (vulkan_globals.device, garbage->image_view, NULL);
		vkDestroyImage (vulkan_globals.device, garbage->image, NULL);
		R_FreeDescriptorSet (garbage->descriptor_set, &vulkan_globals.single_texture_set_layout);
		if (garbage->storage_descriptor_set)
			R_FreeDescriptorSet (garbage->descriptor_set, &vulkan_globals.single_texture_cs_write_set_layout);

		GL_HeapFree (garbage->heap, garbage->allocation, &num_vulkan_tex_allocations);
	}
	num_garbage_textures[current_garbage_index] = 0;

	SDL_UnlockMutex (texmgr_mutex);
}

/*
================
GL_DeleteTexture
================
*/
static void GL_DeleteTexture (gltexture_t *texture)
{
	SDL_LockMutex (texmgr_mutex);

	int				   garbage_index;
	texture_garbage_t *garbage;

	if (texture->shared)
	{
		TexMgr_Detach (texture);
		goto mutex_unlock;
	}

	if (texture->image_view == VK_NULL_HANDLE)
		goto mutex_unlock;

	if (in_update_screen)
	{
		garbage_index = num_garbage_textures[current_garbage_index]++;
		garbage = &texture_garbage[garbage_index][current_garbage_index];
		garbage->image = texture->image;
		garbage->target_image_view = texture->target_image_view;
		garbage->image_view = texture->image_view;
		garbage->frame_buffer = texture->frame_buffer;
		garbage->descriptor_set = texture->descriptor_set;
		garbage->storage_descriptor_set = texture->storage_descriptor_set;
		garbage->allocation = texture->allocation;
		garbage->heap = texmgr_heap;
	}
	else
	{
		GL_WaitForDeviceIdle ();

		if (texture->frame_buffer != VK_NULL_HANDLE)
			vkDestroyFramebuffer (vulkan_globals.device, texture->frame_buffer, NULL);
		if (texture->target_image_view)
			vkDestroyImageView (vulkan_globals.device, texture->target_image_view, NULL);
		vkDestroyImageView (vulkan_globals.device, texture->image_view, NULL);
		vkDestroyImage (vulkan_globals.device, texture->image, NULL);
		R_FreeDescriptorSet (texture->descriptor_set, &vulkan_globals.single_texture_set_layout);
		if (texture->storage_descriptor_set)
			R_FreeDescriptorSet (texture->storage_descriptor_set, &vulkan_globals.single_texture_cs_write_set_layout);

		GL_HeapFree (texmgr_heap, texture->allocation, &num_vulkan_tex_allocations);
	}

	texture->frame_buffer = VK_NULL_HANDLE;
	texture->target_image_view = VK_NULL_HANDLE;
	texture->image_view = VK_NULL_HANDLE;
	texture->image = VK_NULL_HANDLE;
	texture->allocation = NULL;

mutex_unlock:
	SDL_UnlockMutex (texmgr_mutex);
}

glheapstats_t TexMgr_GetHeapStats (void)
{
	SDL_LockMutex (texmgr_mutex);
	glheapstats_t stats = *GL_HeapGetStats (texmgr_heap);
	SDL_UnlockMutex (texmgr_mutex);
	return stats;
}

/*
================================================================================

	TEXTURE STREAMING

	The textures of image files (TexMgr_LoadImageFile). Each distinct file,
	by its contents, is one teximage_t with one image on the GPU, whatever
	number of gltexture_t are loaded of it under different names. One with
	mips keeps all of them only while there is memory for it: what the
	device says is free decides a limit for stream_heap, TexStream_Plan
	(texture_stream.c) decides which mips each image keeps within it, and
	TexMgr_StreamFrame makes it so, a few images a frame. An image's mips
	are given up by copying the smaller ones to a smaller image on the GPU,
	and brought back by a worker.

	One with mips is stored in blocks where the device has them
	(texture_codec.c): BC5 for a normal map, which is known by its name, BC7
	for any other. Its whole chain is encoded once, when its file is first
	loaded, and kept in a file in the user's cache folder that is named
	after the hash of the image file's bytes: the next load, and every worker
	that brings mips back, reads the mips it needs from there and decodes
	no image.

	Everything here is under texmgr_mutex but TexMgr_WantShared, which only
	touches an atomic, and what a worker does with its own job.

================================================================================
*/

// What makes two textures of the same file different images: their pixels or their sampler
#define TEXIMAGE_KEY_FLAGS		(TEXPREF_MIPMAP | TEXPREF_LINEAR | TEXPREF_NEAREST | TEXPREF_ALPHA | TEXPREF_PAD | TEXPREF_NOPICMIP | TEXPREF_PREMULTIPLY)
// Of those, what changes its texels and not only how they are sampled: what the file of its mips is named after
#define TEXCACHE_KEY_FLAGS		(TEXIMAGE_KEY_FLAGS & ~(TEXPREF_LINEAR | TEXPREF_NEAREST))
#define STREAM_JOBS_MOST		4 // files being read again at once
#define STREAM_DEMOTES_A_FRAME	8
#define STREAM_WANT_HOLD_FRAMES 60 // a size asked for holds this long after something smaller is asked for
#define STREAM_SEGMENT_BYTES	((VkDeviceSize)STREAM_HEAP_MEMORY_SIZE_MB * 1024 * 1024)

typedef struct
{
	VkImage				image;
	VkImageView			image_view;
	VkDescriptorSet		descriptor_set;
	glheapallocation_t *allocation; // NULL: none of the others either
} texobjects_t;

typedef struct stream_job_s stream_job_t;

typedef struct teximage_s
{
	struct teximage_s *next;
	uint64_t		   hash[2]; // of the file's bytes
	size_t			   file_size;
	unsigned		   key_flags;
	texcodec_t		   codec_wanted;		  // from its flags and name; with the above, what makes it this image
	texcodec_t		   codec;				  // RGBA8 when it is smaller than a block of the one wanted
	char			   file[TEXMGR_NAME_MAX]; // as Image_ReadImageFile takes it
	unsigned int	   min_path_id;
	unsigned int	   content_id;
	gltexture_t		  *users;
	int				   num_users;
	int				   pins;	// threads between finding it and becoming a user
	qboolean		   loading; // the thread that made it has not finished; others wait on stream_cond
	qboolean		   failed;	// the file could not be decoded: kept so that it is not tried for every texture of it
	unsigned		   alpha_flags;
	unsigned		   source_width, source_height; // of the file
	unsigned		   width, height;				// in full, after gl_picmip
	int				   num_mips;					// of the full chain, which ends before a mip is smaller than a block; 1 without TEXPREF_MIPMAP
	int				   floor_drop;					// the most mips it gives up; 0 for one that is not streamed
	int				   resident_drop;				// mips `objects` leaves out; num_mips when there are no objects
	texobjects_t	   objects;						// none when no memory could be had: its textures then show notexture
	atomic_uint32_t	   want_now;					// the largest size asked for since the last TexMgr_StreamFrame, 0 for none
	uint32_t		   want;						// the size it is taken to be drawn at
	int				   want_frame;					// when `want` was last asked for
	int				   seen_frame;
	int				   retry_frame; // no new attempt to bring mips in before this
	stream_job_t	  *job;
} teximage_t;

struct stream_job_s
{
	teximage_t	   *image; // NULL once the image is gone: what the job made is thrown away
	char			file[TEXMGR_NAME_MAX];
	unsigned int	min_path_id;
	unsigned		flags;
	uint64_t		hash[2];
	size_t			file_size;
	texcodec_t		codec_wanted, codec;
	int				width, height, num_mips;
	int				drop;
	texobjects_t	objects; // made before the file is read, so that no file is read for an image there is no memory for
	byte		   *chain;
	int				chain_first; // the largest mip `chain` has: `drop`, or 0 when all of them had to be made anew
	atomic_uint32_t done; // 1: chain is ready, 2: the file is gone or is another image now
};

static teximage_t	*stream_images;
static stream_job_t *stream_jobs[STREAM_JOBS_MOST];
static int			 stream_frame;
static VkDeviceSize	 stream_limit;			// device memory stream_heap may hold
static uint64_t		 stream_resident_bytes; // of the mips of all images, without what waits to be destroyed
static double		 stream_budget_time, stream_squeeze_until;
static qboolean		 stream_maps_dirty; // images changed outside TexMgr_StreamFrame: materials have to look at their maps again
static int			 stream_waiting;	// images drawn with fewer mips than they are wanted at, as of the last frame
static qboolean		 stream_budget_from_device;
static VkDeviceSize	 stream_device_budget, stream_device_usage;

static texstream_item_t *stream_items;
static teximage_t	   **stream_item_images;
static int				 stream_items_size;

static qboolean TexMgr_SharedIsResident (const gltexture_t *glt)
{
	return glt->shared->objects.allocation != NULL;
}

static uint64_t TexMgr_StreamBytes (const teximage_t *img, int drop)
{
	return TexCodec_ChainBytes (img->codec, img->width, img->height, img->num_mips, drop);
}

static VkFormat TexMgr_StreamFormat (texcodec_t codec)
{
	return codec == TEXCODEC_BC7 ? VK_FORMAT_BC7_UNORM_BLOCK : codec == TEXCODEC_BC5 ? VK_FORMAT_BC5_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
}

/*
================
TexMgr_StreamCodecFor -- how the texture of an image file is to be stored: in blocks when it has mips and the device
has the formats, a normal map (which is known by its name ending in _norm or _normal) as its two channels
================
*/
static texcodec_t TexMgr_StreamCodecFor (const char *file, unsigned flags)
{
	if (!(flags & TEXPREF_MIPMAP) || !vulkan_globals.texture_compression_bc || !r_texture_compress.value)
		return TEXCODEC_RGBA8;
	size_t		length = strlen (file);
	const char *dot = strrchr (file, '.');
	if (dot && !strchr (dot, '/') && !strchr (dot, '\\') && strlen (dot) <= 5)
		length = (size_t)(dot - file);
	if ((length >= 5 && !q_strncasecmp (file + length - 5, "_norm", 5)) || (length >= 7 && !q_strncasecmp (file + length - 7, "_normal", 7)))
		return TEXCODEC_BC5;
	return TEXCODEC_BC7;
}

/*
================
TexMgr_HashBytes -- 128 bits of a file's contents: two files with the same are taken to be the same image
================
*/
static void TexMgr_HashBytes (const byte *data, size_t size, uint64_t hash[2])
{
	uint64_t a = 0x9E3779B97F4A7C15ull ^ (uint64_t)size, b = 0xC2B2AE3D27D4EB4Full + (uint64_t)size;
	size_t	 i = 0;
	for (;;)
	{
		uint64_t k = 0;
		if (i + 8 <= size)
			memcpy (&k, data + i, 8);
		else if (i < size)
			memcpy (&k, data + i, size - i);
		else
			break;
		a = (a ^ k) * 0xFF51AFD7ED558CCDull;
		a = (a << 31) | (a >> 33);
		b = (b + k) * 0xC4CEB9FE1A85EC53ull;
		b ^= b >> 29;
		i += 8;
	}
	a ^= a >> 33;
	a *= 0xC4CEB9FE1A85EC53ull;
	a ^= a >> 33;
	b ^= b >> 32;
	b *= 0xFF51AFD7ED558CCDull;
	b ^= b >> 29;
	hash[0] = a;
	hash[1] = b;
}

/*
================
TexMgr_StreamRefreshBudget -- what the device says is free, as the limit of stream_heap
================
*/
static void TexMgr_StreamRefreshBudget (qboolean force)
{
	const double now = Sys_DoubleTime ();
	if (!force && stream_limit && now - stream_budget_time < 0.5)
		return;
	stream_budget_time = now;

	VkDeviceSize	   size;
	const VkDeviceSize held = GL_HeapGetDeviceBytes (stream_heap);
	const uint64_t	   forced = r_texture_budget_mb.value > 0 ? (uint64_t)r_texture_budget_mb.value << 20 : 0;
	stream_budget_from_device = GL_QueryMemoryBudget (stream_memory_type, &size, &stream_device_budget, &stream_device_usage);
	VkDeviceSize limit = TexStream_Budget (stream_budget_from_device, size, stream_device_budget, stream_device_usage, held, forced, STREAM_SEGMENT_BYTES);
	// The device refused what it had said there was room for: nothing more is asked of it for a while
	if (now < stream_squeeze_until && limit > q_max (held, STREAM_SEGMENT_BYTES))
		limit = q_max (held, STREAM_SEGMENT_BYTES);
	stream_limit = limit;
	GL_HeapSetLimit (stream_heap, limit);
}

/*
================
TexMgr_StreamCreate -- an image for the mips from `drop` down, with nothing in it yet. False when there is no memory.
================
*/
static qboolean TexMgr_StreamCreate (const teximage_t *img, int drop, qboolean within_limit, texobjects_t *out)
{
	memset (out, 0, sizeof (*out));
	uint32_t width = img->width, height = img->height;
	for (int i = 0; i < drop; ++i)
	{
		width /= 2;
		height /= 2;
	}
	const int levels = img->num_mips - drop;
	if (levels < 1 || !width || !height)
		return false;

	ZEROED_STRUCT (VkImageCreateInfo, image_create_info);
	image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_create_info.imageType = VK_IMAGE_TYPE_2D;
	image_create_info.format = TexMgr_StreamFormat (img->codec);
	image_create_info.extent.width = width;
	image_create_info.extent.height = height;
	image_create_info.extent.depth = 1;
	image_create_info.mipLevels = levels;
	image_create_info.arrayLayers = 1;
	image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	// A source too: its small mips are copied to a smaller image when the large ones are given up
	image_create_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (vkCreateImage (vulkan_globals.device, &image_create_info, NULL, &out->image) != VK_SUCCESS)
		return false;

	VkMemoryRequirements memory_requirements;
	vkGetImageMemoryRequirements (vulkan_globals.device, out->image, &memory_requirements);
	if (!within_limit)
		GL_HeapSetLimit (stream_heap, 0);
	out->allocation = GL_HeapTryAllocate (stream_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_tex_allocations);
	if (!within_limit)
		GL_HeapSetLimit (stream_heap, stream_limit);
	if (!out->allocation)
	{
		if (!within_limit || GL_HeapGetDeviceBytes (stream_heap) + q_max (STREAM_SEGMENT_BYTES, memory_requirements.size) <= stream_limit)
		{
			Con_DPrintf ("Texture streaming: the device refused memory within its budget; asking for no more for a while\n");
			stream_squeeze_until = Sys_DoubleTime () + 5.0;
			TexMgr_StreamRefreshBudget (true);
		}
		goto fail;
	}
	if (vkBindImageMemory (vulkan_globals.device, out->image, GL_HeapGetAllocationMemory (out->allocation), GL_HeapGetAllocationOffset (out->allocation)) !=
		VK_SUCCESS)
		goto fail;

	ZEROED_STRUCT (VkImageViewCreateInfo, image_view_create_info);
	image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	image_view_create_info.image = out->image;
	image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	image_view_create_info.format = TexMgr_StreamFormat (img->codec);
	image_view_create_info.components.r = VK_COMPONENT_SWIZZLE_R;
	image_view_create_info.components.g = VK_COMPONENT_SWIZZLE_G;
	image_view_create_info.components.b = VK_COMPONENT_SWIZZLE_B;
	image_view_create_info.components.a = VK_COMPONENT_SWIZZLE_A;
	image_view_create_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_view_create_info.subresourceRange.levelCount = levels;
	image_view_create_info.subresourceRange.layerCount = 1;
	if (vkCreateImageView (vulkan_globals.device, &image_view_create_info, NULL, &out->image_view) != VK_SUCCESS)
		goto fail;

	GL_SetObjectName ((uint64_t)out->image, VK_OBJECT_TYPE_IMAGE, va ("%s image", img->file));
	GL_SetObjectName ((uint64_t)out->image_view, VK_OBJECT_TYPE_IMAGE_VIEW, va ("%s image view", img->file));
	out->descriptor_set = R_AllocateDescriptorSet (&vulkan_globals.single_texture_set_layout);
	GL_SetObjectName ((uint64_t)out->descriptor_set, VK_OBJECT_TYPE_DESCRIPTOR_SET, va ("%s desc set", img->file));
	TexMgr_WriteDescriptor (out->descriptor_set, out->image_view, img->key_flags);
	return true;

fail:
	if (out->allocation)
		GL_HeapFree (stream_heap, out->allocation, &num_vulkan_tex_allocations);
	vkDestroyImage (vulkan_globals.device, out->image, NULL);
	memset (out, 0, sizeof (*out));
	return false;
}

/*
================
TexMgr_StreamDestroy -- at once when nothing may be drawing with them, else when the frames that may are done
================
*/
static void TexMgr_StreamDestroy (texobjects_t *objects, qboolean defer)
{
	if (!objects->allocation)
		return;
	if (defer)
	{
		texture_garbage_t *garbage = &texture_garbage[num_garbage_textures[current_garbage_index]++][current_garbage_index];
		memset (garbage, 0, sizeof (*garbage));
		garbage->image = objects->image;
		garbage->image_view = objects->image_view;
		garbage->descriptor_set = objects->descriptor_set;
		garbage->allocation = objects->allocation;
		garbage->heap = stream_heap;
	}
	else
	{
		GL_WaitForDeviceIdle ();
		vkDestroyImageView (vulkan_globals.device, objects->image_view, NULL);
		vkDestroyImage (vulkan_globals.device, objects->image, NULL);
		R_FreeDescriptorSet (objects->descriptor_set, &vulkan_globals.single_texture_set_layout);
		GL_HeapFree (stream_heap, objects->allocation, &num_vulkan_tex_allocations);
	}
	memset (objects, 0, sizeof (*objects));
}

/*
================
TexMgr_StreamUpload -- `chain` is the mips from `drop` down, one after the other
================
*/
static void TexMgr_StreamUpload (const teximage_t *img, const texobjects_t *objects, int drop, const byte *chain)
{
	const int levels = img->num_mips - drop;
	const int size = (int)TexMgr_StreamBytes (img, drop);
	ZEROED_STRUCT_ARRAY (VkBufferImageCopy, regions, MAX_MIPS);

	VkBuffer		staging_buffer;
	VkCommandBuffer command_buffer;
	int				staging_offset;
	// Where a mip starts in the buffer has to be a whole number of blocks
	const int		block = TexCodec_Block (img->codec), block_bytes = TexCodec_BlockBytes (img->codec);
	unsigned char  *staging_memory = R_StagingAllocate (size, block_bytes, &command_buffer, &staging_buffer, &staging_offset);

	uint32_t width = img->width, height = img->height;
	for (int i = 0; i < drop; ++i)
	{
		width /= 2;
		height /= 2;
	}
	int offset = 0;
	for (int level = 0; level < levels; ++level)
	{
		regions[level].bufferOffset = staging_offset + offset;
		regions[level].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		regions[level].imageSubresource.layerCount = 1;
		regions[level].imageSubresource.mipLevel = level;
		regions[level].imageExtent.width = width;
		regions[level].imageExtent.height = height;
		regions[level].imageExtent.depth = 1;
		offset += (int)TexStream_LevelBytes (width, height, block, block_bytes);
		width /= 2;
		height /= 2;
	}

	ZEROED_STRUCT (VkImageMemoryBarrier, barrier);
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = objects->image;
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.levelCount = levels;
	barrier.subresourceRange.layerCount = 1;
	barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.srcAccessMask = 0;
	barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
	vkCmdCopyBufferToImage (command_buffer, staging_buffer, objects->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, regions);
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);

	R_StagingBeginCopy ();
	memcpy (staging_memory, chain, size);
	R_StagingEndCopy ();
}

/*
================
TexMgr_StreamCopyDown -- fills `to`, which leaves out more mips, from the mips `from` has
================
*/
static void TexMgr_StreamCopyDown (const teximage_t *img, const texobjects_t *from, int from_drop, const texobjects_t *to, int to_drop)
{
	const int levels = img->num_mips - to_drop;
	ZEROED_STRUCT_ARRAY (VkImageCopy, regions, MAX_MIPS);
	uint32_t width = img->width, height = img->height;
	for (int i = 0; i < to_drop; ++i)
	{
		width /= 2;
		height /= 2;
	}
	for (int level = 0; level < levels; ++level)
	{
		regions[level].srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		regions[level].srcSubresource.layerCount = 1;
		regions[level].srcSubresource.mipLevel = level + to_drop - from_drop;
		regions[level].dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		regions[level].dstSubresource.layerCount = 1;
		regions[level].dstSubresource.mipLevel = level;
		regions[level].extent.width = width;
		regions[level].extent.height = height;
		regions[level].extent.depth = 1;
		width /= 2;
		height /= 2;
	}

	// Only the command buffer is wanted of the staging allocation
	VkCommandBuffer command_buffer;
	R_StagingAllocate (4, 4, &command_buffer, NULL, NULL);

	ZEROED_STRUCT_ARRAY (VkImageMemoryBarrier, barriers, 2);
	for (int i = 0; i < 2; ++i)
	{
		barriers[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barriers[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[i].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barriers[i].subresourceRange.layerCount = 1;
	}
	barriers[0].image = from->image;
	barriers[0].subresourceRange.levelCount = img->num_mips - from_drop;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[1].image = to->image;
	barriers[1].subresourceRange.levelCount = levels;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].srcAccessMask = 0;
	barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	vkCmdPipelineBarrier (
		command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, barriers);
	vkCmdCopyImage (
		command_buffer, from->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, regions);
	// The frame before this one may not have been submitted yet and still draws with `from`: it goes back to what that frame expects
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	vkCmdPipelineBarrier (command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 2, barriers);

	R_StagingBeginCopy ();
	R_StagingEndCopy ();
}

/*
================
TexMgr_StreamPublish -- every texture of the image gets the image's objects
================
*/
static void TexMgr_StreamPublish (teximage_t *img)
{
	const qboolean resident = img->objects.allocation != NULL;
	for (gltexture_t *glt = img->users; glt; glt = glt->shared_next)
	{
		glt->image = resident ? img->objects.image : notexture->image;
		glt->image_view = resident ? img->objects.image_view : notexture->image_view;
		glt->descriptor_set = resident ? img->objects.descriptor_set : notexture->descriptor_set;
	}
}

/*
================
TexMgr_StreamDemote -- gives up the mips above `drop`. With `old`, what it had is left to the caller to destroy.
================
*/
static qboolean TexMgr_StreamDemote (teximage_t *img, int drop, texobjects_t *old)
{
	texobjects_t smaller;
	// Not held to the limit: this is what brings the heap back under it
	if (!TexMgr_StreamCreate (img, drop, false, &smaller))
		return false;
	TexMgr_StreamCopyDown (img, &img->objects, img->resident_drop, &smaller, drop);
	texobjects_t previous = img->objects;
	stream_resident_bytes -= TexMgr_StreamBytes (img, img->resident_drop);
	stream_resident_bytes += TexMgr_StreamBytes (img, drop);
	img->objects = smaller;
	img->resident_drop = drop;
	TexMgr_StreamPublish (img);
	if (old)
		*old = previous;
	else
		TexMgr_StreamDestroy (&previous, true);
	return true;
}

/*
================
TexMgr_StreamDecode -- a file's pixels as TexMgr_LoadImage32 would upload them: RGBA, at the size gl_picmip leaves
================
*/
static void TexMgr_StreamSize (unsigned flags, int w, int h, int *width, int *height)
{
	int picmip = (flags & TEXPREF_NOPICMIP) ? 0 : q_max ((int)gl_picmip.value, 0);
	int mipwidth = q_max (w >> picmip, 1);
	int mipheight = q_max (h >> picmip, 1);
	int maxsize = (int)vulkan_globals.device_properties.limits.maxImageDimension2D;
	if (!(flags & TEXPREF_NOPICMIP) && gl_max_size.value)
		maxsize = q_min (q_max ((int)gl_max_size.value, 1), maxsize);
	if ((mipwidth > maxsize) || (mipheight > maxsize))
	{
		if (mipwidth >= mipheight)
		{
			mipheight = q_max ((mipheight * maxsize) / mipwidth, 1);
			mipwidth = maxsize;
		}
		else
		{
			mipwidth = q_max ((mipwidth * maxsize) / mipheight, 1);
			mipheight = maxsize;
		}
	}
	*width = mipwidth;
	*height = mipheight;
}

static atomic_uint32_t stream_decodes, stream_cache_reads, stream_cache_writes;
static double		   stream_seconds_decoding, stream_seconds_making, stream_seconds_reading; // by the threads that load, under texmgr_mutex

static byte *TexMgr_StreamDecode (const byte *file, size_t file_size, unsigned flags, int *source_width, int *source_height, int *width, int *height, unsigned *alpha)
{
	int	  w = 0, h = 0;
	byte *data = Image_DecodeImageFile (file, file_size, &w, &h);
	if (!data || w < 1 || h < 1)
	{
		Mem_Free (data);
		return NULL;
	}
	Atomic_IncrementUInt32 (&stream_decodes);
	*source_width = w;
	*source_height = h;
	if (flags & TEXPREF_PREMULTIPLY)
		TexMgr_PreMultiply32 (data, w, h);

	int mipwidth, mipheight;
	TexMgr_StreamSize (flags, w, h, &mipwidth, &mipheight);
	*alpha = TexMgr_DetectAlpha (data, w * h);
	if (w != mipwidth || h != mipheight)
	{
		TexMgr_Downsample ((unsigned *)data, w, h, mipwidth, mipheight);
		if ((flags | *alpha) & TEXPREF_ALPHA)
			TexMgr_AlphaEdgeFix (data, mipwidth, mipheight);
	}
	*width = mipwidth;
	*height = mipheight;
	return data;
}

#define STREAM_ENCODE_ROWS	  16 // rows of blocks a thread takes at a time
#define STREAM_ENCODE_HELPERS 5	 // workers asked to help with one mip

typedef struct
{
	texcodec_t		codec;
	const byte	   *rgba;
	int				width, height, rows, parts;
	byte		   *out;
	atomic_uint32_t next, done; // the part to take next, and the parts that are finished
	atomic_uint32_t users;		// the threads that may still look at this
} stream_encode_t;

static void TexMgr_StreamEncodeParts (stream_encode_t *encode)
{
	for (;;)
	{
		const int part = (int)Atomic_IncrementUInt32 (&encode->next);
		if (part >= encode->parts)
			break;
		const int first = part * STREAM_ENCODE_ROWS;
		TexCodec_EncodeRows (encode->codec, encode->rgba, encode->width, encode->height, first, q_min (STREAM_ENCODE_ROWS, encode->rows - first), encode->out);
		Atomic_IncrementUInt32 (&encode->done);
	}
	if (Atomic_DecrementUInt32 (&encode->users) == 1)
		Mem_Free (encode);
}

static void TexMgr_StreamEncodeTask (stream_encode_t **payload)
{
	TexMgr_StreamEncodeParts (*payload);
}

/*
================
TexMgr_StreamEncode -- one mip from its RGBA texels. The rows of a large one are shared with workers that have nothing
else to do; the thread that asks takes rows itself and waits for no worker to start, as it may be a worker, and all of
the others may be waiting the same way.
================
*/
static void TexMgr_StreamEncode (texcodec_t codec, const byte *rgba, int width, int height, byte *out)
{
	const int rows = TexCodec_Rows (codec, height);
	const int parts = (rows + STREAM_ENCODE_ROWS - 1) / STREAM_ENCODE_ROWS;
	const int helpers = q_min (q_min (parts, Tasks_NumWorkers ()) - 1, STREAM_ENCODE_HELPERS);
	if (codec == TEXCODEC_RGBA8 || helpers < 1)
	{
		TexCodec_EncodeRows (codec, rgba, width, height, 0, rows, out);
		return;
	}
	stream_encode_t *encode = (stream_encode_t *)Mem_Alloc (sizeof (stream_encode_t));
	encode->codec = codec;
	encode->rgba = rgba;
	encode->width = width;
	encode->height = height;
	encode->rows = rows;
	encode->parts = parts;
	encode->out = out;
	// The helpers, this thread taking parts, and this thread waiting for the parts others took
	Atomic_StoreUInt32 (&encode->users, (uint32_t)helpers + 2);
	// What a helper finds left when it starts it takes; one that starts when nothing is left only lets go of `encode`
	for (int i = 0; i < helpers; ++i)
		Task_AllocateAssignFuncAndSubmit ((task_func_t)TexMgr_StreamEncodeTask, &encode, sizeof (encode));
	TexMgr_StreamEncodeParts (encode);
	while ((int)Atomic_LoadUInt32 (&encode->done) < parts)
		SDL_Delay (0);
	if (Atomic_DecrementUInt32 (&encode->users) == 1)
		Mem_Free (encode);
}

/*
================
TexMgr_StreamBuildChain -- the mips from `first` to the last of `num_mips`, one after the other as `codec` stores them,
each made from the one above as TexMgr_LoadImage32 makes them. Takes `data`, the RGBA of the largest.
================
*/
static byte *TexMgr_StreamBuildChain (byte *data, int width, int height, int first, int num_mips, texcodec_t codec)
{
	if (num_mips == 1 && codec == TEXCODEC_RGBA8)
		return data;
	const size_t size = (size_t)TexCodec_ChainBytes (codec, width, height, num_mips, first);
	const int	 block = TexCodec_Block (codec), block_bytes = TexCodec_BlockBytes (codec);
	byte		*chain = (byte *)Mem_AllocNonZero (size);
	byte		*level = data;
	size_t		 offset = 0;
	for (int i = 0; i < num_mips; ++i)
	{
		if (i >= first)
		{
			TexMgr_StreamEncode (codec, level, width, height, chain + offset);
			offset += (size_t)TexStream_LevelBytes (width, height, block, block_bytes);
		}
		if (i + 1 == num_mips)
			break;
		byte *next = (byte *)Mem_AllocNonZero ((size_t)(width / 2) * (height / 2) * 4);
		stbir_resize_uint8_linear (level, width, height, 0, next, width / 2, height / 2, 0, STBIR_4CHANNEL);
		Mem_Free (level);
		level = next;
		width /= 2;
		height /= 2;
	}
	assert (offset == size);
	Mem_Free (level);
	return chain;
}

/*
================================================================================

	The files of mips. One file an image, in a folder of the user's that is
	no game's: an image file with the same bytes is the same image in any.
	A file is written under another name and renamed when it is whole, so
	that two processes may write the same one. Reading one makes it the
	most recently used, which is the time it was last written to.

================================================================================
*/

#define STREAM_CACHE_TOUCH_SECONDS (12 * 60 * 60) // a file read again sooner is not marked as used again

static char			   stream_cache_dir[MAX_OSPATH]; // "" when there is none
static atomic_uint32_t stream_cache_started, stream_cache_serial;
static uint64_t		   stream_cache_token;

typedef struct
{
	char	 name[96];
	uint64_t size;
	int64_t	 used;
} stream_cache_file_t;

typedef struct
{
	stream_cache_file_t *files;
	int					 count, size;
	int64_t				 now;
	qboolean			 everything; // texcache_clear
} stream_cache_list_t;

#ifdef USE_SDL3
static SDL_EnumerationResult SDLCALL TexMgr_CacheListFile (void *userdata, const char *dirname, const char *fname)
{
	stream_cache_list_t *list = (stream_cache_list_t *)userdata;
	const size_t		 length = strlen (fname);
	const qboolean		 entry = length > 5 && !strcmp (fname + length - 5, ".qtex");
	const qboolean		 partial = length > 4 && !strcmp (fname + length - 4, ".tmp");
	char				 path[MAX_OSPATH];
	SDL_PathInfo		 info;
	if ((!entry && !partial) || length >= sizeof (list->files[0].name))
		return SDL_ENUM_CONTINUE;
	q_snprintf (path, sizeof (path), "%s%s", dirname, fname);
	if (!SDL_GetPathInfo (path, &info) || info.type != SDL_PATHTYPE_FILE)
		return SDL_ENUM_CONTINUE;
	if (partial)
	{
		// What a process that did not live to rename it left behind
		if (list->everything || list->now - info.modify_time > SDL_SECONDS_TO_NS (3600))
			SDL_RemovePath (path);
		return SDL_ENUM_CONTINUE;
	}
	if (list->count == list->size)
	{
		list->size = list->size * 2 + 256;
		list->files = (stream_cache_file_t *)Mem_Realloc (list->files, list->size * sizeof (stream_cache_file_t));
	}
	stream_cache_file_t *file = &list->files[list->count++];
	q_strlcpy (file->name, fname, sizeof (file->name));
	file->size = info.size;
	file->used = info.modify_time;
	return SDL_ENUM_CONTINUE;
}

static int TexMgr_CacheOldestFirst (const void *a, const void *b)
{
	const stream_cache_file_t *file_a = (const stream_cache_file_t *)a, *file_b = (const stream_cache_file_t *)b;
	if (file_a->used != file_b->used)
		return file_a->used < file_b->used ? -1 : 1;
	return strcmp (file_a->name, file_b->name);
}
#endif

/*
================
TexMgr_CacheTrim -- removes the files of least recent use until what is left is within `limit` bytes. What the folder
held before goes to `files` and `bytes`; the number removed is returned.
================
*/
static int TexMgr_CacheTrim (uint64_t limit, qboolean everything, int *files, uint64_t *bytes)
{
	int removed = 0;
	*files = 0;
	*bytes = 0;
#ifdef USE_SDL3
	if (!stream_cache_dir[0])
		return 0;
	stream_cache_list_t list = {NULL, 0, 0, 0, everything};
	SDL_Time			now = 0;
	SDL_GetCurrentTime (&now);
	list.now = now;
	SDL_EnumerateDirectory (stream_cache_dir, TexMgr_CacheListFile, &list);
	uint64_t total = 0;
	for (int i = 0; i < list.count; ++i)
		total += list.files[i].size;
	*files = list.count;
	*bytes = total;
	if (total > limit)
		qsort (list.files, list.count, sizeof (stream_cache_file_t), TexMgr_CacheOldestFirst);
	for (int i = 0; i < list.count && total > limit; ++i)
	{
		char path[MAX_OSPATH];
		q_snprintf (path, sizeof (path), "%s/%s", stream_cache_dir, list.files[i].name);
		if (SDL_RemovePath (path))
		{
			total -= list.files[i].size;
			++removed;
		}
	}
	Mem_Free (list.files);
#endif
	return removed;
}

/*
================
TexMgr_CacheStart -- once, by the first thread to load an image file: where the files are, and the ones of least
recent use removed when there are more than r_texture_cache_mb of them. Not before, when the settings are not read yet.
================
*/
static void TexMgr_CacheStart (void)
{
	uint32_t none = 0;
	if (!Atomic_CompareExchangeUInt32 (&stream_cache_started, &none, 1))
	{
		// Another thread is at it: no file is looked for before it is known where
		while (Atomic_LoadUInt32 (&stream_cache_started) != 2)
			SDL_Delay (1);
		return;
	}
	stream_cache_token = SDL_GetPerformanceCounter ();
#ifdef USE_SDL3
#ifndef _WIN32
	const char *cache_home = getenv ("XDG_CACHE_HOME"), *home = getenv ("HOME");
	if (cache_home && cache_home[0] == '/')
		q_snprintf (stream_cache_dir, sizeof (stream_cache_dir), "%s/quiver/texcache", cache_home);
	else if (home && home[0] == '/')
		q_snprintf (stream_cache_dir, sizeof (stream_cache_dir), "%s/.cache/quiver/texcache", home);
#endif
	if (!stream_cache_dir[0])
	{
		// No such folder on this system: with the user's other files
		char *pref = SDL_GetPrefPath ("", "quiver");
		if (pref)
		{
			q_snprintf (stream_cache_dir, sizeof (stream_cache_dir), "%stexcache", pref);
			SDL_free (pref);
		}
	}
	// Not Sys_mkdir, which does not return when it cannot: a game runs without these files
	if (stream_cache_dir[0] && !SDL_CreateDirectory (stream_cache_dir))
	{
		Con_Warning ("Texture cache: no folder %s; the mips of textures are made anew every time\n", stream_cache_dir);
		stream_cache_dir[0] = 0;
	}
#endif
	if (stream_cache_dir[0] && r_texture_cache_mb.value > 0)
	{
		int			   files;
		uint64_t	   bytes;
		const uint64_t limit = (uint64_t)r_texture_cache_mb.value << 20;
		const int	   removed = TexMgr_CacheTrim (limit, false, &files, &bytes);
		if (removed)
			Con_Printf (
				"Texture cache: %d of %d files of least recent use removed from %s, which held %.0f MB of the %.0f MB of r_texture_cache_mb\n", removed, files,
				stream_cache_dir, bytes / 1048576.0, limit / 1048576.0);
	}
	Atomic_StoreUInt32 (&stream_cache_started, 2);
}

static qboolean TexMgr_CacheUsable (void)
{
	return stream_cache_dir[0] && r_texture_cache.value;
}

/*
================
TexMgr_CacheOpen -- the file of an image's mips, with what it says of them in `header`. NULL when there is none that
is whole. With `touch`, it becomes the most recently used.
================
*/
static FILE *TexMgr_CacheOpen (const texcache_key_t *key, texcache_header_t *header, qboolean touch)
{
	if (!TexMgr_CacheUsable ())
		return NULL;
	char name[96], path[MAX_OSPATH];
	TexCache_Name (key, name, sizeof (name));
	q_snprintf (path, sizeof (path), "%s/%s", stream_cache_dir, name);
	FILE *file = Sys_fopen (path, "rb");
	if (!file)
		return NULL;
	if (!TexCache_ReadHeader (file, key, header))
	{
		fclose (file);
		return NULL;
	}
#ifdef USE_SDL3
	SDL_PathInfo info;
	SDL_Time	 now = 0;
	if (touch && SDL_GetCurrentTime (&now) && SDL_GetPathInfo (path, &info) && now - info.modify_time > SDL_SECONDS_TO_NS (STREAM_CACHE_TOUCH_SECONDS))
	{
		// Writing what is there already is what every system counts as a change
		FILE *same = Sys_fopen (path, "r+b");
		if (same)
		{
			fwrite (header->magic, sizeof (header->magic), 1, same);
			fclose (same);
		}
	}
#endif
	return file;
}

/*
================
TexMgr_CacheReadTail -- the mips from `drop` down out of an open file, which is closed. NULL when they could not be read.
================
*/
static byte *TexMgr_CacheReadTail (FILE *file, const texcache_header_t *header, int drop)
{
	const uint64_t bytes = TexCodec_ChainBytes ((texcodec_t)header->codec, header->width, header->height, (int)header->num_mips, drop);
	byte		  *chain = (byte *)Mem_AllocNonZero ((size_t)bytes);
	if (!TexCache_ReadTail (file, header, bytes, chain))
	{
		Mem_Free (chain);
		chain = NULL;
	}
	else
		Atomic_IncrementUInt32 (&stream_cache_reads);
	fclose (file);
	return chain;
}

/*
================
TexMgr_CacheWrite -- `chain` is every mip
================
*/
static void TexMgr_CacheWrite (const texcache_header_t *header, const byte *chain)
{
	if (!TexMgr_CacheUsable ())
		return;
	char name[96], path[MAX_OSPATH], partial[MAX_OSPATH];
	TexCache_Name (&header->key, name, sizeof (name));
	q_snprintf (path, sizeof (path), "%s/%s", stream_cache_dir, name);
	q_snprintf (
		partial, sizeof (partial), "%s.%llx-%u.tmp", path, (unsigned long long)stream_cache_token, (unsigned)Atomic_IncrementUInt32 (&stream_cache_serial));
	FILE *file = Sys_fopen (partial, "wb");
	if (!file)
		return;
	const qboolean written = TexCache_Write (file, header, chain);
	if (fclose (file) == 0 && written)
	{
		// Another process may have put the same file there since, and not every system renames over one: either will do
		if (Sys_rename (partial, path) == 0 || (Sys_remove (path) == 0 && Sys_rename (partial, path) == 0))
		{
			Atomic_IncrementUInt32 (&stream_cache_writes);
			return;
		}
	}
	Sys_remove (partial);
}

/*
================
TexMgr_StreamLoad -- the first load of an image, by the thread that found no image of the file's contents
================
*/
static void TexMgr_StreamLoad (teximage_t *img, const byte *file, size_t file_size)
{
	const qboolean		 mipmapped = (img->key_flags & TEXPREF_MIPMAP) != 0;
	const texcache_key_t key = {{img->hash[0], img->hash[1]}, file_size, img->key_flags & TEXCACHE_KEY_FLAGS, img->codec_wanted};
	texcache_header_t	 header;
	int					 source_width = 0, source_height = 0, width = 0, height = 0;
	unsigned			 alpha = 0;
	byte				*data = NULL;

	const double started = Sys_DoubleTime ();
	double		 decoding = 0, reading = 0, making = 0;

	// One without mips is not brought back by any worker, and is stored as its file was decoded: it has no file of mips
	FILE *cached = mipmapped ? TexMgr_CacheOpen (&key, &header, true) : NULL;
	if (cached)
	{
		// Mips made when gl_picmip or gl_max_size were not what they are now are of another size
		TexMgr_StreamSize (img->key_flags, (int)header.source_width, (int)header.source_height, &width, &height);
		if ((uint32_t)width != header.width || (uint32_t)height != header.height)
		{
			fclose (cached);
			cached = NULL;
		}
	}
	if (cached)
	{
		img->source_width = header.source_width;
		img->source_height = header.source_height;
		img->alpha_flags = header.alpha_flags;
		img->codec = (texcodec_t)header.codec;
		img->num_mips = (int)header.num_mips;
	}
	else
	{
		data = TexMgr_StreamDecode (file, file_size, img->key_flags, &source_width, &source_height, &width, &height, &alpha);
		decoding = Sys_DoubleTime () - started;
		if (!data)
		{
			SDL_LockMutex (texmgr_mutex);
			img->failed = true;
			img->loading = false;
			SDL_BroadcastCondition (stream_cond);
			SDL_UnlockMutex (texmgr_mutex);
			return;
		}
		img->source_width = source_width;
		img->source_height = source_height;
		img->alpha_flags = alpha;
		// No mip is smaller than a block, so one that is smaller than a block to begin with is not stored in blocks
		img->codec = q_min (width, height) < TexCodec_Block (img->codec_wanted) ? TEXCODEC_RGBA8 : img->codec_wanted;
		img->num_mips = mipmapped ? TexStream_NumMips (width, height, TexCodec_Block (img->codec)) : 1;
	}
	img->width = width;
	img->height = height;
	img->floor_drop = mipmapped ? TexStream_FloorDrop (width, height, TexCodec_Block (img->codec)) : 0;
	if (img->num_mips > MAX_MIPS)
		Sys_Error ("Texture has over %d mips", MAX_MIPS);

	// While half of what there is room for is not taken, in full at once, as textures always were. Past that only
	// the small mips: what is drawn then decides which images get the rest.
	SDL_LockMutex (texmgr_mutex);
	TexMgr_StreamRefreshBudget (false);
	int drop = 0;
	if (img->floor_drop && stream_resident_bytes + TexMgr_StreamBytes (img, 0) > stream_limit / 16 * 7)
		drop = img->floor_drop;
	uint64_t reserved = TexMgr_StreamBytes (img, drop);
	stream_resident_bytes += reserved;
	SDL_UnlockMutex (texmgr_mutex);

	// The mips from `first` down: out of their file, or made, and then all of them, which go to their file
	byte *chain = NULL;
	int	  first = drop;
	if (cached)
	{
		chain = TexMgr_CacheReadTail (cached, &header, drop);
		reading = Sys_DoubleTime () - started;
	}
	if (!chain && !data)
	{
		// The file of mips could not be read after all
		data = TexMgr_StreamDecode (file, file_size, img->key_flags, &source_width, &source_height, &width, &height, &alpha);
		if (data && ((unsigned)width != img->width || (unsigned)height != img->height))
		{
			Mem_Free (data);
			data = NULL;
		}
	}
	if (!chain && data)
	{
		const qboolean keep = mipmapped && TexMgr_CacheUsable ();
		first = keep ? 0 : drop;
		chain = TexMgr_StreamBuildChain (data, width, height, first, img->num_mips, img->codec);
		if (keep)
		{
			TexCache_FillHeader (&header, &key, img->codec, img->source_width, img->source_height, img->width, img->height, img->num_mips, img->alpha_flags);
			TexMgr_CacheWrite (&header, chain);
		}
		making = Sys_DoubleTime () - started - decoding - reading;
	}

	SDL_LockMutex (texmgr_mutex);
	stream_seconds_decoding += decoding;
	stream_seconds_reading += reading;
	stream_seconds_making += making;
	int made = drop;
	if (!chain)
		made = img->num_mips;
	else if (!TexMgr_StreamCreate (img, made, true, &img->objects))
	{
		// No memory for what was meant: its small mips, and if not even those, notexture until there is
		made = img->floor_drop;
		if (made == drop || !TexMgr_StreamCreate (img, made, true, &img->objects))
			made = img->num_mips;
	}
	stream_resident_bytes -= reserved;
	stream_resident_bytes += TexMgr_StreamBytes (img, made);
	img->resident_drop = made;
	if (made < img->num_mips)
		// The mips from `made` down are the end of the chain there is
		TexMgr_StreamUpload (img, &img->objects, made, chain + (TexMgr_StreamBytes (img, first) - TexMgr_StreamBytes (img, made)));
	else if (chain)
		Con_DPrintf ("Texture streaming: no memory for %s; it shows as notexture until there is\n", img->file);
	else
		img->failed = true;
	img->seen_frame = stream_frame - 100000;
	img->content_id = Atomic_IncrementUInt32 (&texmgr_content_serial);
	img->loading = false;
	SDL_BroadcastCondition (stream_cond);
	SDL_UnlockMutex (texmgr_mutex);
	Mem_Free (chain);
}

/*
================
TexMgr_StreamFreeImage -- an image no texture is of any more
================
*/
static void TexMgr_StreamFreeImage (teximage_t *img)
{
	for (teximage_t **link = &stream_images; *link; link = &(*link)->next)
		if (*link == img)
		{
			*link = img->next;
			break;
		}
	if (img->job)
		img->job->image = NULL;
	stream_resident_bytes -= TexMgr_StreamBytes (img, img->resident_drop);
	TexMgr_StreamDestroy (&img->objects, in_update_screen);
	Mem_Free (img);
}

/*
================
TexMgr_Detach -- a texture stops being one of its image's
================
*/
static void TexMgr_Detach (gltexture_t *glt)
{
	teximage_t *img = glt->shared;
	for (gltexture_t **link = &img->users; *link; link = &(*link)->shared_next)
		if (*link == glt)
		{
			*link = glt->shared_next;
			break;
		}
	glt->shared = NULL;
	glt->shared_next = NULL;
	glt->image = VK_NULL_HANDLE;
	glt->image_view = VK_NULL_HANDLE;
	glt->descriptor_set = VK_NULL_HANDLE;
	glt->allocation = NULL;
	if (--img->num_users > 0 || img->pins > 0)
		return;
	TexMgr_StreamFreeImage (img);
}

/*
================
TexMgr_LoadImageFile
================
*/
gltexture_t *TexMgr_LoadImageFile (qmodel_t *owner, const char *name, const char *file, unsigned int min_path_id, unsigned flags)
{
	if (isDedicated || !stream_heap || !stream_cond || !r_texture_streaming.value)
		return NULL;
	size_t file_size = 0;
	byte  *bytes = Image_ReadImageFile (file, min_path_id, &file_size);
	if (!bytes)
		return NULL;
	uint64_t hash[2];
	TexMgr_HashBytes (bytes, file_size, hash);
	const unsigned	 key_flags = flags & TEXIMAGE_KEY_FLAGS;
	const texcodec_t codec_wanted = TexMgr_StreamCodecFor (file, flags);
	TexMgr_CacheStart ();

	SDL_LockMutex (texmgr_mutex);
	teximage_t *img;
	for (img = stream_images; img; img = img->next)
		if (img->hash[0] == hash[0] && img->hash[1] == hash[1] && img->file_size == file_size && img->key_flags == key_flags &&
			img->codec_wanted == codec_wanted)
			break;
	const qboolean first = !img;
	if (first)
	{
		img = (teximage_t *)Mem_Alloc (sizeof (teximage_t));
		img->hash[0] = hash[0];
		img->hash[1] = hash[1];
		img->file_size = file_size;
		img->key_flags = key_flags;
		img->codec_wanted = img->codec = codec_wanted;
		q_strlcpy (img->file, file, sizeof (img->file));
		img->min_path_id = min_path_id;
		img->loading = true;
		img->next = stream_images;
		stream_images = img;
	}
	++img->pins;
	// Another thread is loading the same contents under another name. (Never with this mutex locked twice: the one
	// caller that loads under it, TexMgr_AssignOpenPBR, is not run while models load.)
	while (!first && img->loading)
		SDL_WaitCondition (stream_cond, texmgr_mutex);
	SDL_UnlockMutex (texmgr_mutex);

	if (first)
		TexMgr_StreamLoad (img, bytes, file_size);
	Mem_Free (bytes);

	SDL_LockMutex (texmgr_mutex);
	--img->pins;
	if (img->failed)
	{
		SDL_UnlockMutex (texmgr_mutex);
		return NULL;
	}
	gltexture_t *glt = NULL;
	if ((flags & TEXPREF_OVERWRITE) && (glt = TexMgr_FindTexture (owner, name)))
	{
		if (glt->shared == img)
		{
			SDL_UnlockMutex (texmgr_mutex);
			return glt;
		}
		++img->pins; // it may be the texture's own image, were it its last
		GL_DeleteTexture (glt);
		--img->pins;
	}
	else
	{
		glt = TexMgr_NewTexture ();
		glt->openpbr = 0;
	}
	glt->owner = owner;
	q_strlcpy (glt->name, name, sizeof (glt->name));
	glt->path_id = (glt->owner ? glt->owner->path_id : 0);
	glt->width = img->width;
	glt->height = img->height;
	glt->flags = flags | img->alpha_flags;
	glt->shirt = -1;
	glt->pants = -1;
	q_strlcpy (glt->source_file, file, sizeof (glt->source_file));
	glt->source_offset = 0;
	glt->source_format = SRC_RGBA;
	glt->source_width = img->source_width;
	glt->source_height = img->source_height;
	glt->source_crc = 0;
	glt->content_id = img->content_id;
	glt->target_image_view = VK_NULL_HANDLE;
	glt->frame_buffer = VK_NULL_HANDLE;
	glt->storage_descriptor_set = VK_NULL_HANDLE;
	glt->allocation = NULL;
	glt->shared = img;
	glt->shared_next = img->users;
	img->users = glt;
	++img->num_users;
	TexMgr_StreamPublish (img);
	SDL_UnlockMutex (texmgr_mutex);

	if (!glt->openpbr)
		OpenPBR_AssignTexture (glt);
	return glt;
}

/*
================
TexMgr_WantShared
================
*/
static void TexMgr_WantImage (teximage_t *img, float texels)
{
	const uint32_t want = texels >= TEXMGR_WANT_FULL ? 65535 : texels >= 1.0f ? (uint32_t)(texels + 0.999f) : 1;
	uint32_t	   seen = Atomic_LoadUInt32 (&img->want_now);
	while (seen < want && !Atomic_CompareExchangeUInt32 (&img->want_now, &seen, want))
	{
	}
}

void TexMgr_WantShared (gltexture_t *glt, float texels)
{
	if (glt->shared)
		TexMgr_WantImage (glt->shared, texels);
	if (glt->openpbr)
	{
		gltexture_t *maps[2];
		OpenPBR_TextureMaps (glt, maps);
		for (int i = 0; i < 2; ++i)
			if (maps[i] && maps[i]->shared)
				TexMgr_WantImage (maps[i]->shared, texels);
	}
}

/*
================
TexMgr_PixelsPerUnit
================
*/
float TexMgr_PixelsPerUnit (const float *mvp, const float *center, float radius, float viewport_height)
{
	// Rows 1 and 3 of the matrix: what a step in the model's space adds to clip y and to clip w
	const float y_step = sqrtf (mvp[1] * mvp[1] + mvp[5] * mvp[5] + mvp[9] * mvp[9]);
	const float w_step = sqrtf (mvp[3] * mvp[3] + mvp[7] * mvp[7] + mvp[11] * mvp[11]);
	// w where the sphere is nearest; without perspective w does not change and is mvp[15]
	const float w = mvp[3] * center[0] + mvp[7] * center[1] + mvp[11] * center[2] + mvp[15] - radius * w_step;
	if (!(w > 1e-6f))
		return 1e9f; // the eye is inside the sphere, or it is all behind it: as near as can be
	return y_step * viewport_height * 0.5f / w;
}

/*
================
TexMgr_StreamJobTask -- on a worker: the mips that are to be brought in, out of the file of the image's mips. Only
when there is none are they made again from the image file.
================
*/
static void TexMgr_StreamJobTask (stream_job_t **payload)
{
	stream_job_t		*job = *payload;
	const qboolean		 mipmapped = (job->flags & TEXPREF_MIPMAP) != 0;
	const texcache_key_t key = {{job->hash[0], job->hash[1]}, job->file_size, job->flags & TEXCACHE_KEY_FLAGS, job->codec_wanted};
	texcache_header_t	 header;
	FILE				*cached = mipmapped ? TexMgr_CacheOpen (&key, &header, false) : NULL;
	if (cached && (header.width != (uint32_t)job->width || header.height != (uint32_t)job->height || header.codec != (uint32_t)job->codec ||
				   header.num_mips != (uint32_t)job->num_mips))
	{
		fclose (cached);
		cached = NULL;
	}
	job->chain_first = job->drop;
	if (cached)
		job->chain = TexMgr_CacheReadTail (cached, &header, job->drop);
	if (job->chain)
	{
		Atomic_StoreUInt32 (&job->done, 1);
		return;
	}

	// No file of its mips, or none any more: the image file again, if it is still the one that was loaded
	size_t	 file_size = 0;
	byte	*bytes = Image_ReadImageFile (job->file, job->min_path_id, &file_size);
	byte	*data = NULL;
	uint64_t hash[2] = {0, 0};
	int		 source_width = 0, source_height = 0, width = 0, height = 0;
	unsigned alpha = 0;
	if (bytes && file_size == job->file_size)
		TexMgr_HashBytes (bytes, file_size, hash);
	if (bytes && file_size == job->file_size && hash[0] == job->hash[0] && hash[1] == job->hash[1])
	{
		data = TexMgr_StreamDecode (bytes, file_size, job->flags, &source_width, &source_height, &width, &height, &alpha);
		if (data && (width != job->width || height != job->height))
		{
			Mem_Free (data);
			data = NULL;
		}
	}
	Mem_Free (bytes);
	if (data)
	{
		const qboolean keep = mipmapped && TexMgr_CacheUsable ();
		job->chain_first = keep ? 0 : job->drop;
		job->chain = TexMgr_StreamBuildChain (data, job->width, job->height, job->chain_first, job->num_mips, job->codec);
		if (keep)
		{
			TexCache_FillHeader (&header, &key, job->codec, source_width, source_height, job->width, job->height, job->num_mips, alpha);
			TexMgr_CacheWrite (&header, job->chain);
		}
	}
	Atomic_StoreUInt32 (&job->done, data ? 1 : 2);
}

/*
================
TexMgr_StreamStartJob -- false when there is no memory for any more of the image's mips
================
*/
static qboolean TexMgr_StreamStartJob (teximage_t *img, int drop, int slot)
{
	texobjects_t objects;
	// What is wanted, or as much of it as there is memory for
	const int last = q_min (img->resident_drop - 1, q_max (img->floor_drop, drop));
	int		  made = drop;
	while (made <= last && !TexMgr_StreamCreate (img, made, true, &objects))
		++made;
	if (made > last)
	{
		img->retry_frame = stream_frame + 60;
		return false;
	}
	stream_job_t *job = (stream_job_t *)Mem_Alloc (sizeof (stream_job_t));
	job->image = img;
	q_strlcpy (job->file, img->file, sizeof (job->file));
	job->min_path_id = img->min_path_id;
	job->flags = img->key_flags;
	job->hash[0] = img->hash[0];
	job->hash[1] = img->hash[1];
	job->file_size = img->file_size;
	job->codec_wanted = img->codec_wanted;
	job->codec = img->codec;
	job->width = img->width;
	job->height = img->height;
	job->num_mips = img->num_mips;
	job->drop = made;
	job->objects = objects;
	img->job = job;
	stream_jobs[slot] = job;
	Task_AllocateAssignFuncAndSubmit ((task_func_t)TexMgr_StreamJobTask, &job, sizeof (job));
	return true;
}

/*
================
TexMgr_StreamFinishJob -- the mips a worker made go into the image made for them, which becomes the image's. True when it did.
================
*/
static qboolean TexMgr_StreamFinishJob (int slot)
{
	stream_job_t *job = stream_jobs[slot];
	teximage_t	 *img = job->image;
	const qboolean ready = Atomic_LoadUInt32 (&job->done) == 1;
	stream_jobs[slot] = NULL;
	if (img)
		img->job = NULL;
	if (img && ready)
	{
		// The mips from `drop` down are the end of the chain there is
		TexMgr_StreamUpload (img, &job->objects, job->drop, job->chain + (TexMgr_StreamBytes (img, job->chain_first) - TexMgr_StreamBytes (img, job->drop)));
		texobjects_t previous = img->objects;
		stream_resident_bytes -= TexMgr_StreamBytes (img, img->resident_drop);
		stream_resident_bytes += TexMgr_StreamBytes (img, job->drop);
		img->objects = job->objects;
		img->resident_drop = job->drop;
		TexMgr_StreamPublish (img);
		TexMgr_StreamDestroy (&previous, true);
	}
	else
	{
		// The image is gone, or its file is: not tried again soon
		if (img)
			img->retry_frame = stream_frame + 600;
		TexMgr_StreamDestroy (&job->objects, true);
	}
	Mem_Free (job->chain);
	Mem_Free (job);
	return img && ready;
}

/*
================
TexMgr_StreamFrame
================
*/
void TexMgr_StreamFrame (void)
{
	if (!stream_heap || !stream_images)
		return;
	SDL_LockMutex (texmgr_mutex);
	++stream_frame;
	TexMgr_StreamRefreshBudget (false);
	qboolean changed = stream_maps_dirty;
	stream_maps_dirty = false;

	// What workers have ready. A large one is some milliseconds of copying: one of those a frame.
	qboolean large = false;
	for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
	{
		stream_job_t *job = stream_jobs[slot];
		if (!job || !Atomic_LoadUInt32 (&job->done))
			continue;
		const qboolean is_large = job->image && TexMgr_StreamBytes (job->image, job->drop) > 4 * 1024 * 1024;
		if (is_large && large)
			continue;
		large |= is_large;
		changed |= TexMgr_StreamFinishJob (slot);
	}

	// What each image is drawn at, and what it should keep
	const float bias = powf (2.0f, CLAMP (-8.0f, r_texture_stream_bias.value, 8.0f));
	int			count = 0, total = 0;
	uint64_t fixed = 0;
	for (teximage_t *img = stream_images; img; img = img->next)
		++total;
	if (total > stream_items_size)
	{
		stream_items_size = total + 64;
		stream_items = (texstream_item_t *)Mem_Realloc (stream_items, stream_items_size * sizeof (texstream_item_t));
		stream_item_images = (teximage_t **)Mem_Realloc (stream_item_images, stream_items_size * sizeof (teximage_t *));
	}
	for (teximage_t *img = stream_images; img; img = img->next)
	{
		if (img->loading || img->failed)
			continue;
		const uint32_t now = Atomic_LoadUInt32 (&img->want_now);
		if (now)
		{
			Atomic_StoreUInt32 (&img->want_now, 0);
			img->seen_frame = stream_frame;
			// A smaller size is believed only once nothing larger was asked for in a while: no going back and forth
			if (now >= img->want || stream_frame - img->want_frame > STREAM_WANT_HOLD_FRAMES)
			{
				img->want = now;
				img->want_frame = stream_frame;
			}
		}
		if (!img->floor_drop)
		{
			fixed += TexMgr_StreamBytes (img, img->resident_drop);
			continue;
		}
		texstream_item_t *item = &stream_items[count];
		item->width = img->width;
		item->height = img->height;
		item->block = TexCodec_Block (img->codec);
		item->block_bytes = TexCodec_BlockBytes (img->codec);
		item->floor_drop = img->floor_drop;
		item->resident_drop = img->resident_drop;
		item->wanted_drop = TexStream_WantedDrop (img->width, img->height, (float)img->want * bias, item->block);
		item->age = (uint32_t)q_min (stream_frame - img->seen_frame, 1000000);
		item->priority = img->want;
		stream_item_images[count++] = img;
	}
	// An eighth is left for what the heap cannot pack
	const uint64_t budget = stream_limit > fixed ? (stream_limit - fixed) / 8 * 7 : 0;
	TexStream_Plan (stream_items, count, budget);

	// Give up first: it is what makes room
	int demoted = 0;
	stream_waiting = 0;
	for (int i = 0; i < count; ++i)
	{
		teximage_t			   *img = stream_item_images[i];
		const texstream_item_t *item = &stream_items[i];
		if (item->age <= TEXSTREAM_GRACE_FRAMES && img->resident_drop > item->wanted_drop)
			++stream_waiting;
		if (item->target_drop > img->resident_drop && !img->job && demoted < STREAM_DEMOTES_A_FRAME && TexMgr_StreamDemote (img, item->target_drop, NULL))
		{
			++demoted;
			changed = true;
		}
	}

	// Bring in: the images furthest below what they should have first, then the ones drawn largest
	for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
	{
		if (stream_jobs[slot])
			continue;
		teximage_t *best = NULL;
		int			best_drop = 0;
		int64_t		best_score = 0;
		for (int i = 0; i < count; ++i)
		{
			teximage_t *img = stream_item_images[i];
			if (img->job || stream_frame < img->retry_frame || stream_items[i].target_drop >= img->resident_drop)
				continue;
			const int64_t score = (int64_t)(img->resident_drop - stream_items[i].target_drop) * 65536 + img->want;
			if (!best || score > best_score)
			{
				best = img;
				best_drop = stream_items[i].target_drop;
				best_score = score;
			}
		}
		// One that is not streamed but got no memory when it was loaded
		for (teximage_t *img = stream_images; img && !best; img = img->next)
			if (!img->floor_drop && !img->loading && !img->failed && !img->objects.allocation && !img->job && stream_frame >= img->retry_frame)
				best = img;
		if (!best)
			break;
		TexMgr_StreamStartJob (best, best_drop, slot);
	}

	// Over the limit: what was given up is free two frames later, and the segments left empty go back to the device
	if (GL_HeapGetDeviceBytes (stream_heap) > stream_limit)
		GL_HeapTrim (stream_heap, &num_vulkan_tex_allocations);

	static double logged;
	if (r_texture_stream_log.value > 0 && Sys_DoubleTime () - logged >= r_texture_stream_log.value)
	{
		logged = Sys_DoubleTime ();
		int full = 0, floor = 0, seen = 0, jobs = 0, wanted[6] = {0}, has[6] = {0};
		for (int i = 0; i < count; ++i)
		{
			full += stream_item_images[i]->resident_drop == 0;
			floor += stream_item_images[i]->resident_drop >= stream_item_images[i]->floor_drop;
			seen += stream_items[i].age <= TEXSTREAM_GRACE_FRAMES;
			if (stream_items[i].age <= TEXSTREAM_GRACE_FRAMES)
				++wanted[q_min (stream_items[i].wanted_drop, 5)];
			++has[q_min (stream_item_images[i]->resident_drop, 5)];
		}
		for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
			jobs += stream_jobs[slot] != NULL;
		Con_Printf (
			"texstream frame %d: held %u of %u MB, mips %u MB, %d images: %d drawn, %d full, %d smallest, %d short of wanted, %d reading\n", stream_frame,
			(unsigned)(GL_HeapGetDeviceBytes (stream_heap) >> 20), (unsigned)(stream_limit >> 20), (unsigned)(stream_resident_bytes >> 20), count, seen, full,
			floor, stream_waiting, jobs);
		Con_Printf (
			"  image files decoded %u, mips read from their files %u times, files of mips written %u; loading took %.1f s decoding, %.1f s making mips, "
			"%.1f s reading them\n",
			(unsigned)Atomic_LoadUInt32 (&stream_decodes), (unsigned)Atomic_LoadUInt32 (&stream_cache_reads),
			(unsigned)Atomic_LoadUInt32 (&stream_cache_writes), stream_seconds_decoding, stream_seconds_making, stream_seconds_reading);
		Con_Printf (
			"  mips left out, images wanting / having: none %d/%d, one %d/%d, two %d/%d, three %d/%d, four %d/%d, more %d/%d\n", wanted[0], has[0], wanted[1],
			has[1], wanted[2], has[2], wanted[3], has[3], wanted[4], has[4], wanted[5], has[5]);
	}
	SDL_UnlockMutex (texmgr_mutex);

	if (changed)
		OpenPBR_MapsChanged ();
}

/*
================
TexMgr_StreamReclaim -- every streamed image down to its small mips, at once, for a texture that cannot do with less.
texmgr_mutex is held. False when nothing could be freed.
================
*/
static qboolean TexMgr_StreamReclaim (void)
{
	// Mid-frame the frame being drawn uses what would be destroyed
	if (!stream_heap || in_update_screen)
		return false;
	int count = 0, freed = 0;
	for (teximage_t *img = stream_images; img; img = img->next)
		++count;
	if (!count)
		return false;
	texobjects_t *old = (texobjects_t *)Mem_Alloc (count * sizeof (texobjects_t));
	for (teximage_t *img = stream_images; img; img = img->next)
		if (!img->loading && !img->job && img->objects.allocation && img->resident_drop < img->floor_drop && TexMgr_StreamDemote (img, img->floor_drop, &old[freed]))
			++freed;
	for (int i = 0; i < freed; ++i)
		TexMgr_StreamDestroy (&old[i], false);
	Mem_Free (old);
	stream_maps_dirty = true;
	stream_squeeze_until = Sys_DoubleTime () + 5.0;
	const uint32_t segments = GL_HeapTrim (stream_heap, &num_vulkan_tex_allocations);
	TexMgr_StreamRefreshBudget (true);
	Con_DPrintf ("Texture streaming: %d images gave up their large mips for a texture that had no memory, %u segments freed\n", freed, segments);
	return segments > 0;
}

/*
================
TexMgr_StreamShutdown -- before the device goes: no worker is left with a job
================
*/
static void TexMgr_StreamShutdown (void)
{
	if (!texmgr_mutex)
		return;
	for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
	{
		stream_job_t *job = stream_jobs[slot];
		if (!job)
			continue;
		while (!Atomic_LoadUInt32 (&job->done))
			SDL_Delay (1);
		SDL_LockMutex (texmgr_mutex);
		if (job->image)
			job->image->job = NULL;
		TexMgr_StreamDestroy (&job->objects, false);
		stream_jobs[slot] = NULL;
		SDL_UnlockMutex (texmgr_mutex);
		Mem_Free (job->chain);
		Mem_Free (job);
	}
}

/*
================
TexMgr_StreamStatus
================
*/
qboolean TexMgr_StreamStatus (char *text, size_t size)
{
	if (!stream_heap || !stream_images)
		return false;
	int loading = 0;
	for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
		loading += stream_jobs[slot] != NULL;
	q_snprintf (
		text, size, "Textures %u of %u MB%s", (unsigned)(GL_HeapGetDeviceBytes (stream_heap) >> 20), (unsigned)(stream_limit >> 20),
		stream_waiting ? va (", %d waiting for memory or loading", stream_waiting) : loading ? ", loading" : "");
	return true;
}

/*
================
TexMgr_StreamInfo_f -- "texstream"
================
*/
static void TexMgr_StreamInfo_f (void)
{
	SDL_LockMutex (texmgr_mutex);
	if (!stream_heap)
	{
		SDL_UnlockMutex (texmgr_mutex);
		return;
	}
	TexMgr_StreamRefreshBudget (true);
	int		 images = 0, users = 0, full = 0, partial = 0, floor = 0, absent = 0, fixed = 0, jobs = 0;
	int		 stored[TEXCODEC_COUNT] = {0};
	uint64_t all_bytes = 0, stored_bytes[TEXCODEC_COUNT] = {0}, rgba_bytes = 0;
	for (teximage_t *img = stream_images; img; img = img->next)
	{
		if (img->failed || img->loading)
			continue;
		++images;
		users += img->num_users;
		all_bytes += TexMgr_StreamBytes (img, 0);
		++stored[img->codec];
		stored_bytes[img->codec] += TexMgr_StreamBytes (img, 0);
		rgba_bytes += (img->key_flags & TEXPREF_MIPMAP) ? TexStream_ChainBytes (img->width, img->height, 0, 1, 4) : (uint64_t)img->width * img->height * 4;
		if (!img->objects.allocation)
			++absent;
		else if (!img->floor_drop)
			++fixed;
		else if (img->resident_drop == 0)
			++full;
		else if (img->resident_drop >= img->floor_drop)
			++floor;
		else
			++partial;
	}
	for (int slot = 0; slot < STREAM_JOBS_MOST; ++slot)
		jobs += stream_jobs[slot] != NULL;
	const glheapstats_t *stats = GL_HeapGetStats (stream_heap);
	Con_Printf ("Streamed textures: %d images for %d textures, %.1f MB with every mip\n", images, users, all_bytes / 1048576.0);
	Con_Printf ("  stored as:");
	for (int codec = 0; codec < TEXCODEC_COUNT; ++codec)
		Con_Printf ("%s %s %d (%.1f MB)", codec ? "," : "", TexCodec_Name ((texcodec_t)codec), stored[codec], stored_bytes[codec] / 1048576.0);
	Con_Printf ("; all of them as RGBA8 with mips down to one texel would be %.1f MB\n", rgba_bytes / 1048576.0);
	if (!vulkan_globals.texture_compression_bc)
		Con_Printf ("  the device has no BC formats: nothing is stored in blocks\n");
	if (r_texture_budget_mb.value > 0)
		Con_Printf ("  budget %.0f MB, set by r_texture_budget_mb\n", stream_limit / 1048576.0);
	else if (stream_budget_from_device)
		Con_Printf (
			"  budget %.0f MB: the device allows this process %.0f MB and it uses %.0f MB\n", stream_limit / 1048576.0, stream_device_budget / 1048576.0,
			stream_device_usage / 1048576.0);
	else
		Con_Printf ("  budget %.0f MB: half of the device's memory, which does not say what is free\n", stream_limit / 1048576.0);
	Con_Printf (
		"  held %.0f MB in %u segments, %.1f MB of it mips in use, %.1f MB allocated\n", GL_HeapGetDeviceBytes (stream_heap) / 1048576.0, stats->num_segments,
		stream_resident_bytes / 1048576.0, stats->num_bytes_allocated / 1048576.0);
	Con_Printf (
		"  with every mip %d, with some %d, at their smallest %d, too small to stream %d, without memory %d\n", full, partial, floor, fixed, absent);
	Con_Printf ("  drawn with fewer mips than wanted %d, files being read %d\n", stream_waiting, jobs);
	SDL_UnlockMutex (texmgr_mutex);

	Con_Printf (
		"  image files decoded %u, mips read from their files %u times, files of mips written %u\n", (unsigned)Atomic_LoadUInt32 (&stream_decodes),
		(unsigned)Atomic_LoadUInt32 (&stream_cache_reads), (unsigned)Atomic_LoadUInt32 (&stream_cache_writes));
	if (Atomic_LoadUInt32 (&stream_cache_started) != 2)
		Con_Printf ("  files of mips: no image file was loaded yet\n");
	else if (!stream_cache_dir[0])
		Con_Printf ("  files of mips: there is no folder for them\n");
	else
	{
		int		 files;
		uint64_t bytes;
		TexMgr_CacheTrim (UINT64_MAX, false, &files, &bytes);
		Con_Printf (
			"  files of mips: %d with %.1f MB in %s%s, kept to %.0f MB (r_texture_cache_mb)\n", files, bytes / 1048576.0, stream_cache_dir,
			r_texture_cache.value ? "" : ", not used while r_texture_cache is 0", r_texture_cache_mb.value);
	}
}

/*
================
TexMgr_CacheClear_f -- "texcache_clear": every file of mips goes. The images that are loaded keep what they have, and
make their file again when they next bring mips in.
================
*/
static void TexMgr_CacheClear_f (void)
{
	TexMgr_CacheStart ();
	if (!stream_cache_dir[0])
	{
		Con_Printf ("There is no folder for the files of mips\n");
		return;
	}
	int		  files;
	uint64_t  bytes;
	const int removed = TexMgr_CacheTrim (0, true, &files, &bytes);
	Con_Printf ("%d of %d files with %.1f MB removed from %s\n", removed, files, bytes / 1048576.0, stream_cache_dir);
}
