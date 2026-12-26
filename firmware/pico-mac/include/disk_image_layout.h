/* See src/disk_image_layout.c */
#ifndef DISK_IMAGE_LAYOUT_H
#define DISK_IMAGE_LAYOUT_H

#include <stdint.h>

enum { DISK_IMAGE_UNKNOWN = 0, DISK_IMAGE_BARE, DISK_IMAGE_DISKCOPY, DISK_IMAGE_PARTITION };

/* Read len bytes at pos into buf; 0 = ok */
typedef int (*disk_image_read_fn)(void *ctx, uint64_t pos, uint8_t *buf, unsigned int len);

/* Returns the kind of file, and where its volume starts and how long it is (a multiple of 512) */
int disk_image_layout(disk_image_read_fn rd, void *ctx, uint64_t file_size, uint64_t *offset, uint64_t *size);

#endif
