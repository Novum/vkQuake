/* What texture streaming decides, without Vulkan: how much memory textures may
 * hold, which mip a texture is wanted at, and which textures give up their
 * large mips when not all of it fits. The texture manager (gl_texmgr.c) does
 * what is decided here. */
#ifndef TEXTURE_STREAM_H
#define TEXTURE_STREAM_H

#include <stdbool.h>
#include <stdint.h>

/* A streamed texture never gives up the mips at or below this size. */
#define TEXSTREAM_FLOOR_SIZE 64
/* A texture not drawn for more than this many frames counts as unseen. */
#define TEXSTREAM_GRACE_FRAMES 30

/* How a texture's texels are stored is given as `block`, the texels along the side of a block, and `block_bytes`, the
 * bytes of a block: 1 and 4 for RGBA8, 4 and 16 for BC7 and BC5. */

/* The number of mips of a full chain, as the texture manager makes them: the last is where the shorter side reaches
 * `block`, so that no mip is smaller than a block. 0 for a texture that is smaller than one. */
int TexStream_NumMips (uint32_t width, uint32_t height, int block);
/* Bytes of one mip. A side that is no whole number of blocks has a last block that is partly outside it. */
uint64_t TexStream_LevelBytes (uint32_t width, uint32_t height, int block, int block_bytes);
/* Bytes of the chain that is left when the `drop` largest mips are left out. */
uint64_t TexStream_ChainBytes (uint32_t width, uint32_t height, int drop, int block, int block_bytes);
/* The most mips a texture may give up: what leaves its longer side at TEXSTREAM_FLOOR_SIZE or below. */
int TexStream_FloorDrop (uint32_t width, uint32_t height, int block);
/* The mips a texture can do without when its longer side is shown across `texels` pixels. */
int TexStream_WantedDrop (uint32_t width, uint32_t height, float texels, int block);

/* Bytes of device memory streamed textures may hold in all.
 *   has_budget: the device says what this process may use (heap_budget) and what it uses (heap_usage)
 *   held: what streamed textures hold of that usage now
 *   forced: a budget the user set, 0 for none
 *   minimum: never less than this (one heap segment) */
uint64_t TexStream_Budget (bool has_budget, uint64_t heap_size, uint64_t heap_budget, uint64_t heap_usage, uint64_t held, uint64_t forced, uint64_t minimum);

typedef struct
{
	uint32_t width, height; /* in full */
	int		 block, block_bytes;
	int		 floor_drop;	/* TexStream_FloorDrop */
	int		 resident_drop; /* mips left out now */
	int		 wanted_drop;	/* TexStream_WantedDrop of where it was last drawn */
	uint32_t age;			/* frames since it was last drawn */
	uint32_t priority;		/* who gets what is left over first: the size it is drawn at */
	int		 target_drop;	/* out: mips it should leave out */
} texstream_item_t;

/* Sets every item's target_drop so that the chains fit in `budget` bytes:
 *  - with room for it, a drawn texture gets what it wants and nothing is taken away;
 *  - short of room, textures not drawn lately go down to their floor, the longest unseen first;
 *  - still short, every drawn texture gives up the same number of mips below what it wants, and what room that
 *    leaves goes to the ones of highest priority, a mip each. */
void TexStream_Plan (texstream_item_t *items, int count, uint64_t budget);

#endif
