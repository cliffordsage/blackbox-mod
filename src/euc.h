/* EUCLID: a four-track Euclidean sequencer (src/euc.c, the engine; src/euc_page.c, its page, a tab of the Looper page).
 * Each track spreads Pulses hits as evenly as it can over Steps steps, turned by Rotate, at a Division of the Blackbox's
 * tempo, and plays a note or a chord on each hit: into the Blackbox's own MIDI in (its pads and keys play what their MIDI
 * settings say for that channel and note), out of the MIDI jack and USB, or both. Probability per track with a per-step
 * override, accent per step, swing per track. It follows the stock sequencer's transport (src/seqfix.c, looper_clock_now):
 * it plays while the Blackbox plays, at its tempo, from its musical time (960 ticks a beat). */
#pragma once
#include <stdint.h>

#define EUC_TRACKS   4
#define EUC_MAX      64               /* steps a track, at most */
#define EUC_CHORDS   10
#define EUC_DIVS     8
#define EUC_OUT_PADS 1                /* the Blackbox's own MIDI in */
#define EUC_OUT_MIDI 2                /* the MIDI jack and USB */
#define EUC_PROB_TRACK 0xff           /* a step's probability: use the track's */
#define EUC_ARPS     5                /* OFF UP DOWN UP-DOWN RANDOM */
#define EUC_ARP_RATES 6
#define EUC_SCALES   9
#define EUC_HARMS    6
#define EUC_VOICES   8                /* notes a hit can sound at once */
#define EUC_ARP_MAX  16               /* notes in an arpeggio's cycle */

struct euc_track {                    /* what is saved (bbeuc.bin): 16 bytes of settings, then the steps */
    uint8_t steps, pulses, rot, div;  /* 1..64, 0..steps, 0..steps-1, division index (euc_div_ticks) */
    uint8_t note, chord, vel, gate;   /* 0..127, chord index (0 = one note), 1..127, 1..100 % of a step */
    uint8_t prob, acc_vel, swing, chan;   /* 0..100 %, 1..127, 50..75 %, 0..15 */
    uint8_t out, mute, _r[2];         /* EUC_OUT_PADS | EUC_OUT_MIDI, 0 / 1 */
    uint8_t sprob[EUC_MAX];           /* per step: EUC_PROB_TRACK or 0..100 % */
    uint8_t sacc[EUC_MAX / 8];        /* per step: accent bits */
};

/* The MIDI FX chain of a track (saved after the tracks in bbeuc.bin): a hit's notes (the note and its chord) go through
 * RANDOM (note, octave, velocity), then SCALE (quantized to the scale, harmony voices added in the scale), then ARP (played
 * one at a time until the track's next hit). */
struct euc_fx {
    uint8_t arp, arp_rate, arp_oct, _a;   /* mode (EUC_ARPS), rate index (euc_arp_ticks), octaves 1..4 */
    uint8_t scale, root, harm, _s;        /* scale index (0 = off), 0..11 (C..B), harmony index */
    uint8_t rnd_note, rnd_oct, rnd_vel, _r;   /* +- semitones 0..12, octave jump chance 0..100 %, +- velocity 0..64 */
};

struct euc_voice {                    /* a track's notes now sounding */
    double off;                       /* the tick they end */
    uint8_t n, port, chan, _r;        /* how many, where they went (EUC_OUT_*), the channel */
    uint8_t note[4];                  /* (the first four; note2 has the rest) */
};

struct euc_arp {                      /* a track's arpeggio in progress */
    double next;                      /* the tick of its next note */
    double len;                       /* ticks between its notes */
    double until;                     /* it stops at this tick (the track's next step) */
    uint8_t n, i, vel, on;            /* notes in the cycle, the next one, the velocity, running */
    uint8_t notes[EUC_ARP_MAX];
};

struct euc_mem {
    struct euc_track t[EUC_TRACKS];
    struct euc_voice v[EUC_TRACKS];
    double last;                      /* the musical time of the last block (ticks), < 0 when stopped */
    uint32_t next[EUC_TRACKS];        /* the next step of each track to play, counted from the transport's start */
    uint8_t pos[EUC_TRACKS];          /* the step of the cycle each track played last (for the page) */
    uint32_t hit_blk[EUC_TRACKS];     /* the block of each track's last hit (the page lights it) */
    uint32_t blocks;                  /* audio blocks since boot */
    uint32_t rnd;                     /* the probability's random numbers */
    uint32_t sent, lost;              /* notes played; notes the Blackbox's MIDI in had no room for */
    uint8_t running, stall, _r0[2];
    struct {                          /* the page (src/euc_page.c) */
        uint8_t sel, sheet, step, _r;    /* the track shown, the knob sheet, the step the STEP sheet edits */
        int16_t kacc[4];              /* knob counts not yet a step */
        uint32_t tap_blk;             /* the last tap on a track row (a double tap mutes it) */
        uint8_t tap_trk, _r1[3];
    } ui;
    /* v1.1 */
    double free_pos;                  /* the transport's position without a sequence playing (our own count at its tempo) */
    uint8_t src, _r2[3];              /* where the time comes from: 0 stopped, 1 the sequencer, 2 the transport alone */
    uint8_t note2[EUC_TRACKS][EUC_VOICES - 4];   /* each voice's notes past the fourth */
    struct euc_fx fx[EUC_TRACKS];
    struct euc_arp arp[EUC_TRACKS];
};

void euc_boot(void);                  /* from looper_boot, while nothing else allocates */
struct euc_mem *euc_mem(void);        /* 0 if there was no memory for it this boot */
void euc_block(int frames);           /* once an audio block, from looper_in */
void euc_defaults(struct euc_track *t, int k);
void euc_fx_defaults(struct euc_fx *f);
uint32_t euc_arp_ticks(int rate);
const char *euc_arp_name(int a);
const char *euc_arp_rate_name(int r);
const char *euc_scale_name(int s);
const char *euc_harm_name(int h);
uint32_t euc_div_ticks(int div);      /* a step's length in ticks (960 a beat) */
const char *euc_div_name(int div);
const char *euc_chord_name(int c);
int euc_hit(const struct euc_track *t, int i);   /* step i of the cycle (0..steps-1) is a hit */
void euc_all_off(void);               /* every sounding note ended now */

/* bbeuc.bin, written with the project (src/lira_pad.c) */
unsigned euc_pack(void *buf, unsigned max);       /* bytes written, 0 when there is nothing to save */
void euc_unpack(const void *buf, unsigned n);

/* the page (src/euc_page.c), drawn and touched by src/looper_page.c */
void euc_page_draw(int w, int foot);
void euc_page_touch(int x, int d, int w, int foot);
void euc_page_knob(int knob, int counts);
void euc_page_sheet(int sheet);
int euc_page_sheet_now(void);
uint32_t euc_page_sig(void);
#define EUC_SHEETS 6                  /* the footer: PATTERN SOUND FEEL STEP OUT FX (FX: ARP, SCALE, RANDOM in turn) */
#define EUC_PAGES  8                  /* the knob sheets: those five, then ARP SCALE RANDOM */
#define EUC_SHEET_PITCH 51            /* the footer's sheet buttons: 51 px apart, 49 wide */
#define EUC_SHEET_W     49
