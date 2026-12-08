#include "cutout_mask.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct cutout_mask_s
{
	int		 width, height;
	uint8_t *alpha; /* width * height */
	/* Blocks of 1 << shift texels a side; table_width by table_height of
	 * them; the table holds, for each (x, y), how many kept blocks there
	 * are left of x and above y: (table_width + 1) * (table_height + 1). */
	int		  shift_x, shift_y, table_width, table_height;
	uint32_t *table;
	bool	  holes, kept;
};

static bool CutoutMask_TexelKept (uint8_t alpha)
{
	return (float)alpha / 255.0f >= CUTOUT_MASK_KEEP;
}

cutout_mask_t *CutoutMask_Build (const uint8_t *alpha, size_t stride, int width, int height)
{
	if (!alpha || stride < 1 || width < 1 || height < 1 || width > 65536 || height > 65536) return NULL;
	cutout_mask_t *m = calloc (1, sizeof (*m));
	if (!m) return NULL;
	m->width = width;
	m->height = height;
	while ((width >> m->shift_x) > CUTOUT_MASK_TABLE_MAX)
		++m->shift_x;
	while ((height >> m->shift_y) > CUTOUT_MASK_TABLE_MAX)
		++m->shift_y;
	m->table_width = ((width - 1) >> m->shift_x) + 1;
	m->table_height = ((height - 1) >> m->shift_y) + 1;
	m->alpha = malloc ((size_t)width * (size_t)height);
	uint8_t *blocks = calloc ((size_t)m->table_width * (size_t)m->table_height, 1);
	m->table = calloc ((size_t)(m->table_width + 1) * (size_t)(m->table_height + 1), sizeof (*m->table));
	if (!m->alpha || !blocks || !m->table)
	{
		free (blocks);
		CutoutMask_Free (m);
		return NULL;
	}
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			const uint8_t a = alpha[((size_t)y * (size_t)width + (size_t)x) * stride];
			m->alpha[(size_t)y * (size_t)width + (size_t)x] = a;
			if (CutoutMask_TexelKept (a))
			{
				m->kept = true;
				blocks[(size_t)(y >> m->shift_y) * (size_t)m->table_width + (size_t)(x >> m->shift_x)] = 1;
			}
			else
				m->holes = true;
		}
	const size_t row = (size_t)m->table_width + 1;
	for (int y = 0; y < m->table_height; ++y)
		for (int x = 0; x < m->table_width; ++x)
			m->table[(size_t)(y + 1) * row + (size_t)(x + 1)] = blocks[(size_t)y * (size_t)m->table_width + (size_t)x] + m->table[(size_t)y * row + (size_t)(x + 1)] +
																m->table[(size_t)(y + 1) * row + (size_t)x] - m->table[(size_t)y * row + (size_t)x];
	free (blocks);
	return m;
}

void CutoutMask_Free (cutout_mask_t *m)
{
	if (!m) return;
	free (m->alpha);
	free (m->table);
	free (m);
}

int CutoutMask_Width (const cutout_mask_t *m)
{
	return m ? m->width : 0;
}

int CutoutMask_Height (const cutout_mask_t *m)
{
	return m ? m->height : 0;
}

bool CutoutMask_HasHoles (const cutout_mask_t *m)
{
	return m && m->holes;
}

bool CutoutMask_HasKept (const cutout_mask_t *m)
{
	return m && m->kept;
}

/* n wrapped into 0 .. size - 1, as a repeating texture is. */
static int CutoutMask_Wrap (int64_t n, int size)
{
	int64_t r = n % size;
	return (int)(r < 0 ? r + size : r);
}

float CutoutMask_Alpha (const cutout_mask_t *m, float u, float v)
{
	if (!m || !isfinite (u) || !isfinite (v)) return 1.0f;
	/* fract (uv * size - 0.5): the texel centres are at half texels. Done
	 * in double, so a coordinate far from the origin keeps its fraction. */
	const double x = (double)u * m->width - 0.5, y = (double)v * m->height - 0.5;
	const double fx0 = floor (x), fy0 = floor (y);
	const float	 fx = (float)(x - fx0), fy = (float)(y - fy0);
	const int	 x0 = CutoutMask_Wrap ((int64_t)fx0, m->width), x1 = CutoutMask_Wrap ((int64_t)fx0 + 1, m->width);
	const int	 y0 = CutoutMask_Wrap ((int64_t)fy0, m->height), y1 = CutoutMask_Wrap ((int64_t)fy0 + 1, m->height);
	const float	 a00 = m->alpha[(size_t)y0 * m->width + x0] / 255.0f, a10 = m->alpha[(size_t)y0 * m->width + x1] / 255.0f;
	const float	 a01 = m->alpha[(size_t)y1 * m->width + x0] / 255.0f, a11 = m->alpha[(size_t)y1 * m->width + x1] / 255.0f;
	/* mix (mix (a.w, a.z, f.x), mix (a.x, a.y, f.x), f.y), as the shader blends the gathered four. */
	const float upper = a00 + (a10 - a00) * fx, lower = a01 + (a11 - a01) * fx;
	return upper + (lower - upper) * fy;
}

bool CutoutMask_Keeps (const cutout_mask_t *m, float u, float v)
{
	if (!m) return true;
	if (!m->holes) return true;
	if (!m->kept) return false;
	return CutoutMask_Alpha (m, u, v) >= CUTOUT_MASK_KEEP;
}

/* Kept blocks from block bx0 to bx1 and by0 to by1, all inside the table. */
static uint32_t CutoutMask_Count (const cutout_mask_t *m, int bx0, int by0, int bx1, int by1)
{
	const size_t row = (size_t)m->table_width + 1;
	return m->table[(size_t)(by1 + 1) * row + (size_t)(bx1 + 1)] - m->table[(size_t)by0 * row + (size_t)(bx1 + 1)] - m->table[(size_t)(by1 + 1) * row + (size_t)bx0] +
		   m->table[(size_t)by0 * row + (size_t)bx0];
}

/* The texels from first to first + count - 1, wrapped: one or two runs
 * inside the texture. Returns how many runs. */
static int CutoutMask_Runs (int64_t first, int64_t count, int size, int runs[2][2])
{
	if (count >= size)
	{
		runs[0][0] = 0;
		runs[0][1] = size - 1;
		return 1;
	}
	const int start = CutoutMask_Wrap (first, size);
	const int end = start + (int)count - 1;
	if (end < size)
	{
		runs[0][0] = start;
		runs[0][1] = end;
		return 1;
	}
	runs[0][0] = start;
	runs[0][1] = size - 1;
	runs[1][0] = 0;
	runs[1][1] = end - size;
	return 2;
}

/* Whether any texel from x0 to x1 and y0 to y1 (whole numbers, wrapped) is
 * kept: false if there are none. */
static bool CutoutMask_AnyKept (const cutout_mask_t *m, double x0, double y0, double x1, double y1)
{
	if (x1 < x0 || y1 < y0) return false;
	const double  wide = x1 - x0 + 1, tall = y1 - y0 + 1;
	const int64_t columns = wide >= m->width ? m->width : (int64_t)wide, rows = tall >= m->height ? m->height : (int64_t)tall;
	int			  across[2][2], down[2][2];
	const int	  nx = CutoutMask_Runs (columns >= m->width ? 0 : (int64_t)x0, columns, m->width, across);
	const int	  ny = CutoutMask_Runs (rows >= m->height ? 0 : (int64_t)y0, rows, m->height, down);
	for (int i = 0; i < nx; ++i)
		for (int j = 0; j < ny; ++j)
			if (CutoutMask_Count (m, across[i][0] >> m->shift_x, down[j][0] >> m->shift_y, across[i][1] >> m->shift_x, down[j][1] >> m->shift_y)) return true;
	return false;
}

/* Whether the point at (x, y), where texel centres are whole numbers, is kept. */
static bool CutoutMask_KeptAt (const cutout_mask_t *m, double x, double y)
{
	/* Brought into the first repeat, so that the float keeps its fraction. */
	x -= floor (x / m->width) * m->width;
	y -= floor (y / m->height) * m->height;
	return CutoutMask_Alpha (m, (float)((x + 0.5) / m->width), (float)((y + 0.5) / m->height)) >= CUTOUT_MASK_KEEP;
}

bool CutoutMask_KeepsAny (const cutout_mask_t *m, float u0, float v0, float u1, float v1)
{
	if (!m) return true;
	if (!m->holes) return true;
	if (!m->kept) return false;
	if (!isfinite (u0) || !isfinite (u1) || !isfinite (v0) || !isfinite (v1)) return true;
	if (u1 < u0)
	{
		const float t = u0;
		u0 = u1;
		u1 = t;
	}
	if (v1 < v0)
	{
		const float t = v0;
		v0 = v1;
		v1 = t;
	}
	/* Where texel centres are whole numbers. */
	const double x0 = (double)u0 * m->width - 0.5, x1 = (double)u1 * m->width - 0.5;
	const double y0 = (double)v0 * m->height - 0.5, y1 = (double)v1 * m->height - 0.5;
	/* Between texel centres the blend is bilinear, so its most over the
	 * rectangle is at a texel centre in it, or where a row or column of
	 * centres crosses its edge, or at a corner. A kept texel whose centre is
	 * in it is kept there. */
	if (CutoutMask_AnyKept (m, ceil (x0), ceil (y0), floor (x1), floor (y1))) return true;
	const double edge = (floor (x1) - ceil (x0) + 1) + (floor (y1) - ceil (y0) + 1);
	if (m->shift_x || m->shift_y || edge > 4096)
		/* Counted in blocks, or a long way round: whether anything bears on
		 * it at all, the texel before its first point to the one after its
		 * last. A texel further out than for a small picture, and small. */
		return CutoutMask_AnyKept (m, floor (x0), floor (y0), floor (x1) + 1, floor (y1) + 1);
	/* The rest along its edges. */
	const double xs[2] = {x0, x1}, ys[2] = {y0, y1};
	for (int k = 0; k < 2; ++k)
	{
		for (double y = ceil (y0); y <= y1; y += 1)
			if (CutoutMask_KeptAt (m, xs[k], y)) return true;
		for (double x = ceil (x0); x <= x1; x += 1)
			if (CutoutMask_KeptAt (m, x, ys[k])) return true;
		for (int j = 0; j < 2; ++j)
			if (CutoutMask_KeptAt (m, xs[k], ys[j])) return true;
	}
	return false;
}
