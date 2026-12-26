/* video_vnb.h : vnbvga behind x86/pc/video_if.h */
#ifndef VIDEO_VNB_H
#define VIDEO_VNB_H
#include "video_if.h"
#include "vnbvga.h"
/* vram: 256 KB, 4-byte aligned. frame: the panel's, w x h dots, stride bytes a line; draw() keeps it up to date.
 * now_us: the clock for 3DAh; NULL: the time poll() last brought, which moves once a run slice. Set v->opt afterwards. */
void video_vnb_init(video_if *vi, vnbvga_t *v, uint8_t *vram, uint32_t vram_size, uint8_t *frame, int w, int h, int stride, uint32_t (*now_us)(void *));
/* The flat path (vnbvga.h): buf, 64 KB, 4-byte aligned, best in fast memory. After video_vnb_init and before pc_init; without this call, or
 * with NULL, or with a CPU that has no vnb386_direct(), there is none. The frame must be 800 x 600. */
void video_vnb_flat(uint8_t *buf);
#endif
