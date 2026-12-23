/* os1v: a lean OpenSynth1 voice engine in plain C for the 1010music Blackbox (Cortex-M7, 48 kHz, 128-frame blocks).
 *
 * Ported from OpenSynth1 (MIT, letsdig / OpenSynth1 contributors): Source/PluginProcessor.cpp (Synth1Voice) and
 * Source/OpenSynthFilter.h. Kept: Osc 1 (sine / saw / pulse / triangle, colour), Osc 2 (saw / pulse / triangle / noise,
 * pitch, fine, key track, sync, ring), FM, sub osc, mod envelope, the five filters with saturation, filter and amp ADSR,
 * two LFOs (free, tempo-synced, key-synced), glide. Left out on purpose: Osc 1 Detune, Unison, the plug-in's own
 * delay / chorus / distortion / EQ (the Blackbox's pad and FX sends do those), pan (the pad pans), arpeggiator, the
 * MIDI controller routing.
 *
 * What changed from the plug-in, for CPU: everything that is not audio (envelopes, LFOs, glide, pitch, filter cutoff
 * and coefficients) runs once every OS1_CR samples ("control rate", 3 kHz); the amp envelope is ramped linearly between
 * control points; divisions in the oscillators are replaced by reciprocals worked out at control rate; the voice is
 * mono (one filter instead of two).
 *
 * Parameters are kept in Synth1's own units and ids (the plug-in's parameter ids, 0..127 mostly), so .sy1 presets can be
 * loaded later by copying numbers. */
#ifndef OS1V_H
#define OS1V_H
#include <stdint.h>

#define OS1_CR      16          /* control-rate period, samples */
#define OS1_SR      48000.0f
#define OS1_NPARAM  112
#define OS1_MAXV    4

/* Parameter ids (the plug-in's). */
enum {
  P_OSC1_SHAPE = 0, P_OSC2_SHAPE = 1, P_OSC2_PITCH = 2, P_OSC2_FINE = 3, P_OSC2_KBD = 4, P_OSC_MIX = 5, P_OSC2_SYNC = 6,
  P_OSC2_RING = 7, P_PW = 8, P_KEYSHIFT = 9, P_MENV_ON = 10, P_MENV_AMT = 11, P_MENV_ATT = 12, P_MENV_DEC = 13,
  P_FLT_TYPE = 14, P_FENV_A = 15, P_FENV_D = 16, P_FENV_S = 17, P_FENV_R = 18, P_CUTOFF = 19, P_RES = 20, P_FENV_AMT = 21,
  P_FLT_TRACK = 22, P_FLT_SAT = 23, P_FLT_VEL = 24, P_AENV_A = 25, P_AENV_D = 26, P_AENV_S = 27, P_AENV_R = 28,
  P_GAIN = 29, P_AMP_VEL = 30, P_PLAYMODE = 38, P_PORTA = 39, P_PB_RANGE = 40,
  P_LFO1_DST = 41, P_LFO1_TYPE = 42, P_LFO1_SPD = 43, P_LFO1_DEPTH = 44, P_OSC1_FM = 45,
  P_LFO2_DST = 46, P_LFO2_TYPE = 47, P_LFO2_SPD = 48, P_LFO2_DEPTH = 49,
  P_LFO1_ON = 57, P_LFO2_ON = 58, P_LFO1_SYNC = 67, P_LFO1_KEY = 68, P_LFO2_SYNC = 69, P_LFO2_KEY = 70,
  P_MENV_DST = 71, P_FINE = 72, P_PORTA_AUTO = 74, P_PHASE_SHIFT = 91, P_SUB_GAIN = 95, P_SUB_SHAPE = 96, P_SUB_OCT = 97,
  P_OSC2_PITCH_ON = 108, P_OSC2_FINE_ON = 109,
};

typedef struct {               /* per-block values shared by all voices (os1_prepare) */
  int shape1, shape2, kbd2, sync, ring, ftype, fvel, menv_on, menv_dst, sub_on, sub_shape, lfo_on[2], lfo_shape[2],
      lfo_dst[2], lfo_key[2];
  float pw, semi2, mix, fm, menv_amt, menv_att_inc, menv_dec_k, sub_gain, sub_mul, res, cutoff, track, famt_raw, famt,
      sat_k, vel_sens, gain, glide_k, pitch_ratio, fixed_base, lfo_inc[2], lfo_depth[2], lfo_gphase[2], lfo_grc[2], lfo_grn[2];
  float a_att, a_dec, a_sus, a_rel, f_att, f_dec, f_sus, f_rel; /* per control step */
  float bend;
} os1_shared;

/* Per-voice modulation (a Blackbox pad's mod routes: velocity, LFO, wheels), in fractions of each control's full range;
   the caller sets them before os1_voice_run. All 0 = the patch as it is. */
enum { OS1_M_PITCH2 = 0, OS1_M_MIX, OS1_M_FM, OS1_M_PW, OS1_M_CUTOFF, OS1_M_RES, OS1_M_FAMT, OS1_M_DRIVE, OS1_NMOD };

typedef struct {
  float out, start, phase, sus, k_dec, k_rel, rate;
  uint8_t st;
} os1_env;

typedef struct {
  /* oscillators */
  float ph1, ph2, phs;
  /* control-rate values held for the next OS1_CR samples */
  float dt1, dt2, dts, idt1, idt2, pw, sawpw, isawpw, tri_a, tri_b, fm, sub_mul, g1;
  float amp, amp_step, lim_gain;
  /* filter */
  float s[4], sp[3], inprev, svf1, svf2, v[4], vhp, lim_env;
  float c1, ca, rs, svf_f, lG, lgh, ld1, le1, ld2, le2, ld3, lhpc, lhpd, lk, lmk;
  /* note */
  float target, glide, vel, level, menv_t, menv_v, lfo_ph[2], lfo_rc[2], lfo_rn[2];
  int note, held;
  uint32_t age, rng;
  float mod[OS1_NMOD];          /* see OS1_M_*: set by the caller */
  float res_v, mix_v, sat_v;    /* this voice's resonance, osc mix, drive (the shared values + mod), for voice_audio */
  os1_env aenv, fenv;
} os1_voice;

typedef struct {
  float p[OS1_NPARAM];          /* the patch, Synth1 units */
  float bpm;                    /* for tempo-synced LFOs */
  float bend;                   /* pitch-wheel, -1..1 */
  int nvoices;                  /* polyphony, 1..OS1_MAXV */
  uint32_t clock, rng;
  os1_shared sh;
  os1_voice v[OS1_MAXV];
} os1_synth;

void os1_init(os1_synth *s);                                 /* default patch, nothing playing */
void os1_note_on(os1_synth *s, int note, float velocity);    /* velocity 0..1 */
void os1_note_off(os1_synth *s, int note);
void os1_render(os1_synth *s, float *out, int n);           /* adds n mono frames to out; n a multiple of OS1_CR */
int os1_active(const os1_synth *s);                          /* voices sounding */

/* Driving the voices yourself (a Blackbox pad: one engine voice per pad voice). Once a block: os1_prepare, then
   os1_voice_run for each sounding voice (adds n frames), then os1_advance. */
void os1_prepare(os1_synth *s);
void os1_advance(os1_synth *s, int n);
void os1_voice_start(os1_synth *s, int i, float hz, float vel);
void os1_voice_pitch(os1_synth *s, int i, float hz);          /* a held voice moves (glides) to a new pitch */
void os1_voice_release(os1_synth *s, int i);
void os1_voice_run(os1_synth *s, int i, float *out, int n);

#endif
