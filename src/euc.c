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
    for (int k = 0; k < EUC_TRACKS; k++)
        euc_defaults(&m->t[k], k);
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

static void voice_off(struct euc_mem *m, int k)
{
    struct euc_voice *v = &m->v[k];
    for (int i = 0; i < v->n; i++)
        out(m, v->port, (uint8_t)(0x80 | v->chan), v->note[i], 0);
    v->n = 0;
}

void euc_all_off(void)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return;
    for (int k = 0; k < EUC_TRACKS; k++)
        voice_off(m, k);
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

static void fire(struct euc_mem *m, int k, uint32_t step)
{
    struct euc_track *t = &m->t[k];
    int n = t->steps ? t->steps : 1, i = (int)(step % (uint32_t)n);
    m->pos[k] = (uint8_t)i;
    if (!euc_hit(t, i))
        return;
    voice_off(m, k);                                     /* (a new hit ends the last one's notes) */
    if (t->mute)
        return;
    unsigned pr = t->sprob[i] == EUC_PROB_TRACK ? t->prob : t->sprob[i];
    if (pr < 100u && rnd(m) % 100u >= pr)
        return;
    int acc = (t->sacc[i >> 3] >> (i & 7)) & 1;
    uint8_t vel = acc ? t->acc_vel : t->vel;
    struct euc_voice *v = &m->v[k];
    v->port = t->out;
    v->chan = t->chan & 15;
    const int8_t *iv = chord_iv[t->chord < EUC_CHORDS ? t->chord : 0];
    for (int c = 0; c < 4 && iv[c] >= 0; c++) {
        int note = t->note + iv[c];
        if (note > 127)
            break;
        out(m, v->port, (uint8_t)(0x90 | v->chan), (uint8_t)note, vel ? vel : 1);
        v->note[v->n++] = (uint8_t)note;
    }
    double g = step_len(t) * (double)(t->gate ? t->gate : 1) / 100.0;
    v->off = step_start(t, step) + (g < 1.0 ? 1.0 : g);
    m->hit_blk[k] = m->blocks;
    m->sent++;
}

void euc_block(void)
{
    struct euc_mem *m = euc_mem();
    if (!m)
        return;
    m->blocks++;
    double now = looper_running() ? seqfix_now() : -1.0;
    if (now >= 0.0 && m->running && now == m->last) {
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
    if (!m->running || now < m->last - 1.0 || now > m->last + 3840.0) {   /* started, or the transport jumped: join at `now` */
        euc_all_off();
        for (int k = 0; k < EUC_TRACKS; k++)
            m->next[k] = first_step(&m->t[k], now);
        m->running = 1;
    }
    m->last = now;
    for (int k = 0; k < EUC_TRACKS; k++) {
        struct euc_track *t = &m->t[k];
        struct euc_voice *v = &m->v[k];
        if (v->n && v->off <= now)
            voice_off(m, k);
        for (int guard = 0; guard < 8 && step_start(t, m->next[k]) <= now; guard++)
            fire(m, k, m->next[k]++);
        double s = step_start(t, m->next[k]);
        if (s <= now || s > now + 2.0 * step_len(t))     /* (a change of Division or a burst left it behind, or far ahead: rejoin without playing) */
            m->next[k] = first_step(t, now) + 1u;
    }
}

/* ---- bbeuc.bin */
#define FILE_MAGIC 0x31435542u                           /* "BUC1" */
struct euc_file {
    uint32_t magic;
    uint16_t ver, size;
    struct euc_track t[EUC_TRACKS];
    uint32_t crc;
};

static void copy(void *d, const void *s, unsigned n)   /* (no memcpy here: struct copies would call it) */
{
    for (unsigned i = 0; i < n; i++)
        ((volatile uint8_t *)d)[i] = ((const volatile uint8_t *)s)[i];
}

static uint32_t file_crc(const struct euc_file *f)
{
    uint32_t h = 2166136261u;
    const uint8_t *q = (const uint8_t *)f;
    for (unsigned i = 0; i < sizeof *f - 4; i++)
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
    f->ver = 1;
    f->size = (uint16_t)sizeof *f;
    for (int k = 0; k < EUC_TRACKS; k++)
        copy(&f->t[k], &m->t[k], sizeof f->t[k]);
    f->crc = file_crc(f);
    return sizeof *f;
}

static uint8_t lim(uint8_t x, uint8_t lo, uint8_t hi) { return x < lo ? lo : x > hi ? hi : x; }

void euc_unpack(const void *buf, unsigned n)
{
    struct euc_mem *m = euc_mem();
    const struct euc_file *f = (const struct euc_file *)buf;
    if (!m || n != sizeof *f || f->magic != FILE_MAGIC || f->ver != 1 || f->size != sizeof *f || f->crc != file_crc(f))
        return;
    euc_all_off();
    for (int k = 0; k < EUC_TRACKS; k++) {
        struct euc_track t;
        copy(&t, &f->t[k], sizeof t);
        t.steps = lim(t.steps, 1, EUC_MAX);
        t.pulses = lim(t.pulses, 0, t.steps);
        t.rot = (uint8_t)(t.rot % t.steps);
        t.div = lim(t.div, 0, EUC_DIVS - 1);
        t.note = lim(t.note, 0, 127);
        t.chord = lim(t.chord, 0, EUC_CHORDS - 1);
        t.vel = lim(t.vel, 1, 127);
        t.gate = lim(t.gate, 1, 100);
        t.prob = lim(t.prob, 0, 100);
        t.acc_vel = lim(t.acc_vel, 1, 127);
        t.swing = lim(t.swing, 50, 75);
        t.chan &= 15;
        t.out &= EUC_OUT_PADS | EUC_OUT_MIDI;
        t.mute &= 1;
        for (int i = 0; i < EUC_MAX; i++)
            if (t.sprob[i] != EUC_PROB_TRACK && t.sprob[i] > 100)
                t.sprob[i] = EUC_PROB_TRACK;
        copy(&m->t[k], &t, sizeof t);
    }
    m->running = 0;                                      /* (rejoins the transport on the next block) */
}
