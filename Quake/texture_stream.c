#include "texture_stream.h"
#include <stdlib.h>

int TexStream_NumMips (uint32_t width, uint32_t height, int block)
{
	int mips = 0;
	while (width >= (uint32_t)block && height >= (uint32_t)block)
	{
		width /= 2;
		height /= 2;
		++mips;
	}
	return mips;
}

uint64_t TexStream_LevelBytes (uint32_t width, uint32_t height, int block, int block_bytes)
{
	return (uint64_t)((width + block - 1) / block) * ((height + block - 1) / block) * block_bytes;
}

uint64_t TexStream_ChainBytes (uint32_t width, uint32_t height, int drop, int block, int block_bytes)
{
	uint64_t bytes = 0;
	for (int level = 0; width >= (uint32_t)block && height >= (uint32_t)block; ++level, width /= 2, height /= 2)
		if (level >= drop) bytes += TexStream_LevelBytes (width, height, block, block_bytes);
	return bytes;
}

int TexStream_FloorDrop (uint32_t width, uint32_t height, int block)
{
	const int most = TexStream_NumMips (width, height, block) - 1;
	uint32_t  longer = width > height ? width : height;
	int		  drop = 0;
	while (drop < most && longer > TEXSTREAM_FLOOR_SIZE)
	{
		longer /= 2;
		++drop;
	}
	return drop;
}

int TexStream_WantedDrop (uint32_t width, uint32_t height, float texels, int block)
{
	const int floor_drop = TexStream_FloorDrop (width, height, block);
	uint32_t  longer = width > height ? width : height;
	int		  drop = 0;
	if (!(texels > 0)) return floor_drop;
	/* The next mip down is enough while it still has a texel for every pixel. */
	while (drop < floor_drop && (float)(longer / 2) >= texels)
	{
		longer /= 2;
		++drop;
	}
	return drop;
}

uint64_t TexStream_Budget (bool has_budget, uint64_t heap_size, uint64_t heap_budget, uint64_t heap_usage, uint64_t held, uint64_t forced, uint64_t minimum)
{
	uint64_t budget;
	if (forced)
		budget = forced;
	else if (has_budget)
	{
		/* What is left for everything else the renderer allocates later: a tenth, and not less than 256 MB. */
		uint64_t	   reserve = heap_budget / 10;
		const uint64_t least = (uint64_t)256 << 20;
		if (reserve < least) reserve = least;
		const uint64_t room = heap_budget > heap_usage ? heap_budget - heap_usage : 0;
		const uint64_t reach = held + room;
		budget = reach > reserve ? reach - reserve : 0;
	}
	else
		budget = heap_size / 2;
	return budget > minimum ? budget : minimum;
}

static uint64_t TexStream_ItemBytes (const texstream_item_t *item, int drop)
{
	return TexStream_ChainBytes (item->width, item->height, drop, item->block, item->block_bytes);
}

static uint64_t TexStream_Sum (const texstream_item_t *items, int count)
{
	uint64_t sum = 0;
	for (int i = 0; i < count; ++i)
		sum += TexStream_ItemBytes (&items[i], items[i].target_drop);
	return sum;
}

static const texstream_item_t *sort_items;

static int TexStream_HighestFirst (const void *a, const void *b)
{
	const uint32_t priority_a = sort_items[*(const int *)a].priority, priority_b = sort_items[*(const int *)b].priority;
	if (priority_a != priority_b) return priority_a > priority_b ? -1 : 1;
	return *(const int *)a - *(const int *)b;
}

static int TexStream_OldestFirst (const void *a, const void *b)
{
	const uint32_t age_a = sort_items[*(const int *)a].age, age_b = sort_items[*(const int *)b].age;
	if (age_a != age_b) return age_a > age_b ? -1 : 1;
	return *(const int *)a - *(const int *)b;
}

void TexStream_Plan (texstream_item_t *items, int count, uint64_t budget)
{
	if (!items || count <= 0) return;
	/* With room: what is drawn gets what it wants, and nothing is taken away. */
	for (int i = 0; i < count; ++i)
	{
		texstream_item_t *item = &items[i];
		if (item->wanted_drop > item->floor_drop) item->wanted_drop = item->floor_drop;
		if (item->wanted_drop < 0) item->wanted_drop = 0;
		const bool seen = item->age <= TEXSTREAM_GRACE_FRAMES;
		item->target_drop = seen && item->wanted_drop < item->resident_drop ? item->wanted_drop : item->resident_drop;
	}
	uint64_t sum = TexStream_Sum (items, count);
	if (sum <= budget) return;

	/* Short of room: the unseen go down to their floor, the longest unseen first. */
	int *order = (int *)malloc ((size_t)count * sizeof (int));
	int	 unseen = 0;
	if (order)
	{
		for (int i = 0; i < count; ++i)
			if (items[i].age > TEXSTREAM_GRACE_FRAMES) order[unseen++] = i;
		sort_items = items;
		qsort (order, (size_t)unseen, sizeof (int), TexStream_OldestFirst);
	}
	for (int k = 0; k < unseen && sum > budget; ++k)
	{
		texstream_item_t *item = &items[order[k]];
		if (item->target_drop >= item->floor_drop) continue;
		sum -= TexStream_ItemBytes (item, item->target_drop);
		item->target_drop = item->floor_drop;
		sum += TexStream_ItemBytes (item, item->target_drop);
	}
	free (order);
	if (sum <= budget) return;
	for (int i = 0; i < count; ++i)
		if (items[i].age > TEXSTREAM_GRACE_FRAMES) items[i].target_drop = items[i].floor_drop;

	/* Still short: what is drawn gives up `bias` mips below what it wants, the same for all. */
	for (int bias = 0;; ++bias)
	{
		bool lower = false;
		for (int i = 0; i < count; ++i)
		{
			texstream_item_t *item = &items[i];
			if (item->age > TEXSTREAM_GRACE_FRAMES) continue;
			item->target_drop = item->wanted_drop + bias;
			if (item->target_drop >= item->floor_drop)
				item->target_drop = item->floor_drop;
			else
				lower = true;
		}
		sum = TexStream_Sum (items, count);
		if (!lower || sum <= budget) break;
	}
	if (sum > budget) return;

	/* A whole mip from every texture is a coarse step, and can leave most of the room unused: it goes to the
	 * textures of highest priority, one mip more each. */
	order = (int *)malloc ((size_t)count * sizeof (int));
	if (!order) return;
	int seen = 0;
	for (int i = 0; i < count; ++i)
		if (items[i].age <= TEXSTREAM_GRACE_FRAMES && items[i].target_drop > items[i].wanted_drop) order[seen++] = i;
	sort_items = items;
	qsort (order, (size_t)seen, sizeof (int), TexStream_HighestFirst);
	for (int k = 0; k < seen; ++k)
	{
		texstream_item_t *item = &items[order[k]];
		const uint64_t	  more = TexStream_ItemBytes (item, item->target_drop - 1) - TexStream_ItemBytes (item, item->target_drop);
		if (sum + more > budget) continue;
		--item->target_drop;
		sum += more;
	}
	free (order);
}
