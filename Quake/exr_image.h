#ifndef EXR_IMAGE_H
#define EXR_IMAGE_H

#include <stddef.h>

/* Decodes an OpenEXR image to RGBA8. The result is malloc'd and must be
 * released with free(). NULL is returned with a message in `error` when the
 * file cannot be read. */
unsigned char *EXR_Decode (const unsigned char *data, size_t size, int *width, int *height,
	char *error, size_t error_size);

#endif
