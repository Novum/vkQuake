/*
Copyright (C) 2026 Quiver contributors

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
// exr_image.c -- OpenEXR reader
//
// Scanline OpenEXR images with NONE, RLE, ZIP, ZIPS, PIZ or DWA
// (DWAA/DWAB) compression.  Textures only need a handful of channels, so
// tiled, deep and multipart files are rejected with a warning instead of
// being read half-way.

#include "exr_image.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "miniz.h"

#define EXR_MAX_CHANNELS 16
#define EXR_MAX_DIMENSION 16384
#define EXR_MAX_PIXELS (128u * 1024u * 1024u)
#define EXR_MAX_HUFFMAN_BITS 32

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct
{
	char name[128];
	int type; // 0 = UINT, 1 = HALF, 2 = FLOAT
} exr_channel_t;

static int exr_name_is (const char *name, const char *wanted);
static int exr_huffman_unpack (const unsigned char *src, size_t src_size, int16_t *out, int out_count);

typedef struct
{
	int32_t x_min, y_min, x_max, y_max;
	uint32_t width, height;
	uint8_t compression;
	int channel_count;
	exr_channel_t channels[EXR_MAX_CHANNELS];
	uint32_t bpp[EXR_MAX_CHANNELS];
	size_t line_bytes;
	const unsigned char *data;
	size_t size;
	size_t chunk_table;
	int chunks;
	int scan_lines;
} exr_image_t;

enum
{
	EXR_UINT = 0,
	EXR_HALF = 1,
	EXR_FLOAT = 2
};

enum
{
	EXR_NONE = 0,
	EXR_RLE = 1,
	EXR_ZIPS = 2,
	EXR_ZIP = 3,
	EXR_PIZ = 4,
	EXR_PXR24 = 5,
	EXR_B44 = 6,
	EXR_B44A = 7,
	EXR_DWAA = 8,
	EXR_DWAB = 9
};

static int exr_fail (char *error, size_t error_size, const char *message)
{
	if (error && error_size)
		snprintf (error, error_size, "%s", message);
	return 0;
}

static uint16_t exr_rd16 (const unsigned char *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t exr_rd32 (const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t exr_rd64 (const unsigned char *p)
{
	return (uint64_t)exr_rd32 (p) | ((uint64_t)exr_rd32 (p + 4) << 32);
}

static int exr_read_string (const unsigned char *data, size_t size, size_t *at, char *out, size_t out_size)
{
	size_t start = *at;
	while (*at < size && data[*at])
		++*at;
	if (*at >= size)
		return 0;
	const size_t length = *at - start;
	if (length + 1 > out_size)
		return 0;
	memcpy (out, data + start, length);
	out[length] = 0;
	++*at;
	return 1;
}

static int exr_parse_channels (exr_image_t *image, const unsigned char *value, uint32_t size,
	char *error, size_t error_size)
{
	size_t at = 0;
	while (at < size && value[at])
	{
		if (image->channel_count >= EXR_MAX_CHANNELS)
			return exr_fail (error, error_size, "EXR has too many channels");
		exr_channel_t *channel = &image->channels[image->channel_count];
		if (!exr_read_string (value, size, &at, channel->name, sizeof (channel->name)))
			return exr_fail (error, error_size, "EXR channel name is damaged");
		if (size - at < 16)
			return exr_fail (error, error_size, "EXR channel list is truncated");
		channel->type = (int)exr_rd32 (value + at);
		if (channel->type < EXR_UINT || channel->type > EXR_FLOAT)
			return exr_fail (error, error_size, "EXR channel has an unknown pixel type");
		/* pLinear and the reserved bytes, then xSampling and ySampling. */
		if (exr_rd32 (value + at + 8) != 1 || exr_rd32 (value + at + 12) != 1)
			return exr_fail (error, error_size, "EXR subsampled channels are not supported");
		at += 16;
		++image->channel_count;
	}
	if (!image->channel_count)
		return exr_fail (error, error_size, "EXR has no channels");
	return 1;
}

static int exr_parse (exr_image_t *image, const unsigned char *data, size_t size,
	char *error, size_t error_size)
{
	memset (image, 0, sizeof (*image));
	if (size < 8 || exr_rd32 (data) != 0x01312f76u)
		return exr_fail (error, error_size, "Not an OpenEXR file");
	const uint32_t version = exr_rd32 (data + 4);
	if ((version & 0xff) != 2)
		return exr_fail (error, error_size, "Unsupported OpenEXR version");
	if (version & 0x200)
		return exr_fail (error, error_size, "Tiled OpenEXR files are not supported");
	if (version & 0x800)
		return exr_fail (error, error_size, "Deep OpenEXR files are not supported");
	if (version & 0x1000)
		return exr_fail (error, error_size, "Multipart OpenEXR files are not supported");

	int have_channels = 0, have_compression = 0, have_window = 0;
	size_t at = 8;
	for (;;)
	{
		char name[64];
		if (!exr_read_string (data, size, &at, name, sizeof (name)))
			return exr_fail (error, error_size, "EXR header is truncated");
		if (!name[0])
			break;
		char type[64];
		if (!exr_read_string (data, size, &at, type, sizeof (type)))
			return exr_fail (error, error_size, "EXR attribute type is truncated");
		if (size - at < 4)
			return exr_fail (error, error_size, "EXR attribute size is truncated");
		const uint32_t length = exr_rd32 (data + at);
		at += 4;
		if (length > size - at)
			return exr_fail (error, error_size, "EXR attribute lies past the end of the file");
		const unsigned char *value = data + at;
		if (!strcmp (name, "channels"))
		{
			if (!strcmp (type, "chlist") && exr_parse_channels (image, value, length, error, error_size))
				have_channels = 1;
			else
				return exr_fail (error, error_size, "EXR channel list is invalid");
		}
		else if (!strcmp (name, "compression"))
		{
			if (strcmp (type, "compression") || length < 1)
				return exr_fail (error, error_size, "EXR compression attribute is invalid");
			image->compression = value[0];
			if (image->compression > EXR_DWAB)
				return exr_fail (error, error_size, "EXR uses an unknown compression");
			have_compression = 1;
		}
		else if (!strcmp (name, "dataWindow"))
		{
			if (strcmp (type, "box2i") || length < 16)
				return exr_fail (error, error_size, "EXR data window is invalid");
			image->x_min = (int32_t)exr_rd32 (value + 0);
			image->y_min = (int32_t)exr_rd32 (value + 4);
			image->x_max = (int32_t)exr_rd32 (value + 8);
			image->y_max = (int32_t)exr_rd32 (value + 12);
			have_window = 1;
		}
		at += length;
	}
	if (!have_channels || !have_compression || !have_window)
		return exr_fail (error, error_size, "EXR header is missing channels, compression or data window");
	if (image->x_max < image->x_min || image->y_max < image->y_min)
		return exr_fail (error, error_size, "EXR data window is reversed");
	const int64_t width = (int64_t)image->x_max - image->x_min + 1;
	const int64_t height = (int64_t)image->y_max - image->y_min + 1;
	if (width <= 0 || height <= 0 || width > EXR_MAX_DIMENSION || height > EXR_MAX_DIMENSION ||
		(uint64_t)width * (uint64_t)height > EXR_MAX_PIXELS)
		return exr_fail (error, error_size, "EXR image dimensions are not supported");
	image->width = (uint32_t)width;
	image->height = (uint32_t)height;

	if (image->compression == EXR_PXR24)
		return exr_fail (error, error_size, "EXR PXR24 compression is not supported");
	if (image->compression == EXR_B44 || image->compression == EXR_B44A)
		return exr_fail (error, error_size, "EXR B44 compression is not supported");

	switch (image->compression)
	{
		case EXR_NONE: case EXR_RLE: case EXR_ZIPS: image->scan_lines = 1; break;
		case EXR_ZIP: case EXR_PXR24: image->scan_lines = 16; break;
		case EXR_PIZ: case EXR_B44: case EXR_B44A: case EXR_DWAA: image->scan_lines = 32; break;
		case EXR_DWAB: image->scan_lines = 256; break;
		default: return exr_fail (error, error_size, "EXR uses an unknown compression");
	}

	size_t line_bytes = 0;
	for (int i = 0; i < image->channel_count; ++i)
	{
		image->bpp[i] = image->channels[i].type == EXR_HALF ? 2 : 4;
		line_bytes += (size_t)image->width * image->bpp[i];
	}
	image->line_bytes = line_bytes;

	image->chunks = (int)((image->height + image->scan_lines - 1) / image->scan_lines);
	image->chunk_table = at;
	if ((size_t)image->chunks > (size - at) / 8)
		return exr_fail (error, error_size, "EXR chunk table is truncated");
	image->data = data;
	image->size = size;
	return 1;
}

static float exr_half_to_float (uint16_t half)
{
	const uint32_t sign = (uint32_t)(half & 0x8000u) << 16;
	uint32_t exponent = (half >> 10) & 0x1f;
	uint32_t mantissa = half & 0x3ff;
	uint32_t bits;
	if (exponent == 0)
	{
		if (mantissa == 0)
			bits = sign;
		else
		{
			/* A half subnormal is a normal float once the mantissa has been
			 * shifted into place. */
			exponent = 127 - 15 + 1;
			while (!(mantissa & 0x400))
			{
				mantissa <<= 1;
				--exponent;
			}
			mantissa &= 0x3ff;
			bits = sign | (exponent << 23) | (mantissa << 13);
		}
	}
	else if (exponent == 31)
		bits = sign | 0x7f800000u | (mantissa << 13);
	else
		bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
	float value;
	memcpy (&value, &bits, sizeof (value));
	return value;
}

static float exr_sample (const unsigned char *p, int type)
{
	if (type == EXR_HALF)
		return exr_half_to_float (exr_rd16 (p));
	if (type == EXR_FLOAT)
	{
		const uint32_t bits = exr_rd32 (p);
		float value;
		memcpy (&value, &bits, sizeof (value));
		return value;
	}
	return (float)exr_rd32 (p) / 4294967295.0f;
}

static int exr_inflate (const unsigned char *src, size_t src_size, unsigned char *dst, size_t dst_size)
{
	const size_t written = tinfl_decompress_mem_to_mem (dst, dst_size, src, src_size,
		TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
	return written == dst_size;
}

/* OpenEXR stores byte differences in compressed blocks, then splits the byte
 * stream into two halves so that similar bytes end up next to each other. */
static void exr_predictor (unsigned char *data, size_t size)
{
	if (!size)
		return;
	int previous = data[0];
	for (size_t i = 1; i < size; ++i)
	{
		const int value = data[i] + previous - 128;
		previous = data[i] = (unsigned char)value;
	}
}

static int exr_rle (unsigned char *dst, size_t dst_size, const unsigned char *src, size_t src_size)
{
	size_t out = 0, in = 0;
	while (in < src_size)
	{
		const int8_t count = (int8_t)src[in++];
		if (count < 0)
		{
			const size_t run = (size_t)(-count);
			if (run > src_size - in || run > dst_size - out)
				return 0;
			memcpy (dst + out, src + in, run);
			in += run;
			out += run;
		}
		else
		{
			const size_t run = (size_t)count + 1;
			if (in >= src_size || run > dst_size - out)
				return 0;
			memset (dst + out, src[in], run);
			++in;
			out += run;
		}
	}
	return out == dst_size;
}

static inline void exr_wdec14 (uint16_t low, uint16_t high, uint16_t *a, uint16_t *b)
{
	const int16_t low_signed = (int16_t)low, high_signed = (int16_t)high;
	const int high_int = high_signed;
	const int a_int = (int)low_signed + (high_int & 1) + (high_int >> 1);
	const int16_t a_signed = (int16_t)a_int;
	*a = (uint16_t)a_signed;
	*b = (uint16_t)(a_signed - high_signed);
}

#define EXR_WAVE_MASK 0xffff
static inline void exr_wdec16 (uint16_t low, uint16_t high, uint16_t *a, uint16_t *b)
{
	const int m = low, d = high;
	const int b_int = (m - (d >> 1)) & EXR_WAVE_MASK;
	const int a_int = (d + b_int - (1 << 15)) & EXR_WAVE_MASK;
	*b = (uint16_t)b_int;
	*a = (uint16_t)a_int;
}

static void exr_wave_decode (uint16_t *in, int nx, int ox, int ny, int oy, uint16_t max_value)
{
	const int wave14 = max_value < (1 << 14);
	const int n = nx > ny ? ny : nx;
	int p = 1;
	while (p <= n)
		p <<= 1;
	p >>= 1;
	int p2 = p;
	p >>= 1;
	while (p >= 1)
	{
		uint16_t *py = in;
		uint16_t *ey = in + oy * (ny - p2);
		uint16_t i00, i01, i10, i11;
		const int oy1 = oy * p, oy2 = oy * p2, ox1 = ox * p, ox2 = ox * p2;
		for (; py <= ey; py += oy2)
		{
			uint16_t *px = py;
			uint16_t *ex = py + ox * (nx - p2);
			for (; px <= ex; px += ox2)
			{
				uint16_t *p01 = px + ox1;
				uint16_t *p10 = px + oy1;
				uint16_t *p11 = p10 + ox1;
				if (wave14)
				{
					exr_wdec14 (*px, *p10, &i00, &i10);
					exr_wdec14 (*p01, *p11, &i01, &i11);
					exr_wdec14 (i00, i01, px, p01);
					exr_wdec14 (i10, i11, p10, p11);
				}
				else
				{
					exr_wdec16 (*px, *p10, &i00, &i10);
					exr_wdec16 (*p01, *p11, &i01, &i11);
					exr_wdec16 (i00, i01, px, p01);
					exr_wdec16 (i10, i11, p10, p11);
				}
			}
			if (nx & p)
			{
				uint16_t *p10 = px + oy1;
				if (wave14)
					exr_wdec14 (*px, *p10, &i00, p10);
				else
					exr_wdec16 (*px, *p10, &i00, p10);
				*px = i00;
			}
		}
		if (ny & p)
		{
			uint16_t *px = py;
			uint16_t *ex = py + ox * (nx - p2);
			for (; px <= ex; px += ox2)
			{
				uint16_t *p01 = px + ox1;
				if (wave14)
					exr_wdec14 (*px, *p01, &i00, p01);
				else
					exr_wdec16 (*px, *p01, &i00, p01);
				*px = i00;
			}
		}
		p2 = p;
		p >>= 1;
	}
}

static uint16_t exr_reverse_lut (const uint8_t *bitmap, uint16_t *lut)
{
	int count = 0;
	for (int value = 0; value < 65536; ++value)
		if (value == 0 || (bitmap[value >> 3] & (1 << (value & 7))))
			lut[count++] = (uint16_t)value;
	memset (lut + count, 0, (size_t)(65536 - count) * sizeof (*lut));
	return (uint16_t)(count - 1);
}

/* PIZ: a bitmap of the values present, one Huffman-coded block of 16-bit
 * words, then a wavelet transform per channel. */
static int exr_piz (const exr_image_t *image, const unsigned char *src, size_t src_size,
	unsigned char *dst, size_t dst_size)
{
	if (src_size < 8 || dst_size % 2)
		return 0;
	size_t at = 0;
	const uint16_t min_non_zero = exr_rd16 (src + at); at += 2;
	const uint16_t max_non_zero = exr_rd16 (src + at); at += 2;
	if (max_non_zero >= 8192)
		return 0;
	uint8_t bitmap[8192] = {0};
	if (min_non_zero <= max_non_zero)
	{
		const size_t length = (size_t)(max_non_zero - min_non_zero + 1);
		if (length > src_size - at)
			return 0;
		memcpy (bitmap + min_non_zero, src + at, length);
		at += length;
	}
	if (src_size - at < 4)
		return 0;
	at += 4;

	const int lines = (int)(dst_size / image->line_bytes);
	if (!lines)
		return 0;
	const size_t words = dst_size / 2;
	uint16_t *data = malloc (words * sizeof (*data));
	uint16_t *lut = malloc (65536 * sizeof (*lut));
	if (!data || !lut)
	{ free (data); free (lut); return 0; }
	if (!exr_huffman_unpack (src + at, src_size - at, (int16_t *)data, (int)words))
	{ free (data); free (lut); return 0; }
	const uint16_t max_value = exr_reverse_lut (bitmap, lut);

	size_t channel_base = 0;
	for (int c = 0; c < image->channel_count; ++c)
	{
		const int components = image->bpp[c] == 2 ? 1 : 2;
		if (channel_base + (size_t)image->width * (size_t)lines * components > words)
		{ free (data); free (lut); return 0; }
		for (int component = 0; component < components; ++component)
			exr_wave_decode (data + channel_base + component, (int)image->width, components,
				lines, (int)image->width * components, max_value);
		channel_base += (size_t)image->width * (size_t)lines * components;
	}
	for (size_t i = 0; i < words; ++i)
		data[i] = lut[data[i]];

	/* The words are grouped by channel plane; scatter expects the file's
	 * per-scanline layout. */
	unsigned char *out = dst;
	for (int line = 0; line < lines; ++line)
	{
		size_t channel_base = 0;
		for (int c = 0; c < image->channel_count; ++c)
		{
			const int components = image->bpp[c] == 2 ? 1 : 2;
			const uint16_t *source = data + channel_base + (size_t)line * image->width * components;
			for (uint32_t x = 0; x < image->width * (uint32_t)components; ++x)
			{
				out[0] = (unsigned char)(source[x] & 0xff);
				out[1] = (unsigned char)(source[x] >> 8);
				out += 2;
			}
			channel_base += (size_t)image->width * (size_t)lines * components;
		}
	}
	free (data); free (lut);
	return (size_t)(out - dst) == dst_size;
}

static int exr_unpack (const exr_image_t *image, const unsigned char *src, size_t src_size,
	unsigned char *dst, size_t dst_size)
{
	/* A block that did not shrink is stored as it is. */
	if (src_size >= dst_size)
	{
		if (src_size != dst_size)
			return 0;
		memcpy (dst, src, dst_size);
		return 1;
	}
	switch (image->compression)
	{
		case EXR_NONE:
			return 0;
		case EXR_PIZ:
			return exr_piz (image, src, src_size, dst, dst_size);
		case EXR_RLE:
			if (!exr_rle (dst, dst_size, src, src_size))
				return 0;
			break;
		case EXR_ZIPS:
		case EXR_ZIP:
			if (!exr_inflate (src, src_size, dst, dst_size))
				return 0;
			break;
		default:
			return 0;
	}
	exr_predictor (dst, dst_size);
	/* The predictor works on the two interleaved halves; undo that through a
	 * copy because the second half of the source overlaps the destination. */
	unsigned char *ordered = malloc (dst_size);
	if (!ordered)
		return 0;
	memcpy (ordered, dst, dst_size);
	for (size_t i = 0; i < dst_size / 2; ++i)
	{
		dst[i * 2] = ordered[i];
		dst[i * 2 + 1] = ordered[dst_size / 2 + i];
	}
	free (ordered);
	return 1;
}

/* ------------------------------- Huffman -------------------------------- */

typedef struct
{
	unsigned char *data;
	size_t size;
	size_t bit;
} exr_bits_t;

static int exr_bit_get (const exr_bits_t *bits)
{
	if ((bits->bit >> 3) >= bits->size)
		return 0;
	return (bits->data[bits->bit >> 3] >> (7 - (bits->bit & 7))) & 1;
}

static uint32_t exr_bits_read (exr_bits_t *bits, int count)
{
	uint32_t value = 0;
	while (count-- > 0)
	{
		value = (value << 1) | (uint32_t)exr_bit_get (bits);
		++bits->bit;
	}
	return value;
}

static int exr_huffman_unpack (const unsigned char *src, size_t src_size,
	int16_t *out, int out_count)
{
	if (src_size < 20 || out_count < 0)
		return 0;
	const int32_t first = (int32_t)exr_rd32 (src + 0);
	const int32_t last = (int32_t)exr_rd32 (src + 4);
	const uint32_t n_bits = exr_rd32 (src + 12);
	if (first < 0 || last < first || last >= 65536)
		return 0;

	uint64_t *lengths = calloc (65537, sizeof (*lengths));
	if (!lengths)
		return 0;
	exr_bits_t bits = {.data = (unsigned char *)src + 20, .size = src_size - 20, .bit = 0};
	int ok = 0;
	for (int32_t symbol = first; symbol <= last; ++symbol)
	{
		if (bits.size * 8 - bits.bit < 6)
			goto done;
		int length = (int)exr_bits_read (&bits, 6);
		lengths[symbol] = (uint64_t)length;
		if (length == 63)
		{
			if (bits.size * 8 - bits.bit < 8)
				goto done;
			int run = (int)exr_bits_read (&bits, 8) + 6;
			if (symbol + run > last + 1)
				goto done;
			while (run--)
				lengths[symbol++] = 0;
			--symbol;
		}
		else if (length >= 59)
		{
			int run = length - 59 + 2;
			if (symbol + run > last + 1)
				goto done;
			while (run--)
				lengths[symbol++] = 0;
			--symbol;
		}
	}
	const size_t table_bytes = (bits.bit + 7) / 8;
	if (table_bytes > src_size - 20 || n_bits > (src_size - 20 - table_bytes) * 8u)
		goto done;

	/* Canonical codes: shorter codes get the low values, and symbols of one
	 * length take values in increasing order. */
	uint64_t counts[59] = {0};
	for (int i = 0; i <= 65536; ++i)
		++counts[lengths[i]];
	uint64_t code = 0;
	for (int length = 58; length > 0; --length)
	{
		const uint64_t next = (code + counts[length]) >> 1;
		counts[length] = code;
		code = next;
	}
	for (int i = 0; i <= 65536; ++i)
	{
		const int length = (int)(lengths[i] & 63);
		if (length > 0)
			lengths[i] = (uint64_t)length | (counts[length]++ << 6);
	}

	int run_symbol = -1;
	int entries = 0;
	typedef struct { int symbol, length; uint64_t code; } huf_entry_t;
	huf_entry_t *entries_at = malloc (65538 * sizeof (*entries_at));
	if (!entries_at)
		goto done;
	for (int32_t symbol = first; symbol < last; ++symbol)
	{
		const int length = (int)(lengths[symbol] & 63);
		if (length > EXR_MAX_HUFFMAN_BITS)
		{ free (entries_at); goto done; }
		if (length > 0)
			entries_at[entries++] = (huf_entry_t){symbol, length, (uint64_t)(lengths[symbol] >> 6)};
		else
			run_symbol = symbol;
	}
	if (first > 0)
		run_symbol = 0;
	else if (last < 65535)
		run_symbol = 65535;
	if (run_symbol < 0)
	{ free (entries_at); goto done; }
	const int run_length = (int)(lengths[last] & 63);
	if (run_length > EXR_MAX_HUFFMAN_BITS)
	{ free (entries_at); goto done; }
	entries_at[entries++] = (huf_entry_t){run_symbol, run_length, (uint64_t)(lengths[last] >> 6)};

	/* Index the canonical codes by length for a bit-at-a-time decode. */
	int length_first[EXR_MAX_HUFFMAN_BITS + 1] = {0};
	int length_count[EXR_MAX_HUFFMAN_BITS + 1] = {0};
	for (int i = 0; i < entries; ++i)
	{
		const int length = entries_at[i].length;
		if (length <= 0)
			continue;
		if (!length_count[length] || (int)entries_at[i].code < length_first[length])
			length_first[length] = (int)entries_at[i].code;
		++length_count[length];
	}
	int length_offset[EXR_MAX_HUFFMAN_BITS + 1] = {0};
	int symbols_total = 0;
	for (int length = 1; length <= EXR_MAX_HUFFMAN_BITS; ++length)
	{
		length_offset[length] = symbols_total;
		symbols_total += length_count[length];
	}
	int *symbols = malloc ((size_t)(symbols_total ? symbols_total : 1) * sizeof (*symbols));
	if (!symbols)
	{ free (entries_at); goto done; }
	for (int i = 0; i < symbols_total; ++i)
		symbols[i] = 0;
	for (int i = 0; i < entries; ++i)
	{
		const int length = entries_at[i].length;
		if (length <= 0)
			continue;
		const int slot = (int)entries_at[i].code - length_first[length];
		if (slot < 0 || slot >= length_count[length])
		{ free (entries_at); free (symbols); goto done; }
		symbols[length_offset[length] + slot] = entries_at[i].symbol;
	}
	free (entries_at);

	exr_bits_t coded = {.data = (unsigned char *)src + 20 + table_bytes,
		.size = src_size - 20 - table_bytes, .bit = 0};
	int written = 0;
	while (coded.bit < n_bits && written < out_count)
	{
		uint32_t value = 0;
		int found = -1;
		for (int length = 1; length <= EXR_MAX_HUFFMAN_BITS && coded.bit < n_bits; ++length)
		{
			value = (value << 1) | (uint32_t)exr_bit_get (&coded);
			++coded.bit;
			if (length_count[length])
			{
				const int index = (int)value - length_first[length];
				if (index >= 0 && index < length_count[length])
				{
					found = symbols[length_offset[length] + index];
					break;
				}
			}
		}
		if (found < 0)
			break;
		if (found == run_symbol)
		{
			if (coded.bit + 8 > n_bits || !written)
				break;
			int run = (int)exr_bits_read (&coded, 8);
			if (run > out_count - written)
				break;
			const int16_t fill = out[written - 1];
			while (run-- > 0)
				out[written++] = fill;
		}
		else
			out[written++] = (int16_t)found;
	}
	free (symbols);
	ok = 1;
done:
	free (lengths);
	return ok;
}

/* -------------------------------- DWA ----------------------------------- */

static const unsigned char exr_zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static void exr_idct_1d (float *block, int step)
{
	const float a = .5f * cosf ((float)M_PI / 4.f);
	const float b = .5f * cosf ((float)M_PI / 16.f);
	const float c = .5f * cosf ((float)M_PI / 8.f);
	const float d = .5f * cosf (3.f * (float)M_PI / 16.f);
	const float e = .5f * cosf (5.f * (float)M_PI / 16.f);
	const float f = .5f * cosf (3.f * (float)M_PI / 8.f);
	const float g = .5f * cosf (7.f * (float)M_PI / 16.f);
	const float alpha[4] = {c * block[2 * step], f * block[2 * step], c * block[6 * step], f * block[6 * step]};
	const float beta[4] = {
		b * block[1 * step] + d * block[3 * step] + e * block[5 * step] + g * block[7 * step],
		d * block[1 * step] - g * block[3 * step] - b * block[5 * step] - e * block[7 * step],
		e * block[1 * step] - b * block[3 * step] + g * block[5 * step] + d * block[7 * step],
		g * block[1 * step] - e * block[3 * step] + d * block[5 * step] - b * block[7 * step]};
	const float theta[4] = {
		a * (block[0 * step] + block[4 * step]),
		alpha[0] + alpha[3],
		alpha[1] - alpha[2],
		a * (block[0 * step] - block[4 * step])};
	const float gamma[4] = {theta[0] + theta[1], theta[3] + theta[2], theta[3] - theta[2], theta[0] - theta[1]};
	block[0 * step] = gamma[0] + beta[0];
	block[1 * step] = gamma[1] + beta[1];
	block[2 * step] = gamma[2] + beta[2];
	block[3 * step] = gamma[3] + beta[3];
	block[4 * step] = gamma[3] - beta[3];
	block[5 * step] = gamma[2] - beta[2];
	block[6 * step] = gamma[1] - beta[1];
	block[7 * step] = gamma[0] - beta[0];
}

static void exr_idct (float *block)
{
	for (int i = 0; i < 8; ++i)
		exr_idct_1d (block + i, 8);
	for (int i = 0; i < 8; ++i)
		exr_idct_1d (block + i * 8, 1);
}

static void exr_yuv_to_rgb (float y, float u, float v, float *r, float *g, float *b)
{
	*r = y + 1.5747f * v;
	*g = y - 0.1873f * u - 0.4682f * v;
	*b = y + 1.8556f * u;
}

static float exr_to_linear (float value)
{
	const float magnitude = fabsf (value);
	if (magnitude <= 1.f)
		return copysignf (powf (magnitude, 2.2f), value);
	return copysignf (expf (2.2f * (magnitude - 1.f)), value);
}

static void exr_ac_uncompress (const int16_t *ac, int ac_count, int *at, float *block)
{
	int n = 1;
	while (n < 64 && *at < ac_count)
	{
		const uint16_t value = (uint16_t)ac[(*at)++];
		if (value == 0xff00)
			n = 64;
		else if ((value >> 8) == 0xff)
			n += value & 0xff;
		else
		{
			block[exr_zigzag[n]] = exr_half_to_float (value);
			++n;
		}
	}
}

static int exr_dwa_block (const exr_image_t *image, const unsigned char *src, size_t src_size,
	int lines, unsigned char *pixels, int row0, char *error, size_t error_size)
{
	const int width = (int)image->width;
	if (image->channel_count < 1 || image->channel_count > 4)
		return exr_fail (error, error_size, "EXR DWA has an unexpected channel count");
	int color_channels = 1, alpha_channel = -1;
	for (int c = 0; c < image->channel_count; ++c)
	{
		const char *name = image->channels[c].name;
		if (exr_name_is (name, "A"))
			alpha_channel = c;
	}
	for (int c = 0; c < image->channel_count; ++c)
		if (exr_name_is (image->channels[c].name, "R") || exr_name_is (image->channels[c].name, "G") ||
			exr_name_is (image->channels[c].name, "B"))
		{
			color_channels = 3;
			break;
		}
	if (src_size < 88 || exr_rd64 (src) != 2)
		return exr_fail (error, error_size, "EXR DWA block is damaged");

	const uint64_t low_uncompressed = exr_rd64 (src + 8);
	const uint64_t low_size = exr_rd64 (src + 16);
	const uint64_t ac_size = exr_rd64 (src + 24);
	const uint64_t dc_size = exr_rd64 (src + 32);
	const uint64_t rle_compressed = exr_rd64 (src + 40);
	const uint64_t rle_uncompressed = exr_rd64 (src + 48);
	const uint64_t rle_raw_size = exr_rd64 (src + 56);
	const uint64_t ac_count = exr_rd64 (src + 64);
	const uint64_t dc_count = exr_rd64 (src + 72);
	const uint64_t ac_compression = exr_rd64 (src + 80);
	if (low_size > src_size || ac_size > src_size || dc_size > src_size || rle_compressed > src_size ||
		low_uncompressed > src_size || ac_count > 0x7fffffff || dc_count > 0x7fffffff)
		return exr_fail (error, error_size, "EXR DWA sizes are damaged");
	if (ac_compression > 1)
		return exr_fail (error, error_size, "EXR DWA uses an unknown AC compression");

	const uint16_t skip = exr_rd16 (src + 88);
	if (skip < 2 || (uint64_t)src_size < 88ull + skip + low_size + ac_size + dc_size + rle_compressed)
		return exr_fail (error, error_size, "EXR DWA block is truncated");
	const unsigned char *at = src + 88 + skip + low_size;
	const unsigned char *ac_data = at;
	at += ac_size;
	const unsigned char *dc_data = at;
	at += dc_size;
	const unsigned char *rle_data = at;

	const int dc_w = (width + 7) >> 3;
	const int dc_h = (lines + 7) >> 3;
	if (dc_count != (uint64_t)dc_w * (uint64_t)dc_h * (uint64_t)color_channels)
		return exr_fail (error, error_size, "EXR DWA DC block has the wrong size");
	if (ac_count > (uint64_t)3 * (uint64_t)width * (uint64_t)lines)
		return exr_fail (error, error_size, "EXR DWA AC block has the wrong size");

	int16_t *ac = NULL;
	if (ac_count)
	{
		ac = malloc ((size_t)ac_count * sizeof (*ac));
		if (!ac)
			return exr_fail (error, error_size, "Out of memory reading an EXR");
		if (ac_compression == 0)
		{
			if (!exr_huffman_unpack (ac_data, (size_t)ac_size, ac, (int)ac_count))
			{ free (ac); return exr_fail (error, error_size, "EXR DWA Huffman data is damaged"); }
		}
		else if (!exr_inflate (ac_data, (size_t)ac_size, (unsigned char *)ac, (size_t)ac_count * 2))
		{ free (ac); return exr_fail (error, error_size, "EXR DWA AC data is damaged"); }
	}

	uint16_t *dc = malloc ((size_t)(dc_count ? dc_count : 1) * sizeof (*dc));
	unsigned char *dc_temp = malloc ((size_t)(dc_count ? dc_count : 1) * 2);
	unsigned char *rle = NULL, *rle_raw = NULL;
	if (!dc || !dc_temp)
	{ free (ac); free (dc); free (dc_temp); return exr_fail (error, error_size, "Out of memory reading an EXR"); }
	if (!exr_inflate (dc_data, (size_t)dc_size, dc_temp, (size_t)dc_count * 2))
	{ free (ac); free (dc); free (dc_temp); return exr_fail (error, error_size, "EXR DWA DC data is damaged"); }
	exr_predictor (dc_temp, (size_t)dc_count * 2);
	for (uint64_t i = 0; i < dc_count; ++i)
		dc[i] = (uint16_t)((uint16_t)dc_temp[i] | ((uint16_t)dc_temp[dc_count + i] << 8));

	int have_alpha = 0;
	const uint64_t rle_limit = (uint64_t)width * (uint64_t)lines * 16 + 65536;
	if (rle_raw_size > rle_limit || rle_uncompressed > rle_limit)
	{ free (ac); free (dc); free (dc_temp); return exr_fail (error, error_size, "EXR DWA alpha block is too large"); }
	if (alpha_channel >= 0 && rle_raw_size > 0 && rle_compressed > 0 && rle_uncompressed > 0)
	{
		if ((uint64_t)2 * width * lines > rle_raw_size)
		{ free (ac); free (dc); free (dc_temp); return exr_fail (error, error_size, "EXR DWA alpha block is damaged"); }
		rle = malloc ((size_t)rle_uncompressed);
		rle_raw = malloc ((size_t)rle_raw_size);
		if (!rle || !rle_raw || !exr_inflate (rle_data, (size_t)rle_compressed, rle, (size_t)rle_uncompressed) ||
			!exr_rle (rle_raw, (size_t)rle_raw_size, rle, (size_t)rle_uncompressed))
		{
			free (ac); free (dc); free (dc_temp); free (rle); free (rle_raw);
			return exr_fail (error, error_size, "EXR DWA alpha data is damaged");
		}
		have_alpha = 1;
	}

	const int half = image->channels[0].type == EXR_HALF;
	if (!half && image->channels[0].type != EXR_FLOAT)
	{ free (ac); free (dc); free (dc_temp); free (rle); free (rle_raw); return exr_fail (error, error_size, "EXR DWA UINT channels are not supported"); }
	int ac_at = 0;
	for (int y = 0; y < lines; y += 8)
	{
		for (int x = 0; x < width; x += 8)
		{
			const int block_w = width - x < 8 ? width - x : 8;
			const int block_h = lines - y < 8 ? lines - y : 8;
			float planes[3][64];
			memset (planes, 0, sizeof (planes));
			for (int component = 0; component < color_channels; ++component)
			{
				const size_t index = (size_t)(x >> 3) + (size_t)(y >> 3) * dc_w +
					(size_t)dc_w * dc_h * component;
				planes[component][0] = exr_half_to_float (dc[index]);
				exr_ac_uncompress (ac, (int)ac_count, &ac_at, planes[component]);
				exr_idct (planes[component]);
			}
			for (int by = 0; by < block_h; ++by)
			{
				const int row = row0 + y + by;
				if (row < 0 || row >= (int)image->height)
					continue;
				unsigned char *dst = pixels + ((size_t)row * image->width + x) * 4;
				for (int bx = 0; bx < block_w; ++bx, dst += 4)
				{
					const int index = bx + by * 8;
					float r, g, b;
					if (color_channels == 3)
					{
						/* DWA stores the channels in their file order, which is B, G, R. */
						exr_yuv_to_rgb (planes[0][index], planes[1][index], planes[2][index], &r, &g, &b);
						r = exr_to_linear (r);
						g = exr_to_linear (g);
						b = exr_to_linear (b);
					}
					else
						r = g = b = exr_to_linear (planes[0][index]);
					r = r < 0 ? 0 : r > 1 ? 1 : r;
					g = g < 0 ? 0 : g > 1 ? 1 : g;
					b = b < 0 ? 0 : b > 1 ? 1 : b;
					dst[0] = (unsigned char)(r * 255.f + .5f);
					dst[1] = (unsigned char)(g * 255.f + .5f);
					dst[2] = (unsigned char)(b * 255.f + .5f);
					if (alpha_channel >= 0)
					{
						float a = 1.f;
						if (have_alpha)
						{
							const size_t pixel = (size_t)(row - row0) * width + x + bx;
							const uint16_t bits = (uint16_t)(rle_raw[pixel] |
								(rle_raw[rle_raw_size / 2 + pixel] << 8));
							a = exr_half_to_float (bits);
						}
						dst[3] = (unsigned char)((a < 0 ? 0 : a > 1 ? 1 : a) * 255.f + .5f);
					}
					else
						dst[3] = 255;
				}
			}
		}
	}

	free (ac); free (dc); free (dc_temp); free (rle); free (rle_raw);
	return 1;
}

/* ------------------------------ Assembling ------------------------------ */

static int exr_name_is (const char *name, const char *wanted)
{
	const size_t length = strlen (name), wanted_length = strlen (wanted);
	return length == wanted_length && !strcmp (name, wanted) ? 1 :
		length > wanted_length && name[length - wanted_length - 1] == '.' &&
		!strcmp (name + length - wanted_length, wanted);
}

static unsigned char exr_byte (float value)
{
	if (!(value > 0.f))
		return 0;
	if (value >= 1.f)
		return 255;
	return (unsigned char)(value * 255.f + .5f);
}

static void exr_write_pixel (const exr_image_t *image, const unsigned char *row,
	int channel_index[4], int channel_count, int x, unsigned char *pixel)
{
	float value[4] = {0.f, 0.f, 0.f, 1.f};
	size_t offset = 0;
	for (int c = 0; c < channel_count; ++c)
	{
		const uint32_t bpp = image->bpp[c];
		for (int target = 0; target < 4; ++target)
			if (channel_index[target] == c)
				value[target] = exr_sample (row + offset + (size_t)x * bpp, image->channels[c].type);
		offset += (size_t)image->width * bpp;
	}
	pixel[0] = exr_byte (value[0]);
	pixel[1] = exr_byte (value[1]);
	pixel[2] = exr_byte (value[2]);
	pixel[3] = exr_byte (value[3]);
}

static int exr_scatter (const exr_image_t *image, const unsigned char *block, int lines,
	int row0, unsigned char *pixels)
{
	int channel_index[4] = {-1, -1, -1, -1};
	int y_index = -1;
	for (int c = 0; c < image->channel_count; ++c)
	{
		const char *name = image->channels[c].name;
		if (exr_name_is (name, "R")) channel_index[0] = c;
		else if (exr_name_is (name, "G")) channel_index[1] = c;
		else if (exr_name_is (name, "B")) channel_index[2] = c;
		else if (exr_name_is (name, "A")) channel_index[3] = c;
		else if (exr_name_is (name, "Y")) y_index = c;
	}
	const int luminance = channel_index[0] < 0 && channel_index[1] < 0 && channel_index[2] < 0 && y_index >= 0;
	for (int line = 0; line < lines; ++line)
	{
		const int row = row0 + line;
		if (row < 0 || row >= (int)image->height)
			continue;
		const unsigned char *source = block + (size_t)line * image->line_bytes;
		unsigned char *pixel = pixels + (size_t)row * image->width * 4;
		if (luminance)
		{
			size_t offset = 0;
			for (int c = 0; c < image->channel_count; ++c)
			{
				if (c == y_index)
				{
					for (uint32_t x = 0; x < image->width; ++x)
					{
						const float value = exr_sample (source + offset + (size_t)x * image->bpp[c],
							image->channels[c].type);
						pixel[x * 4 + 0] = pixel[x * 4 + 1] = pixel[x * 4 + 2] = exr_byte (value);
						pixel[x * 4 + 3] = 255;
					}
					break;
				}
				offset += (size_t)image->width * image->bpp[c];
			}
			/* Dedicated alpha, if the file has one beside Y. */
			if (channel_index[3] >= 0)
			{
				size_t alpha_offset = 0;
				for (int c = 0; c < channel_index[3]; ++c)
					alpha_offset += (size_t)image->width * image->bpp[c];
				for (uint32_t x = 0; x < image->width; ++x)
					pixel[x * 4 + 3] = exr_byte (exr_sample (source + alpha_offset + (size_t)x * image->bpp[channel_index[3]],
						image->channels[channel_index[3]].type));
			}
			continue;
		}
		for (uint32_t x = 0; x < image->width; ++x)
			exr_write_pixel (image, source, channel_index, image->channel_count, (int)x, pixel + x * 4);
	}
	return 1;
}

unsigned char *EXR_Decode (const unsigned char *data, size_t size, int *width, int *height,
	char *error, size_t error_size)
{
	exr_image_t image;
	if (!exr_parse (&image, data, size, error, error_size))
		return NULL;
	const size_t pixel_bytes = (size_t)image.width * image.height * 4;
	unsigned char *pixels = calloc (pixel_bytes, 1);
	if (!pixels)
	{
		exr_fail (error, error_size, "Out of memory reading an EXR");
		return NULL;
	}
	unsigned char *block = NULL;
	for (int chunk = 0; chunk < image.chunks; ++chunk)
	{
		const uint64_t offset = exr_rd64 (data + image.chunk_table + (size_t)chunk * 8);
		if (offset > size || size - (size_t)offset < 8)
		{ free (block); free (pixels); exr_fail (error, error_size, "EXR chunk table points past the file"); return NULL; }
		const int32_t chunk_y = (int32_t)exr_rd32 (data + offset);
		const uint32_t chunk_size = exr_rd32 (data + offset + 4);
		if (chunk_y < image.y_min || chunk_y > image.y_max || chunk_size > size - (size_t)offset - 8)
		{ free (block); free (pixels); exr_fail (error, error_size, "EXR chunk is damaged"); return NULL; }
		const unsigned char *chunk_data = data + offset + 8;
		const int64_t last_line = (int64_t)chunk_y + image.scan_lines - 1;
		const int lines = last_line <= image.y_max ? image.scan_lines : image.y_max - chunk_y + 1;
		const int row = chunk_y - image.y_min;
		if (image.compression == EXR_DWAA || image.compression == EXR_DWAB)
		{
			if (!exr_dwa_block (&image, chunk_data, chunk_size, lines, pixels, row, error, error_size))
			{ free (block); free (pixels); return NULL; }
			continue;
		}
		const size_t needed = (size_t)lines * image.line_bytes;
		block = realloc (block, needed);
		if (!block)
		{ free (pixels); exr_fail (error, error_size, "Out of memory reading an EXR"); return NULL; }
		if (!exr_unpack (&image, chunk_data, chunk_size, block, needed))
		{ free (block); free (pixels); exr_fail (error, error_size, "EXR uses a compression this reader does not support"); return NULL; }
		if (!exr_scatter (&image, block, lines, row, pixels))
		{ free (block); free (pixels); exr_fail (error, error_size, "EXR pixels could not be assembled"); return NULL; }
	}
	free (block);
	*width = (int)image.width;
	*height = (int)image.height;
	return pixels;
}
