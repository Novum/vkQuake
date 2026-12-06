#include "texture_codec.h"
#include "texture_stream.h"
#include <string.h>

#include "bc7enc.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#include "stb_dxt.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static const struct
{
	int			block, block_bytes;
	const char *name;
} codecs[TEXCODEC_COUNT] = {{1, 4, "RGBA8"}, {4, 16, "BC7"}, {4, 16, "BC5"}};

int TexCodec_Block (texcodec_t codec)
{
	return codecs[codec].block;
}

int TexCodec_BlockBytes (texcodec_t codec)
{
	return codecs[codec].block_bytes;
}

const char *TexCodec_Name (texcodec_t codec)
{
	return codecs[codec].name;
}

int TexCodec_Rows (texcodec_t codec, int height)
{
	return (height + codecs[codec].block - 1) / codecs[codec].block;
}

uint64_t TexCodec_ChainBytes (texcodec_t codec, uint32_t width, uint32_t height, int num_mips, int drop)
{
	if (drop >= num_mips)
		return 0;
	/* One that has no chain is its one mip whatever its size */
	if (num_mips == 1)
		return TexStream_LevelBytes (width, height, codecs[codec].block, codecs[codec].block_bytes);
	return TexStream_ChainBytes (width, height, drop, codecs[codec].block, codecs[codec].block_bytes);
}

static bc7enc_compress_block_params bc7_params;

void TexCodec_Init (void)
{
	bc7enc_compress_block_init ();
	/* Measured on 2048x2048 base colour and ORM maps, one thread: 5 to 23 megapixels a second with 16 partitions tried
	 * against 24 to 38 with none, which leaves a block of two distinct colours visibly wrong. All 64 partitions and
	 * the higher levels cost up to twice the time for under half a decibel. The weights are the same for every
	 * channel: an ORM map's are three unrelated quantities, and nothing here is in a perceptual space. */
	memset (&bc7_params, 0, sizeof (bc7_params));
	bc7_params.m_max_partitions_mode = 16;
	bc7_params.m_weights[0] = bc7_params.m_weights[1] = bc7_params.m_weights[2] = bc7_params.m_weights[3] = 1;
	bc7_params.m_uber_level = 0;
	bc7_params.m_perceptual = BC7ENC_FALSE;
	bc7_params.m_try_least_squares = BC7ENC_TRUE;
	bc7_params.m_mode_partition_estimation_filterbank = BC7ENC_TRUE;
	bc7_params.m_use_mode5_for_alpha = BC7ENC_TRUE;
	bc7_params.m_use_mode7_for_alpha = BC7ENC_TRUE;
}

void TexCodec_EncodeRows (texcodec_t codec, const uint8_t *rgba, int width, int height, int first_row, int rows, uint8_t *out)
{
	if (codec == TEXCODEC_RGBA8)
	{
		memcpy (out + (size_t)first_row * width * 4, rgba + (size_t)first_row * width * 4, (size_t)rows * width * 4);
		return;
	}
	const int across = (width + 3) / 4;
	for (int row = first_row; row < first_row + rows; ++row)
	{
		uint8_t *block = out + ((size_t)row * across) * 16;
		for (int column = 0; column < across; ++column, block += 16)
		{
			uint8_t texels[16 * 4];
			for (int y = 0; y < 4; ++y)
			{
				const int	   from_y = row * 4 + y < height ? row * 4 + y : height - 1;
				const uint8_t *from = rgba + ((size_t)from_y * width + column * 4) * 4;
				if (column * 4 + 4 <= width)
					memcpy (texels + y * 16, from, 16);
				else
					for (int x = 0; x < 4; ++x)
						memcpy (texels + (y * 4 + x) * 4, from + (column * 4 + x < width ? x : width - 1 - column * 4) * 4, 4);
			}
			if (codec == TEXCODEC_BC7)
				bc7enc_compress_block (block, texels, &bc7_params);
			else
			{
				uint8_t two[16 * 2];
				for (int i = 0; i < 16; ++i)
				{
					two[i * 2] = texels[i * 4];
					two[i * 2 + 1] = texels[i * 4 + 1];
				}
				stb_compress_bc5_block (block, two);
			}
		}
	}
}

static const char texcache_magic[8] = {'Q', 'V', 'R', 'T', 'E', 'X', '\r', '\n'};

void TexCache_Name (const texcache_key_t *key, char *name, size_t size)
{
	snprintf (
		name, size, "%016llx%016llx-%llx-%x-%s.qtex", (unsigned long long)key->hash[0], (unsigned long long)key->hash[1], (unsigned long long)key->file_size,
		(unsigned)key->flags, key->codec < TEXCODEC_COUNT ? codecs[key->codec].name : "none");
}

void TexCache_FillHeader (
	texcache_header_t *header, const texcache_key_t *key, texcodec_t codec, uint32_t source_width, uint32_t source_height, uint32_t width, uint32_t height,
	int num_mips, uint32_t alpha_flags)
{
	memset (header, 0, sizeof (*header));
	memcpy (header->magic, texcache_magic, sizeof (header->magic));
	header->version = TEXCACHE_VERSION;
	header->header_bytes = sizeof (*header);
	header->key = *key;
	header->codec = codec;
	header->source_width = source_width;
	header->source_height = source_height;
	header->width = width;
	header->height = height;
	header->num_mips = (uint32_t)num_mips;
	header->alpha_flags = alpha_flags;
	header->chain_bytes = TexCodec_ChainBytes (codec, width, height, num_mips, 0);
}

bool TexCache_Write (FILE *file, const texcache_header_t *header, const uint8_t *chain)
{
	return fwrite (header, sizeof (*header), 1, file) == 1 && fwrite (chain, 1, (size_t)header->chain_bytes, file) == (size_t)header->chain_bytes &&
		   fflush (file) == 0;
}

bool TexCache_ReadHeader (FILE *file, const texcache_key_t *key, texcache_header_t *header)
{
	if (fseek (file, 0, SEEK_SET) || fread (header, sizeof (*header), 1, file) != 1)
		return false;
	if (memcmp (header->magic, texcache_magic, sizeof (header->magic)) || header->version != TEXCACHE_VERSION || header->header_bytes != sizeof (*header))
		return false;
	if (header->key.hash[0] != key->hash[0] || header->key.hash[1] != key->hash[1] || header->key.file_size != key->file_size ||
		header->key.flags != key->flags || header->key.codec != key->codec)
		return false;
	if (header->codec >= TEXCODEC_COUNT || !header->width || !header->height || header->width > 65536 || header->height > 65536)
		return false;
	const int block = codecs[header->codec].block;
	if (header->num_mips != 1 && (int)header->num_mips != TexStream_NumMips (header->width, header->height, block))
		return false;
	if (header->width < (uint32_t)block || header->height < (uint32_t)block)
		return false;
	if (header->chain_bytes != TexCodec_ChainBytes ((texcodec_t)header->codec, header->width, header->height, (int)header->num_mips, 0))
		return false;
	/* One that was cut short is no use: a mip is read from where it should be without looking at it */
	if (fseek (file, 0, SEEK_END))
		return false;
	return (uint64_t)ftell (file) == sizeof (*header) + header->chain_bytes;
}

bool TexCache_ReadTail (FILE *file, const texcache_header_t *header, uint64_t bytes, uint8_t *out)
{
	if (bytes > header->chain_bytes)
		return false;
	if (fseek (file, (long)(sizeof (*header) + header->chain_bytes - bytes), SEEK_SET))
		return false;
	return fread (out, 1, (size_t)bytes, file) == (size_t)bytes;
}
