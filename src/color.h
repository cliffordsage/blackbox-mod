#ifndef COLOR_H
#define COLOR_H
#include <stdint.h>
#include "b2.h"
/* Interface colours (src/color.c). */
#define COLOR_STOCK 0x0000fa00u          /* hue 0, saturation 100 %, no tint: the colours as they are */
#define COLOR_NONE  0xffffffffu          /* no settings give this key: the CLUT is to be written */
#define OS1_ID0     0x1dbu               /* OpenSynth's 24 controls (lira_pad.c P0, octls), in groups of four */
#define OS1_GROUPS  6
struct color_state {
    uint32_t key;                        /* the settings the CLUT's stock colours were made with */
    uint32_t theme;                      /* the machine page whose colours are in the CLUT (looper_page.c clut_write), 0 = the stock screens' */
};
#define COLOR_ST ((volatile struct color_state *)b2_itcm(0x110u))      /* ITCM, in the 512 bytes src/cave.ld leaves empty: not cached, and off the cache line of the card loader's marks (src/b2.h) */
uint32_t color_map(uint32_t argb);       /* a colour as the settings want it */
#endif
