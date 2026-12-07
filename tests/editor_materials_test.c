/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's material library: which files are materials, reading a WAD's
 * directory, merging the two kinds of source, ordering and searching. */
#include "editor_materials.h"
#include "texture_names.h"
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_u32 (unsigned char *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
/* A WAD2 file with one lump per entry: type 'D' entries are textures with a
 * header of name, width and height; other types are arbitrary data. */
typedef struct { const char *name; char type; int width, height; } wad_entry_t;
static size_t make_wad (unsigned char *out, const wad_entry_t *entries, int count)
{
	size_t at = 12;
	memset (out, 0, 4096); memcpy (out, "WAD2", 4);
	uint32_t positions[16];
	for (int i = 0; i < count; ++i)
	{
		positions[i] = (uint32_t)at;
		strncpy ((char *)out + at, entries[i].name, 16);
		put_u32 (out + at + 16, (uint32_t)entries[i].width); put_u32 (out + at + 20, (uint32_t)entries[i].height);
		at += 40;
	}
	put_u32 (out + 4, (uint32_t)count); put_u32 (out + 8, (uint32_t)at);
	for (int i = 0; i < count; ++i)
	{
		unsigned char *lump = out + at + (size_t)i * 32;
		put_u32 (lump, positions[i]); put_u32 (lump + 4, 40); put_u32 (lump + 8, 40);
		lump[12] = (unsigned char)entries[i].type;
		strncpy ((char *)lump + 16, entries[i].name, 16);
	}
	return at + (size_t)count * 32;
}

static size_t read_dir (const unsigned char *wad) { return wad[8] | (size_t)wad[9] << 8 | (size_t)wad[10] << 16 | (size_t)wad[11] << 24; }

static void test_names (void)
{
	char name[EDITOR_MATERIAL_NAME_MAX];
	assert (EditorMaterials_NameFromImage ("textures/brick.png", name) && !strcmp (name, "brick"));
	/* Names are lower case whatever the file's is, and any of the image types will do. */
	assert (EditorMaterials_NameFromImage ("textures/Brick_01.PNG", name) && !strcmp (name, "brick_01"));
	assert (EditorMaterials_NameFromImage ("textures/metal.tga", name) && !strcmp (name, "metal"));
	assert (EditorMaterials_NameFromImage ("textures/wood.JPG", name) && EditorMaterials_NameFromImage ("textures/wood.jpeg", name));
	assert (EditorMaterials_NameFromImage ("textures/a.b.png", name) && !strcmp (name, "a.b"));
	/* A liquid's '*' is written '#' in a file name. */
	assert (EditorMaterials_NameFromImage ("textures/#lava1.png", name) && !strcmp (name, "*lava1"));
	/* A name may be 255 characters long, folders included, and no longer. */
	char path[400] = "textures/"; memset (path + 9, 'a', 255); strcpy (path + 9 + 255, ".png");
	assert (EditorMaterials_NameFromImage (path, name) && strlen (name) == 255);
	memset (path + 9, 'a', 256); strcpy (path + 9 + 256, ".png"); strcpy (name, "untouched");
	assert (!EditorMaterials_NameFromImage (path, name) && !strcmp (name, "untouched"));
	/* Folders are part of the name. */
	assert (EditorMaterials_NameFromImage ("textures/Walls/Brick_Red.png", name) && !strcmp (name, "walls/brick_red"));
	assert (EditorMaterials_NameFromImage ("textures/a/b/c/d.tga", name) && !strcmp (name, "a/b/c/d"));
	assert (EditorMaterials_NameFromImage ("textures/v1.2/metal.png", name) && !strcmp (name, "v1.2/metal"));
	assert (EditorMaterials_NameFromImage ("textures/liquids/#lava.png", name) && !strcmp (name, "liquids/*lava"));
	assert (EditorMaterials_NameFromImage ("textures/#odd/tile.png", name) && !strcmp (name, "#odd/tile")); /* only the file's own name */
	assert (!EditorMaterials_NameFromImage ("textures/walls/brick_normal.png", name));
	/* A path that is not a plain chain of folders, or whose only dot is in a folder's name. */
	assert (!EditorMaterials_NameFromImage ("textures//brick.png", name) && !EditorMaterials_NameFromImage ("textures/walls//brick.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/../brick.png", name) && !EditorMaterials_NameFromImage ("textures/walls/../brick.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/./brick.png", name) && !EditorMaterials_NameFromImage ("textures/walls/.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/v1.png/brick", name) && !EditorMaterials_NameFromImage ("textures/walls/", name));
	assert (!EditorMaterials_NameFromImage ("textures/wa lls/brick.png", name) && !EditorMaterials_NameFromImage ("textures/walls\\brick.png", name));
	/* The other maps of a material are not materials themselves. */
	assert (!EditorMaterials_NameFromImage ("textures/brick_normal.png", name) && !EditorMaterials_NameFromImage ("textures/brick_orm.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/brick_glow.png", name) && !EditorMaterials_NameFromImage ("textures/brick_luma.tga", name));
	assert (!EditorMaterials_NameFromImage ("textures/brick_gloss.png", name));
	/* ...but a name that is only such a word, or merely contains one, is. */
	assert (EditorMaterials_NameFromImage ("textures/_normal.png", name) && EditorMaterials_NameFromImage ("textures/normal_brick.png", name));
	/* Not images, not in the textures folder itself, or not nameable in a map. */
	assert (!EditorMaterials_NameFromImage ("textures/brick.openpbr", name) && !EditorMaterials_NameFromImage ("textures/brick", name));
	assert (!EditorMaterials_NameFromImage ("textures/brick.pngx", name) && !EditorMaterials_NameFromImage ("textures/brick.pn", name));
	assert (!EditorMaterials_NameFromImage ("textures/.png", name));
	assert (!EditorMaterials_NameFromImage ("gfx/brick.png", name) && !EditorMaterials_NameFromImage ("textures", name));
	assert (!EditorMaterials_NameFromImage ("brick.png", name) && !EditorMaterials_NameFromImage ("textures\\brick.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/two words.png", name) && !EditorMaterials_NameFromImage ("textures/br{ck.png", name));
	assert (!EditorMaterials_NameFromImage ("textures/br\"ck.png", name) && !EditorMaterials_NameFromImage ("textures/br(ck).png", name));
	assert (!EditorMaterials_NameFromImage ("textures/caf\xc3\xa9.png", name));
	assert (!EditorMaterials_NameFromImage (NULL, name) && !EditorMaterials_NameFromImage ("textures/brick.png", NULL));
}

static void test_images (void)
{
	editor_materials_t library = {0};
	assert (EditorMaterials_AddImage (&library, "textures/stone.png") && EditorMaterials_AddImage (&library, "textures/brick.tga"));
	assert (!EditorMaterials_AddImage (&library, "textures/brick_normal.png") && !EditorMaterials_AddImage (&library, "textures/readme.txt"));
	assert (library.count == 2);
	/* The file offered first keeps the name. */
	assert (EditorMaterials_AddImage (&library, "textures/BRICK.png") && library.count == 2);
	const editor_material_t *brick = EditorMaterials_Find (&library, "brick");
	assert (brick && brick->sources == EDITOR_MATERIAL_IMAGE && !strcmp (brick->image, "textures/brick.tga") && !*brick->wad && !brick->width);
	assert (!EditorMaterials_Find (&library, "Brick") && !EditorMaterials_Find (&library, "bric") && !EditorMaterials_Find (&library, NULL));
	/* Many more than the first allocation holds. */
	for (int i = 0; i < 300; ++i)
	{
		char path[64]; snprintf (path, sizeof (path), "textures/t%03d.png", i);
		assert (EditorMaterials_AddImage (&library, path));
	}
	assert (library.count == 302 && EditorMaterials_Find (&library, "t299") && !strcmp (EditorMaterials_Find (&library, "stone")->image, "textures/stone.png"));
	EditorMaterials_Free (&library); assert (!library.items && !library.count && !library.capacity);
	EditorMaterials_Free (&library); EditorMaterials_Free (NULL);
	assert (!EditorMaterials_AddImage (NULL, "textures/stone.png"));
}

static void test_wads (void)
{
	static unsigned char wad[4096];
	editor_materials_t library = {0};
	const wad_entry_t entries[] = {{"STONE1", 'D', 128, 128}, {"conchars", 'B', 128, 128}, {"metal2_4", 'D', 64, 32}, {"bad name", 'D', 64, 64},
		{"zero", 'D', 0, 64}, {"huge", 'D', 8192, 64}, {"*water1", 'D', 64, 64}, {"", 'D', 64, 64}, {"a/b", 'D', 64, 64}, {"abcdefghijklmno", 'D', 64, 64}};
	const size_t length = make_wad (wad, entries, 10);
	/* Textures only, with their sizes; names in lower case. */
	assert (EditorMaterials_AddWad (&library, "base.wad", wad, length) == 4 && library.count == 4);
	assert (EditorMaterials_Find (&library, "abcdefghijklmno") && !EditorMaterials_Find (&library, "a/b")); /* 15 characters at most, and no folders */
	const editor_material_t *stone = EditorMaterials_Find (&library, "stone1"), *metal = EditorMaterials_Find (&library, "metal2_4");
	assert (stone && stone->sources == EDITOR_MATERIAL_WAD && stone->width == 128 && stone->height == 128 && !strcmp (stone->wad, "base.wad") && !*stone->image);
	assert (metal && metal->width == 64 && metal->height == 32 && EditorMaterials_Find (&library, "*water1"));
	assert (!EditorMaterials_Find (&library, "conchars") && !EditorMaterials_Find (&library, "zero") && !EditorMaterials_Find (&library, "huge"));
	/* The WAD offered first keeps a texture another also has. */
	const wad_entry_t more[] = {{"stone1", 'D', 64, 64}, {"wood", 'D', 32, 32}};
	const size_t more_length = make_wad (wad, more, 2);
	assert (EditorMaterials_AddWad (&library, "extra.wad", wad, more_length) == 1 && library.count == 5);
	stone = EditorMaterials_Find (&library, "stone1"); assert (stone->width == 128 && !strcmp (stone->wad, "base.wad"));
	assert (!strcmp (EditorMaterials_Find (&library, "wood")->wad, "extra.wad"));
	/* An image and a WAD texture of one name are one material with both. */
	assert (EditorMaterials_AddImage (&library, "textures/stone1.png") && library.count == 5);
	stone = EditorMaterials_Find (&library, "stone1");
	assert (stone->sources == (EDITOR_MATERIAL_IMAGE | EDITOR_MATERIAL_WAD) && stone->width == 128 && !strcmp (stone->image, "textures/stone1.png"));
	assert (EditorMaterials_AddImage (&library, "textures/tiles.png"));
	const wad_entry_t tiles[] = {{"tiles", 'D', 256, 256}};
	assert (EditorMaterials_AddWad (&library, "third.wad", wad, make_wad (wad, tiles, 1)) == 1 && library.count == 6);
	assert (EditorMaterials_Find (&library, "tiles")->sources == (EDITOR_MATERIAL_IMAGE | EDITOR_MATERIAL_WAD) && EditorMaterials_Find (&library, "tiles")->width == 256);
	EditorMaterials_Free (&library);

	/* Damage: nothing is read from outside the data given. */
	const wad_entry_t pair[] = {{"one", 'D', 16, 16}, {"two", 'D', 16, 16}};
	const size_t whole = make_wad (wad, pair, 2);
	assert (EditorMaterials_AddWad (&library, "w.wad", wad, whole) == 2); EditorMaterials_Free (&library);
	assert (EditorMaterials_AddWad (&library, "w.wad", wad, whole - 1) == 1 && library.count == 1); EditorMaterials_Free (&library); /* directory cut short */
	assert (EditorMaterials_AddWad (&library, "w.wad", wad, whole - 33) == 0); /* and shorter still */
	/* Too short even for a header: in buffers of exactly that size, so that
	 * a read past the end would be caught. */
	unsigned char *stub = malloc (11); assert (stub); memcpy (stub, wad, 11);
	assert (EditorMaterials_AddWad (&library, "w.wad", stub, 11) == 0 && EditorMaterials_AddWad (&library, "w.wad", stub, 4) == 0);
	assert (EditorMaterials_AddWad (&library, "w.wad", stub, 0) == 0);
	free (stub);
	assert (EditorMaterials_AddWad (&library, "w.wad", NULL, whole) == 0 && EditorMaterials_AddWad (NULL, "w.wad", wad, whole) == 0);
	unsigned char *copy = malloc (whole); assert (copy);
	memcpy (copy, wad, whole); put_u32 (copy + 8, 0xfffffff0u); /* directory beyond the end */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 0);
	memcpy (copy, wad, whole); put_u32 (copy + 4, 0x7fffffffu); /* more entries claimed than there are */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 2); EditorMaterials_Free (&library);
	memcpy (copy, wad, whole); put_u32 (copy + read_dir (copy), 0xfffffff0u); /* a lump beyond the end */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 1 && EditorMaterials_Find (&library, "two")); EditorMaterials_Free (&library);
	memcpy (copy, wad, whole); put_u32 (copy + read_dir (copy) + 4, 23); /* a lump too small for its header */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 1); EditorMaterials_Free (&library);
	memcpy (copy, wad, whole); copy[read_dir (copy) + 13] = 1; /* a compressed lump */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 1); EditorMaterials_Free (&library);
	memcpy (copy, wad, whole); memset (copy + read_dir (copy) + 16, 'x', 16); /* a name with no end */
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 1); EditorMaterials_Free (&library);
	memcpy (copy, wad, whole); memcpy (copy, "WAD3", 4);
	assert (EditorMaterials_AddWad (&library, "w.wad", copy, whole) == 0);
	free (copy);
}

static void test_order_and_search (void)
{
	editor_materials_t library = {0}; size_t found[8];
	const char *files[] = {"textures/wood_plank.png", "textures/brick_red.png", "textures/metal.png", "textures/brick_wet.png", "textures/wood.png"};
	for (int i = 0; i < 5; ++i) assert (EditorMaterials_AddImage (&library, files[i]));
	EditorMaterials_Sort (&library);
	const char *sorted[] = {"brick_red", "brick_wet", "metal", "wood", "wood_plank"};
	for (int i = 0; i < 5; ++i) assert (!strcmp (library.items[i].name, sorted[i]));
	/* An empty query is everything, in order. */
	assert (EditorMaterials_Filter (&library, "", found, 8) == 5 && found[0] == 0 && found[4] == 4);
	assert (EditorMaterials_Filter (&library, NULL, found, 8) == 5 && EditorMaterials_Filter (&library, "   ", found, 8) == 5);
	/* Part of a name, in any case. */
	assert (EditorMaterials_Filter (&library, "brick", found, 8) == 2 && found[0] == 0 && found[1] == 1);
	assert (EditorMaterials_Filter (&library, "WOOD", found, 8) == 2 && found[0] == 3 && found[1] == 4);
	assert (EditorMaterials_Filter (&library, "k", found, 8) == 3);
	/* Every word must be there. */
	assert (EditorMaterials_Filter (&library, "brick wet", found, 8) == 1 && found[0] == 1);
	assert (EditorMaterials_Filter (&library, " wet  brick ", found, 8) == 1 && EditorMaterials_Filter (&library, "brick wood", found, 8) == 0);
	assert (EditorMaterials_Filter (&library, "stone", found, 8) == 0 && EditorMaterials_Filter (&library, "averyveryverylongword", found, 8) == 0);
	/* A word longer than any name can be matches nothing, even where a name is its beginning. */
	char longest[300] = "textures/", query[300]; memset (longest + 9, 'a', 255); strcpy (longest + 9 + 255, ".png");
	assert (EditorMaterials_AddImage (&library, longest));
	memset (query, 'a', 255); query[255] = 0; assert (EditorMaterials_Filter (&library, query, found, 8) == 1);
	memset (query, 'a', 256); query[256] = 0; assert (EditorMaterials_Filter (&library, query, found, 8) == 0);
	EditorMaterials_Sort (&library); assert (strlen (library.items[0].name) == 255);
	/* Folders are searched like any other part of the name. */
	assert (EditorMaterials_AddImage (&library, "textures/walls/plaster.png"));
	assert (EditorMaterials_Filter (&library, "walls", found, 8) == 1 && EditorMaterials_Filter (&library, "walls/pl", found, 8) == 1);
	library.count = 0; for (int i = 0; i < 5; ++i) assert (EditorMaterials_AddImage (&library, files[i]));
	EditorMaterials_Sort (&library);
	/* The count is of all matches, however many fit. */
	found[1] = 99; assert (EditorMaterials_Filter (&library, "", found, 1) == 5 && found[0] == 0 && found[1] == 99);
	assert (EditorMaterials_Filter (&library, "wood", NULL, 0) == 2 && EditorMaterials_Filter (NULL, "", found, 8) == 0);
	EditorMaterials_Sort (NULL);
	EditorMaterials_Free (&library);
}

static void test_shrink (void)
{
	uint8_t *out = NULL; int w = 0, h = 0;
	/* A 4 by 2 image: the left half red, the right half blue with half alpha. */
	uint8_t image[4 * 2 * 4];
	for (int y = 0; y < 2; ++y) for (int x = 0; x < 4; ++x)
	{
		uint8_t *p = image + (y * 4 + x) * 4;
		p[0] = x < 2 ? 200 : 0; p[1] = 0; p[2] = x < 2 ? 0 : 100; p[3] = x < 2 ? 255 : 128;
	}
	/* Small enough already: an exact copy. */
	assert (EditorMaterials_ShrinkImage (image, 4, 2, 4, &out, &w, &h) && w == 4 && h == 2 && !memcmp (out, image, sizeof (image))); free (out);
	assert (EditorMaterials_ShrinkImage (image, 4, 2, 100, &out, &w, &h) && w == 4 && h == 2); free (out);
	/* Halved: each pixel is the average of a 2 by 2 block, and the proportions hold. */
	assert (EditorMaterials_ShrinkImage (image, 4, 2, 2, &out, &w, &h) && w == 2 && h == 1);
	assert (out[0] == 200 && out[1] == 0 && out[2] == 0 && out[3] == 255 && out[4] == 0 && out[6] == 100 && out[7] == 128); free (out);
	/* To one pixel: the average of everything, rounded. */
	assert (EditorMaterials_ShrinkImage (image, 4, 2, 1, &out, &w, &h) && w == 1 && h == 1);
	assert (out[0] == 100 && out[2] == 50 && out[3] == 192); free (out); /* (255 + 128) / 2 = 191.5 */
	/* A tall image is limited by its height; a very thin one keeps a pixel of width. */
	uint8_t column[1 * 64 * 4]; memset (column, 77, sizeof (column));
	assert (EditorMaterials_ShrinkImage (column, 1, 64, 16, &out, &w, &h) && w == 1 && h == 16 && out[0] == 77 && out[63] == 77); free (out);
	/* Rows are averaged as columns are. */
	uint8_t rows[1 * 4 * 4]; memset (rows, 255, sizeof (rows)); rows[0] = 0; rows[4] = 100; rows[8] = 200; rows[12] = 40;
	assert (EditorMaterials_ShrinkImage (rows, 1, 4, 2, &out, &w, &h) && w == 1 && h == 2 && out[0] == 50 && out[4] == 120); free (out);
	/* Odd sizes: 5 wide to 3. Every input pixel is counted once. */
	uint8_t row[5 * 4]; for (int x = 0; x < 5; ++x) { row[x * 4] = (uint8_t)(x * 50); row[x * 4 + 1] = row[x * 4 + 2] = 0; row[x * 4 + 3] = 255; }
	assert (EditorMaterials_ShrinkImage (row, 5, 1, 3, &out, &w, &h) && w == 3 && h == 1);
	assert (out[0] == 0 && out[4] == 75 && out[8] == 175); free (out); /* blocks of 1, 2 and 2 pixels */
	/* Nothing sensible to do. */
	out = NULL;
	assert (!EditorMaterials_ShrinkImage (NULL, 4, 2, 2, &out, &w, &h) && !EditorMaterials_ShrinkImage (image, 0, 2, 2, &out, &w, &h));
	assert (!EditorMaterials_ShrinkImage (image, 4, -1, 2, &out, &w, &h) && !EditorMaterials_ShrinkImage (image, 4, 2, 0, &out, &w, &h));
	assert (!EditorMaterials_ShrinkImage (image, 4, 2, 2, NULL, &w, &h) && !EditorMaterials_ShrinkImage (image, 20000, 2, 2, &out, &w, &h) && !out);
}

static void test_wad_image (void)
{
	/* One 2 by 2 texture whose four pixels are palette entries 1, 2, 3 and 255. */
	unsigned char wad[256]; uint8_t palette[768], *out = NULL; int w = 0, h = 0;
	memset (wad, 0, sizeof (wad)); memcpy (wad, "WAD2", 4);
	for (int i = 0; i < 256; ++i) { palette[i * 3] = (uint8_t)i; palette[i * 3 + 1] = (uint8_t)(255 - i); palette[i * 3 + 2] = 7; }
	const size_t lump = 12, pixels = lump + 40, directory = pixels + 4;
	strcpy ((char *)wad + lump, "Tile"); put_u32 (wad + lump + 16, 2); put_u32 (wad + lump + 20, 2); put_u32 (wad + lump + 24, 40);
	wad[pixels] = 1; wad[pixels + 1] = 2; wad[pixels + 2] = 3; wad[pixels + 3] = 255;
	put_u32 (wad + 4, 1); put_u32 (wad + 8, (uint32_t)directory);
	put_u32 (wad + directory, (uint32_t)lump); put_u32 (wad + directory + 4, 44); wad[directory + 12] = 'D'; strcpy ((char *)wad + directory + 16, "Tile");
	const size_t length = directory + 32;
	assert (EditorMaterials_WadImage (wad, length, "tile", palette, &out, &w, &h) && w == 2 && h == 2);
	assert (out[0] == 1 && out[1] == 254 && out[2] == 7 && out[3] == 255 && out[4] == 2 && out[8] == 3 && out[12] == 255 && out[13] == 0 && out[15] == 255);
	free (out); out = NULL;
	assert (EditorMaterials_WadImage (wad, length, "TILE", palette, &out, &w, &h)); free (out); out = NULL;
	/* Another name, a longer or shorter one, or not a texture. */
	assert (!EditorMaterials_WadImage (wad, length, "tiles", palette, &out, &w, &h) && !EditorMaterials_WadImage (wad, length, "til", palette, &out, &w, &h));
	assert (!EditorMaterials_WadImage (wad, length, "", palette, &out, &w, &h) && !EditorMaterials_WadImage (wad, length, NULL, palette, &out, &w, &h));
	assert (!EditorMaterials_WadImage (wad, length, "tile", NULL, &out, &w, &h) && !EditorMaterials_WadImage (NULL, length, "tile", palette, &out, &w, &h));
	wad[directory + 12] = 'B'; assert (!EditorMaterials_WadImage (wad, length, "tile", palette, &out, &w, &h)); wad[directory + 12] = 'D';
	/* Damage: the picture must lie inside its lump, and the lump inside the file. */
	unsigned char *copy = malloc (length); assert (copy);
	memcpy (copy, wad, length); put_u32 (copy + lump + 16, 3); /* wider than the data */
	assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + lump + 24, 41); /* picture starts a byte late */
	assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + lump + 24, 0xfffffff0u);
	assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + lump + 16, 0); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + lump + 20, 70000); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + directory + 4, 39); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	/* A lump too short for a texture's header, at the very end of the data. */
	memcpy (copy, wad, length); put_u32 (copy + directory, (uint32_t)(length - 20)); put_u32 (copy + directory + 4, 20);
	assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + directory + 4, 4000); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); put_u32 (copy + directory, 0xfffffff0u); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); copy[directory + 13] = 1; assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h));
	assert (!EditorMaterials_WadImage (copy, length - 1, "tile", palette, &out, &w, &h) && !EditorMaterials_WadImage (copy, 11, "tile", palette, &out, &w, &h));
	memcpy (copy, wad, length); memcpy (copy, "WAD3", 4); assert (!EditorMaterials_WadImage (copy, length, "tile", palette, &out, &w, &h) && !out);
	free (copy);
}

static uint32_t get_u32 (const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* A BSP map with one texture lump, and optionally a BSPX Q_TEXTURE_NAMES lump. */
typedef struct { const char *name; int width, height; uint8_t pixel; } bsp_tex_t;
static size_t make_bsp (unsigned char *out, uint32_t version, const bsp_tex_t *texs, int count,
	const uint8_t *names, size_t names_length)
{
	memset (out, 0, 8192);
	put_u32 (out, version);
	const size_t lump = 124;
	size_t at = lump + 4 + (size_t)count * 4;
	for (int i = 0; i < count; ++i)
	{
		put_u32 (out + lump + 4 + (size_t)i * 4, (uint32_t)(at - lump));
		strncpy ((char *)out + at, texs[i].name, 16);
		put_u32 (out + at + 16, (uint32_t)texs[i].width); put_u32 (out + at + 20, (uint32_t)texs[i].height);
		put_u32 (out + at + 24, 40);
		const size_t pixels = (size_t)texs[i].width * texs[i].height;
		memset (out + at + 40, texs[i].pixel, pixels);
		at += 40 + pixels;
	}
	put_u32 (out + lump, (uint32_t)count);
	put_u32 (out + 4 + 2 * 8, (uint32_t)lump);
	put_u32 (out + 4 + 2 * 8 + 4, (uint32_t)(at - lump));
	if (names && names_length)
	{
		const size_t base = (at + 3) & ~(size_t)3;
		memcpy (out + base, "BSPX", 4); put_u32 (out + base + 4, 1);
		memcpy (out + base + 8, "Q_TEXTURE_NAMES", 15);
		put_u32 (out + base + 8 + 24, (uint32_t)(base + 8 + 32));
		put_u32 (out + base + 8 + 28, (uint32_t)names_length);
		memcpy (out + base + 8 + 32, names, names_length);
		at = base + 8 + 32 + names_length;
	}
	return at;
}

static void test_materialx (void)
{
	char name[EDITOR_MATERIAL_NAME_MAX];
	editor_materials_t library = {0};
	assert (EditorMaterials_NameFromMtlx ("textures/Walls/Office.MTLX", name) && !strcmp (name, "walls/office"));
	assert (EditorMaterials_NameFromMtlx ("textures/stone.mtlx", name) && !strcmp (name, "stone"));
	assert (!EditorMaterials_NameFromMtlx ("textures/.mtlx", name) && !EditorMaterials_NameFromMtlx ("textures/a b.mtlx", name) &&
		!EditorMaterials_NameFromMtlx ("models/stone.mtlx", name) && !EditorMaterials_NameFromMtlx ("textures/stone.png", name));
	assert (EditorMaterials_AddMtlx (&library, "textures/Walls/Office.MTLX", "textures/Walls/Office_Color", NULL));
	assert (library.count == 1);
	const editor_material_t *material = EditorMaterials_Find (&library, "walls/office");
	assert (material && (material->sources & EDITOR_MATERIAL_MTLX) && (material->sources & EDITOR_MATERIAL_IMAGE));
	assert (!strcmp (material->image, "textures/Walls/Office_Color") && !strcmp (material->mtlx, "textures/Walls/Office.MTLX"));
	assert (!(material->sources & EDITOR_MATERIAL_CUTOUT));
	/* The map names it in lower case; the engine receives the file's spelling. */
	EditorMaterials_GameName (material, name);
	assert (!strcmp (name, "Walls/Office"));
	assert (!EditorMaterials_AddMtlx (&library, "textures/Office.MTLX", "", NULL));
	assert (!EditorMaterials_AddMtlx (NULL, "textures/Office.MTLX", "textures/Office_Color", NULL));
	/* USD layers are material files too; a text and a binary one of the same
	 * name are one material. */
	assert (EditorMaterials_NameFromMtlx ("textures/Fence008A_4K-JPG.usda", name) && !strcmp (name, "fence008a_4k-jpg"));
	assert (EditorMaterials_NameFromMtlx ("textures/props/Crate.USD", name) && !strcmp (name, "props/crate"));
	assert (!EditorMaterials_NameFromMtlx ("textures/Crate.usdz", name) && !EditorMaterials_NameFromMtlx ("textures/.usdc", name));
	assert (EditorMaterials_AddMtlx (&library, "textures/Fence008A_4K-JPG.usda", "textures/Fence008A_4K_Color", "textures/Fence008A_4K_Opacity"));
	assert (EditorMaterials_AddMtlx (&library, "textures/Fence008A_4K-JPG.usdc", "textures/Fence008A_4K_Color", "textures/Fence008A_4K_Opacity"));
	assert (library.count == 2);
	material = EditorMaterials_Find (&library, "fence008a_4k-jpg");
	/* An opacity image makes a cutout, which the editor compiles as a fence. */
	assert (material && (material->sources & EDITOR_MATERIAL_MTLX) && (material->sources & EDITOR_MATERIAL_CUTOUT));
	EditorMaterials_GameName (material, name);
	assert (!strcmp (name, "Fence008A_4K-JPG"));
	/* The file offered last describes it: one without opacity makes it whole. */
	assert (EditorMaterials_AddMtlx (&library, "textures/Fence008A_4K-JPG.usd", "textures/Fence008A_4K_Color", ""));
	material = EditorMaterials_Find (&library, "fence008a_4k-jpg");
	assert (material && !(material->sources & EDITOR_MATERIAL_CUTOUT));
	EditorMaterials_Free (&library);
}

static void test_nodraw (void)
{
	editor_materials_t library = {0};
	assert (EditorMaterials_AddTools (&library) && library.count == 1);
	const editor_material_t *material = EditorMaterials_Find (&library, EDITOR_MATERIAL_NODRAW);
	assert (material && (material->sources & EDITOR_MATERIAL_TOOL) && !(material->sources & EDITOR_MATERIAL_IMAGE));
	assert (EditorMaterials_IsNodraw ("nodraw") && !EditorMaterials_IsNodraw ("nodraw2") && !EditorMaterials_IsNodraw ("walls/nodraw") &&
		!EditorMaterials_IsNodraw (NULL));
	/* The compiler deletes the faces of this name. */
	assert (!strcmp (EDITOR_MATERIAL_NODRAW_COMPILED, "skip"));
	/* A picture file of the same name joins it, and gives its look. */
	assert (EditorMaterials_AddImage (&library, "textures/nodraw.png") && library.count == 1);
	material = EditorMaterials_Find (&library, EDITOR_MATERIAL_NODRAW);
	assert ((material->sources & EDITOR_MATERIAL_TOOL) && (material->sources & EDITOR_MATERIAL_IMAGE));
	int width = 0, height = 0;
	uint8_t *picture = EditorMaterials_NodrawPicture (&width, &height);
	assert (picture && width == 64 && height == 64);
	/* Opaque diagonal stripes 16 texels wide, which meet across the repeat:
	 * a step right from the last column lands on the stripe of the first. */
	for (int i = 0; i < width * height; ++i) assert (picture[i * 4 + 3] == 255);
	assert (picture[0] == 230 && picture[16 * 4] == 40 && picture[(63 * 64 + 63) * 4] == 40);
	for (int y = 0; y < 64; ++y) assert ((picture[(y * 64 + 63) * 4] == 230) == (((63 + y) / 16) % 2 == 0) && (((64 + y) / 16) % 2) == ((y / 16) % 2));
	free (picture);
	EditorMaterials_Free (&library);
}

static void test_parts (void)
{
	editor_materials_t library = {0};
	size_t found[8];
	assert (EditorMaterials_AddImage (&library, "textures/Fence008A_4K_Color.jpg") && EditorMaterials_AddImage (&library, "textures/fence008a_4k_opacity.PNG"));
	assert (EditorMaterials_AddImage (&library, "textures/Fence008A_4K_Roughness.jpg") && EditorMaterials_AddImage (&library, "textures/fence_old.png"));
	assert (EditorMaterials_AddImage (&library, "textures/tiles.png"));
	assert (EditorMaterials_AddMtlx (&library, "textures/Fence008A_4K-JPG.usdc", "textures/Fence008A_4K_Color", "textures/Fence008A_4K_Opacity"));
	/* The tiles picture is also in a WAD: a material of its own whatever uses it. */
	static unsigned char wad[4096];
	const wad_entry_t tiles[] = {{"tiles", 'D', 16, 16}};
	assert (EditorMaterials_AddWad (&library, "w.wad", wad, make_wad (wad, tiles, 1)) == 1);
	assert (library.count == 6 && EditorMaterials_Listed (&library) == 6);
	/* Paths with or without an extension, in any case; empty and missing ones are passed over. */
	const char *const parts[] = {"textures/Fence008A_4K_Color", "TEXTURES/FENCE008A_4K_OPACITY", "", NULL, "textures/Fence008A_4K_Roughness.png",
		"textures/Fence008A_4K-JPG", "textures/tiles", "textures/fence"};
	assert (EditorMaterials_HideParts (&library, parts, 8) == 3);
	assert (EditorMaterials_Listed (&library) == 3);
	assert (EditorMaterials_Filter (&library, "fence", found, 8) == 2);
	assert (!strcmp (library.items[found[0]].name, "fence008a_4k-jpg") || !strcmp (library.items[found[1]].name, "fence008a_4k-jpg"));
	assert (EditorMaterials_Filter (&library, "", found, 8) == 3);
	/* Still found by name, so faces that already use one keep their picture. */
	const editor_material_t *color = EditorMaterials_Find (&library, "fence008a_4k_color");
	assert (color && (color->sources & EDITOR_MATERIAL_PART) && (color->sources & EDITOR_MATERIAL_IMAGE));
	assert (!(EditorMaterials_Find (&library, "fence008a_4k-jpg")->sources & EDITOR_MATERIAL_PART));
	assert (!(EditorMaterials_Find (&library, "tiles")->sources & EDITOR_MATERIAL_PART));
	assert (EditorMaterials_HideParts (NULL, parts, 8) == 0 && EditorMaterials_HideParts (&library, NULL, 0) == 0 && EditorMaterials_Listed (NULL) == 0);
	EditorMaterials_Free (&library);

	/* The rest of a set goes too, though the file does not name it; another
	 * picture, or one in another folder, stays. */
	const char *const files[] = {"textures/asphalt_02_diff_2k.jpg", "textures/asphalt_02_ao_2k.png", "textures/Asphalt_02_ARM_2k.png",
		"textures/asphalt_02_nor_dx_2k.png", "textures/asphalt_02_cracked_2k.png", "textures/asphalt_02_2k.png", "textures/asphalt_02_ao_4k.png",
		"textures/roads/asphalt_02_ao_2k.png", "textures/Fence008A_4K_NormalDX.jpg", "textures/fence008a_4k_basecolor.jpg",
		"textures/Fence008A_4K_Base_Color.jpg", "textures/Fence008A_4K_Base.jpg", "textures/ao.png"};
	for (size_t i = 0; i < sizeof (files) / sizeof (files[0]); ++i) assert (EditorMaterials_AddImage (&library, files[i]));
	const char *const asphalt[] = {"textures/asphalt_02_diff_2k.jpg", "textures/asphalt_02_rough_2k.exr", "textures/Fence008A_4K_Color", "textures/ao"};
	assert (EditorMaterials_HideParts (&library, asphalt, 4) == 8);
	const char *const kept[] = {"asphalt_02_cracked_2k", "asphalt_02_2k", "asphalt_02_ao_4k", "roads/asphalt_02_ao_2k", "fence008a_4k_base"};
	for (size_t i = 0; i < sizeof (kept) / sizeof (kept[0]); ++i)
	{
		const editor_material_t *material = EditorMaterials_Find (&library, kept[i]);
		assert (material && !(material->sources & EDITOR_MATERIAL_PART));
	}
	assert (EditorMaterials_Listed (&library) == 5);
	EditorMaterials_Free (&library);
}

static void test_bsp (void)
{
	static unsigned char bsp[8192];
	uint8_t palette[768], *picture = NULL; int w = 0, h = 0;
	for (int i = 0; i < 256; ++i) { palette[i * 3] = (uint8_t)i; palette[i * 3 + 1] = (uint8_t)(255 - i); palette[i * 3 + 2] = 7; }
	const bsp_tex_t textures[] = {{"STONE1", 2, 2, 7}, {"sky1", 2, 2, 9}, {"*water1", 2, 2, 3}, {"bad name", 2, 2, 1}, {"", 2, 2, 1}};
	editor_materials_t library = {0};
	size_t length = make_bsp (bsp, 29, textures, 5, NULL, 0);
	assert (EditorMaterials_AddBsp (&library, "maps/e1m1.bsp", bsp, length) == 3 && library.count == 3);
	const editor_material_t *sky = EditorMaterials_Find (&library, "sky1");
	assert (sky && sky->sources == EDITOR_MATERIAL_BSP && sky->width == 2 && sky->height == 2 &&
		!strcmp (sky->bsp, "maps/e1m1.bsp") && !strcmp (sky->bsp_texture, "sky1") && !sky->full[0]);
	assert (EditorMaterials_BspImage (bsp, length, "SKY1", palette, &picture, &w, &h) && w == 2 && h == 2);
	assert (picture[0] == 9 && picture[4] == 9 && picture[7] == 255);
	free (picture);
	/* An image and a BSP texture of one name are one material with both. */
	assert (EditorMaterials_AddImage (&library, "textures/sky1.png"));
	assert (EditorMaterials_Find (&library, "sky1")->sources == (EDITOR_MATERIAL_IMAGE | EDITOR_MATERIAL_BSP));
	EditorMaterials_Free (&library);
	/* BSP2, whose texture lump is the same. */
	length = make_bsp (bsp, 0x32505342u, textures, 5, NULL, 0);
	assert (EditorMaterials_AddBsp (&library, "maps/bsp2.bsp", bsp, length) == 3); EditorMaterials_Free (&library);
	/* A BSPX stand-in gets its original full name, while the picture is read
	 * from the short compiled name. */
	qtn_entry_t entry = {0};
	strcpy (entry.short_name, "wal~abcd"); strcpy (entry.full_name, "Walls/Brick_Red");
	uint8_t *names = NULL; size_t names_length = 0;
	assert (QTN_Encode (&entry, 1, &names, &names_length));
	const bsp_tex_t named[] = {{"wal~abcd", 2, 2, 5}};
	length = make_bsp (bsp, 29, named, 1, names, names_length);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", bsp, length) == 1);
	const editor_material_t *brick = EditorMaterials_Find (&library, "walls/brick_red");
	assert (brick && !strcmp (brick->bsp_texture, "wal~abcd") && !strcmp (brick->full, "Walls/Brick_Red"));
	char game[EDITOR_MATERIAL_NAME_MAX]; EditorMaterials_GameName (brick, game); assert (!strcmp (game, "Walls/Brick_Red"));
	assert (EditorMaterials_BspImage (bsp, length, "wal~abcd", palette, &picture, &w, &h) && w == 2 && h == 2);
	free (picture); free (names); EditorMaterials_Free (&library);
	/* Damage: nothing is read past the data given. */
	const bsp_tex_t one[] = {{"only", 2, 2, 1}};
	length = make_bsp (bsp, 29, one, 1, NULL, 0);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", bsp, length) == 1); EditorMaterials_Free (&library);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", bsp, length - 1) == 0);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", bsp, 100) == 0);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", bsp, 0) == 0);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", NULL, length) == 0 && EditorMaterials_AddBsp (NULL, "maps/x.bsp", bsp, length) == 0);
	unsigned char *copy = malloc (length); assert (copy); memcpy (copy, bsp, length);
	put_u32 (copy, 30); assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", copy, length) == 0);
	put_u32 (copy, 29); put_u32 (copy + 4 + 2 * 8, 0xfffffff0u);
	assert (EditorMaterials_AddBsp (&library, "maps/x.bsp", copy, length) == 0);
	free (copy);
}static void test_tile_size (void)
{
	static const int cases[][4] = {{64, 64, 64, 64}, {128, 128, 128, 128}, {256, 256, 128, 128}, {1024, 1024, 128, 128}, {512, 256, 128, 64},
		{129, 16, 64, 16}, {100, 60, 96, 64}, {300, 300, 80, 80}, {24, 24, 32, 32}, {23, 23, 16, 16}, {1, 1, 16, 16}, {2048, 16, 128, 16},
		{0, -5, 16, 16}, {40, 104, 48, 112}, {120, 120, 128, 128}, {64, 512, 16, 128}};
	for (size_t i = 0; i < sizeof (cases) / sizeof (cases[0]); ++i)
	{
		int w = 0, h = 0; EditorMaterials_TileSize (cases[i][0], cases[i][1], &w, &h);
		if (w != cases[i][2] || h != cases[i][3]) fprintf (stderr, "%d x %d gave %d x %d\n", cases[i][0], cases[i][1], w, h);
		assert (w == cases[i][2] && h == cases[i][3]);
	}
}
static void test_build_wad (void)
{
	/* A palette whose first 224 colours are greys by index and whose last
	 * 32 are pure red: the game's full-bright colours, which a compiled
	 * texture must not use by accident. */
	uint8_t palette[768], *wad = NULL, *picture = NULL; size_t length = 0; int w = 0, h = 0;
	for (int i = 0; i < 256; ++i) { palette[i * 3] = i < 224 ? (uint8_t)i : 255; palette[i * 3 + 1] = palette[i * 3 + 2] = i < 224 ? (uint8_t)i : 0; }
	/* A 32 by 32 image: left half grey 100, right half pure red. A 64 by 16 one of grey 50, to be made 32 by 16. */
	static uint8_t halves[32 * 32 * 4], strip[64 * 16 * 4];
	for (int i = 0; i < 32 * 32; ++i)
	{
		const int red = i % 32 >= 16;
		halves[i * 4] = red ? 255 : 100; halves[i * 4 + 1] = halves[i * 4 + 2] = red ? 0 : 100; halves[i * 4 + 3] = 255;
	}
	for (int i = 0; i < 64 * 16; ++i) { strip[i * 4] = strip[i * 4 + 1] = strip[i * 4 + 2] = 50; strip[i * 4 + 3] = 255; }
	const editor_wad_texture_t textures[] = {{"halves~1a2b", halves, 32, 32, 32, 32}, {"*strip", strip, 64, 16, 32, 16}};
	assert (EditorMaterials_BuildWad (textures, 2, palette, &wad, &length) && wad);
	/* The library reads it back: two textures of the tile sizes. */
	editor_materials_t library = {0};
	assert (EditorMaterials_AddWad (&library, "built.wad", wad, length) == 2);
	const editor_material_t *a = EditorMaterials_Find (&library, "halves~1a2b"), *b = EditorMaterials_Find (&library, "*strip");
	assert (a && a->width == 32 && a->height == 32 && b && b->width == 32 && b->height == 16);
	EditorMaterials_Free (&library);
	/* The picture comes back in palette colours: grey as it was, and red as
	 * the nearest of the ordinary colours, never a full-bright one. */
	assert (EditorMaterials_WadImage (wad, length, "halves~1a2b", palette, &picture, &w, &h) && w == 32 && h == 32);
	assert (picture[0] == 100 && picture[1] == 100 && picture[2] == 100 && picture[15 * 4] == 100);
	const uint8_t *red = picture + 16 * 4; assert (red[0] == red[1] && red[1] == red[2] && red[0] < 224); /* a grey, since that is all there is */
	free (picture);
	assert (EditorMaterials_WadImage (wad, length, "*strip", palette, &picture, &w, &h) && w == 32 && h == 16 && picture[0] == 50 && picture[(32 * 16 - 1) * 4] == 50);
	free (picture);
	/* The file itself: a directory after the lumps, each lump a header and four sizes of the picture. */
	assert (!memcmp (wad, "WAD2", 4) && get_u32 (wad + 4) == 2);
	const size_t first = 40 + 32 * 32 * 85 / 64, second = 40 + 32 * 16 * 85 / 64, directory = get_u32 (wad + 8);
	assert (directory == 12 + first + second && length == directory + 64);
	assert (get_u32 (wad + directory) == 12 && get_u32 (wad + directory + 4) == first && get_u32 (wad + directory + 8) == first && wad[directory + 12] == 'D' && !wad[directory + 13]);
	assert (!strcmp ((const char *)wad + directory + 16, "halves~1a2b") && !strcmp ((const char *)wad + directory + 32 + 16, "*strip"));
	assert (get_u32 (wad + directory + 32) == 12 + first && get_u32 (wad + directory + 36) == second);
	const uint8_t *lump = wad + 12;
	assert (!strcmp ((const char *)lump, "halves~1a2b") && get_u32 (lump + 16) == 32 && get_u32 (lump + 20) == 32);
	assert (get_u32 (lump + 24) == 40 && get_u32 (lump + 28) == 40 + 1024 && get_u32 (lump + 32) == 40 + 1024 + 256 && get_u32 (lump + 36) == 40 + 1024 + 256 + 64);
	/* The smaller copies are of the same picture: left grey, right not; no pixel anywhere is a full-bright index. */
	assert (lump[40 + 1024] == 100 && lump[40 + 1024 + 15] != 100 && lump[40 + 1024 + 256 + 64] == 100 && lump[40 + 1024 + 256 + 64 + 3] != 100);
	for (size_t i = 40; i < first; ++i) assert (lump[i] < 224);
	free (wad); wad = NULL;
	/* No textures: a valid, empty WAD. */
	assert (EditorMaterials_BuildWad (NULL, 0, palette, &wad, &length) && length == 12 && get_u32 (wad + 4) == 0 && get_u32 (wad + 8) == 12);
	assert (EditorMaterials_AddWad (&library, "empty.wad", wad, length) == 0); free (wad); wad = NULL;
	/* What cannot be built. */
	editor_wad_texture_t bad = textures[0];
	bad.tile_width = 24; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length)); /* not a multiple of 16 */
	bad = textures[0]; bad.tile_height = 0; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	bad = textures[0]; bad.tile_width = 8192; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	bad = textures[0]; bad.rgba = NULL; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	bad = textures[0]; bad.width = 0; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	bad = textures[0]; bad.name[0] = 0; assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	bad = textures[0]; memset (bad.name, 'x', sizeof (bad.name)); assert (!EditorMaterials_BuildWad (&bad, 1, palette, &wad, &length));
	const editor_wad_texture_t twice[] = {textures[0], textures[0]};
	assert (!EditorMaterials_BuildWad (twice, 2, palette, &wad, &length) && !wad);
	assert (!EditorMaterials_BuildWad (textures, 2, NULL, &wad, &length) && !EditorMaterials_BuildWad (textures, 2, palette, NULL, &length) && !EditorMaterials_BuildWad (NULL, 2, palette, &wad, &length));
	/* Colours are matched on all three channels: two palette entries with
	 * the same red, and a pixel near the second in green and blue. */
	uint8_t tinted[768], pixel[16 * 16 * 4]; memset (tinted, 0, sizeof (tinted));
	tinted[10 * 3] = 100; tinted[11 * 3] = 100; tinted[11 * 3 + 1] = 200; tinted[11 * 3 + 2] = 50;
	for (int i = 0; i < 256; ++i) { pixel[i * 4] = 100; pixel[i * 4 + 1] = 190; pixel[i * 4 + 2] = 60; pixel[i * 4 + 3] = 255; }
	const editor_wad_texture_t one = {"tint", pixel, 16, 16, 16, 16};
	assert (EditorMaterials_BuildWad (&one, 1, tinted, &wad, &length) && wad[12 + 40] == 11); free (wad); wad = NULL;
	/* A picture larger than its tile is averaged down; one smaller is enlarged. */
	static uint8_t checker[64 * 64 * 4], tiny[4 * 4 * 4];
	for (int i = 0; i < 64 * 64; ++i) { const uint8_t v = (i % 64 + i / 64) % 2 ? 200 : 0; checker[i * 4] = checker[i * 4 + 1] = checker[i * 4 + 2] = v; checker[i * 4 + 3] = 255; }
	for (int i = 0; i < 16; ++i) { tiny[i * 4] = tiny[i * 4 + 1] = tiny[i * 4 + 2] = i % 4 < 2 ? 30 : 90; tiny[i * 4 + 3] = 255; }
	const editor_wad_texture_t scaled[] = {{"checker", checker, 64, 64, 16, 16}, {"tiny", tiny, 4, 4, 16, 16}};
	assert (EditorMaterials_BuildWad (scaled, 2, palette, &wad, &length));
	assert (EditorMaterials_WadImage (wad, length, "checker", palette, &picture, &w, &h) && w == 16 && picture[0] == 100 && picture[255 * 4] == 100); free (picture);
	assert (EditorMaterials_WadImage (wad, length, "tiny", palette, &picture, &w, &h) && w == 16 && picture[0] == 30 && picture[7 * 4] == 30 && picture[8 * 4] == 90 && picture[15 * 4] == 90);
	free (picture); free (wad);
}

/* The game finds a file only under its own spelling. */
static void test_game_name (void)
{
	editor_materials_t library = {0}; char name[EDITOR_MATERIAL_NAME_MAX];
	static const uint8_t no_wad[12] = "WAD2";
	assert (EditorMaterials_AddImage (&library, "textures/Walls/Old_Town/Brick_Red.PNG") && EditorMaterials_AddImage (&library, "textures/Liquids/#Slime.tga"));
	assert (EditorMaterials_AddImage (&library, "textures/plain.jpeg") && EditorMaterials_AddImage (&library, "textures/#Top.png"));
	assert (!EditorMaterials_AddWad (&library, "base.wad", no_wad, sizeof (no_wad)));
	const editor_material_t *brick = EditorMaterials_Find (&library, "walls/old_town/brick_red"), *slime = EditorMaterials_Find (&library, "liquids/*slime");
	const editor_material_t *plain = EditorMaterials_Find (&library, "plain"), *top = EditorMaterials_Find (&library, "*top");
	assert (brick && slime && plain && top);
	EditorMaterials_GameName (brick, name); assert (!strcmp (name, "Walls/Old_Town/Brick_Red"));
	EditorMaterials_GameName (slime, name); assert (!strcmp (name, "Liquids/*Slime"));
	EditorMaterials_GameName (plain, name); assert (!strcmp (name, "plain"));
	EditorMaterials_GameName (top, name); assert (!strcmp (name, "*Top"));
	/* One that is only in a WAD keeps its name. */
	editor_material_t wad_only = {.name = "stone1", .sources = EDITOR_MATERIAL_WAD, .wad = "base.wad", .image = "textures/STONE1.png"};
	EditorMaterials_GameName (&wad_only, name); assert (!strcmp (name, "stone1"));
	/* The longest name, in upper case. */
	char path[EDITOR_MATERIAL_PATH_MAX] = "textures/", expected[EDITOR_MATERIAL_NAME_MAX];
	memset (path + 9, 'Q', 255); memcpy (path + 9 + 255, ".png", 5);
	memset (expected, 'Q', 255); expected[255] = 0;
	assert (EditorMaterials_AddImage (&library, path));
	char lowered[EDITOR_MATERIAL_NAME_MAX]; memset (lowered, 'q', 255); lowered[255] = 0;
	const editor_material_t *longest = EditorMaterials_Find (&library, lowered);
	assert (longest);
	EditorMaterials_GameName (longest, name); assert (!strcmp (name, expected));
	EditorMaterials_Free (&library);
}

static void test_liquid (void)
{
	assert (EditorMaterials_IsLiquid ("*water") && EditorMaterials_IsLiquid ("liquids/*slime") && EditorMaterials_IsLiquid ("a/b/*"));
	assert (!EditorMaterials_IsLiquid ("water") && !EditorMaterials_IsLiquid ("*liquids/slime") && !EditorMaterials_IsLiquid ("liquids/s*lime"));
	assert (!EditorMaterials_IsLiquid ("") && !EditorMaterials_IsLiquid (NULL) && !EditorMaterials_IsLiquid ("liquids/"));
}

/* The compiler's own rule (TextureAxisFromPlane with its default
 * settings), so that the editor shows a face as a playtest will. */
static void test_world_uv (void)
{
	static const float base[6][3][3] = {
		{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}}, {{0, 0, -1}, {1, 0, 0}, {0, -1, 0}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, -1}},
		{{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}};
	static const float normals[][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {1, 1, 0}, {-1, 1, 0}, {1, 0, 1}, {0, 1, 1},
		{0, -1, -1}, {1, 1, 1}, {-1, -1, -1}, {3, 2, 1}, {1, 3, 2}, {2, 1, 3}, {0.6f, -0.8f, 0}, {-0.8f, 0.6f, 0.1f}, {0.1f, 0.2f, -0.3f}, {5, -5, 4.99f}};
	static const float point[3] = {96, -40, 72};
	for (size_t n = 0; n < sizeof (normals) / sizeof (normals[0]); ++n)
	{
		int	  best_axis = 0;
		float best = 0, uv[2];
		for (int i = 0; i < 6; ++i)
		{
			const float dot = normals[n][0] * base[i][0][0] + normals[n][1] * base[i][0][1] + normals[n][2] * base[i][0][2];
			if (dot > best) { best = dot; best_axis = i; }
		}
		const float s = point[0] * base[best_axis][1][0] + point[1] * base[best_axis][1][1] + point[2] * base[best_axis][1][2];
		const float t = point[0] * base[best_axis][2][0] + point[1] * base[best_axis][2][1] + point[2] * base[best_axis][2][2];
		EditorMaterials_WorldUV (normals[n], point, NULL, 64, 32, uv);
		assert (uv[0] == s / 64 && uv[1] == t / 32);
	}
	/* A floor: across with x, down the picture as y falls. A wall: down the picture as z falls. */
	float uv[2];
	EditorMaterials_WorldUV ((const float[3]){0, 0, 1}, (const float[3]){128, 64, 500}, NULL, 128, 64, uv); assert (uv[0] == 1 && uv[1] == -1);
	EditorMaterials_WorldUV ((const float[3]){1, 0, 0}, (const float[3]){500, 128, 64}, NULL, 128, 64, uv); assert (uv[0] == 1 && uv[1] == -1);
	EditorMaterials_WorldUV ((const float[3]){0, 1, 0}, (const float[3]){128, 500, 64}, NULL, 128, 64, uv); assert (uv[0] == 1 && uv[1] == -1);
	/* Aligned: the compiler's own arithmetic (SetTexinfo_QuakeEd), written
	 * out as it is there, for every way a face can face. */
	static const double alignments[][5] = {{0, 0, 1, 1, 0}, {8, -16, 1, 1, 0}, {0, 0, 2, 0.5, 0}, {0, 0, 1, 1, 30}, {8, -16, 2, 0.5, 30}, {3, 5, -2, 4, -135},
		{0, 0, 0, 0, 90}, {-100, 250, 0.25, -0.125, 359.5}, {1, 2, 3, 4, 180}};
	for (size_t n = 0; n < sizeof (normals) / sizeof (normals[0]); ++n)
		for (size_t a = 0; a < sizeof (alignments) / sizeof (alignments[0]); ++a)
		{
			int	   best_axis = 0;
			float  best = 0, got[2];
			double vecs[2][3], out[2];
			for (int i = 0; i < 6; ++i)
			{
				const float dot = normals[n][0] * base[i][0][0] + normals[n][1] * base[i][0][1] + normals[n][2] * base[i][0][2];
				if (dot > best) { best = dot; best_axis = i; }
			}
			for (int i = 0; i < 2; ++i) for (int j = 0; j < 3; ++j) vecs[i][j] = base[best_axis][1 + i][j];
			const double ang = alignments[a][4] / 180.0 * 3.14159265358979323846, sinv = sin (ang), cosv = cos (ang);
			const int	 sv = vecs[0][0] ? 0 : vecs[0][1] ? 1 : 2, tv = vecs[1][0] ? 0 : vecs[1][1] ? 1 : 2;
			for (int i = 0; i < 2; ++i)
			{
				const double ns = cosv * vecs[i][sv] - sinv * vecs[i][tv], nt = sinv * vecs[i][sv] + cosv * vecs[i][tv];
				vecs[i][sv] = ns; vecs[i][tv] = nt;
			}
			for (int i = 0; i < 2; ++i)
			{
				const double scale = alignments[a][2 + i] ? alignments[a][2 + i] : 1;
				out[i] = (point[0] * vecs[i][0] + point[1] * vecs[i][1] + point[2] * vecs[i][2]) / scale + alignments[a][i];
			}
			EditorMaterials_WorldUV (normals[n], point, alignments[a], 64, 32, got);
			assert (fabs (got[0] - out[0] / 64) < 1e-5 && fabs (got[1] - out[1] / 32) < 1e-5);
			if (!a) { float plain[2]; EditorMaterials_WorldUV (normals[n], point, NULL, 64, 32, plain); assert (plain[0] == got[0] && plain[1] == got[1]); }
		}
	/* By hand, on a floor. A shift moves the picture by texels; a scale of
	 * two makes each texel two units; a quarter turn swaps the directions. */
	const float up[3] = {0, 0, 1}, at[3] = {8, 4, 0};
	EditorMaterials_WorldUV (up, at, (const double[5]){16, 32, 1, 1, 0}, 64, 64, uv); assert (uv[0] == (8 + 16) / 64.0f && uv[1] == (-4 + 32) / 64.0f);
	EditorMaterials_WorldUV (up, at, (const double[5]){0, 0, 2, 4, 0}, 64, 64, uv); assert (uv[0] == 4 / 64.0f && uv[1] == -1 / 64.0f);
	EditorMaterials_WorldUV (up, at, (const double[5]){0, 0, 1, 1, 90}, 64, 64, uv); assert (fabsf (uv[0] - 4 / 64.0f) < 1e-6f && fabsf (uv[1] - 8 / 64.0f) < 1e-6f);
	EditorMaterials_WorldUV (up, at, (const double[5]){0, 0, -1, 1, 0}, 64, 64, uv); assert (uv[0] == -8 / 64.0f && uv[1] == -4 / 64.0f);
	/* A scale is applied before the shift, which stays in texels. */
	EditorMaterials_WorldUV (up, at, (const double[5]){16, 0, 2, 1, 0}, 64, 64, uv); assert (uv[0] == (4 + 16) / 64.0f);
	/* A size that is not known does not divide by nothing. */
	EditorMaterials_WorldUV ((const float[3]){0, 0, 1}, (const float[3]){8, 4, 0}, NULL, 0, -5, uv); assert (uv[0] == 8 && uv[1] == -4);
}

/* Fit lays one whole picture over the face: its corners are at the
 * picture's corners, whatever size either is. */
static void test_fit (void)
{
	static const struct { float normal[3], points[4][3]; int tile[2]; } cases[] = {
		{{0, 0, 1}, {{0, 0, 0}, {128, 0, 0}, {128, 64, 0}, {0, 64, 0}}, {64, 64}},
		{{0, 0, -1}, {{-96, 32, 128}, {160, 32, 128}, {160, 224, 128}, {-96, 224, 128}}, {128, 32}},
		{{1, 0, 0}, {{256, -40, 8}, {256, 88, 8}, {256, 88, 200}, {256, -40, 200}}, {16, 128}},
		{{0, -1, 0}, {{1000, 64, -64}, {1024, 64, -64}, {1024, 64, 448}, {1000, 64, 448}}, {64, 64}},
		{{0.6f, 0.8f, 0}, {{0, 100, 0}, {80, 40, 0}, {80, 40, 96}, {0, 100, 96}}, {32, 64}},
		{{0, 0, 1}, {{5000, 7000, 0}, {5001, 7000, 0}, {5001, 7003, 0}, {5000, 7003, 0}}, {128, 128}}};
	for (size_t c = 0; c < sizeof (cases) / sizeof (cases[0]); ++c)
	{
		double alignment[5] = {9, 9, 9, 9, 9};
		float  low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f};
		EditorMaterials_FitAlignment (cases[c].normal, cases[c].points, 4, cases[c].tile[0], cases[c].tile[1], alignment);
		assert (alignment[4] == 0 && alignment[2] > 0 && alignment[3] > 0);
		assert (fabs (alignment[0]) < cases[c].tile[0] && fabs (alignment[1]) < cases[c].tile[1]);
		for (int p = 0; p < 4; ++p)
		{
			float uv[2];
			EditorMaterials_WorldUV (cases[c].normal, cases[c].points[p], alignment, cases[c].tile[0], cases[c].tile[1], uv);
			for (int i = 0; i < 2; ++i) { if (uv[i] < low[i]) low[i] = uv[i]; if (uv[i] > high[i]) high[i] = uv[i]; }
		}
		/* One repeat exactly, starting on a whole one. */
		for (int i = 0; i < 2; ++i) assert (fabsf (high[i] - low[i] - 1) < 1e-4f && fabsf (low[i] - roundf (low[i])) < 1e-4f);
	}
	/* The first case by hand: 128 by 64 units under a 64 by 64 picture. */
	double alignment[5];
	EditorMaterials_FitAlignment (cases[0].normal, cases[0].points, 4, 64, 64, alignment);
	assert (alignment[0] == 0 && alignment[2] == 2 && alignment[3] == 1 && alignment[4] == 0 && !signbit (alignment[0]));
	/* Down the picture is the way y falls, so the top is at y = 64: sixty-four texels up, which is none. */
	assert (alignment[1] == 0 && !signbit (alignment[1]));
	/* A face with no extent one way is left at one texel to the unit that way. */
	static const float line[3][3] = {{0, 0, 0}, {64, 0, 0}, {128, 0, 0}};
	EditorMaterials_FitAlignment (cases[0].normal, line, 3, 64, 64, alignment);
	assert (alignment[2] == 2 && alignment[3] == 1 && alignment[4] == 0);
	/* Nor does an unknown size divide by nothing. */
	EditorMaterials_FitAlignment (cases[0].normal, cases[0].points, 4, 0, -1, alignment);
	assert (alignment[2] == 128 && alignment[3] == 64);
}

static void test_merge_wad (void)
{
	uint8_t palette[768], *merged = NULL, *extra = NULL; size_t length = 0, extra_length = 0;
	for (int i = 0; i < 256; ++i) { palette[i * 3] = i < 224 ? (uint8_t)i : 255; palette[i * 3 + 1] = palette[i * 3 + 2] = i < 224 ? (uint8_t)i : 0; }
	/* A base WAD with a texture to replace, another to keep, and a lump that is
	 * not a texture at all. */
	static unsigned char base[4096];
	const wad_entry_t entries[] = {{"STONE1", 'D', 64, 64}, {"other", 'D', 32, 32}, {"marker", 'B', 0, 0}};
	const size_t base_length = make_wad (base, entries, 3);
	/* New pictures: stone1 is now 16 by 16, and fresh is new. */
	static uint8_t stone[16 * 16 * 4], fresh[16 * 16 * 4];
	for (int i = 0; i < 16 * 16; ++i) { stone[i * 4] = 40; stone[i * 4 + 1] = 50; stone[i * 4 + 2] = 60; stone[i * 4 + 3] = 255;
		fresh[i * 4] = 160; fresh[i * 4 + 1] = 170; fresh[i * 4 + 2] = 180; fresh[i * 4 + 3] = 255; }
	const editor_wad_texture_t textures[] = {{"stone1", stone, 16, 16, 16, 16}, {"fresh", fresh, 16, 16, 16, 16}};
	assert (EditorMaterials_MergeWad (base, base_length, textures, 2, palette, &merged, &length) && merged);
	/* The library sees all three textures; stone1 is the new size and the
	 * other two are untouched. */
	editor_materials_t library = {0};
	assert (EditorMaterials_AddWad (&library, "merged.wad", merged, length) == 3);
	assert (EditorMaterials_Find (&library, "stone1")->width == 16 && EditorMaterials_Find (&library, "other")->width == 32 &&
		EditorMaterials_Find (&library, "fresh")->width == 16);
	EditorMaterials_Free (&library);
	/* The non-texture lump survives, and the replaced name appears once. */
	const size_t directory = read_dir (merged);
	assert (get_u32 (merged + 4) == 4);
	int markers = 0, stone_lumps = 0;
	for (size_t i = 0; i < 4; ++i)
	{
		const char *name = (const char *)merged + directory + i * 32 + 16;
		if (!strcmp (name, "marker")) ++markers;
		if (!strcmp (name, "stone1")) ++stone_lumps;
	}
	assert (markers == 1 && stone_lumps == 1);
	/* A WAD that is not WAD2 is refused; an absent base behaves like BuildWad. */
	free (merged); merged = NULL;
	assert (!EditorMaterials_MergeWad ("NOPE", 4, textures, 2, palette, &merged, &length) && !merged);
	assert (EditorMaterials_MergeWad (NULL, 0, textures, 2, palette, &merged, &length) && merged);
	assert (EditorMaterials_AddWad (&library, "new.wad", merged, length) == 2);
	EditorMaterials_Free (&library); free (merged);
	assert (!EditorMaterials_MergeWad (base, base_length, textures, 2, NULL, &extra, &extra_length) && !extra);
}

int main (void)
{
	test_fit ();
	test_world_uv ();
	test_liquid ();
	test_game_name ();
	test_tile_size ();
	test_build_wad ();
	test_merge_wad ();
	test_shrink ();
	test_wad_image ();
	test_names ();
	test_images ();
	test_nodraw ();
	test_materialx ();
	test_parts ();
	test_wads ();
	test_bsp ();
	test_order_and_search ();
	puts ("editor material library tests passed");
	return 0;
}
