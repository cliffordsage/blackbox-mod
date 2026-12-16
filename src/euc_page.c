/*
 * EUCLID page: a tab of the Looper page in SONG's round (after DRONE-8). src/looper_page.c draws the frame and hands over the
 * area between the top bar and the footer, the touches there and the four knobs; the footer holds the five knob sheets.
 *
 *   left       the selected track's cycle as a ring of steps: hits joined into a polygon, the step playing lit, accents
 *              yellow, the note (or chord) in the middle. A tap on the ring picks that step and opens the STEP sheet.
 *   right      the four tracks (tap: select, double tap: mute), then the four values the knobs turn, laid out as the knobs
 *              are (top-left, top-right / bottom-left, bottom-right; a tap on one: its next value, round to the first after
 *              the last), and a line saying what the sheet is for.
 *   sheets     PATTERN  STEPS PULSES ROTATE DIVISION
 *              SOUND    NOTE CHORD VELOCITY GATE
 *              FEEL     PROBABILITY ACCENT VEL SWING CHANNEL
 *              STEP     STEP  STEP PROB  ACCENT  (the step picked on the ring)
 *              OUT      OUTPUT CHANNEL MUTE
 *              FX       ARP (MODE RATE OCTAVES), then SCALE (SCALE ROOT HARMONY), then RANDOM (NOTE OCTAVE VELOCITY): each tap on FX
 *                       goes to the next of the three
 * Knobs: STEP_COUNTS a step (a guess, as the TRIG page's: tune on the unit).
 */
#include <stdint.h>

#include "euc.h"

void lp_box(int x, int d, int w, int h, int color);
void lp_frame(int x, int d, int w, int h, int color, int th);
void lp_text(int x, int d, const char *s, int color, int scale);
void lp_text_c(int x, int d, int w, const char *s, int color, int scale);
void lp_hline(int x, int d, int w, int color);
void lp_vline(int x, int d, int h, int color);
unsigned looper_running(void);

/* palette (looper_page.c's) */
#define C_BG     0x02
#define C_RAIL   0x10
#define C_GREY   0x09
#define C_LIGHT  0x16
#define C_WHITE  0x0f
#define C_GREEN  0x0b
#define C_RED    0x0c
#define C_REC    0x06
#define C_YELLOW 0x14
#define C_CYAN   0x1b
#define C_PINK   0x20

#define TOP         16
#define STEP_COUNTS 80            /* encoder counts a step (v1.1: 4x slower than v1's 20, from the unit) */
#define LIT_BLOCKS  40            /* a track's light stays on this long after a hit (~110 ms) */
#define DTAP_BLOCKS 150           /* two taps on a track row within ~0.4 s: mute */
#define ROW_H       19
#define CELL_H      28

enum { SH_PATTERN, SH_SOUND, SH_FEEL, SH_STEP, SH_OUT, SH_ARP, SH_SCALE, SH_RAND };
enum { V_STEPS, V_PULSES, V_ROT, V_DIV, V_NOTE, V_CHORD, V_VEL, V_GATE, V_PROB, V_ACC, V_SWING, V_CHAN, V_STEP, V_SPROB, V_SACC,
       V_OUT, V_MUTE, V_ARP, V_ARATE, V_AOCT, V_SCALE, V_ROOT, V_HARM, V_RNOTE, V_ROCT, V_RVEL, VALUES, V_NONE = -1 };
static const char *const val_name[VALUES] = {"STEPS", "PULSES", "ROTATE", "DIVISION", "NOTE", "CHORD", "VELOCITY", "GATE",
                                             "PROBABILITY", "ACCENT VEL", "SWING", "CHANNEL", "STEP", "STEP PROB", "ACCENT",
                                             "OUTPUT", "MUTE", "ARP", "ARP RATE", "OCTAVES", "SCALE", "ROOT", "HARMONY",
                                             "RND NOTE", "RND OCTAVE", "RND VEL"};
static const int8_t sheet_vals[EUC_PAGES][4] = {
    {V_STEPS, V_PULSES, V_ROT, V_DIV},
    {V_NOTE, V_CHORD, V_VEL, V_GATE},
    {V_PROB, V_ACC, V_SWING, V_CHAN},
    {V_STEP, V_SPROB, V_SACC, V_NONE},
    {V_OUT, V_CHAN, V_MUTE, V_NONE},
    {V_ARP, V_ARATE, V_AOCT, V_NONE},
    {V_SCALE, V_ROOT, V_HARM, V_NONE},
    {V_RNOTE, V_ROCT, V_RVEL, V_NONE},
};
static const char *const sheet_hint[EUC_PAGES] = {
    "Hits spread evenly.",              /* (at most 24 characters: the panel's width) */
    "What each hit plays.",
    "Chance, accent, shuffle.",
    "Tap the ring for a step.",
    "PADS = this Blackbox.",
    "FX 1/3: ARP. Tap FX: next",
    "FX 2/3: SCALE. Tap FX",
    "FX 3/3: RANDOM. Tap FX",
};

#define UI (&m->ui)

/* ---- text */
static char *put_s(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_u(char *p, unsigned v)
{
    char t[10];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *p++ = t[--n];
    return p;
}

static char *put_note(char *p, int n)                 /* 60 = C3, as the Blackbox names them */
{
    static const char *const nm[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    p = put_s(p, nm[n % 12]);
    int o = n / 12 - 2;
    if (o < 0) {
        *p++ = '-';
        o = -o;
    }
    return put_u(p, (unsigned)o);
}

static const char *out_name(int o)
{
    return o == (EUC_OUT_PADS | EUC_OUT_MIDI) ? "BOTH" : o == EUC_OUT_MIDI ? "MIDI" : o == EUC_OUT_PADS ? "PADS" : "OFF";
}

static int sel_trk(const struct euc_mem *m) { return UI->sel & (EUC_TRACKS - 1); }
static int sheet_of(const struct euc_mem *m) { return UI->sheet < EUC_PAGES ? UI->sheet : 0; }
static int step_of(const struct euc_mem *m, const struct euc_track *t) { return UI->step < t->steps ? UI->step : t->steps - 1; }

static const char *root_name(int r)
{
    static const char *const nm[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return nm[(unsigned)r % 12u];
}
static const char *out_name_i(int o) { return out_name(o); }
static const char *mute_name(int o) { return o ? "ON" : "OFF"; }

/* How each value is kept, shown and turned: most are one byte of the track (or of its FX) between lo and hi. */
enum { K_NUM, K_PCT, K_PM, K_PCTOFF, K_NOTE, K_LIST, K_WRAP, K_CHAN, K_SPECIAL };
struct vd {
    uint8_t fx, off, lo, hi, mul, kind;
    const char *(*name)(int);
};
static const struct vd vds[VALUES] = {
    [V_STEPS] = {0, 0, 1, EUC_MAX, 1, K_SPECIAL, 0},
    [V_PULSES] = {0, 1, 0, EUC_MAX, 1, K_SPECIAL, 0},
    [V_ROT] = {0, 2, 0, 0, 1, K_SPECIAL, 0},
    [V_DIV] = {0, 3, 0, EUC_DIVS - 1, 1, K_LIST, euc_div_name},
    [V_NOTE] = {0, 4, 0, 127, 1, K_NOTE, 0},
    [V_CHORD] = {0, 5, 0, EUC_CHORDS - 1, 1, K_LIST, euc_chord_name},
    [V_VEL] = {0, 6, 1, 127, 1, K_NUM, 0},
    [V_GATE] = {0, 7, 5, 100, 5, K_PCT, 0},
    [V_PROB] = {0, 8, 0, 100, 5, K_PCT, 0},
    [V_ACC] = {0, 9, 1, 127, 1, K_NUM, 0},
    [V_SWING] = {0, 10, 50, 75, 1, K_PCT, 0},
    [V_CHAN] = {0, 11, 0, 15, 1, K_CHAN, 0},
    [V_STEP] = {0, 0, 0, 0, 1, K_SPECIAL, 0},
    [V_SPROB] = {0, 0, 0, 0, 1, K_SPECIAL, 0},
    [V_SACC] = {0, 0, 0, 0, 1, K_SPECIAL, 0},
    [V_OUT] = {0, 12, 1, 3, 1, K_LIST, out_name_i},
    [V_MUTE] = {0, 13, 0, 1, 1, K_LIST, mute_name},
    [V_ARP] = {1, 0, 0, EUC_ARPS - 1, 1, K_LIST, euc_arp_name},
    [V_ARATE] = {1, 1, 0, EUC_ARP_RATES - 1, 1, K_LIST, euc_arp_rate_name},
    [V_AOCT] = {1, 2, 1, 4, 1, K_NUM, 0},
    [V_SCALE] = {1, 4, 0, EUC_SCALES - 1, 1, K_LIST, euc_scale_name},
    [V_ROOT] = {1, 5, 0, 11, 1, K_WRAP, root_name},
    [V_HARM] = {1, 6, 0, EUC_HARMS - 1, 1, K_LIST, euc_harm_name},
    [V_RNOTE] = {1, 8, 0, 12, 1, K_PM, 0},
    [V_ROCT] = {1, 9, 0, 100, 5, K_PCTOFF, 0},
    [V_RVEL] = {1, 10, 0, 64, 2, K_PM, 0},
};

static uint8_t *vbyte(struct euc_mem *m, const struct vd *d)
{
    int k = sel_trk(m);
    return d->fx ? (uint8_t *)&m->fx[k] + d->off : (uint8_t *)&m->t[k] + d->off;
}

static void value_text(struct euc_mem *m, int v, char *b)
{
    const struct euc_track *t = &m->t[sel_trk(m)];
    const struct vd *d = &vds[v];
    int s = step_of(m, t), x = *vbyte(m, d);
    char *p = b;
    switch (d->kind) {
    case K_NUM: p = put_u(p, (unsigned)x); break;
    case K_PCT: p = put_u(p, (unsigned)x); *p++ = '%'; break;
    case K_CHAN: p = put_u(p, (unsigned)x + 1u); break;
    case K_NOTE: p = put_note(p, x); break;
    case K_LIST: case K_WRAP: p = put_s(p, d->name(x)); break;
    case K_PM: case K_PCTOFF:
        if (!x) {
            p = put_s(p, "OFF");
        } else if (d->kind == K_PM) {
            p = put_s(p, "+-");
            p = put_u(p, (unsigned)x);
        } else {
            p = put_u(p, (unsigned)x);
            *p++ = '%';
        }
        break;
    default:
        if (v == V_STEP) {
            p = put_u(p, (unsigned)s + 1u);
            p = put_s(p, euc_hit(t, s) ? " HIT" : " REST");
        } else if (v == V_SPROB && t->sprob[s] != EUC_PROB_TRACK) {
            p = put_u(p, t->sprob[s]);
            *p++ = '%';
        } else if (v == V_SPROB) {
            p = put_s(p, "TRACK");
        } else if (v == V_SACC) {
            p = put_s(p, mute_name((t->sacc[s >> 3] >> (s & 7)) & 1));
        } else {
            p = put_u(p, (unsigned)x);               /* STEPS PULSES ROTATE */
        }
    }
    *p = 0;
}

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static int wrap(int x, int n) { return (x % n + n) % n; }

static void step_value(struct euc_mem *m, int v, int n)
{
    struct euc_track *t = &m->t[sel_trk(m)];
    const struct vd *d = &vds[v];
    uint8_t *b = vbyte(m, d);
    int s = step_of(m, t);
    if (d->kind == K_WRAP) {
        *b = (uint8_t)(d->lo + wrap(*b - d->lo + n, d->hi - d->lo + 1));
    } else if (d->kind != K_SPECIAL) {
        *b = (uint8_t)clampi(*b + n * d->mul, d->lo, d->hi);
    } else if (v == V_STEPS) {
        t->steps = (uint8_t)clampi(t->steps + n, 1, EUC_MAX);
        if (t->pulses > t->steps)
            t->pulses = t->steps;
        t->rot = (uint8_t)(t->rot % t->steps);
    } else if (v == V_PULSES) {
        t->pulses = (uint8_t)clampi(t->pulses + n, 0, t->steps);
    } else if (v == V_ROT) {
        t->rot = (uint8_t)wrap(t->rot + n, t->steps);   /* (wraps round: endless, as the knob) */
    } else if (v == V_STEP) {
        UI->step = (uint8_t)wrap(s + n, t->steps);
    } else if (v == V_SPROB) {                       /* below 0 %: TRACK (the step follows the track's probability) */
        int q = t->sprob[s] == EUC_PROB_TRACK ? -5 : t->sprob[s];
        q = clampi(q + n * 5, -5, 100);
        t->sprob[s] = (uint8_t)(q < 0 ? EUC_PROB_TRACK : q);
    } else if (v == V_SACC) {
        uint8_t bit = (uint8_t)(1u << (s & 7));
        t->sacc[s >> 3] = (uint8_t)(n > 0 ? t->sacc[s >> 3] | bit : t->sacc[s >> 3] & ~bit);
    }
}

/* ---- the ring: sine without libm (a parabola, refined; error well under a pixel at these sizes) */
static float sin_turns(float u)                      /* sin(2 pi u) */
{
    u -= (float)(int)u;
    if (u < 0.f)
        u += 1.f;
    float x = u < .5f ? u : u - 1.f;                 /* -0.5 .. 0.5 */
    float y = 8.f * x - 16.f * x * (x < 0.f ? -x : x);
    return .225f * (y * (y < 0.f ? -y : y) - y) + y;
}

struct ring { int cx, cy, r; };

static void step_xy(const struct ring *g, int n, int i, int *x, int *y)
{
    float u = (float)i / (float)n;                   /* step 0 at the top, clockwise */
    *x = g->cx + (int)((float)g->r * sin_turns(u) + (sin_turns(u) < 0.f ? -.5f : .5f));
    float c = sin_turns(u + .25f);
    *y = g->cy - (int)((float)g->r * c + (c < 0.f ? -.5f : .5f));
}

static void line(int x0, int y0, int x1, int y1, int color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int guard = 0; guard < 1024; guard++) {
        lp_box(x0, y0, 1, 1, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * e;
        if (e2 >= dy) {
            e += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            e += dx;
            y0 += sy;
        }
    }
}

static int lit(const struct euc_mem *m, int k) { return m->running && m->hit_blk[k] && m->blocks - m->hit_blk[k] < LIT_BLOCKS; }

static void ring_geom(int w, int foot, struct ring *g)
{
    int h = foot - TOP, side = w / 2 < h ? w / 2 : h;
    g->r = side / 2 - 10;
    g->cx = 4 + side / 2;
    g->cy = TOP + h / 2;
}

static void draw_ring(const struct euc_mem *m, int w, int foot)
{
    const struct euc_track *t = &m->t[sel_trk(m)];
    struct ring g;
    ring_geom(w, foot, &g);
    int n = t->steps, play = m->running ? m->pos[sel_trk(m)] : -1, edit = sheet_of(m) == SH_STEP ? step_of(m, t) : -1;
    int fx = 0, fy = 0, px = 0, py = 0, first = 1;
    for (int i = 0; i < n; i++) {                    /* the polygon: each hit to the next, the last back to the first */
        if (!euc_hit(t, i))
            continue;
        int x, y;
        step_xy(&g, n, i, &x, &y);
        if (first) {
            fx = x;
            fy = y;
            first = 0;
        } else {
            line(px, py, x, y, t->mute ? C_GREY : C_LIGHT);
        }
        px = x;
        py = y;
    }
    if (!first && t->pulses > 2)
        line(px, py, fx, fy, t->mute ? C_GREY : C_LIGHT);
    for (int i = 0; i < n; i++) {
        int x, y, hit = euc_hit(t, i), acc = (t->sacc[i >> 3] >> (i & 7)) & 1;
        step_xy(&g, n, i, &x, &y);
        int sz = n > 40 ? 3 : 5;
        if (i == play)
            lp_box(x - 3, y - 3, 7, 7, hit ? (lit(m, sel_trk(m)) ? C_REC : C_CYAN) : C_GREEN);
        else if (hit)
            lp_box(x - sz / 2, y - sz / 2, sz, sz, acc ? C_YELLOW : t->mute ? C_GREY : C_WHITE);
        else
            lp_frame(x - sz / 2, y - sz / 2, sz, sz, acc ? C_YELLOW : C_RAIL, 1);
        if (i == edit)
            lp_frame(x - 5, y - 5, 11, 11, C_PINK, 1);
    }
    char b[24], *p;
    p = put_note(b, t->note);
    *p = 0;
    lp_text_c(g.cx - 40, g.cy - 12, 80, b, t->mute ? C_GREY : C_WHITE, 2);
    const struct euc_fx *f = &m->fx[sel_trk(m)];
    if (t->mute)
        lp_text_c(g.cx - 40, g.cy + 8, 80, "MUTED", C_RED, 1);
    else if (t->chord)
        lp_text_c(g.cx - 40, g.cy + 8, 80, euc_chord_name(t->chord), C_LIGHT, 1);
    if (!t->mute && (f->arp || f->scale)) {              /* the FX that change what plays, under it */
        p = put_s(b, f->arp ? "ARP " : "");
        if (f->arp)
            p = put_s(p, euc_arp_name(f->arp));
        if (f->arp && f->scale)
            *p++ = ' ';
        if (f->scale)
            p = put_s(p, euc_scale_name(f->scale));
        *p = 0;
        lp_text_c(g.cx - 50, g.cy + 20, 100, b, C_PINK, 1);
    }
}

static int panel_x(int w) { return w / 2 + 4; }
#define CELLS_D (TOP + 2 + EUC_TRACKS * ROW_H + 2)  /* the top of the four value boxes */

/* A tap on a value box: the next value, round to the first after the last (so every value can be set without a knob). */
static void tap_value(struct euc_mem *m, int v)
{
    struct euc_track *t = &m->t[sel_trk(m)];
    const struct vd *d = &vds[v];
    uint8_t *b = vbyte(m, d);
    int s = step_of(m, t);
    if (d->kind == K_SPECIAL) {
        if (v == V_STEPS && t->steps >= EUC_MAX)
            step_value(m, v, 1 - EUC_MAX);
        else if (v == V_PULSES && t->pulses >= t->steps)
            t->pulses = 0;
        else if (v == V_SPROB && t->sprob[s] == 100)
            t->sprob[s] = EUC_PROB_TRACK;
        else if (v == V_SACC)
            step_value(m, v, (t->sacc[s >> 3] >> (s & 7)) & 1 ? -1 : 1);
        else
            step_value(m, v, 1);
    } else if (d->kind != K_WRAP && *b + d->mul > d->hi) {
        *b = d->lo;
    } else {
        step_value(m, v, 1);
    }
}

static void draw_tracks(const struct euc_mem *m, int w)
{
    int x0 = panel_x(w), pw = w - x0 - 4;
    char b[32], *p;
    for (int k = 0; k < EUC_TRACKS; k++) {
        const struct euc_track *t = &m->t[k];
        int d = TOP + 2 + k * ROW_H, on = sel_trk(m) == k;
        lp_frame(x0, d, pw, ROW_H - 2, on ? C_CYAN : C_RAIL, 1);
        p = put_u(b, (unsigned)k + 1u);
        p = put_s(p, " ");
        p = put_u(p, t->steps);
        *p++ = '/';
        p = put_u(p, t->pulses);
        *p++ = ' ';
        p = put_note(p, t->note);
        *p++ = ' ';
        p = put_s(p, t->mute ? "MUTE" : out_name(t->out));
        *p = 0;
        lp_text(x0 + 4, d + 5, b, t->mute ? C_GREY : on ? C_WHITE : C_LIGHT, 1);
        if (lit(m, k) && !t->mute)
            lp_box(x0 + pw - 10, d + 5, 6, 6, C_REC);
    }
}

static void draw_cells(struct euc_mem *m, int w, int d0)
{
    int x0 = panel_x(w), pw = w - x0 - 4, cw = (pw - 2) / 2, sh = sheet_of(m);
    char b[24];
    for (int c = 0; c < 4; c++) {
        int v = sheet_vals[sh][c], x = x0 + (c & 1) * (cw + 2), d = d0 + (c >> 1) * CELL_H;
        if (v == V_NONE)
            continue;
        lp_frame(x, d, cw, CELL_H - 3, C_PINK, 1);
        lp_text_c(x, d + 3, cw, val_name[v], C_LIGHT, 1);
        value_text(m, v, b);
        lp_text_c(x, d + 14, cw, b, C_WHITE, 1);
    }
}

void euc_page_draw(int w, int foot)
{
    struct euc_mem *m = euc_mem();
    lp_box(1, 1, w - 2, TOP - 2, C_BG);
    lp_box(1, TOP, w - 2, foot - TOP, C_BG);
    lp_text(6, 3, "EUCLID v1.2", C_CYAN, 1);
    if (!m) {
        lp_text(6, TOP + 10, "NO MEMORY FOR EUCLID THIS BOOT", C_REC, 1);
        return;
    }
    lp_text(w - 40, 3, m->running ? "PLAY" : "STOP", m->running ? C_GREEN : C_GREY, 1);
    draw_ring(m, w, foot);
    draw_tracks(m, w);
    int dc = CELLS_D;
    draw_cells(m, w, dc);
    lp_text(panel_x(w), dc + 2 * CELL_H + 2, sheet_hint[sheet_of(m)], C_GREY, 1);
    if (m->lost) {
        char b[24], *p = put_s(b, "LOST ");
        p = put_u(p, m->lost);
        *p = 0;
        lp_text(w - 100, 3, b, C_RED, 1);
    }
}

void euc_page_touch(int x, int d, int w, int foot)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return;
    int x0 = panel_x(w);
    if (x >= x0 && d >= CELLS_D && d < CELLS_D + 2 * CELL_H) {   /* a value box: its next value */
        int cw = (w - x0 - 4 - 2) / 2, col = x - x0 >= cw + 1 ? 1 : 0, row = (d - CELLS_D) / CELL_H;
        int v = sheet_vals[sheet_of(m)][row * 2 + col];
        if (v != V_NONE)
            tap_value(m, v);
        return;
    }
    if (x >= x0) {                                   /* a track row: select it; a second tap soon after: mute it */
        int k = (d - TOP - 2) / ROW_H;
        if (d >= TOP + 2 && k >= 0 && k < EUC_TRACKS) {
            if (UI->tap_trk == k && m->blocks - UI->tap_blk < DTAP_BLOCKS) {
                m->t[k].mute ^= 1;
                UI->tap_blk = 0;
            } else {
                UI->tap_blk = m->blocks;
            }
            UI->tap_trk = (uint8_t)k;
            UI->sel = (uint8_t)k;
        }
        return;
    }
    const struct euc_track *t = &m->t[sel_trk(m)];   /* the ring: the step nearest the touch, then the STEP sheet */
    struct ring g;
    ring_geom(w, foot, &g);
    int best = -1, bd = 0x7fffffff;
    for (int i = 0; i < t->steps; i++) {
        int sx, sy;
        step_xy(&g, t->steps, i, &sx, &sy);
        int dd = (sx - x) * (sx - x) + (sy - d) * (sy - d);
        if (dd < bd) {
            bd = dd;
            best = i;
        }
    }
    if (best >= 0 && bd <= 18 * 18) {
        UI->step = (uint8_t)best;
        UI->sheet = SH_STEP;
    }
}

void euc_page_sheet(int sheet)                      /* a footer button: 0..4 its sheet, 5 FX (ARP, then SCALE, RANDOM in turn on each tap) */
{
    struct euc_mem *m = euc_mem();
    if (m && sheet >= 0 && sheet < EUC_SHEETS) {
        if (sheet == SH_ARP)
            sheet = UI->sheet >= SH_ARP && UI->sheet < SH_RAND ? UI->sheet + 1 : SH_ARP;
        UI->sheet = (uint8_t)sheet;
        for (int i = 0; i < 4; i++)
            UI->kacc[i] = 0;
    }
}

int euc_page_sheet_now(void)
{
    struct euc_mem *m = euc_mem();
    int s = m ? sheet_of(m) : 0;
    return s > SH_ARP ? SH_ARP : s;                  /* (ARP, SCALE and RANDOM are all the FX button) */
}

void euc_page_knob(int knob, int counts)             /* knob: 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right (looper_page.c's knob_slot) */
{
    struct euc_mem *m = euc_mem();
    if (!m || knob < 0 || knob > 3)
        return;
    int a = UI->kacc[knob] + counts, steps = a / STEP_COUNTS;
    UI->kacc[knob] = (int16_t)(a - steps * STEP_COUNTS);
    if (!steps)
        return;
    int v = sheet_vals[sheet_of(m)][knob];
    if (v != V_NONE)
        step_value(m, v, steps);
}

uint32_t euc_page_sig(void)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return 0;
    uint32_t h = 2166136261u;
    const uint8_t *q = (const uint8_t *)&m->t[sel_trk(m)];
    for (unsigned i = 0; i < sizeof m->t[0]; i++)
        h = (h ^ q[i]) * 16777619u;
    for (int k = 0; k < EUC_TRACKS; k++) {
        h = (h ^ m->pos[k] ^ (uint32_t)lit(m, k) << 8 ^ (uint32_t)m->t[k].mute << 9 ^ (uint32_t)m->t[k].steps << 10 ^ (uint32_t)m->t[k].pulses << 17) * 16777619u;
        h = (h ^ m->t[k].note ^ (uint32_t)m->t[k].out << 8) * 16777619u;
        const uint8_t *fq = (const uint8_t *)&m->fx[k];
        for (unsigned i = 0; i < sizeof m->fx[0]; i++)
            h = (h ^ fq[i]) * 16777619u;
    }
    h = (h ^ UI->sel ^ (uint32_t)UI->sheet << 4 ^ (uint32_t)UI->step << 8 ^ (uint32_t)m->running << 16 ^ m->lost << 17) * 16777619u;
    return h;
}
