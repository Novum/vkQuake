/* How the mips of an image file's texture are stored for the GPU, and how they are kept in a file once made, without
 * Vulkan. The texture manager (gl_texmgr.c) decides which textures are stored how and where the files are. */
#ifndef TEXTURE_CODEC_H
#define TEXTURE_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum
{
	TEXCODEC_RGBA8, /* as decoded: four bytes a texel */
	TEXCODEC_BC7,	/* colour with or without alpha: blocks of 4x4 texels in 16 bytes */
	TEXCODEC_BC5,	/* the red and green of a normal map, each on its own: blocks of 4x4 texels in 16 bytes */
	TEXCODEC_COUNT
} texcodec_t;

/* The texels along the side of a block, and the bytes of one: what texture_stream.h counts with. */
int			TexCodec_Block (texcodec_t codec);
int			TexCodec_BlockBytes (texcodec_t codec);
const char *TexCodec_Name (texcodec_t codec);
/* The rows of blocks of a mip of this height. */
int			TexCodec_Rows (texcodec_t codec, int height);
/* Bytes of the mips from `drop` down of a chain of `num_mips`. */
uint64_t	TexCodec_ChainBytes (texcodec_t codec, uint32_t width, uint32_t height, int num_mips, int drop);

/* Once, before anything is encoded, by one thread. */
void TexCodec_Init (void);
/* `rows` rows of blocks of one mip, from `first_row`, out of its RGBA texels. `out` is where the mip's first block
 * goes: rows may be encoded by several threads at once. A block that reaches past the mip's edge repeats the edge. */
void TexCodec_EncodeRows (texcodec_t codec, const uint8_t *rgba, int width, int height, int first_row, int rows, uint8_t *out);

/* Another number whenever the same key would give other bytes: an encoder's settings, how mips are made. */
#define TEXCACHE_VERSION 1

/* What a file of mips is the mips of. */
typedef struct
{
	uint64_t hash[2];	/* of the image file's bytes */
	uint64_t file_size; /* of the image file */
	uint32_t flags;		/* the texture flags that change its texels */
	uint32_t codec;		/* the one asked for */
} texcache_key_t;

typedef struct
{
	char		   magic[8];
	uint32_t	   version, header_bytes;
	texcache_key_t key;
	uint32_t	   codec; /* of the mips: RGBA8 for an image smaller than a block of the one asked for */
	uint32_t	   source_width, source_height;
	uint32_t	   width, height; /* of the largest mip */
	uint32_t	   num_mips;
	uint32_t	   alpha_flags;
	uint32_t	   unused;
	uint64_t	   chain_bytes; /* all mips, the largest first, follow the header */
} texcache_header_t;

/* The name of the file for a key, without a folder. */
void TexCache_Name (const texcache_key_t *key, char *name, size_t size);
void TexCache_FillHeader (
	texcache_header_t *header, const texcache_key_t *key, texcodec_t codec, uint32_t source_width, uint32_t source_height, uint32_t width, uint32_t height,
	int num_mips, uint32_t alpha_flags);
/* `chain` is every mip, the largest first. False when not all of it could be written. */
bool TexCache_Write (FILE *file, const texcache_header_t *header, const uint8_t *chain);
/* False unless the file is whole and is of this key as this version writes it. */
bool TexCache_ReadHeader (FILE *file, const texcache_key_t *key, texcache_header_t *header);
/* The last `bytes` of the chain, which are its smallest mips. */
bool TexCache_ReadTail (FILE *file, const texcache_header_t *header, uint64_t bytes, uint8_t *out);

#endif
