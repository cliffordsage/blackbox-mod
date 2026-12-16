/*
 * EUCLID engine (src/euc.h). Runs once an audio block from looper_in (src/looper.c), on the audio task, as Trigger2MIDI does.
 *
 * Time: the stock sequencer's musical time (seqfix_now, 960 ticks a beat), taken while the transport runs (looper_running).
 * Step k of a track (counted from the transport's tick 0) starts at k * len, every odd step later by the swing; step k is
 * cycle position k % steps. So the tracks line up on the song's bar 1, and tracks of other lengths drift against each other
 * (the polyrhythm). A jump of the transport (a locate, a loop of the pattern, a restart) ends the notes and picks up from
 * the new time; a transport that stops ends them too.
 *
 * Hits: position i is a hit when ((i + rot) * pulses) % steps < pulses (the even spread, Bresenham's form of Bjorklund's).
 *
 * Out: the Blackbox's own MIDI in (the software ring the USB receive path fills, as Trigger2MIDI's INT port), and / or the
 * MIDI jack and USB through the stock send (fw_midi_send).
 */
#include <stdint.h>

#include "euc.h"

#define FN(addr) ((addr) | 1u)
typedef void *(*alloc_fn)(uint32_t bytes);
typedef uint32_t (*free_fn)(void);
typedef void (*midi_send_fn)(void *mgr, const uint8_t *msg, int uart, int usb);
#define fw_alloc     ((alloc_fn)FN(0x08044404))
#define fw_ext_free  ((free_fn)FN(0x080443f0))
#define fw_midi_send ((midi_send_fn)FN(0x08044a0e))
#define MIDI_MGR     ((void *)0x24002e88u)
#define MGR_RING     (0x24002e88u + 0x4000u)   /* the software incoming ring: entries +0x660 + 5 n, read index +0xb60, write index +0xb64 */

struct euc_root {
    uint32_t magic;
    struct euc_mem *mem;
};
#define R ((volatile struct euc_root *)0x388003a0u)      /* backup SRAM, free between crash.c's 0x390 and b2's 0x3c8 (src/b2.h) */
#define MAGIC 0x31435545u                                /* "EUC1" */
#define SPARE (256u * 1024u)                              /* leave at least this much in the allocator */
#define STALL_BLOCKS 4                                    /* the musical time stood still this long = stopped */
#define XPORT ((volatile uint32_t *)0x38800674u)          /* the stock transport, once a block (src/cpu.c mcl_xport_block): [1] = running | tempo x 10 << 8 */

void bkp_enable(void);
double seqfix_now(void);
unsigned looper_running(void);

static const uint16_t div_ticks[EUC_DIVS] = {960, 480, 240, 120, 640, 320, 160, 80};
static const char *const div_names[EUC_DIVS] = {"1/4", "1/8", "1/16", "1/32", "1/4T", "1/8T", "1/16T", "1/32T"};
static const char *const chord_names[EUC_CHORDS] = {"OFF", "MAJ", "MIN", "7TH", "MIN7", "MAJ7", "SUS2", "SUS4", "POWER", "OCT"};
static const int8_t chord_iv[EUC_CHORDS][4] = {   /* semitones above the note; -1 = no voice */
    {0, -1, -1, -1}, {0, 4, 7, -1}, {0, 3, 7, -1}, {0, 4, 7, 10}, {0, 3, 7, 10},
    {0, 4, 7, 11}, {0, 2, 7, -1}, {0, 5, 7, -1}, {0, 7, 12, -1}, {0, 12, -1, -1},
};

static const uint16_t arp_ticks[EUC_ARP_RATES] = {480, 240, 120, 320, 160, 80};
static const char *const arp_rate_names[EUC_ARP_RATES] = {"1/8", "1/16", "1/32", "1/8T", "1/16T", "1/32T"};
static const char *const arp_names[EUC_ARPS] = {"OFF", "UP", "DOWN", "UP-DOWN", "RANDOM"};
static const char *const scale_names[EUC_SCALES] = {"OFF", "MAJOR", "MINOR", "DORIAN", "MIXOLYD", "HARM MIN", "PENT MAJ", "PENT MIN", "BLUES"};
static const uint8_t scale_len[EUC_SCALES] = {12, 7, 7, 7, 7, 7, 5, 5, 6};
static const uint8_t scale_deg[EUC_SCALES][12] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, {0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10},
    {0, 2, 4, 5, 7, 9, 10}, {0, 2, 3, 5, 7, 8, 11}, {0, 2, 4, 7, 9}, {0, 3, 5, 7, 10}, {0, 3, 5, 6, 7, 10},
};
static const char *const harm_names[EUC_HARMS] = {"OFF", "+3RD", "+5TH", "+3RD+5TH", "+OCT", "-OCT"};

uint32_t euc_arp_ticks(int r) { return arp_ticks[r >= 0 && r < EUC_ARP_RATES ? r : 1]; }
const char *euc_arp_rate_name(int r) { return arp_rate_names[r >= 0 && r < EUC_ARP_RATES ? r : 1]; }
const char *euc_arp_name(int a) { return arp_names[a >= 0 && a < EUC_ARPS ? a : 0]; }
const char *euc_scale_name(int s) { return scale_names[s >= 0 && s < EUC_SCALES ? s : 0]; }
const char *euc_harm_name(int h) { return harm_names[h >= 0 && h < EUC_HARMS ? h : 0]; }

void euc_fx_defaults(struct euc_fx *f)
{
    uint8_t *b = (uint8_t *)f;
    for (unsigned i = 0; i < sizeof *f; i++)
        b[i] = 0;
    f->arp_rate = 1;                  /* 1/16 */
    f->arp_oct = 1;
}

uint32_t euc_div_ticks(int div) { return div_ticks[div >= 0 && div < EUC_DIVS ? div : 2]; }
const char *euc_div_name(int div) { return div_names[div >= 0 && div < EUC_DIVS ? div : 2]; }
const char *euc_chord_name(int c) { return chord_names[c >= 0 && c < EUC_CHORDS ? c : 0]; }

void euc_defaults(struct euc_track *t, int k)
{
    static const uint8_t st[EUC_TRACKS] = {16, 16, 12, 7}, pu[EUC_TRACKS] = {4, 3, 5, 3}, nt[EUC_TRACKS] = {36, 38, 42, 46};
    uint8_t *b = (uint8_t *)t;
    for (unsigned i = 0; i < sizeof *t; i++)
        b[i] = 0;
    t->steps = st[k & 3];
    t->pulses = pu[k & 3];
    t->div = 2;                       /* 1/16 */
    t->note = nt[k & 3];              /* C1 D1 F#1 A#1: the Blackbox's pads 1..4 under the GM drum notes */
    t->vel = 100;
    t->gate = 50;
    t->prob = 100;
    t->acc_vel = 127;
    t->swing = 50;
    t->chan = 0;
    t->out = EUC_OUT_PADS;
    t->mute = k != 0;                 /* one track plays at first; the others are a tap away */
    for (int i = 0; i < EUC_MAX; i++)
        t->sprob[i] = EUC_PROB_TRACK;
}

void euc_boot(void)
{
    bkp_enable();
    R->magic = 0;
    R->mem = 0;
    uint32_t need = sizeof(struct euc_mem);
    if (fw_ext_free() < need + SPARE)
        return;                                 /* no EUCLID this boot rather than a halt */
    struct euc_mem *m = (struct euc_mem *)fw_alloc(need);
    if (!m)
        return;
    uint8_t *b = (uint8_t *)m;
    for (uint32_t i = 0; i < need; i++)
        b[i] = 0;
    for (int k = 0; k < EUC_TRACKS; k++) {
        euc_defaults(&m->t[k], k);
        euc_fx_defaults(&m->fx[k]);
    }
    m->last = -1.0;
    m->rnd = 0x9e3779b9u;
    R->mem = m;
    R->magic = MAGIC;
}

struct euc_mem *euc_mem(void)
{
    return R->magic == MAGIC ? R->mem : 0;
}

int euc_hit(const struct euc_track *t, int i)
{
    int n = t->steps;
    if (n < 1 || t->pulses == 0 || i < 0 || i >= n)
        return 0;
    return ((unsigned)((i + t->rot) % n) * t->pulses) % (unsigned)n < t->pulses;
}

/* ---- out */
static int midi_int(uint8_t status, uint8_t d1, uint8_t d2)     /* one message into the Blackbox's own MIDI in; 0 if its ring is full */
{
    volatile uint32_t *rd = (volatile uint32_t *)(MGR_RING + 0xb60u), *wr = (volatile uint32_t *)(MGR_RING + 0xb64u);
    uint32_t w = *wr;
    if (w - *rd >= 255u)
        return 0;
    volatile uint8_t *e = (volatile uint8_t *)(MGR_RING + 0x660u + (w & 0xffu) * 5u);
    e[0] = status;
    e[1] = d1;
    e[2] = d2;
    e[3] = 0;
    e[4] = 3;
    __asm volatile("dmb" ::: "memory");
    *wr = w + 1u;
    return 1;
}

static void out(struct euc_mem *m, int port, uint8_t status, uint8_t d1, uint8_t d2)
{
    if (port & EUC_OUT_MIDI) {
        uint8_t msg[5] = {status, d1, d2, 0, 3};
        fw_midi_send(MIDI_MGR, msg, 1, 1);
    }
    if ((port & EUC_OUT_PADS) && !midi_int(status, d1, d2))
        m->lost++;
}

static uint8_t *vnote(struct euc_mem *m, int k, int i)   /* a voice's i-th note (the first four in the voice, the rest in note2) */
{
    return i < 4 ? &m->v[k].note[i] : &m->note2[k][i - 4];
}

static void voice_off(struct euc_mem *m, int k)
{
    struct euc_voice *v = &m->v[k];
    for (int i = 0; i < v->n; i++)
        out(m, v->port, (uint8_t)(0x80 | v->chan), *vnote(m, k, i), 0);
    v->n = 0;
}

static void voice_on(struct euc_mem *m, int k, const struct euc_track *t, uint8_t note, uint8_t vel)
{
    struct euc_voice *v = &m->v[k];
    if (v->n >= EUC_VOICES)
        return;
    v->port = t->out;
    v->chan = t->chan & 15;
    out(m, v->port, (uint8_t)(0x90 | v->chan), note, vel ? vel : 1);
    *vnote(m, k, v->n++) = note;
    m->sent++;
}

void euc_all_off(void)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return;
    for (int k = 0; k < EUC_TRACKS; k++) {
        voice_off(m, k);
        m->arp[k].on = 0;
    }
}

static uint32_t rnd(struct euc_mem *m)
{
    uint32_t x = m->rnd;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rnd = x ? x : 0x9e3779b9u;
    return m->rnd;
}

/* ---- time */
static double step_len(const struct euc_track *t)
{
    return (double)euc_div_ticks(t->div);
}

static double step_start(const struct euc_track *t, uint32_t k)
{
    double len = step_len(t), s = (double)k * len;
    if ((k & 1u) && t->swing > 50)
        s += len * (double)(t->swing - 50) / 50.0;      /* 75 % = the off step half a step late (a 3:1 shuffle) */
    return s;
}

static uint32_t first_step(const struct euc_track *t, double now)   /* the step to play next when joining at `now` */
{
    double len = step_len(t);
    uint32_t k = now > 0.0 ? (uint32_t)(now / len) : 0u;
    if (k && step_start(t, k) > now)
        k--;
    double late = now - step_start(t, k);
    return late <= 30.0 ? k : k + 1u;                     /* a step begun up to 30 ticks ago still plays (the block it began in has gone) */
}

/* ---- the MIDI FX */
static int clamp_note(int n) { return n < 0 ? 0 : n > 127 ? 127 : n; }

static int quantize(int n, int scale, int root)         /* the nearest note of the scale (a tie goes down) */
{
    if (scale <= 0 || scale >= EUC_SCALES)
        return n;
    int pc = ((n - root) % 12 + 12) % 12, best = 0, bd = 99;
    for (int d = 0; d < scale_len[scale]; d++) {
        int s = scale_deg[scale][d];
        int dist[3] = {s - pc, s + 12 - pc, s - 12 - pc};
        for (int q = 0; q < 3; q++) {
            int a = dist[q] < 0 ? -dist[q] : dist[q];
            if (a < bd || (a == bd && dist[q] < best)) {
                bd = a;
                best = dist[q];
            }
        }
    }
    return n + best;
}

static int degree_up(int n, int scale, int root, int steps)   /* the note `steps` degrees of the scale above n (n in the scale) */
{
    if (scale <= 0 || scale >= EUC_SCALES)
        return n + (steps == 2 ? 4 : steps == 4 ? 7 : 0);    /* (no scale: a major third, a fifth) */
    int len = scale_len[scale], rel = n - root, o = rel >= 0 ? rel / 12 : -((11 - rel) / 12), pc = rel - 12 * o, di = 0;
    for (int d = 0; d < len; d++)
        if (scale_deg[scale][d] == pc)
            di = d;
    int ti = di + steps;
    return root + 12 * (o + ti / len) + scale_deg[scale][ti % len];
}

static int add_note(uint8_t *list, int n, int note)      /* a set, kept in rising order */
{
    if (note < 0 || note > 127 || n >= EUC_VOICES)
        return n;
    int at = n;
    for (int i = 0; i < n; i++) {
        if (list[i] == note)
            return n;
        if (list[i] > note) {
            at = i;
            break;
        }
    }
    for (int i = n; i > at; i--)
        list[i] = list[i - 1];
    list[at] = (uint8_t)note;
    return n + 1;
}

static int rnd_pm(struct euc_mem *m, int r)              /* -r .. r */
{
    return r > 0 ? (int)(rnd(m) % (uint32_t)(2 * r + 1)) - r : 0;
}

static void fire(struct euc_mem *m, int k, uint32_t step)
{
    struct euc_track *t = &m->t[k];
    const struct euc_fx *f = &m->fx[k];
    int n = t->steps ? t->steps : 1, i = (int)(step % (uint32_t)n);
    m->pos[k] = (uint8_t)i;
    if (!euc_hit(t, i))
        return;
    voice_off(m, k);                                     /* (a new hit ends the last one's notes and its arpeggio) */
    m->arp[k].on = 0;
    if (t->mute)
        return;
    unsigned pr = t->sprob[i] == EUC_PROB_TRACK ? t->prob : t->sprob[i];
    if (pr < 100u && rnd(m) % 100u >= pr)
        return;
    int acc = (t->sacc[i >> 3] >> (i & 7)) & 1;
    int vel = (acc ? t->acc_vel : t->vel) + rnd_pm(m, f->rnd_vel);
    vel = vel < 1 ? 1 : vel > 127 ? 127 : vel;
    /* RANDOM: the hit's note moves (the chord with it) */
    int root = t->note + rnd_pm(m, f->rnd_note);
    if (f->rnd_oct && rnd(m) % 100u < f->rnd_oct)
        root += rnd(m) & 1 ? 12 : -12;
    root = clamp_note(root);
    /* SCALE: the note into the scale, the chord built on it, harmony voices in the scale */
    uint8_t notes[EUC_VOICES];
    int nn = 0, base = quantize(root, f->scale, f->root);
    const int8_t *iv = chord_iv[t->chord < EUC_CHORDS ? t->chord : 0];
    for (int c = 0; c < 4 && iv[c] >= 0; c++)
        nn = add_note(notes, nn, f->scale ? quantize(base + iv[c], f->scale, f->root) : base + iv[c]);
    int h = f->harm;
    if (h == 1 || h == 3)
        nn = add_note(notes, nn, degree_up(base, f->scale, f->root, 2));
    if (h == 2 || h == 3)
        nn = add_note(notes, nn, degree_up(base, f->scale, f->root, 4));
    if (h == 4)
        nn = add_note(notes, nn, base + 12);
    if (h == 5)
        nn = add_note(notes, nn, base - 12);
    m->hit_blk[k] = m->blocks;
    double len = step_len(t), start = step_start(t, step);
    if (!f->arp || nn == 0) {                            /* all at once */
        for (int c = 0; c < nn; c++)
            voice_on(m, k, t, notes[c], (uint8_t)vel);
        double g = len * (double)(t->gate ? t->gate : 1) / 100.0;
        m->v[k].off = start + (g < 1.0 ? 1.0 : g);
        return;
    }
    /* ARP: the notes over the octaves, one at a time from now until the track's cycle comes round (or its next hit) */
    struct euc_arp *a = &m->arp[k];
    int oct = f->arp_oct < 1 ? 1 : f->arp_oct > 4 ? 4 : f->arp_oct;
    a->n = 0;
    for (int o = 0; o < oct; o++)
        for (int c = 0; c < nn && a->n < EUC_ARP_MAX; c++)
            if (notes[c] + 12 * o <= 127)
                a->notes[a->n++] = (uint8_t)(notes[c] + 12 * o);
    a->i = 0;
    a->vel = (uint8_t)vel;
    a->len = (double)euc_arp_ticks(f->arp_rate);
    a->next = start;
    a->until = start + len * (double)n;
    a->on = a->n > 0;
}

static void arp_step(struct euc_mem *m, int k)            /* the arpeggio's next note */
{
    struct euc_arp *a = &m->arp[k];
    const struct euc_track *t = &m->t[k];
    int mode = m->fx[k].arp, n = a->n, idx;
    if (mode == 4)
        idx = (int)(rnd(m) % (uint32_t)n);
    else if (mode == 2)
        idx = n - 1 - a->i % n;
    else if (mode == 3 && n > 1) {
        int p = a->i % (2 * n - 2);
        idx = p < n ? p : 2 * n - 2 - p;
    } else
        idx = a->i % n;
    a->i++;
    voice_off(m, k);
    voice_on(m, k, t, a->notes[idx], a->vel);
    double g = a->len * (double)(t->gate ? t->gate : 1) / 100.0;
    m->v[k].off = a->next + (g < 1.0 ? 1.0 : g);
    a->next += a->len;
}

/* The time of this block: the sequencer's while a sequence plays (it follows the song exactly), else, while the transport
 * runs with no sequence, our own count from where it started at the stock clock's tempo. -1 when stopped. */
static double block_time(struct euc_mem *m, int frames)
{
    if (looper_running()) {
        m->src = 1;
        return seqfix_now();
    }
    uint32_t x = XPORT[1];
    float bpm = (float)(x >> 8) * .1f;
    if (!(x & 1u) || bpm < 20.f || bpm > 400.f || frames <= 0) {
        m->src = 0;
        return -1.0;
    }
    if (m->src != 2) {
        m->src = 2;
        m->free_pos = 0.0;                               /* (from the top: Play starts the count) */
        return 0.0;
    }
    m->free_pos += (double)bpm * 16.0 * (double)frames / 48000.0;   /* 960 ticks a beat = 16 a second at 1 BPM */
    return m->free_pos;
}

void euc_block(int frames)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return;
    m->blocks++;
    uint8_t was = m->src;
    double now = block_time(m, frames);
    if (now >= 0.0 && m->running && now == m->last && m->src == 1) {
        if (++m->stall >= STALL_BLOCKS)
            now = -1.0;                                  /* the time stands still: the transport stopped */
    } else {
        m->stall = 0;
    }
    if (now < 0.0) {
        if (m->running) {
            euc_all_off();
            m->running = 0;
        }
        m->last = -1.0;
        return;
    }
    if (!m->running || was != m->src || now < m->last - 1.0 || now > m->last + 3840.0) {   /* started, or the transport jumped: join at `now` */
        euc_all_off();
        for (int k = 0; k < EUC_TRACKS; k++)
            m->next[k] = first_step(&m->t[k], now);
        m->running = 1;
    }
    m->last = now;
    for (int k = 0; k < EUC_TRACKS; k++) {
        struct euc_track *t = &m->t[k];
        struct euc_voice *v = &m->v[k];
        struct euc_arp *a = &m->arp[k];
        if (v->n && v->off <= now)
            voice_off(m, k);
        for (int guard = 0; guard < 8 && step_start(t, m->next[k]) <= now; guard++) {
            fire(m, k, m->next[k]++);
            for (int g2 = 0; g2 < 8 && a->on && a->next <= now && a->next < step_start(t, m->next[k]); g2++)
                arp_step(m, k);                          /* (the arpeggio's notes before the next step) */
        }
        double s = step_start(t, m->next[k]);
        if (s <= now || s > now + 2.0 * step_len(t))     /* (a change of Division or a burst left it behind, or far ahead: rejoin without playing) */
            m->next[k] = first_step(t, now) + 1u;
        if (a->on && a->next >= a->until)
            a->on = 0;
        for (int g2 = 0; g2 < 8 && a->on && a->next <= now; g2++)
            arp_step(m, k);
    }
}

/* ---- bbeuc.bin */
#define FILE_MAGIC 0x31435542u                           /* "BUC1" */
struct euc_file {                                        /* ver 1 ends after t (crc there); ver 2 adds the FX */
    uint32_t magic;
    uint16_t ver, size;
    struct euc_track t[EUC_TRACKS];
    struct euc_fx fx[EUC_TRACKS];
    uint32_t crc;
};
#define V1_SIZE (8u + EUC_TRACKS * sizeof(struct euc_track) + 4u)

static void copy(void *d, const void *s, unsigned n)   /* (no memcpy here: struct copies would call it) */
{
    for (unsigned i = 0; i < n; i++)
        ((volatile uint8_t *)d)[i] = ((const volatile uint8_t *)s)[i];
}

static uint32_t file_crc(const void *f, unsigned size)
{
    uint32_t h = 2166136261u;
    const uint8_t *q = (const uint8_t *)f;
    for (unsigned i = 0; i < size - 4; i++)
        h = (h ^ q[i]) * 16777619u;
    return h;
}

unsigned euc_pack(void *buf, unsigned max)
{
    struct euc_mem *m = euc_mem();
    struct euc_file *f = (struct euc_file *)buf;
    if (!m || max < sizeof *f)
        return 0;
    uint8_t *b = (uint8_t *)f;
    for (unsigned i = 0; i < sizeof *f; i++)
        b[i] = 0;
    f->magic = FILE_MAGIC;
    f->ver = 2;
    f->size = (uint16_t)sizeof *f;
    for (int k = 0; k < EUC_TRACKS; k++) {
        copy(&f->t[k], &m->t[k], sizeof f->t[k]);
        copy(&f->fx[k], &m->fx[k], sizeof f->fx[k]);
    }
    f->crc = file_crc(f, sizeof *f);
    return sizeof *f;
}


void euc_unpack(const void *buf, unsigned n)
{
    struct euc_mem *m = euc_mem();
    const struct euc_file *f = (const struct euc_file *)buf;
    if (!m || n < 8 || f->magic != FILE_MAGIC)
        return;
    int v2 = f->ver == 2 && n == sizeof *f && f->size == sizeof *f && f->crc == file_crc(f, sizeof *f);
    int v1 = f->ver == 1 && n == V1_SIZE && f->size == V1_SIZE && *(const uint32_t *)((const uint8_t *)f + V1_SIZE - 4) == file_crc(f, V1_SIZE);
    if (!v1 && !v2)
        return;
    euc_all_off();
    for (int k = 0; k < EUC_TRACKS; k++) {             /* (the file checked out: only what would divide by zero or overrun is made safe) */
        struct euc_track *t = &m->t[k];
        copy(t, &f->t[k], sizeof *t);
        if (t->steps < 1 || t->steps > EUC_MAX)
            t->steps = 16;
        if (t->pulses > t->steps)
            t->pulses = t->steps;
        t->rot = (uint8_t)(t->rot % t->steps);
        if (t->div >= EUC_DIVS)
            t->div = 2;
        if (t->chord >= EUC_CHORDS)
            t->chord = 0;
        euc_fx_defaults(&m->fx[k]);
        if (v2)
            copy(&m->fx[k], &f->fx[k], sizeof m->fx[k]);
    }
    m->running = 0;                                      /* (rejoins the transport on the next block) */
}
