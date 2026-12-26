/* video_ref.h : the STAND-IN VGA: tiny386's vga.c (BSD-3 / MIT, compiled unmodified from the reference folder) behind video_if.h */
#ifndef VIDEO_REF_H
#define VIDEO_REF_H
#include "video_if.h"
void video_ref_init(video_if *v, uint8_t *vram, int vram_size, uint8_t *fb, int width, int height);
#endif
