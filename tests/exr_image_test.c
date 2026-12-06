#include "exr_image.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
	unsigned char *data;
	size_t size, capacity;
} buffer_t;

static void reserve (buffer_t *buffer, size_t extra)
{
	if (buffer->size + extra <= buffer->capacity)
		return;
	size_t capacity = buffer->capacity ? buffer->capacity : 256;
	while (capacity < buffer->size + extra)
		capacity *= 2;
	buffer->data = realloc (buffer->data, capacity);
	assert (buffer->data);
	buffer->capacity = capacity;
}

static void put8 (buffer_t *buffer, unsigned value)
{
	reserve (buffer, 1);
	buffer->data[buffer->size++] = (unsigned char)value;
}

static void put16 (buffer_t *buffer, unsigned value)
{
	put8 (buffer, value & 0xff);
	put8 (buffer, (value >> 8) & 0xff);
}

static void put32 (buffer_t *buffer, uint32_t value)
{
	put16 (buffer, value & 0xffff);
	put16 (buffer, value >> 16);
}

static void put64 (buffer_t *buffer, uint64_t value)
{
	put32 (buffer, (uint32_t)value);
	put32 (buffer, (uint32_t)(value >> 32));
}

static void put_data (buffer_t *buffer, const void *data, size_t size)
{
	reserve (buffer, size);
	memcpy (buffer->data + buffer->size, data, size);
	buffer->size += size;
}

static void put_string (buffer_t *buffer, const char *text)
{
	put_data (buffer, text, strlen (text) + 1);
}

static void put_attribute (buffer_t *buffer, const char *name, const char *type,
	const void *value, uint32_t size)
{
	put_string (buffer, name);
	put_string (buffer, type);
	put32 (buffer, size);
	put_data (buffer, value, size);
}

typedef struct
{
	const char *name;
	unsigned short half;
} test_channel_t;

/* Builds a 4x4 uncompressed scanline image. */
static unsigned char *make_exr (const test_channel_t *channels, int channel_count, size_t *out_size)
{
	const int width = 4, height = 4;
	buffer_t out = {0}, list = {0};
	for (int c = 0; c < channel_count; ++c)
	{
		put_string (&list, channels[c].name);
		put32 (&list, 1); // HALF
		put32 (&list, 0); // pLinear and reserved
		put32 (&list, 1); // xSampling
		put32 (&list, 1); // ySampling
	}
	put8 (&list, 0);

	put32 (&out, 0x01312f76u);
	put32 (&out, 2);
	put_attribute (&out, "channels", "chlist", list.data, (uint32_t)list.size);
	const unsigned char compression = 0;
	put_attribute (&out, "compression", "compression", &compression, 1);
	const int32_t window[4] = {0, 0, width - 1, height - 1};
	put_attribute (&out, "dataWindow", "box2i", window, sizeof (window));
	const unsigned char line_order = 0;
	put_attribute (&out, "lineOrder", "lineOrder", &line_order, 1);
	const uint32_t one = 0x3f800000u, center[2] = {0, 0};
	put_attribute (&out, "pixelAspectRatio", "float", &one, 4);
	put_attribute (&out, "screenWindowCenter", "v2f", center, 8);
	put_attribute (&out, "screenWindowWidth", "float", &one, 4);
	put8 (&out, 0);
	free (list.data);

	const size_t table_at = out.size;
	for (int y = 0; y < height; ++y)
		put64 (&out, 0);
	for (int y = 0; y < height; ++y)
	{
		buffer_t row = {0};
		for (int c = 0; c < channel_count; ++c)
			for (int x = 0; x < width; ++x)
				put16 (&row, channels[c].half);
		const uint64_t offset = out.size;
		memcpy (out.data + table_at + (size_t)y * 8, &offset, 8);
		put32 (&out, (uint32_t)y);
		put32 (&out, (uint32_t)row.size);
		put_data (&out, row.data, row.size);
		free (row.data);
	}

	*out_size = out.size;
	return out.data;
}

static void test_uncompressed (int gray)
{
	test_channel_t rgba[4] = {{"B", 0x3a00}, {"G", 0x3400}, {"R", 0x3800}, {"A", 0x3c00}};
	test_channel_t luminance[1] = {{"Y", 0x3800}};
	size_t size = 0;
	unsigned char *file = make_exr (gray ? luminance : rgba, gray ? 1 : 4, &size);
	assert (file && size);
	int width = 0, height = 0;
	char error[256] = "";
	unsigned char *pixels = EXR_Decode (file, size, &width, &height, error, sizeof (error));
	assert (pixels);
	assert (width == 4 && height == 4);
	for (int i = 0; i < width * height; ++i)
	{
		assert (pixels[i * 4 + 0] == 128);
		assert (pixels[i * 4 + 1] == (gray ? 128 : 64));
		assert (pixels[i * 4 + 2] == (gray ? 128 : 191));
		assert (pixels[i * 4 + 3] == 255);
	}
	free (pixels);

	/* A damaged file is refused rather than read out of bounds. */
	pixels = EXR_Decode (file, size / 2, &width, &height, error, sizeof (error));
	assert (!pixels && error[0]);
	free (file);
}

static unsigned char *read_file (const char *path, size_t *size)
{
	FILE *handle = fopen (path, "rb");
	if (!handle)
		return NULL;
	fseek (handle, 0, SEEK_END);
	const long length = ftell (handle);
	fseek (handle, 0, SEEK_SET);
	unsigned char *data = length > 0 ? malloc ((size_t)length) : NULL;
	if (data && fread (data, 1, (size_t)length, handle) != (size_t)length)
	{
		free (data);
		data = NULL;
	}
	fclose (handle);
	*size = data ? (size_t)length : 0;
	return data;
}

/* A compressed half image written by another encoder, so inflate, predictor,
 * reorder and the PIZ wavelet path are covered by real data. */
static void test_fixture (const char *path)
{
	if (!path)
		return;
	size_t size = 0;
	unsigned char *file = read_file (path, &size);
	assert (file && size);
	int width = 0, height = 0;
	char error[256] = "";
	unsigned char *pixels = EXR_Decode (file, size, &width, &height, error, sizeof (error));
	if (!pixels)
		fprintf (stderr, "EXR fixture %s failed: %s\n", path, error);
	assert (pixels);
	assert (width == 16 && height == 16);
	for (int i = 0; i < width * height; ++i)
	{
		assert (pixels[i * 4 + 0] == 128);
		assert (pixels[i * 4 + 1] == 64);
		assert (pixels[i * 4 + 2] == 191);
		assert (pixels[i * 4 + 3] == 255);
	}
	free (pixels);
	free (file);
}

/* A grey DWAA image: the lossy DCT, grey-channel and alpha-less paths. */
static void test_dwa_fixture (const char *path)
{
	if (!path)
		return;
	size_t size = 0;
	unsigned char *file = read_file (path, &size);
	assert (file && size);
	int width = 0, height = 0;
	char error[256] = "";
	unsigned char *pixels = EXR_Decode (file, size, &width, &height, error, sizeof (error));
	if (!pixels)
		fprintf (stderr, "EXR fixture %s failed: %s\n", path, error);
	assert (pixels);
	assert (width == 2048 && height == 32);
	long total = 0;
	int lowest = 255, highest = 0;
	for (int i = 0; i < width * height; ++i)
	{
		const int value = pixels[i * 4];
		assert (pixels[i * 4 + 1] == value && pixels[i * 4 + 2] == value);
		assert (pixels[i * 4 + 3] == 255);
		total += value;
		if (value < lowest) lowest = value;
		if (value > highest) highest = value;
	}
	const double mean = (double)total / (width * height);
	assert (mean > 192.5 && mean < 193.8);
	assert (lowest >= 189 && lowest <= 193);
	assert (highest >= 197 && highest <= 201);
	free (pixels);
	free (file);
}

/* A single Y channel, as roughness maps are stored. */
static void test_gray_fixture (const char *path)
{
	if (!path)
		return;
	size_t size = 0;
	unsigned char *file = read_file (path, &size);
	assert (file && size);
	int width = 0, height = 0;
	char error[256] = "";
	unsigned char *pixels = EXR_Decode (file, size, &width, &height, error, sizeof (error));
	if (!pixels)
		fprintf (stderr, "EXR fixture %s failed: %s\n", path, error);
	assert (pixels);
	assert (width == 16 && height == 16);
	for (int i = 0; i < width * height; ++i)
	{
		assert (pixels[i * 4 + 0] == 128);
		assert (pixels[i * 4 + 1] == 128);
		assert (pixels[i * 4 + 2] == 128);
		assert (pixels[i * 4 + 3] == 255);
	}
	free (pixels);
	free (file);
}

static void test_not_exr (void)
{
	const unsigned char junk[16] = {1, 2, 3, 4};
	int width = 0, height = 0;
	char error[256] = "";
	assert (!EXR_Decode (junk, sizeof (junk), &width, &height, error, sizeof (error)));
	assert (error[0]);
}

int main (int argc, char **argv)
{
	test_uncompressed (0);
	test_uncompressed (1);
	test_fixture (argc > 1 ? argv[1] : NULL);
	test_fixture (argc > 2 ? argv[2] : NULL);
	test_fixture (argc > 3 ? argv[3] : NULL);
	test_gray_fixture (argc > 4 ? argv[4] : NULL);
	test_dwa_fixture (argc > 5 ? argv[5] : NULL);
	test_not_exr ();
	puts ("EXR image tests passed");
	return 0;
}
