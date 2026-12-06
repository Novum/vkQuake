/* Textures stored in blocks, and the files their mips are kept in. */
#include "texture_codec.h"
#include "texture_stream.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* One channel of a BC5 block, which is a BC4 block: two ends and sixteen 3-bit steps between them. */
static void DecodeBC4 (const uint8_t *block, uint8_t out[16])
{
	int values[8] = {block[0], block[1]};
	if (values[0] > values[1])
		for (int i = 1; i < 7; ++i)
			values[i + 1] = ((7 - i) * values[0] + i * values[1]) / 7;
	else
	{
		for (int i = 1; i < 5; ++i)
			values[i + 1] = ((5 - i) * values[0] + i * values[1]) / 5;
		values[6] = 0;
		values[7] = 255;
	}
	uint64_t bits = 0;
	for (int i = 0; i < 6; ++i)
		bits |= (uint64_t)block[2 + i] << (8 * i);
	for (int i = 0; i < 16; ++i)
		out[i] = (uint8_t)values[(bits >> (3 * i)) & 7];
}

static uint8_t *Normals (int width, int height)
{
	uint8_t *rgba = (uint8_t *)malloc ((size_t)width * height * 4);
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			const float nx = 0.6f * sinf (x * 0.21f), ny = 0.6f * cosf (y * 0.17f + x * 0.05f);
			uint8_t	   *texel = rgba + ((size_t)y * width + x) * 4;
			texel[0] = (uint8_t)(nx * 127.5f + 127.5f);
			texel[1] = (uint8_t)(ny * 127.5f + 127.5f);
			texel[2] = (uint8_t)(sqrtf (1 - nx * nx - ny * ny) * 127.5f + 127.5f);
			texel[3] = 255;
		}
	return rgba;
}

static void Sizes (void)
{
	assert (TexCodec_Block (TEXCODEC_RGBA8) == 1 && TexCodec_BlockBytes (TEXCODEC_RGBA8) == 4);
	assert (TexCodec_Block (TEXCODEC_BC7) == 4 && TexCodec_BlockBytes (TEXCODEC_BC7) == 16);
	assert (TexCodec_Block (TEXCODEC_BC5) == 4 && TexCodec_BlockBytes (TEXCODEC_BC5) == 16);
	assert (TexCodec_Rows (TEXCODEC_BC7, 9) == 3 && TexCodec_Rows (TEXCODEC_RGBA8, 9) == 9);
	/* One without a chain is one mip of any size; one with a chain ends where a mip would be smaller than a block. */
	assert (TexCodec_ChainBytes (TEXCODEC_RGBA8, 300, 200, 1, 0) == 300 * 200 * 4);
	assert (TexCodec_ChainBytes (TEXCODEC_RGBA8, 300, 200, 1, 1) == 0);
	assert (TexCodec_ChainBytes (TEXCODEC_RGBA8, 2, 2, 2, 0) == 20);
	assert (TexCodec_ChainBytes (TEXCODEC_BC7, 2048, 2048, 10, 0) == TexStream_ChainBytes (2048, 2048, 0, 4, 16));
	assert (TexCodec_ChainBytes (TEXCODEC_BC5, 8, 8, 2, 1) == 16);
	assert (TexCodec_ChainBytes (TEXCODEC_BC5, 8, 8, 2, 2) == 0);
}

/* The two channels of a normal map come back within what eight values a block allow. */
static void NormalMap (void)
{
	const int width = 64, height = 32;
	uint8_t	 *rgba = Normals (width, height), *blocks = (uint8_t *)malloc ((size_t)width * height);
	TexCodec_EncodeRows (TEXCODEC_BC5, rgba, width, height, 0, height / 4, blocks);
	double squares = 0;
	for (int row = 0; row < height / 4; ++row)
		for (int column = 0; column < width / 4; ++column)
			for (int channel = 0; channel < 2; ++channel)
			{
				uint8_t texels[16];
				DecodeBC4 (blocks + ((size_t)row * (width / 4) + column) * 16 + channel * 8, texels);
				for (int i = 0; i < 16; ++i)
				{
					const int was = rgba[((size_t)(row * 4 + i / 4) * width + column * 4 + i % 4) * 4 + channel];
					squares += (double)(was - texels[i]) * (was - texels[i]);
					assert (abs (was - texels[i]) <= 12);
				}
			}
	/* Over 40 dB */
	assert (squares / (width * height * 2) < 6.5);
	free (blocks);
	free (rgba);
}

/* Rows encoded apart, as several threads do it, are the rows encoded together; and nothing outside the mip is read:
 * a mip that is no whole number of blocks is the same as one that repeats its edge to the next block. */
static void Rows (texcodec_t codec)
{
	const int width = 22, height = 13, wide = 24, high = 16;
	uint8_t	 *whole = Normals (wide, high), *rgba = (uint8_t *)malloc ((size_t)width * height * 4);
	for (int y = 0; y < high; ++y)
		for (int x = 0; x < wide; ++x)
		{
			const int from_x = x < width ? x : width - 1, from_y = y < height ? y : height - 1;
			uint8_t	 *texel = whole + ((size_t)y * wide + x) * 4;
			memcpy (texel, whole + ((size_t)from_y * wide + from_x) * 4, 4);
			texel[3] = (uint8_t)(from_x * 11 + from_y); /* alpha too, for BC7 */
			memcpy (whole + ((size_t)y * wide + x) * 4, texel, 4);
			if (x < width && y < height) memcpy (rgba + ((size_t)y * width + x) * 4, texel, 4);
		}
	const size_t bytes = (size_t)TexStream_LevelBytes (width, height, TexCodec_Block (codec), TexCodec_BlockBytes (codec));
	assert (bytes == 6 * 4 * 16);
	assert (bytes == TexStream_LevelBytes (wide, high, 4, 16));
	uint8_t *together = (uint8_t *)calloc (1, bytes), *apart = (uint8_t *)calloc (1, bytes), *padded = (uint8_t *)calloc (1, bytes);
	TexCodec_EncodeRows (codec, rgba, width, height, 0, 4, together);
	TexCodec_EncodeRows (codec, rgba, width, height, 3, 1, apart);
	TexCodec_EncodeRows (codec, rgba, width, height, 0, 2, apart);
	TexCodec_EncodeRows (codec, rgba, width, height, 2, 1, apart);
	TexCodec_EncodeRows (codec, whole, wide, high, 0, 4, padded);
	assert (!memcmp (together, apart, bytes));
	assert (!memcmp (together, padded, bytes));
	/* Something was written to every block */
	static const uint8_t nothing[16];
	for (size_t block = 0; block < bytes / 16; ++block)
		assert (memcmp (together + block * 16, nothing, 16));
	free (together);
	free (apart);
	free (padded);
	free (rgba);
	free (whole);
}

static void Raw (void)
{
	const int width = 5, height = 3;
	uint8_t	 *rgba = Normals (width, height), out[5 * 3 * 4] = {0};
	TexCodec_EncodeRows (TEXCODEC_RGBA8, rgba, width, height, 1, 2, out);
	TexCodec_EncodeRows (TEXCODEC_RGBA8, rgba, width, height, 0, 1, out);
	assert (!memcmp (rgba, out, sizeof (out)));
	free (rgba);
}

static void Files (void)
{
	const texcache_key_t key = {{0x0123456789abcdefull, 0xfedcba9876543210ull}, 123456, 0x42, TEXCODEC_BC7};
	char				 name[96], other[96];
	TexCache_Name (&key, name, sizeof (name));
	assert (!strcmp (name, "0123456789abcdeffedcba9876543210-1e240-42-BC7.qtex"));
	texcache_key_t another = key;
	another.codec = TEXCODEC_BC5;
	TexCache_Name (&another, other, sizeof (other));
	assert (strcmp (name, other));

	/* 16x8 in blocks: 4x2 blocks and 2x1 blocks */
	texcache_header_t header, read;
	TexCache_FillHeader (&header, &key, TEXCODEC_BC7, 32, 16, 16, 8, 2, 7);
	assert (header.chain_bytes == (8 + 2) * 16);
	uint8_t chain[160], back[160];
	for (int i = 0; i < 160; ++i)
		chain[i] = (uint8_t)(i * 7 + 1);
	FILE *file = tmpfile ();
	assert (file);
	assert (TexCache_Write (file, &header, chain));
	assert (TexCache_ReadHeader (file, &key, &read));
	assert (read.source_width == 32 && read.source_height == 16 && read.width == 16 && read.height == 8);
	assert (read.codec == TEXCODEC_BC7 && read.num_mips == 2 && read.alpha_flags == 7);
	assert (TexCache_ReadTail (file, &read, 160, back) && !memcmp (back, chain, 160));
	/* The smallest mip alone, as a worker reads it */
	assert (TexCache_ReadTail (file, &read, 32, back) && !memcmp (back, chain + 128, 32));
	assert (!TexCache_ReadTail (file, &read, 161, back));
	/* Not the file of another image, or of this one stored otherwise */
	assert (!TexCache_ReadHeader (file, &another, &read));
	another = key;
	another.hash[1] ^= 1;
	assert (!TexCache_ReadHeader (file, &another, &read));
	another = key;
	another.flags = 0;
	assert (!TexCache_ReadHeader (file, &another, &read));
	fclose (file);

	/* One that was cut short, and one of another version */
	file = tmpfile ();
	assert (fwrite (&header, sizeof (header), 1, file) == 1 && fwrite (chain, 1, 159, file) == 159);
	assert (!TexCache_ReadHeader (file, &key, &read));
	fclose (file);
	file = tmpfile ();
	header.version = TEXCACHE_VERSION + 1;
	assert (TexCache_Write (file, &header, chain));
	assert (!TexCache_ReadHeader (file, &key, &read));
	fclose (file);
	/* One whose sizes do not go together */
	file = tmpfile ();
	TexCache_FillHeader (&header, &key, TEXCODEC_BC7, 32, 16, 16, 8, 2, 7);
	header.num_mips = 3;
	assert (TexCache_Write (file, &header, chain));
	assert (!TexCache_ReadHeader (file, &key, &read));
	fclose (file);
	file = tmpfile ();
	assert (!TexCache_ReadHeader (file, &key, &read));
	fclose (file);

	/* An image smaller than a block is asked for in blocks and kept as RGBA8 */
	file = tmpfile ();
	TexCache_FillHeader (&header, &key, TEXCODEC_RGBA8, 2, 2, 2, 2, 2, 0);
	assert (header.chain_bytes == 20);
	assert (TexCache_Write (file, &header, chain));
	assert (TexCache_ReadHeader (file, &key, &read) && read.codec == TEXCODEC_RGBA8 && read.key.codec == TEXCODEC_BC7);
	assert (TexCache_ReadTail (file, &read, 4, back) && !memcmp (back, chain + 16, 4));
	fclose (file);
}

int main (void)
{
	TexCodec_Init ();
	Sizes ();
	NormalMap ();
	Rows (TEXCODEC_BC7);
	Rows (TEXCODEC_BC5);
	Raw ();
	Files ();
	return 0;
}
