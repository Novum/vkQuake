/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A picture multiplied by a colour, for the character builder (character.h): a part painted pale is the colour of
 * whoever wears it in the picture itself, whatever the renderer does or does not do with materials. No engine
 * dependencies: its own copy of the picture readers, kept to this file, and a PNG written without packing. */
#include "character.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__)
/* The readers are many functions, and this file uses one. */
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb_image.h"

static uint32_t Crc (const unsigned char *data, size_t size, uint32_t crc)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; ++i)
		{
			uint32_t c = i;
			for (int k = 0; k < 8; ++k)
				c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	crc = ~crc;
	for (size_t i = 0; i < size; ++i)
		crc = table[(crc ^ data[i]) & 255] ^ (crc >> 8);
	return ~crc;
}

static unsigned char *Put32 (unsigned char *to, uint32_t value)
{
	to[0] = (unsigned char)(value >> 24), to[1] = (unsigned char)(value >> 16), to[2] = (unsigned char)(value >> 8), to[3] = (unsigned char)value;
	return to + 4;
}

/* A piece of a PNG: its length, its name, what is in it, and a sum over the name and that. */
static unsigned char *Chunk (unsigned char *to, const char *name, const unsigned char *data, size_t size)
{
	to = Put32 (to, (uint32_t)size);
	unsigned char *summed = to;
	memcpy (to, name, 4);
	if (size) memcpy (to + 4, data, size);
	return Put32 (to + 4 + size, Crc (summed, size + 4, 0));
}

/* Pixels of four parts each as a PNG whose lines are kept as they are, not packed: larger than it need be, and read
 * by anything. */
static unsigned char *Png (const unsigned char *pixels, int width, int height, size_t *out_size)
{
	const size_t line = (size_t)width * 4 + 1, raw = line * (size_t)height, blocks = (raw + 65534) / 65535;
	const size_t packed = 2 + raw + blocks * 5 + 4;
	unsigned char *stream = malloc (packed ? packed : 1), *file = malloc (8 + 25 + 12 + packed + 12);
	if (!stream || !file)
	{
		free (stream), free (file);
		return NULL;
	}
	/* The lines, each after a nought that says it is as it is, in blocks of no more than 65535 bytes. */
	unsigned char *to = stream;
	uint32_t	   a = 1, b = 0;
	size_t		   done = 0, in_block = 0;
	*to++ = 0x78, *to++ = 0x01;
	for (int y = 0; y < height; ++y)
		for (size_t x = 0; x < line; ++x, ++done)
		{
			if (!in_block)
			{
				in_block = raw - done < 65535 ? raw - done : 65535;
				*to++ = raw - done <= 65535;
				*to++ = (unsigned char)in_block, *to++ = (unsigned char)(in_block >> 8), *to++ = (unsigned char)~in_block, *to++ = (unsigned char)(~in_block >> 8);
			}
			const unsigned char value = x ? pixels[(size_t)y * (size_t)width * 4 + x - 1] : 0;
			*to++ = value;
			a = (a + value) % 65521u, b = (b + a) % 65521u;
			--in_block;
		}
	to = Put32 (to, (b << 16) | a);
	unsigned char header[13], *out = file;
	Put32 (header, (uint32_t)width), Put32 (header + 4, (uint32_t)height);
	header[8] = 8, header[9] = 6, header[10] = header[11] = header[12] = 0;
	memcpy (out, "\x89PNG\r\n\x1a\n", 8);
	out = Chunk (out + 8, "IHDR", header, sizeof (header));
	out = Chunk (out, "IDAT", stream, (size_t)(to - stream));
	out = Chunk (out, "IEND", NULL, 0);
	free (stream);
	*out_size = (size_t)(out - file);
	return file;
}

void *Character_Tinted (void *user, const void *picture, size_t size, const float colour[3], size_t *out_size)
{
	int			   width = 0, height = 0, parts = 0;
	unsigned char *pixels = size < 0x7fffffff ? stbi_load_from_memory (picture, (int)size, &width, &height, &parts, 4) : NULL;
	(void)user;
	if (!pixels || width < 1 || height < 1)
	{
		stbi_image_free (pixels);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)width * (size_t)height; ++i)
		for (int k = 0; k < 3; ++k)
		{
			const float shade = (float)pixels[i * 4 + k] * colour[k];
			pixels[i * 4 + k] = (unsigned char)(shade > 255.0f ? 255.0f : shade < 0.0f ? 0.0f : shade + 0.5f);
		}
	unsigned char *png = Png (pixels, width, height, out_size);
	stbi_image_free (pixels);
	return png;
}
