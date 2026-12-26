/* grey_panel.h: the panel's own grey levels (2 and 4 bits a dot) beside the 1-bit pictures of video_ls060.c (../../vga/README.md, "Grey").
 * grey_panel.inc is part of video_ls060.c when that is built with GREY=1. All of it runs on core 0 but for grey_release(). */
#ifndef GREY_PANEL_H
#define GREY_PANEL_H
#include <stdint.h>
#include <stdbool.h>
/* the hooks in video_ls060.c */
static bool grey_load(void);		/* a load is due: true if it is one of ours, and begun */
static bool grey_more(void);		/* a load is under way: true if it is not at its end yet */
static bool grey_switching(void);	/* the panel is to be set to another way of loading: true if no load may begin now */
#endif
