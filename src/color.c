/*
 * Interface colours. Original 1010music Blackbox, firmware 3.1.9.
 *
 * Every screen is drawn as palette indices, a byte a pixel (34 colours, ARGB, table at 0x080f1d80). When a frame is ready the stock presenter
 * (FUN_0808f7e8) has the DMA2D copy it to the display buffer and look the colours up in its CLUT, which stock loads once at boot
 * (FUN_080418c8, for both layers). So the whole interface is recoloured by rewriting those 34 words: nothing is computed per pixel, and nothing at all
 * while the settings stay as they are.
 *
 * Tools gets a fifth tab, "Col" (patches/color.py; the stock view has six tab buttons and shows as many as have a name):
 *   Hue         turns every colour round the colour wheel (100 % = all the way round)
 *   Saturation  100 % = as drawn, 0 % = black and white
 *   Tint        pulls the greys (most of the interface) towards one colour; coloured things keep part of their own
 *   Tint Hue    which colour: 0 red, 33 green, 67 blue
 * The defaults give the stock colours bit for bit. Saved in settings.tml like the other Tools settings.
 *
 * AN ADD-ON, NOT PART OF THE CAVE. This is linked by itself (src/color.ld) and appended behind the finished cave, whose bytes it does not change. So the
 * payload of flash bank 2 (BBEXTRA.BIN) is the same file with and without the colours, and a unit that already holds it has nothing to load. (Builds
 * v0.5 .. v0.5.2 had this in the cave: every address moved, bank 2 had to be rewritten, and on the unit that load kept restarting.)
 * Nothing in bank 2 may refer to anything here. Until bank 2 is paired this keeps out of the way: stock colours, stock presenter.
 *
 * The machines' pages put their own themes in the CLUT (looper_page.c clut_write) and keep the theme's number in their state; when that changes, or the
 * settings do, color_present() writes the whole CLUT again, with the theme's colours mapped like the rest.
 *
 * OpenSynth's Pos page: the rows of its 24 controls get a background a group of four (color_row). Stock has no spare colours, but the CLUT has 256 places
 * and stock uses the first 34, so the group colours follow them (GROUP_IX..). They go through map() like the rest and so follow the Colour tab.
 * (The CLUT size in FGPFCCR does not limit the look-up: stock's own layer set-up, 0x0807ae54, clears it before every frame.)
 */
#include <stdint.h>
#include "color.h"
#include "tools.h"

#define FN(addr) ((addr) | 1u)
#define fw_present   ((void (*)(void *, int))FN(0x0808f7e8))
#define fw_clut_init ((void (*)(void *))FN(0x080418c8))

#define STORE         0x24028d18u                    /* the global settings (0x24020088 + 0x8c90): +4 entries {u16 id, -, i32 value}, +0xa how many */
#define DMA2D_CR      (*(volatile uint32_t *)0x52001000u)
#define DMA2D_FGPFCCR (*(volatile uint32_t *)0x5200101cu)
#define DMA2D_BGPFCCR (*(volatile uint32_t *)0x52001024u)
#define DMA2D_FGCLUT  ((volatile uint32_t *)0x52001400u)
#define DMA2D_BGCLUT  ((volatile uint32_t *)0x52001800u)
#define PAL_STOCK     ((const uint32_t *)0x080f1d80u)
#define PAL_N         34
#define GROUP_IX      PAL_N                          /* the first palette index stock does not use */
/* The machine pages' themes: looper_page.c's own tables {u8 index, u32 colour}, in bank 2 (read only while a page of theirs shows, so it is paired), and P->_r6[1] */
struct tint {
    uint32_t ix;
    uint32_t argb;
};
extern const struct tint tint_looper[], tint_samplr[], lu_theme[], tint_mcl[];                    /* build.sh takes these and the sizes from out/cave.elf */
extern const char tint_looper_size[], tint_samplr_size[], lu_theme_size[], tint_mcl_size[];
#define PAGE_THEME    (*(const volatile uint8_t *)0x38800f8au)                                    /* 0 stock, 1 Looper, 2 SAMPLR, 3 DRONE-8, 4 MCL */
#define fw_register_num ((void (*)(void *, int, int, const char *, int, int, const char *))FN(0x0808c12c))
#define fw_store_add    ((void (*)(void *, int, int))FN(0x08093ef6))
#define TYPE_PCT      8
#define fw_fill_clip ((void (*)(const void *, const void *, unsigned, void *))FN(0x0808ea56))

/* Dark enough for the white text, and none like the pink of the selected row or the cyan of the tab. */
static const uint32_t group_col[OS1_GROUPS] = {
    0xff2c58a0,     /* oscillators: blue */
    0xff186e6e,     /* mix, FM, sub, pulse width: teal */
    0xff96541a,     /* filter: orange */
    0xff48742a,     /* filter envelope: green */
    0xff963434,     /* sync, ring mod, drive, pitch env: red */
    0xff6a48a4,     /* LFO: purple */
};

uint32_t crash_irq_off(void);
void crash_irq_on(uint32_t pm);

/* The four settings in steps of 1/250 (a byte each): hue | saturation << 8 | tint << 16 | tint hue << 24. One that is not in the store (before the settings
 * are loaded, or an image without comp's registrations) counts as its default: a plain lookup would answer 0, which is black and white. */
static uint32_t settings(void)
{
    uint32_t key = COLOR_STOCK;
    const uint8_t *e = *(const uint8_t *const *)(STORE + 4);
    unsigned n = *(const uint16_t *)(STORE + 10);
    for (; e && n; n--, e += 8) {
        unsigned k = *(const uint16_t *)e - T_UIHUE;
        if (k > 3)
            continue;
        int v = *(const int32_t *)(e + 4);
        v = v < 0 ? 0 : v > 1000 ? 1000 : v;
        key = (key & ~(0xffu << (8 * k))) | (uint32_t)(v / 4) << (8 * k);
    }
    return key;
}

static float clamp01(float x)
{
    return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

/* A pure colour's channel (0 red, 1 green, 2 blue) at hue h, in sixths of the wheel (any h >= 0). */
static float wheel(float h, int ch)
{
    h += (float)(6 - 2 * ch);
    h -= 6.0f * (float)(int)(h * (1.0f / 6.0f));
    return clamp01((h > 3.0f ? h - 3.0f : 3.0f - h) - 1.0f);
}

static uint32_t map(uint32_t argb, uint32_t key)
{
    if (key == COLOR_STOCK)
        return argb;
    float c[3], hi = 0.0f, lo = 1.0f;
    for (int i = 0; i < 3; i++) {
        c[i] = (float)((argb >> (16 - 8 * i)) & 0xffu) * (1.0f / 255.0f);
        hi = c[i] > hi ? c[i] : hi;
        lo = c[i] < lo ? c[i] : lo;
    }
    float d = hi - lo;
    if (d > 0.0f && (key & 0xffu)) {
        float h = (float)(key & 0xffu) * (6.0f / 250.0f) +
                  (hi == c[0] ? 6.0f + (c[1] - c[2]) / d : hi == c[1] ? 2.0f + (c[2] - c[0]) / d : 4.0f + (c[0] - c[1]) / d);
        for (int i = 0; i < 3; i++)
            c[i] = lo + d * wheel(h, i);
    }
    float y = 0.30f * c[0] + 0.59f * c[1] + 0.11f * c[2];
    float sat = (float)((key >> 8) & 0xffu) * (1.0f / 250.0f), th = (float)(key >> 24) * (6.0f / 250.0f);
    float own = hi > 0.0f ? sat * d / hi : 0.0f;                    /* how much colour it has itself: that much less tint, so red, green and the selection still differ */
    float t = (float)((key >> 16) & 0xffu) * (1.0f / 250.0f) * (1.0f - 0.6f * own);
    uint32_t out = argb & 0xff000000u;
    for (int i = 0; i < 3; i++) {
        float v = y + sat * (c[i] - y);
        v += t * (y * (0.35f + 0.65f * wheel(th, i)) - v);          /* never a pure colour: blue text on black could not be read */
        out |= (uint32_t)(clamp01(v) * 255.0f + 0.5f) << (16 - 8 * i);
    }
    return out;
}

/* The stock colour of palette entry i, or the one machine theme `theme` gives it. */
static uint32_t base_color(unsigned i, unsigned theme)
{
    if (i >= PAL_N)
        return group_col[i - PAL_N];
    const struct tint *t = theme == 1 ? tint_looper : theme == 2 ? tint_samplr : theme == 3 ? lu_theme : tint_mcl;
    unsigned n = (theme == 1 ? (unsigned)tint_looper_size : theme == 2 ? (unsigned)tint_samplr_size : theme == 3 ? (unsigned)lu_theme_size :
                  theme == 4 ? (unsigned)tint_mcl_size : 0u) / sizeof *t;
    for (; n; n--, t++)
        if ((t->ix & 0xffu) == i)
            return t->argb;
    return PAL_STOCK[i];
}

/* Replaces stock's CLUT load at boot (bl @0x08041a44): the CLUT holds the stock colours now, but not the groups', so the first frame writes it whatever the
 * settings. (The ITCM outlives a restart, the CLUT does not.) */
void color_boot(void *display)
{
    fw_clut_init(display);
    COLOR_ST->key = COLOR_NONE;
    COLOR_ST->theme = 0;
    COLOR_ST->tick = 0;
}

/* Replaces the presenter's two calls (bl @0x0808b338 the screen, @0x0808b380 the layer over it): a finished frame is about to go to the display.
 * The drawing waits for its own DMA2D transfers, so the DMA2D is idle here; if it is not, the next frame does it. */
void color_present(void *fb, int layer)
{
    if (B2_VERDICT == B2_PAIRED) {
        uint32_t key = settings(), theme = PAGE_THEME;
        if (theme > 4)
            theme = 0;                                       /* (backup SRAM before the pages have set it up) */
        /* (every 16th frame anyway: a page opened and left again within one frame has put unmapped colours back without the theme's number changing here) */
        if (key != COLOR_ST->key || theme != COLOR_ST->theme || !(++COLOR_ST->tick & 15u)) {
            uint32_t v[PAL_N + OS1_GROUPS];
            for (unsigned i = 0; i < PAL_N + OS1_GROUPS; i++)
                v[i] = map(base_color(i, theme), key);
            uint32_t pm = crash_irq_off();
            int idle = !(DMA2D_CR & 1u) && !((DMA2D_FGPFCCR | DMA2D_BGPFCCR) & 0x20u);
            if (idle)
                for (int i = 0; i < PAL_N + OS1_GROUPS; i++)
                    DMA2D_FGCLUT[i] = DMA2D_BGCLUT[i] = v[i];
            crash_irq_on(pm);
            if (idle) {
                COLOR_ST->key = key;
                COLOR_ST->theme = theme;
            }
        }
    }
    fw_present(fb, layer);
}

/* Replaces the background fill of a settings row that is not the selected one (bl @0x080b976e in the row's draw, FUN_080b9710): rect is the row's +4, and the
 * row has its parameter id at +0x324. The ids are OpenSynth's (and the hidden LIRA pad mode's); no other row changes. */
void color_row(const uint8_t *rect, const void *clip, unsigned color, void *fb)
{
    unsigned k = *(const uint16_t *)(rect + 0x320) - OS1_ID0;
    if (k < 4 * OS1_GROUPS && COLOR_ST->key != COLOR_NONE)   /* (the group colours are in the CLUT) */
        color = GROUP_IX + k / 4;
    fw_fill_clip(rect, clip, color, fb);
}

/* The four settings, after comp.c's own (which these call: bl @0x0808d350 and @0x08094886). */
void comp_register(void *table, int param, int type, const char *label, int min, int max, const char *xml);
void comp_defaults(void *store, int param, int value);

void color_register(void *table, int param, int type, const char *label, int min, int max, const char *xml)
{
    comp_register(table, param, type, label, min, max, xml);
    fw_register_num(table, T_UIHUE, TYPE_PCT, "Hue:", 0, 1000, "uihue");
    fw_register_num(table, T_UISAT, TYPE_PCT, "Saturation:", 0, 1000, "uisat");
    fw_register_num(table, T_UITINT, TYPE_PCT, "Tint:", 0, 1000, "uitint");
    fw_register_num(table, T_UITINTHUE, TYPE_PCT, "Tint Hue:", 0, 1000, "uitinthue");
}

void color_defaults(void *store, int param, int value)
{
    comp_defaults(store, param, value);
    for (int i = T_UIHUE; i <= T_UITINTHUE; i++)
        fw_store_add(store, i, i == T_UISAT ? 1000 : 0);
}

const char color_tab[] = "Col";                              /* the Tools tab's name (patches/color.py) */
