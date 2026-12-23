#ifndef COLOR_H
#define COLOR_H
#include <stdint.h>
/* Interface colours (src/color.c). */
#define COLOR_STOCK 0x0000fa00u          /* hue 0, saturation 100 %, no tint: the colours as they are */
struct color_state {
    uint32_t key;                        /* the settings the CLUT's stock colours were made with */
    uint32_t theme;                      /* the machine page whose colours are in the CLUT (looper_page.c clut_write), 0 = the stock screens' */
};
#define COLOR_ST ((volatile struct color_state *)0x388003d8u)      /* backup SRAM, free between b2's 0x3d4 and crash.c's 0x3f0 (src/b2.h) */
uint32_t color_map(uint32_t argb);       /* a colour as the settings want it */
#endif
