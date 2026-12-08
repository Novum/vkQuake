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
// image.c -- image loading

#include "quakedef.h"
#include "exr_image.h"

static byte *Image_LoadPCX (int file_handle, int *width, int *height, const char *image_name);
static byte *Image_LoadLMP (int file_handle, int *width, int *height, const char *image_name);

typedef struct
{
	unsigned int width, height;
} lmpheader_t;

#ifdef _MSC_VER
// Disable warning C4505: Unused functions
#pragma warning(push)
#pragma warning(disable : 4505)
#endif

#ifdef __GNUC__
// Suppress unused function warnings on GCC/clang
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

// STB_IMAGE config:
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_BMP
#define STBI_NO_PSD
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
// plug our Mem_Alloc in stb_image:
#define STBI_MALLOC(sz)		   Mem_AllocNonZero (sz)
#define STBI_REALLOC(p, newsz) Mem_Realloc (p, newsz)
#define STBI_FREE(p)		   Mem_Free (p)
#include "stb_image.h"

#ifdef __GNUC__
// Restore unused function warnings on GCC/clang
#pragma GCC diagnostic pop
#endif

#ifdef _MSC_VER
#pragma warning(pop)
#endif

// STB_IMAGE_WRITE config:
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO		// all file output goes through Sys_fopen
// plug our Mem_Alloc in stb_image_write:
#define STBIW_MALLOC(sz)		Mem_AllocNonZero (sz)
#define STBIW_REALLOC(p, newsz) Mem_Realloc (p, newsz)
#define STBIW_FREE(p)			Mem_Free (p)
#include "stb_image_write.h"

// LODEPNG config:
#define LODEPNG_NO_COMPILE_ALLOCATORS
#define LODEPNG_NO_COMPILE_DECODER
#define LODEPNG_NO_COMPILE_CPP
#define LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
#define LODEPNG_NO_COMPILE_ERROR_TEXT
#include "lodepng.h"
#include "lodepng.c"

void *lodepng_malloc (size_t size)
{
	return Mem_Alloc (size);
}

void *lodepng_realloc (void *ptr, size_t new_size)
{
	return Mem_Realloc (ptr, new_size);
}

void lodepng_free (void *ptr)
{
	Mem_Free (ptr);
}

static int stbi_read_cb (void *user, char *data, int size)
{
	int *file_handle = (int *)user;

	return Sys_FileRead (*file_handle, (void *)data, size);
}

static void stbi_skip_cb (void *user, int n)
{
	int *file_handle = (int *)user;

	qfileofs_t current_pos = Sys_FilePos (*file_handle);

	qfileofs_t new_pos = current_pos + n;

	// mimic default stbi__stdio_skip() :
	Sys_FileSeek (*file_handle, new_pos);

	if (Sys_fgetc (*file_handle) != EOF)
	{
		Sys_FileSeek (*file_handle, new_pos);
	}
}

static int stbi_eof_cb (void *user)
{
	int *file_handle = (int *)user;

	return (int)Sys_feof (*file_handle);
}

/*
============
Image_LoadImage
of an image filename 'name' (with no extension)
either returns a pointer to Mem_Alloc allocated RGBA data
or returns NULL if not loaded, either because not found OR if name
is ignored because from a gamedir with lower priority than min_path_id.
Use min_path_id = 0 if gamedir priority is N/A.
Search order:  png tga jpg exr pcx lmp
Note : makes a thread-safe copy of 'name' so we can use va() as inuput.
============
*/
// image formats supported, ordered by priority
typedef enum
{
	STB_IMAGE_LOADER,
	EXR_LOADER,
	PCX_LOADER,
	LMP_LOADER
} image_loader_t;

static struct
{
	const char	  *file_extension;
	image_loader_t loader;
} supported_image_formats[] = {{"png", STB_IMAGE_LOADER}, {"tga", STB_IMAGE_LOADER}, {"jpg", STB_IMAGE_LOADER},
	{"exr", EXR_LOADER}, {"pcx", PCX_LOADER}, {"lmp", LMP_LOADER}};

const int num_supported_image_formats = countof (supported_image_formats);

qboolean Image_IsSupportedExtension (const char *ext)
{
	for (int i = 0; i < num_supported_image_formats; i++)
		if (!q_strcasecmp (ext, supported_image_formats[i].file_extension))
			return true;
	return false;
}

// The file Image_LoadImage loads for 'name': its index in supported_image_formats and its name with the extension, or -1 for none.
static int Image_FindBestFile (const char *name, unsigned int min_path_id, char loadfilename[MAX_OSPATH])
{
	// 1. Search 'name' image by supported_image_formats, keeping only the best, as:
	// a) The highest path_id wins,
	// b) For equivalent path_id, Highest supported_image_formats[] priority wins. (smallest index)
	int			 best_path_id = -1;
	unsigned int path_id = 0;
	int			 best_image_kind_index = -1;

	for (int image_kind_index = 0; image_kind_index < num_supported_image_formats; image_kind_index++)
	{
		q_snprintf (loadfilename, MAX_OSPATH, "%s.%s", name, supported_image_formats[image_kind_index].file_extension);

		if (COM_FileExists (loadfilename, &path_id))
		{
			if ((int)path_id > best_path_id)
			{
				best_path_id = (int)path_id;
				best_image_kind_index = image_kind_index;
			}
		}
	}

	// at that point, best_image_kind_index points on the highest path_id image,
	// or in case of path_id equality, the best format in terms of priority.
	// min_path_id is the final barrier of entry:
	// if no file was found, this is also used to bail out. (best_path_id  = -1 < min_path_id ( = 0))
	if (best_path_id < (int)min_path_id)
		return -1;

	q_snprintf (loadfilename, MAX_OSPATH, "%s.%s", name, supported_image_formats[best_image_kind_index].file_extension);
	return best_image_kind_index;
}

qboolean Image_FindFile (const char *name, unsigned int min_path_id, char *file, size_t size)
{
	char found[MAX_OSPATH];
	if (Image_FindBestFile (name, min_path_id, found) < 0)
		return false;
	q_strlcpy (file, found, size);
	return true;
}

/*
============
Image_ReadImageFile
The bytes of the file Image_LoadImage would load for 'name', when that is a
png, tga, jpg or exr: Mem_Alloc allocated, their number in 'size'. NULL when
there is no file, or it is of another kind (pcx, lmp): Image_LoadImage loads
those itself.
============
*/
byte *Image_ReadImageFile (const char *name, unsigned int min_path_id, size_t *size)
{
	char	  loadfilename[MAX_OSPATH];
	const int kind = Image_FindBestFile (name, min_path_id, loadfilename);
	if (kind < 0 || (supported_image_formats[kind].loader != STB_IMAGE_LOADER &&
		supported_image_formats[kind].loader != EXR_LOADER))
		return NULL;
	int				  file_handle = -1;
	const qfilesize_t length = COM_OpenFile (loadfilename, &file_handle, NULL);
	if (file_handle < 0)
		return NULL;
	byte *bytes = length > 0 && length < INT_MAX ? (byte *)Mem_AllocNonZero ((size_t)length) : NULL;
	if (bytes && Sys_FileRead (file_handle, bytes, (int)length) != (int)length)
	{
		Mem_Free (bytes);
		bytes = NULL;
	}
	COM_CloseFile (file_handle);
	if (bytes)
		*size = (size_t)length;
	return bytes;
}

/*
============
Image_DecodeImageFile
What Image_ReadImageFile returned, as Mem_Alloc allocated RGBA.
============
*/
byte *Image_DecodeImageFile (const byte *file, size_t size, int *width, int *height)
{
	if (file && size >= 4 && file[0] == 0x76 && file[1] == 0x2f && file[2] == 0x31 && file[3] == 0x01)
	{
		char error[256] = "";
		unsigned char *rgba = EXR_Decode (file, size, width, height, error, sizeof (error));
		if (!rgba)
		{
			Con_Warning ("couldn't load an EXR image (%s)\n", *error ? error : "unknown error");
			return NULL;
		}
		const size_t bytes = (size_t)*width * (size_t)*height * 4;
		byte *copy = bytes ? Mem_AllocNonZero (bytes) : NULL;
		if (copy)
			memcpy (copy, rgba, bytes);
		free (rgba);
		return copy;
	}
	return stbi_load_from_memory (file, (int)size, width, height, NULL, 4);
}

byte *Image_LoadImage (const char *name, int *width, int *height, enum srcformat *fmt, unsigned int min_path_id)
{
	char loadfilename[MAX_OSPATH];
	int	 file_handle = -1;

	const int best_image_kind_index = Image_FindBestFile (name, min_path_id, loadfilename);
	if (best_image_kind_index < 0)
		return NULL;

	// 2. Load image matching supported_image_formats[best_image_kind_index].file_extension

	const qfilesize_t file_size = COM_OpenFile (loadfilename, &file_handle, NULL);

	assert (file_handle >= 0);

	if (supported_image_formats[best_image_kind_index].loader == STB_IMAGE_LOADER)
	{
		stbi_io_callbacks sys_file_cb = {.read = stbi_read_cb, .eof = stbi_eof_cb, .skip = stbi_skip_cb};

		// data is managed by our Mem_Alloc routines, nothing more to do.
		byte *data = stbi_load_from_callbacks (&sys_file_cb, (void *)&file_handle, width, height, NULL, 4);

		if (data)
		{
			*fmt = SRC_RGBA;
		}
		else
			Con_Warning ("couldn't load %s (%s)\n", loadfilename, stbi_failure_reason ());

		COM_CloseFile (file_handle);
		return data;
	}
	else if (supported_image_formats[best_image_kind_index].loader == EXR_LOADER)
	{
		byte *file = NULL, *data = NULL;
		if (file_size > 0 && file_size <= INT_MAX)
			file = Mem_AllocNonZero ((size_t)file_size);
		if (file && Sys_FileRead (file_handle, file, (int)file_size) == file_size)
		{
			char error[256] = "";
			unsigned char *rgba = EXR_Decode (file, (size_t)file_size, width, height, error, sizeof (error));
			if (rgba)
			{
				const size_t bytes = (size_t)*width * (size_t)*height * 4;
				data = bytes ? Mem_AllocNonZero (bytes) : NULL;
				if (data)
				{
					memcpy (data, rgba, bytes);
					*fmt = SRC_RGBA;
				}
				free (rgba);
			}
			else
				Con_Warning ("couldn't load %s (%s)\n", loadfilename, *error ? error : "unknown error");
		}
		else
			Con_Warning ("couldn't read %s\n", loadfilename);
		Mem_Free (file);
		COM_CloseFile (file_handle);
		return data;
	}
	else if (supported_image_formats[best_image_kind_index].loader == PCX_LOADER)
	{
		*fmt = SRC_RGBA;
		return Image_LoadPCX (file_handle, width, height, loadfilename);
	}
	else if (supported_image_formats[best_image_kind_index].loader == LMP_LOADER)
	{
		*fmt = SRC_INDEXED;
		return Image_LoadLMP (file_handle, width, height, loadfilename);
	}

	return NULL;
}

/*
============
Image_GetLMPSize
============
*/
void Image_GetLMPSize (const char *name, int *width, int *height)
{
	char		loadfilename[MAX_OSPATH];
	int			file_handle = -1;
	lmpheader_t qpic;

	q_snprintf (loadfilename, sizeof (loadfilename), "%s.lmp", name);
	const qfilesize_t file_size = COM_OpenFile (loadfilename, &file_handle, NULL);
	if (file_handle == -1)
		return;

	const qboolean valid = Sys_FileRead (file_handle, &qpic, sizeof (qpic)) == sizeof (qpic) &&
						   file_size == sizeof (qpic) + (qfilesize_t)LittleLong (qpic.width) * LittleLong (qpic.height);
	COM_CloseFile (file_handle);

	if (valid)
	{
		*width = (int)LittleLong (qpic.width);
		*height = (int)LittleLong (qpic.height);
	}
}

//==============================================================================
//
//  TGA
//
//==============================================================================

#define TARGAHEADERSIZE 18 /* size on disk */

/*
============
Image_WriteTGA -- writes RGB or RGBA data to a TGA file

returns true if successful
============
*/
qboolean Image_WriteTGA (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown)
{
	int	 handle, i, size, temp, bytes;
	char pathname[MAX_OSPATH];
	byte header[TARGAHEADERSIZE];

	q_snprintf (pathname, sizeof (pathname), "%s/%s", com_gamedir, name);
	handle = Sys_FileOpenWrite (pathname);
	if (handle == -1)
		return false;

	memset (header, 0, TARGAHEADERSIZE);
	header[2] = 2; // uncompressed type
	header[12] = width & 255;
	header[13] = width >> 8;
	header[14] = height & 255;
	header[15] = height >> 8;
	header[16] = bpp; // pixel size
	if (upsidedown)
		header[17] = 0x20; // upside-down attribute

	// swap red and blue bytes
	bytes = bpp / 8;
	size = width * height * bytes;
	for (i = 0; i < size; i += bytes)
	{
		temp = data[i];
		data[i] = data[i + 2];
		data[i + 2] = temp;
	}

	Sys_FileWrite (handle, header, TARGAHEADERSIZE);
	Sys_FileWrite (handle, data, size);
	Sys_FileClose (handle);

	return true;
}

//==============================================================================
//
//  PCX
//
//==============================================================================

typedef struct
{
	char		   signature;
	char		   version;
	char		   encoding;
	char		   bits_per_pixel;
	unsigned short xmin, ymin, xmax, ymax;
	unsigned short hdpi, vdpi;
	byte		   colortable[48];
	char		   reserved;
	char		   color_planes;
	unsigned short bytes_per_line;
	unsigned short palette_type;
	char		   filler[58];
} pcxheader_t;

/*
============
Image_LoadPCX
============
*/
static byte *Image_LoadPCX (int file_handle, int *width, int *height, const char *image_name)
{
	pcxheader_t pcx;
	int			x, y, w, h, readbyte, runlength;
	byte	   *p, *data;
	byte		palette[768];

	// save start of file since we might be inside a pak file
	const int start = Sys_FilePos (file_handle);

	// We may are in a pak file so that resource size is com_filesize
	const int file_size = com_filesize;

	if (Sys_FileRead (file_handle, &pcx, sizeof (pcx)) != sizeof (pcx))
		Sys_Error ("'%s' is not a valid PCX file", image_name);

	pcx.xmin = (unsigned short)LittleShort (pcx.xmin);
	pcx.ymin = (unsigned short)LittleShort (pcx.ymin);
	pcx.xmax = (unsigned short)LittleShort (pcx.xmax);
	pcx.ymax = (unsigned short)LittleShort (pcx.ymax);
	pcx.bytes_per_line = (unsigned short)LittleShort (pcx.bytes_per_line);

	if (pcx.signature != 0x0A)
		Sys_Error ("'%s' is not a valid PCX file", image_name);

	if (pcx.version != 5)
		Sys_Error ("'%s' is version %i, should be 5", image_name, pcx.version);

	if (pcx.encoding != 1 || pcx.bits_per_pixel != 8 || pcx.color_planes != 1)
		Sys_Error ("'%s' has wrong encoding or bit depth", image_name);

	w = pcx.xmax - pcx.xmin + 1;
	h = pcx.ymax - pcx.ymin + 1;

	data = (byte *)Mem_Alloc ((w * h + 1) * 4); //+1 to allow reading padding byte on last line

	// load palette
	Sys_FileSeek (file_handle, start + file_size - 768);

	if (Sys_FileRead (file_handle, palette, 768) != 768)
		Sys_Error ("'%s' is not a valid PCX file", image_name);

	// back to start of image data
	Sys_FileSeek (file_handle, start + sizeof (pcx));

	for (y = 0; y < h; y++)
	{
		p = data + y * w * 4;

		for (x = 0; x < (pcx.bytes_per_line);) // read the extra padding byte if necessary
		{
			readbyte = Sys_fgetc (file_handle);

			if (readbyte >= 0xC0)
			{
				runlength = readbyte & 0x3F;
				readbyte = Sys_fgetc (file_handle);
			}
			else
				runlength = 1;

			while (runlength--)
			{
				p[0] = palette[readbyte * 3];
				p[1] = palette[readbyte * 3 + 1];
				p[2] = palette[readbyte * 3 + 2];
				p[3] = 255;
				p += 4;
				x++;
			}
		}
	}

	COM_CloseFile (file_handle);

	*width = w;
	*height = h;
	return data;
}

//==============================================================================
//
//  QPIC (aka '.lmp')
//
//==============================================================================

/*
============
Image_LoadLMP
============
*/
static byte *Image_LoadLMP (int file_handle, int *width, int *height, const char *image_name)
{
	lmpheader_t qpic;
	size_t		pix;
	void	   *data;

	// We may are in a pak file so that resource size is com_filesize
	const int file_size = com_filesize;

	if (Sys_FileRead (file_handle, &qpic, sizeof (qpic)) != sizeof (qpic))
		Sys_Error ("'%s' is not a valid LMP file", image_name);

	qpic.width = LittleLong (qpic.width);
	qpic.height = LittleLong (qpic.height);

	pix = qpic.width * qpic.height;

	if (file_size != 8 + pix)
	{
		COM_CloseFile (file_handle);
		return NULL;
	}

	data = (byte *)Mem_Alloc (pix); //+1 to allow reading padding byte on last line

	if (Sys_FileRead (file_handle, data, pix) != pix)
		Sys_Error ("'%s' is not a valid LMP file", image_name);

	COM_CloseFile (file_handle);

	*width = qpic.width;
	*height = qpic.height;
	return data;
}

//==============================================================================
//
//  STB_IMAGE_WRITE
//
//==============================================================================

static byte *CopyFlipped (const byte *data, int width, int height, int bpp)
{
	int	  y, rowsize;
	byte *flipped;

	rowsize = width * (bpp / 8);
	flipped = (byte *)Mem_Alloc (height * rowsize);
	if (!flipped)
		return NULL;

	for (y = 0; y < height; y++)
	{
		memcpy (&flipped[y * rowsize], &data[(height - 1 - y) * rowsize], rowsize);
	}
	return flipped;
}

// stbi_write_func that writes to a FILE opened with Sys_fopen, so non-ASCII
// paths work on Windows (stb's own file output goes through ANSI fopen)
static void Image_WriteToFileFunc (void *context, void *data, int size)
{
	fwrite (data, 1, size, (FILE *)context);
}

/*
============
Image_WriteJPG -- writes using stb_image_write

returns true if successful
============
*/
qboolean Image_WriteJPG (const char *name, byte *data, int width, int height, int bpp, int quality, qboolean upsidedown)
{
	unsigned error;
	char	 pathname[MAX_OSPATH];
	byte	*flipped;
	int		 bytes_per_pixel;

	if (!(bpp == 32 || bpp == 24))
		Sys_Error ("bpp not 24 or 32");

	bytes_per_pixel = bpp / 8;

	q_snprintf (pathname, sizeof (pathname), "%s/%s", com_gamedir, name);

	if (!upsidedown)
	{
		flipped = CopyFlipped (data, width, height, bpp);
		if (!flipped)
			return false;
	}
	else
		flipped = data;

	FILE *f = Sys_fopen (pathname, "wb");
	if (f)
	{
		error = stbi_write_jpg_to_func (Image_WriteToFileFunc, f, width, height, bytes_per_pixel, flipped, quality);
		fclose (f);
	}
	else
		error = 0;
	if (!upsidedown)
		Mem_Free (flipped);

	return (error != 0);
}

qboolean Image_WritePNG (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown)
{
	unsigned	   error;
	char		   pathname[MAX_OSPATH];
	byte		  *flipped;
	unsigned char *filters;
	unsigned char *png;
	size_t		   pngsize;
	LodePNGState   state;

	if (!(bpp == 32 || bpp == 24))
		Sys_Error ("bpp not 24 or 32");

	q_snprintf (pathname, sizeof (pathname), "%s/%s", com_gamedir, name);

	flipped = (!upsidedown) ? CopyFlipped (data, width, height, bpp) : data;
	filters = (unsigned char *)Mem_Alloc (height);
	if (!filters || !flipped)
	{
		if (!upsidedown)
			Mem_Free (flipped);
		Mem_Free (filters);
		return false;
	}

	// set some options for faster compression
	lodepng_state_init (&state);
	state.encoder.zlibsettings.use_lz77 = 0;
	state.encoder.auto_convert = 0;
	state.encoder.filter_strategy = LFS_PREDEFINED;
	memset (filters, 1, height); // use filter 1; see https://www.w3.org/TR/PNG-Filters.html
	state.encoder.predefined_filters = filters;

	if (bpp == 24)
	{
		state.info_raw.colortype = LCT_RGB;
		state.info_png.color.colortype = LCT_RGB;
	}
	else
	{
		state.info_raw.colortype = LCT_RGBA;
		state.info_png.color.colortype = LCT_RGBA;
	}

	error = lodepng_encode (&png, &pngsize, flipped, width, height, &state);
	if (error == 0)
	{
		FILE *f = Sys_fopen (pathname, "wb");
		if (f)
		{
			fwrite (png, 1, pngsize, f);
			fclose (f);
		}
		else
			error = 1;
	}
#ifdef LODEPNG_COMPILE_ERROR_TEXT
	else
		Con_Printf ("WritePNG: %s\n", lodepng_error_text (error));
#endif

	lodepng_state_cleanup (&state);
	lodepng_free (png); /* png was allocated by lodepng */
	Mem_Free (filters);
	if (!upsidedown)
		Mem_Free (flipped);

	return (error == 0);
}
