/*
 * EUCLID page: a tab of the Looper page in SONG's round (after DRONE-8). src/looper_page.c draws the frame and hands over the
 * area between the top bar and the footer, the touches there and the four knobs; the footer holds the five knob sheets.
 *
 *   left       the selected track's cycle as a ring of steps: hits joined into a polygon, the step playing lit, accents
 *              yellow, the note (or chord) in the middle. A tap on the ring picks that step and opens the STEP sheet.
 *   right      the four tracks (tap: select, double tap: mute), then the four values the knobs turn, laid out as the knobs
 *              are (top-left, top-right / bottom-left, bottom-right), and a line saying what the sheet is for.
 *   sheets     PATTERN  STEPS PULSES ROTATE DIVISION
 *              SOUND    NOTE CHORD VELOCITY GATE
 *              FEEL     PROBABILITY ACCENT VEL SWING CHANNEL
 *              STEP     STEP  STEP PROB  ACCENT  (the step picked on the ring)
 *              OUT      OUTPUT CHANNEL MUTE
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
#define STEP_COUNTS 20
#define LIT_BLOCKS  40            /* a track's light stays on this long after a hit (~110 ms) */
#define DTAP_BLOCKS 150           /* two taps on a track row within ~0.4 s: mute */
#define ROW_H       19
#define CELL_H      28

enum { SH_PATTERN, SH_SOUND, SH_FEEL, SH_STEP, SH_OUT };
enum { V_STEPS, V_PULSES, V_ROT, V_DIV, V_NOTE, V_CHORD, V_VEL, V_GATE, V_PROB, V_ACC, V_SWING, V_CHAN, V_STEP, V_SPROB, V_SACC,
       V_OUT, V_MUTE, VALUES, V_NONE = -1 };
static const char *const val_name[VALUES] = {"STEPS", "PULSES", "ROTATE", "DIVISION", "NOTE", "CHORD", "VELOCITY", "GATE",
                                             "PROBABILITY", "ACCENT VEL", "SWING", "CHANNEL", "STEP", "STEP PROB", "ACCENT",
                                             "OUTPUT", "MUTE"};
static const int8_t sheet_vals[EUC_SHEETS][4] = {
    {V_STEPS, V_PULSES, V_ROT, V_DIV},
    {V_NOTE, V_CHORD, V_VEL, V_GATE},
    {V_PROB, V_ACC, V_SWING, V_CHAN},
    {V_STEP, V_SPROB, V_SACC, V_NONE},
    {V_OUT, V_CHAN, V_MUTE, V_NONE},
};
static const char *const sheet_hint[EUC_SHEETS] = {
    "Hits spread evenly.",              /* (at most 24 characters: the panel's width) */
    "What each hit plays.",
    "Chance, accent, shuffle.",
    "Tap the ring for a step.",
    "PADS = this Blackbox.",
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
static int sheet_of(const struct euc_mem *m) { return UI->sheet < EUC_SHEETS ? UI->sheet : 0; }
static int step_of(const struct euc_mem *m, const struct euc_track *t) { return UI->step < t->steps ? UI->step : t->steps - 1; }

static void value_text(const struct euc_mem *m, int v, char *b)
{
    const struct euc_track *t = &m->t[sel_trk(m)];
    int s = step_of(m, t);
    char *p = b;
    switch (v) {
    case V_STEPS: p = put_u(p, t->steps); break;
    case V_PULSES: p = put_u(p, t->pulses); break;
    case V_ROT: p = put_u(p, t->rot); break;
    case V_DIV: p = put_s(p, euc_div_name(t->div)); break;
    case V_NOTE: p = put_note(p, t->note); break;
    case V_CHORD: p = put_s(p, euc_chord_name(t->chord)); break;
    case V_VEL: p = put_u(p, t->vel); break;
    case V_GATE: p = put_u(p, t->gate); *p++ = '%'; break;
    case V_PROB: p = put_u(p, t->prob); *p++ = '%'; break;
    case V_ACC: p = put_u(p, t->acc_vel); break;
    case V_SWING: p = put_u(p, t->swing); *p++ = '%'; break;
    case V_CHAN: p = put_u(p, (unsigned)t->chan + 1u); break;
    case V_STEP: p = put_u(p, (unsigned)s + 1u); p = put_s(p, euc_hit(t, s) ? " HIT" : " REST"); break;
    case V_SPROB:
        if (t->sprob[s] == EUC_PROB_TRACK)
            p = put_s(p, "TRACK");
        else {
            p = put_u(p, t->sprob[s]);
            *p++ = '%';
        }
        break;
    case V_SACC: p = put_s(p, (t->sacc[s >> 3] >> (s & 7)) & 1 ? "ON" : "OFF"); break;
    case V_OUT: p = put_s(p, out_name(t->out)); break;
    case V_MUTE: p = put_s(p, t->mute ? "ON" : "OFF"); break;
    default: break;
    }
    *p = 0;
}

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

static void step_value(struct euc_mem *m, int v, int n)
{
    struct euc_track *t = &m->t[sel_trk(m)];
    int s = step_of(m, t);
    switch (v) {
    case V_STEPS:
        t->steps = (uint8_t)clampi(t->steps + n, 1, EUC_MAX);
        if (t->pulses > t->steps)
            t->pulses = t->steps;
        t->rot = (uint8_t)(t->rot % t->steps);
        break;
    case V_PULSES: t->pulses = (uint8_t)clampi(t->pulses + n, 0, t->steps); break;
    case V_ROT: t->rot = (uint8_t)(((t->rot + n) % t->steps + t->steps) % t->steps); break;   /* (wraps round: endless, as the knob) */
    case V_DIV: t->div = (uint8_t)clampi(t->div + n, 0, EUC_DIVS - 1); break;
    case V_NOTE: t->note = (uint8_t)clampi(t->note + n, 0, 127); break;
    case V_CHORD: t->chord = (uint8_t)clampi(t->chord + n, 0, EUC_CHORDS - 1); break;
    case V_VEL: t->vel = (uint8_t)clampi(t->vel + n, 1, 127); break;
    case V_GATE: t->gate = (uint8_t)clampi(t->gate + n * 5, 5, 100); break;
    case V_PROB: t->prob = (uint8_t)clampi(t->prob + n * 5, 0, 100); break;
    case V_ACC: t->acc_vel = (uint8_t)clampi(t->acc_vel + n, 1, 127); break;
    case V_SWING: t->swing = (uint8_t)clampi(t->swing + n, 50, 75); break;
    case V_CHAN: t->chan = (uint8_t)clampi(t->chan + n, 0, 15); break;
    case V_STEP: UI->step = (uint8_t)(((s + n) % t->steps + t->steps) % t->steps); break;
    case V_SPROB: {                                    /* below 0 %: TRACK (the step follows the track's probability) */
        int p = t->sprob[s] == EUC_PROB_TRACK ? -5 : t->sprob[s];
        p = clampi(p + n * 5, -5, 100);
        t->sprob[s] = (uint8_t)(p < 0 ? EUC_PROB_TRACK : p);
        break;
    }
    case V_SACC:
        if (n > 0)
            t->sacc[s >> 3] |= (uint8_t)(1u << (s & 7));
        else
            t->sacc[s >> 3] &= (uint8_t)~(1u << (s & 7));
        break;
    case V_OUT: t->out = (uint8_t)clampi(t->out + n, 1, 3); break;
    case V_MUTE: t->mute = n > 0; break;
    default: break;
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
    if (t->mute)
        lp_text_c(g.cx - 40, g.cy + 8, 80, "MUTED", C_RED, 1);
    else if (t->chord)
        lp_text_c(g.cx - 40, g.cy + 8, 80, euc_chord_name(t->chord), C_LIGHT, 1);
}

static int panel_x(int w) { return w / 2 + 4; }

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

static void draw_cells(const struct euc_mem *m, int w, int d0)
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
    lp_text(6, 3, "EUCLID v1.0", C_CYAN, 1);
    if (!m) {
        lp_text(6, TOP + 10, "NO MEMORY FOR EUCLID THIS BOOT", C_REC, 1);
        return;
    }
    lp_text(w - 40, 3, m->running ? "PLAY" : "STOP", m->running ? C_GREEN : C_GREY, 1);
    draw_ring(m, w, foot);
    draw_tracks(m, w);
    int dc = TOP + 2 + EUC_TRACKS * ROW_H + 2;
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

void euc_page_sheet(int sheet)
{
    struct euc_mem *m = euc_mem();
    if (m && sheet >= 0 && sheet < EUC_SHEETS) {
        UI->sheet = (uint8_t)sheet;
        for (int i = 0; i < 4; i++)
            UI->kacc[i] = 0;
    }
}

int euc_page_sheet_now(void)
{
    struct euc_mem *m = euc_mem();
    return m ? sheet_of(m) : 0;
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
    }
    h = (h ^ UI->sel ^ (uint32_t)UI->sheet << 4 ^ (uint32_t)UI->step << 8 ^ (uint32_t)m->running << 16 ^ m->lost << 17) * 16777619u;
    return h;
}
