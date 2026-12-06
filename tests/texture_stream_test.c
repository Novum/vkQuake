/* What texture streaming decides: budgets, wanted mips, and who gives way. */
#include "texture_stream.h"
#include <assert.h>
#include <stdio.h>

#define MB ((uint64_t)1 << 20)

static uint64_t Sum (const texstream_item_t *items, int count)
{
	uint64_t sum = 0;
	for (int i = 0; i < count; ++i)
		sum += TexStream_ChainBytes (items[i].width, items[i].height, items[i].target_drop, items[i].block, items[i].block_bytes);
	return sum;
}

static texstream_item_t Item (uint32_t size, int resident, int wanted, uint32_t age)
{
	texstream_item_t item = {size, size, 1, 4, TexStream_FloorDrop (size, size, 1), resident, wanted, age, 0, -1};
	return item;
}

static void Chains (void)
{
	assert (TexStream_NumMips (2048, 2048, 1) == 12);
	assert (TexStream_NumMips (1, 1, 1) == 1);
	/* The chain ends where the shorter side reaches 1. */
	assert (TexStream_NumMips (256, 1024, 1) == 9);
	assert (TexStream_ChainBytes (1, 1, 0, 1, 4) == 4);
	assert (TexStream_ChainBytes (2, 2, 0, 1, 4) == 16 + 4);
	assert (TexStream_ChainBytes (2, 2, 1, 1, 4) == 4);
	assert (TexStream_ChainBytes (2048, 2048, 0, 1, 4) == 22369620);
	assert (TexStream_ChainBytes (2048, 2048, 1, 1, 4) == 22369620 - 2048 * 2048 * 4);
	assert (TexStream_ChainBytes (256, 1024, 0, 1, 4) == 4 * (256 * 1024 + 128 * 512 + 64 * 256 + 32 * 128 + 16 * 64 + 8 * 32 + 4 * 16 + 2 * 8 + 1 * 4));

	assert (TexStream_FloorDrop (2048, 2048, 1) == 5);
	assert (TexStream_FloorDrop (64, 64, 1) == 0);
	assert (TexStream_FloorDrop (128, 64, 1) == 1);
	assert (TexStream_FloorDrop (1, 1, 1) == 0);
	/* Never past the last mip: 4096x2 has two. */
	assert (TexStream_FloorDrop (4096, 2, 1) == 1);
}

/* Textures stored in blocks of 4x4 texels in 16 bytes: a byte a texel, and no mip smaller than a block. */
static void Blocks (void)
{
	assert (TexStream_NumMips (2048, 2048, 4) == 10);
	assert (TexStream_NumMips (4, 4, 4) == 1);
	assert (TexStream_NumMips (256, 1024, 4) == 7);
	/* Smaller than a block: it cannot be stored so. */
	assert (TexStream_NumMips (2, 64, 4) == 0);
	assert (TexStream_LevelBytes (4, 4, 4, 16) == 16);
	assert (TexStream_LevelBytes (2048, 2048, 4, 16) == 2048 * 2048);
	/* A side that is no whole number of blocks has a block that is partly outside. */
	assert (TexStream_LevelBytes (6, 9, 4, 16) == 2 * 3 * 16);
	assert (TexStream_LevelBytes (6, 9, 1, 4) == 6 * 9 * 4);
	assert (TexStream_ChainBytes (8, 8, 0, 4, 16) == 64 + 16);
	assert (TexStream_ChainBytes (8, 8, 1, 4, 16) == 16);
	assert (TexStream_ChainBytes (8, 8, 2, 4, 16) == 0);
	/* 2048 down to 4: a quarter of the RGBA8 chain but for its two smallest mips. */
	assert (TexStream_ChainBytes (2048, 2048, 0, 4, 16) == (22369620 - 4 - 16) / 4);
	/* 1000 is 250 blocks, 500 is 125, 250 is 63 with half of one outside. */
	assert (TexStream_ChainBytes (1000, 1000, 0, 4, 16) == 16 * (250 * 250 + 125 * 125 + 63 * 63 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2));
	assert (TexStream_FloorDrop (2048, 2048, 4) == 5);
	assert (TexStream_FloorDrop (4, 4, 4) == 0);
	/* Never past the last mip, which is where the shorter side is a block: 4096x8 has two. */
	assert (TexStream_FloorDrop (4096, 8, 4) == 1);
	assert (TexStream_WantedDrop (2048, 2048, 300, 4) == 2);
	assert (TexStream_WantedDrop (4096, 8, 1, 4) == 1);

	/* A plan counts each texture as it is stored: four in blocks fit where one of the same size as RGBA8 does. */
	texstream_item_t items[5];
	for (int i = 0; i < 5; ++i)
	{
		items[i] = Item (2048, 5, 0, 0);
		if (i)
		{
			items[i].block = 4;
			items[i].block_bytes = 16;
		}
		items[i].priority = 100 - i;
	}
	const uint64_t rgba = TexStream_ChainBytes (2048, 2048, 0, 1, 4), blocks = TexStream_ChainBytes (2048, 2048, 0, 4, 16);
	TexStream_Plan (items, 5, rgba + 4 * blocks);
	for (int i = 0; i < 5; ++i)
		assert (items[i].target_drop == 0);
	assert (Sum (items, 5) == rgba + 4 * blocks);
	TexStream_Plan (items + 1, 4, rgba);
	assert (Sum (items + 1, 4) <= rgba);
	assert (items[1].target_drop == 0 && items[2].target_drop == 0 && items[3].target_drop == 0);
}

static void Wanted (void)
{
	/* Shown one texel to a pixel or larger: all of it. */
	assert (TexStream_WantedDrop (2048, 2048, 2048, 1) == 0);
	assert (TexStream_WantedDrop (2048, 2048, 5000, 1) == 0);
	/* A mip is left out only while the next still has a texel for every pixel. */
	assert (TexStream_WantedDrop (2048, 2048, 1025, 1) == 0);
	assert (TexStream_WantedDrop (2048, 2048, 1024, 1) == 1);
	assert (TexStream_WantedDrop (2048, 2048, 300, 1) == 2);
	assert (TexStream_WantedDrop (2048, 2048, 1, 1) == 5);
	assert (TexStream_WantedDrop (2048, 2048, 0, 1) == 5);
	assert (TexStream_WantedDrop (2048, 2048, -3, 1) == 5);
	/* The longer side decides. */
	assert (TexStream_WantedDrop (256, 1024, 512, 1) == 1);
	assert (TexStream_WantedDrop (32, 32, 1, 1) == 0);
}

static void Budgets (void)
{
	const uint64_t segment = 64 * MB;
	/* Set by hand: as said, but never under a segment. */
	assert (TexStream_Budget (true, 16384 * MB, 4000 * MB, 1000 * MB, 0, 512 * MB, segment) == 512 * MB);
	assert (TexStream_Budget (true, 16384 * MB, 4000 * MB, 1000 * MB, 0, 1 * MB, segment) == segment);
	/* From the device: what textures hold, and what is free, less a tenth of the budget. */
	assert (TexStream_Budget (true, 16384 * MB, 4000 * MB, 1000 * MB, 600 * MB, 0, segment) == (600 + 3000 - 400) * MB);
	/* The same whatever share of the usage is textures: holding more does not earn more. */
	assert (TexStream_Budget (true, 16384 * MB, 4000 * MB, 2000 * MB, 1600 * MB, 0, segment) == (1600 + 2000 - 400) * MB);
	/* The reserve is 256 MB at least. */
	assert (TexStream_Budget (true, 16384 * MB, 1000 * MB, 200 * MB, 0, 0, segment) == (800 - 256) * MB);
	/* Another process took the rest: down to the least, never to nothing. */
	assert (TexStream_Budget (true, 16384 * MB, 1000 * MB, 1200 * MB, 100 * MB, 0, segment) == segment);
	/* A device that does not say: half of its memory. */
	assert (TexStream_Budget (false, 8192 * MB, 0, 0, 0, 0, segment) == 4096 * MB);
}

static void Plans (void)
{
	const uint64_t full = TexStream_ChainBytes (2048, 2048, 0, 1, 4);
	{
		/* Room for all: the drawn rise to what they want, the unseen stay, nothing goes down. */
		texstream_item_t items[4] = {Item (2048, 5, 0, 0), Item (2048, 5, 2, 0), Item (2048, 0, 5, 0), Item (2048, 1, 0, 1000)};
		TexStream_Plan (items, 4, 100 * full);
		assert (items[0].target_drop == 0);
		assert (items[1].target_drop == 2);
		assert (items[2].target_drop == 0); /* wants less than it has: kept while there is room */
		assert (items[3].target_drop == 1);
	}
	{
		/* Short of room: the unseen give way, the longest unseen first, and only as many as needed. */
		texstream_item_t items[4] = {Item (2048, 5, 0, 0), Item (2048, 0, 0, 100), Item (2048, 0, 0, 900), Item (2048, 0, 0, 500)};
		TexStream_Plan (items, 4, 3 * full + MB);
		assert (items[0].target_drop == 0);
		assert (items[2].target_drop == 5);
		assert (items[1].target_drop == 0 && items[3].target_drop == 0);
		assert (Sum (items, 4) <= 3 * full + MB);
		TexStream_Plan (items, 4, 2 * full + full / 2);
		assert (items[2].target_drop == 5 && items[3].target_drop == 5 && items[1].target_drop == 0 && items[0].target_drop == 0);
	}
	{
		/* Still short with every unseen one at its floor: the drawn all give up the same number of mips, here one.
		 * With no room left over (four quarters and a sixteenth do not leave a whole mip of any) that is all. */
		texstream_item_t items[5] = {Item (2048, 0, 0, 0), Item (2048, 5, 0, 0), Item (2048, 0, 1, 0), Item (2048, 0, 0, 0), Item (2048, 0, 0, 77)};
		const uint64_t	 budget = 3 * TexStream_ChainBytes (2048, 2048, 1, 1, 4) + TexStream_ChainBytes (2048, 2048, 2, 1, 4) + MB;
		TexStream_Plan (items, 5, budget);
		assert (items[4].target_drop == 5);
		assert (items[0].target_drop == 1 && items[1].target_drop == 1 && items[3].target_drop == 1);
		assert (items[2].target_drop == 2);
		assert (Sum (items, 5) <= budget);
		/* The same plan again from where it led: nothing moves. */
		for (int i = 0; i < 5; ++i)
			items[i].resident_drop = items[i].target_drop;
		TexStream_Plan (items, 5, budget);
		assert (items[0].target_drop == 1 && items[1].target_drop == 1 && items[2].target_drop == 2 && items[3].target_drop == 1 && items[4].target_drop == 5);
	}
	{
		/* What an even step down leaves unused goes to the textures of highest priority, a mip each: here there is
		 * room for one of the three in full beside two a mip down, and it is the one drawn largest. */
		texstream_item_t items[3] = {Item (2048, 0, 0, 0), Item (2048, 0, 0, 0), Item (2048, 0, 0, 0)};
		items[0].priority = 300;
		items[1].priority = 900;
		items[2].priority = 500;
		const uint64_t budget = full + 2 * TexStream_ChainBytes (2048, 2048, 1, 1, 4) + MB;
		TexStream_Plan (items, 3, budget);
		assert (items[0].target_drop == 1 && items[1].target_drop == 0 && items[2].target_drop == 1);
		assert (Sum (items, 3) <= budget);
		/* And it stays so from there. */
		for (int i = 0; i < 3; ++i)
			items[i].resident_drop = items[i].target_drop;
		TexStream_Plan (items, 3, budget);
		assert (items[0].target_drop == 1 && items[1].target_drop == 0 && items[2].target_drop == 1);
	}
	{
		/* A budget under every floor together: all at their floors, and it returns. */
		texstream_item_t items[3] = {Item (2048, 0, 0, 0), Item (1024, 0, 0, 0), Item (64, 0, 0, 0)};
		TexStream_Plan (items, 3, 16);
		assert (items[0].target_drop == 5 && items[1].target_drop == 4 && items[2].target_drop == 0);
	}
	{
		/* A wanted mip past the floor is the floor. */
		texstream_item_t items[1] = {Item (256, 0, 9, 0)};
		TexStream_Plan (items, 1, 16);
		assert (items[0].target_drop == 2);
	}
	TexStream_Plan (NULL, 0, 0);
}

int main (void)
{
	Chains ();
	Blocks ();
	Wanted ();
	Budgets ();
	Plans ();
	puts ("texture streaming: ok");
	return 0;
}
