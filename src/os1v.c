/* os1v.c: lean OpenSynth1 voice engine (see os1v.h). Plain C99, single-precision, no libm, no allocation. */
#include "os1v.h"

#pragma GCC optimize("O2", "no-tree-loop-distribute-patterns")

#define PI     3.14159265f
#define TWO_PI 6.28318531f
#define HALF_PI 1.57079633f

/* ---- fast math (control rate mostly) ---- */
static inline float ffloor(float x) { float f = (float)(int)x; return f > x ? f - 1.0f : f; }
static inline float wrap1(float x) { return x - ffloor(x); }
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float absf(float x) { return x < 0.0f ? -x : x; }
static float fexp2(float x) {
  x = clampf(x, -126.0f, 126.0f);
  float fi = ffloor(x + 0.5f), f = (x - fi) * 0.69314718f;
  float p = 1.0f + f * (1.0f + f * (0.5f + f * (0.16666667f + f * (0.041666667f + f * (0.0083333333f + f * 0.0013888889f)))));
  union { float f; int32_t i; } u; u.i = ((int32_t)fi + 127) << 23; return p * u.f;
}
static float flog2(float x) {
  union { float f; int32_t i; } u; u.f = x; float e = (float)((u.i >> 23) - 127);
  u.i = (u.i & 0x007FFFFF) | 0x3F800000; float m = u.f, s = (m - 1.0f) / (m + 1.0f), s2 = s * s;
  return e + 2.8853901f * s * (1.0f + s2 * (0.33333333f + s2 * (0.2f + s2 * (0.14285714f + s2 * 0.11111111f))));
}
static inline float fpow(float b, float e) { return b <= 0.0f ? 0.0f : fexp2(e * flog2(b)); }
static inline float fastSin(float x) {             /* the plug-in's own approximation (OpenSynthFilter.h) */
  if (x > PI) x -= TWO_PI; else if (x < -PI) x += TWO_PI;
  if (x > HALF_PI) x = PI - x; else if (x < -HALF_PI) x = -PI - x;
  float x2 = x * x;
  return x * (1.0f + x2 * (-0.16666667f + x2 * (0.008333333f - x2 * 0.0001984127f)));
}
static inline float ftan(float x) { return fastSin(x) / fastSin(x + HALF_PI); }   /* 0 <= x < pi/2 */

static const int8_t kOsc2Semi[128] = {
  -60, -60, -59, -58, -57, -56, -55, -54, -53, -52, -51, -50, -49, -48, -47, -46, -45, -44, -43, -43, -42, -41, -40,
  -39, -38, -37, -36, -35, -34, -33, -32, -31, -30, -29, -28, -27, -26, -26, -25, -24, -23, -22, -21, -20, -19, -18,
  -17, -16, -15, -14, -13, -12, -11, -10, -9, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 8, 9,
  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37,
  38, 39, 40, 41, 42, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60};
static const float kSyncBeats[17] = {64.0f, 32.0f, 16.0f, 8.0f, 4.0f, 3.0f, 2.0f, 1.3333f, 1.5f, 1.0f, 0.6667f,
                                     0.75f, 0.5f, 0.3333f, 0.375f, 0.25f, 0.125f};
static const struct { int16_t id; int16_t v; } kDefaults[] = {
#include "os1_defaults.inc"
};

/* ---- envelopes (Synth1ExponentialADSR, stepped OS1_CR samples at a time) ---- */
enum { E_IDLE, E_ATT, E_DEC, E_SUS, E_REL };
static float map_time(float p) {                  /* updateEnvelopes' mapTime: 5 ms .. 1 s .. 6 s */
  float n = clampf(p, 0.0f, 127.0f) / 127.0f;
  if (n < 0.001f) return 0.005f;
  if (n <= 0.5f) return clampf(0.005f * fpow(200.0f, n / 0.5f), 0.005f, 1.0f);
  return clampf(fpow(6.0f, (n - 0.5f) / 0.5f), 0.005f, 6.0f);
}
static float step_k(float sec) { return fexp2(-6.6438562f * OS1_CR / (sec * OS1_SR)); }  /* (1 - coef)^CR */
static float att_inc(float sec) { return sec > 0.001f ? OS1_CR / (sec * OS1_SR) : 1.0f; }

static float env_step(os1_env *e, float inc, float kd, float sus, float kr) {
  switch (e->st) {
  case E_ATT:
    e->phase += inc;
    if (e->phase >= 1.0f) { e->phase = 1.0f; e->out = 1.0f; e->st = E_DEC; }
    else e->out = e->start + (1.0f - e->start) * (e->phase * e->phase);
    break;
  case E_DEC:
    e->out = sus + (e->out - sus) * kd;
    if (absf(e->out - sus) < 0.0001f) { e->out = sus; e->st = E_SUS; }
    break;
  case E_SUS: e->out = sus; break;
  case E_REL:
    e->out *= kr;
    if (e->out < 0.0001f) { e->out = 0.0f; e->st = E_IDLE; }
    break;
  default: e->out = 0.0f;
  }
  return clampf(e->out, 0.0f, 1.0f);
}
static void env_on(os1_env *e) { e->st = E_ATT; e->start = e->out; e->phase = 0.0f; }
static void env_off(os1_env *e) { if (e->st != E_IDLE) e->st = E_REL; }

/* ---- per-block shared values ---- */
static void prepare(os1_synth *s) {
  const float *p = s->p;
  os1_shared *h = &s->sh;
  h->shape1 = (int)p[P_OSC1_SHAPE]; h->shape2 = (int)p[P_OSC2_SHAPE];
  h->kbd2 = p[P_OSC2_KBD] > 0.5f; h->sync = p[P_OSC2_SYNC] > 0.5f; h->ring = p[P_OSC2_RING] > 0.5f;
  h->pw = clampf(p[P_PW] / 127.0f, 0.05f, 0.95f);
  int pv = (int)clampf(p[P_OSC2_PITCH] + 0.5f, 0.0f, 127.0f);
  h->semi2 = (p[P_OSC2_PITCH_ON] > 0.5f ? (float)kOsc2Semi[pv] : 0.0f) +
             (p[P_OSC2_FINE_ON] > 0.5f ? (p[P_OSC2_FINE] - 64.0f) * 0.96875f / 100.0f : 0.0f);
  h->mix = p[P_OSC_MIX] / 127.0f;
  h->fm = p[P_OSC1_FM] / 127.0f;
  h->menv_on = p[P_MENV_ON] > 0.5f;
  h->menv_amt = (p[P_MENV_AMT] - 64.0f) / 64.0f;
  h->menv_dst = (int)p[P_MENV_DST];
  if (h->menv_on) {
    float att = 0.001f * fpow(12000.0f, clampf(p[P_MENV_ATT], 0.0f, 127.0f) / 127.0f);
    float dec = 0.001f * fpow(12000.0f, clampf(p[P_MENV_DEC], 0.0f, 127.0f) / 127.0f);
    h->menv_att_inc = att;                         /* seconds, see voice_control */
    h->menv_dec_k = -6.6438562f / dec;
  }
  h->sub_gain = p[P_SUB_GAIN] / 127.0f; h->sub_on = h->sub_gain > 0.001f;
  h->sub_shape = (int)p[P_SUB_SHAPE]; h->sub_mul = (int)p[P_SUB_OCT] == 1 ? 0.5f : 1.0f;
  h->ftype = (int)p[P_FLT_TYPE];
  h->res = p[P_RES] / 127.0f;
  h->cutoff = p[P_CUTOFF]; h->track = p[P_FLT_TRACK]; h->famt_raw = p[P_FENV_AMT];
  h->fvel = p[P_FLT_VEL] > 0.5f;
  h->sat_k = p[P_FLT_SAT] > 0.01f ? p[P_FLT_SAT] / 127.0f * 6.0f : 0.0f;
  h->vel_sens = p[P_AMP_VEL] / 127.0f;
  h->gain = p[P_GAIN] > 0.001f ? fpow(p[P_GAIN] / 127.0f, 1.35f) * 1.85f * 0.45f : 0.0f;
  float porta = p[P_PORTA] / 127.0f;
  h->glide_k = porta > 0.01f ? 1.0f - fexp2(-1.442695f * OS1_CR / (porta * 0.5f * OS1_SR)) : 1.0f;
  h->bend = s->bend * p[P_PB_RANGE];
  h->pitch_ratio = fexp2((h->bend + (p[P_FINE] - 64.0f) * (100.0f / 64.0f) / 100.0f) / 12.0f);
  h->fixed_base = 261.6255f * h->pitch_ratio;
  float a, d, r;
  a = map_time(p[P_AENV_A]); d = map_time(p[P_AENV_D]); r = map_time(p[P_AENV_R]);
  h->a_att = att_inc(a); h->a_dec = step_k(d); h->a_rel = step_k(r); h->a_sus = clampf(p[P_AENV_S] / 127.0f, 0, 1);
  a = map_time(p[P_FENV_A]); d = map_time(p[P_FENV_D]); r = map_time(p[P_FENV_R]);
  h->f_att = att_inc(a); h->f_dec = step_k(d); h->f_rel = step_k(r); h->f_sus = clampf(p[P_FENV_S] / 127.0f, 0, 1);
  for (int l = 0; l < 2; ++l) {
    const int on = l ? P_LFO2_ON : P_LFO1_ON, ty = l ? P_LFO2_TYPE : P_LFO1_TYPE, sp = l ? P_LFO2_SPD : P_LFO1_SPD,
              dp = l ? P_LFO2_DEPTH : P_LFO1_DEPTH, ds = l ? P_LFO2_DST : P_LFO1_DST,
              sy = l ? P_LFO2_SYNC : P_LFO1_SYNC, ky = l ? P_LFO2_KEY : P_LFO1_KEY;
    h->lfo_on[l] = p[on] > 0.5f; h->lfo_shape[l] = (int)p[ty]; h->lfo_dst[l] = (int)p[ds]; h->lfo_key[l] = p[ky] > 0.5f;
    h->lfo_depth[l] = p[dp] / 127.0f;
    float spd = p[sp] / 127.0f, hz = 0.1f * fpow(300.0f, spd);
    if (p[sy] > 0.5f && s->bpm > 1.0f) {
      float cyc = 60.0f / s->bpm * kSyncBeats[(int)clampf(spd * 16.0f + 0.5f, 0.0f, 16.0f)];
      if (cyc > 0.001f) hz = 1.0f / cyc;
    }
    h->lfo_inc[l] = hz / OS1_SR;
  }
}

/* ---- oscillators ---- */
static inline float blep(float t, float dt, float idt) {
  if (t < dt) { t *= idt; return t + t - t * t - 1.0f; }
  if (t > 1.0f - dt) { t = (t - 1.0f) * idt; return t * t + t + t + 1.0f; }
  return 0.0f;
}
/* shape: 0 sine, 1 saw (colour), 2 pulse, 3 triangle (colour) */
static inline float osc(const os1_voice *v, int shape, float ph, float dt, float idt) {
  switch (shape) {
  case 0: return fastSin(ph * TWO_PI);
  case 1: {
    float x = ph < v->sawpw ? ph * v->isawpw - 1.0f : -1.0f;
    x -= blep(ph, dt, idt);
    if (v->sawpw < 1.0f) x += blep(wrap1(ph - v->sawpw), dt, idt);
    return x;
  }
  case 2: return (ph < v->pw ? 1.0f : -1.0f) + blep(ph, dt, idt) - blep(wrap1(ph - v->pw), dt, idt);
  case 3: return ph < v->tri_a ? ph * v->tri_b - 1.0f : 1.0f - (ph - v->tri_a) * v->g1;
  }
  return 0.0f;
}
static inline float sub_osc(int shape, float ph) {
  switch (shape) {
  case 0: return fastSin(ph * TWO_PI);
  case 1: return 2.0f * absf(2.0f * ph - 1.0f) - 1.0f;
  case 2: return 1.0f - 2.0f * ph;
  case 3: return ph < 0.5f ? 1.0f : -1.0f;
  }
  return 0.0f;
}
static inline uint32_t xrand(uint32_t *r) { uint32_t x = *r; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *r = x; }
static inline float frand(uint32_t *r) { return (float)(xrand(r) >> 8) * (2.0f / 16777216.0f) - 1.0f; }

static float lfo_wave(int shape, float ph, float rc, float rn) {
  switch (shape) {
  case 0: return 1.0f - 2.0f * ph;
  case 1: return 2.0f * absf(2.0f * ph - 1.0f) - 1.0f;
  case 2: return ph < 0.5f ? 1.0f : -1.0f;
  case 3: return rc;
  case 4: return rc + (rn - rc) * (0.5f - 0.5f * fastSin((ph + 0.5f) * PI));
  default: return fastSin(ph * TWO_PI);
  }
}

/* ---- filter (OpenSynthFilter) ---- */
static inline float diode(float u) {
  if (u < -3.0f) return -9.0f / 7.0f;
  if (u > 3.0f) return 9.0f / 7.0f;
  return (u * (u * u + 27.0f)) / (7.0f * (u * u + 3.0f));
}
static void filter_coeffs(os1_voice *v, int type, float fc, float res) {
  fc = fc < 15.0f ? 15.0f : fc;
  if (type == 1) {
    float w = clampf(2.0f * fc / OS1_SR, 0.0001f, 0.95f);
    v->c1 = 3.6f * w - 1.6f * w * w - 1.0f; v->ca = (v->c1 + 1.0f) * 0.5f;
    float wr = (4.3f * w - 2.5f * w * w) * 0.5f;
    v->rs = res * fexp2((1.0f - wr) * 1.386249f * 1.442695f);
  } else if (type == 4) {
    const float fs2 = 2.0f * OS1_SR;
    float f = fc * 1.5f; f = f > OS1_SR * 0.45f ? OS1_SR * 0.45f : f;
    float g = clampf(ftan(PI * f / fs2), 0.0001f, 10.0f);
    float fhp = fc >= 300.0f ? 120.0f : fc > 100.0f ? 30.0f * fexp2(2.0f * flog2(fc / 100.0f) / 1.5849625f) : 30.0f;
    float gh = ftan(PI * fhp / fs2);
    v->lhpc = 2.0f * gh / (1.0f + gh); v->lhpd = 1.0f / (1.0f + gh);
    v->lk = res * 15.0f; v->lmk = 1.3f * (1.0f + 3.0f * res);
    float G = g / (1.0f + g), h = G * 0.5f;
    v->lG = G; v->lgh = h;
    v->ld1 = 1.0f / (1.0f - h * h); v->le1 = v->ld1 * h;
    v->ld2 = 1.0f / (1.0f - v->le1 * h); v->le2 = v->ld2 * h;
    v->ld3 = 1.0f / (1.0f - v->le2 * h);
  } else {
    v->svf_f = clampf(2.0f * fastSin(PI * fc / (2.0f * OS1_SR)), 0.0001f, 1.414f);
  }
}
static void filter_reset(os1_voice *v) {
  for (int i = 0; i < 4; ++i) v->s[i] = v->v[i] = 0.0f;
  v->sp[0] = v->sp[1] = v->sp[2] = 0.0f;
  v->inprev = v->svf1 = v->svf2 = v->vhp = v->lim_env = 0.0f; v->lim_gain = 1.0f;
}

/* ---- control rate: everything but audio, once every OS1_CR samples ---- */
static void voice_control(os1_synth *s, os1_voice *v, int offset) {
  const os1_shared *h = &s->sh;
  const float *md = v->mod;
  v->glide += (v->target - v->glide) * h->glide_k;
  float lp2 = 0, lp12 = 0, lflt = 0, lamp = 1, lpw = 0, lfm = 0;
  for (int l = 0; l < 2; ++l) {
    if (!h->lfo_on[l]) continue;
    float val;
    if (h->lfo_key[l]) {
      val = lfo_wave(h->lfo_shape[l], v->lfo_ph[l], v->lfo_rc[l], v->lfo_rn[l]);
      v->lfo_ph[l] += h->lfo_inc[l] * OS1_CR;
      if (v->lfo_ph[l] >= 1.0f) { v->lfo_ph[l] -= 1.0f; v->lfo_rc[l] = v->lfo_rn[l]; v->lfo_rn[l] = frand(&v->rng); }
    } else {
      float ph = wrap1(h->lfo_gphase[l] + (float)offset * h->lfo_inc[l]);
      val = lfo_wave(h->lfo_shape[l], ph, h->lfo_grc[l], h->lfo_grn[l]);
    }
    val *= h->lfo_depth[l];
    switch (h->lfo_dst[l]) {
    case 0: lp2 += val * 12.0f; break;
    case 1: lp12 += val * 2.0f; break;
    case 2: lflt += val; break;
    case 3: { float a = 1.0f + val * 0.45f; lamp *= a > 0.0f ? a : 0.0f; } break;
    case 4: lpw += val * 0.4f; break;
    case 5: lfm += val * 0.5f; break;
    default: break;                                /* 6 = pan: the pad pans */
    }
  }
  float menv = 0.0f;
  if (h->menv_on) {
    float att = h->menv_att_inc;
    menv = v->menv_t < att ? v->menv_t / att : fexp2(h->menv_dec_k * (v->menv_t - att));
    v->menv_t += (float)OS1_CR / OS1_SR;
  }
  float m2 = 0, mfm = 0, mpw = 0;
  if (h->menv_on) {
    if (h->menv_dst == 0) m2 = menv * h->menv_amt * 24.0f;
    else if (h->menv_dst == 1) mfm = menv * h->menv_amt;
    else if (h->menv_dst == 2) mpw = menv * h->menv_amt * 0.4f;
  }
  /* pitch */
  float vib = lp12 != 0.0f ? fexp2(lp12 / 12.0f) : 1.0f;
  float f1 = v->glide * h->pitch_ratio * vib;
  float f2 = (h->kbd2 ? f1 : h->fixed_base * vib) * fexp2((h->semi2 + m2 + lp2 + md[OS1_M_PITCH2] * 48.0f) / 12.0f);
  const float isr = 1.0f / OS1_SR;
  v->dt1 = f1 * isr; v->dt2 = f2 * isr; v->dts = f1 * h->sub_mul * isr;
  v->idt1 = 1.0f / v->dt1; v->idt2 = 1.0f / v->dt2;
  /* pulse width / colour */
  float pm = mpw + lpw, pw = clampf(h->pw + md[OS1_M_PW] * 0.9f, 0.05f, 0.95f);
  pw = pm > 0.0f ? pw + pm * (0.95f - pw) : pw + pm * (pw - 0.05f);
  pw = clampf(pw, 0.05f, 0.95f);
  v->pw = pw;
  v->sawpw = pw > 0.5f ? clampf(1.0f - (pw - 0.5f) * 1.8f, 0.05f, 1.0f) : 1.0f;
  v->isawpw = 2.0f / v->sawpw;
  float tp = clampf(pw, 0.01f, 0.99f);
  v->tri_a = tp; v->tri_b = 2.0f / tp; v->g1 = 2.0f / (1.0f - tp);
  float fm = h->fm + mfm + lfm + md[OS1_M_FM];
  v->fm = fm > 0.0f ? fpow(fm, 1.2f) * 9.5f : 0.0f;
  /* filter */
  float fenv = env_step(&v->fenv, h->f_att, h->f_dec, h->f_sus, h->f_rel);
  if (h->fvel) fenv *= v->vel;
  int vnote = 48 + (int)ffloor(12.0f * flog2((v->glide > 10.0f ? v->glide : 10.0f) / 130.81278f) + h->bend + 0.5f);
  float idx = clampf(h->cutoff * (1023.0f / 127.0f), 0.0f, 1023.0f);
  if (h->track > 0.5f) idx += (float)(vnote - 48) * (h->track / 64.0f) * 8.483383f;
  idx += md[OS1_M_CUTOFF] * 1023.0f;
  idx = clampf(idx + fenv * ((h->famt_raw - 64.0f) / 63.0f + md[OS1_M_FAMT] * (127.0f / 63.0f)) * 1023.0f, 0.0f, 1023.0f);
  idx = clampf(idx + lflt * 160.0f, 0.0f, 1023.0f);
  float fc = 15.0f * fexp2(idx * (10.058894f / 1024.0f));            /* the plug-in's 15 Hz .. 16 kHz table */
  fc = clampf(fc, 15.0f, OS1_SR * 0.48f);
  v->res_v = md[OS1_M_RES] != 0.0f ? clampf(h->res + md[OS1_M_RES], 0.0f, 1.0f) : h->res;
  v->mix_v = md[OS1_M_MIX] != 0.0f ? clampf(h->mix + md[OS1_M_MIX], 0.0f, 1.0f) : h->mix;
  if (md[OS1_M_DRIVE] != 0.0f) {
    float d = clampf(h->sat_k * (1.0f / 6.0f) + md[OS1_M_DRIVE], 0.0f, 1.0f);
    v->sat_v = d > 0.01f / 127.0f ? d * 6.0f : 0.0f;
  } else v->sat_v = h->sat_k;
  filter_coeffs(v, h->ftype, fc, v->res_v);
  v->lim_gain = 1.1f / (1.1f + v->lim_env);
  /* amp: ramp to the new value over the next OS1_CR samples */
  float a = env_step(&v->aenv, h->a_att, h->a_dec, h->a_sus, h->a_rel) * h->gain * v->level * lamp;
  v->amp_step = (a - v->amp) * (1.0f / OS1_CR);
}

/* ---- audio rate: OS1_CR samples of one voice ---- */
static void voice_audio(const os1_shared *h, os1_voice *v, float *out, int m) {
  float ph1 = v->ph1, ph2 = v->ph2, phs = v->phs, amp = v->amp, lim = v->lim_env;
  const float dt1 = v->dt1, dt2 = v->dt2, dts = v->dts, idt1 = v->idt1, idt2 = v->idt2, fm = v->fm;
  const float g = 1.0f / (1.0f + h->sub_gain), sg = h->sub_gain * g, m1 = 1.0f - v->mix_v, m2 = v->mix_v;
  const float res = v->res_v, k = v->sat_v;
  const int sh1 = h->shape1, sh2 = h->shape2, ftype = h->ftype;
  for (int i = 0; i < m; ++i) {
    float s2 = 0.0f;
    if (sh2 == 4) s2 = frand(&v->rng);
    else if (sh2) s2 = osc(v, sh2, ph2, dt2, idt2);
    if (h->sync && ph1 + dt1 >= 1.0f) ph2 = 0.0f;
    float rp = fm != 0.0f ? wrap1(ph1 + fm * s2) : ph1;
    float s1 = osc(v, sh1, rp, dt1, idt1);
    ph1 += dt1; if (ph1 >= 1.0f) ph1 -= 1.0f;
    float sub = 0.0f;
    if (h->sub_on) {
      sub = sub_osc(h->sub_shape, fm != 0.0f ? wrap1(phs + fm * s2) : phs);
      phs += dts; if (phs >= 1.0f) phs -= 1.0f;
    }
    ph2 += dt2; if (ph2 >= 1.0f) ph2 -= ffloor(ph2);
    float x = (s1 * g + sub * sg) * m1 + (h->ring ? s1 * s2 : s2) * m2;
    if (k != 0.0f) x = (1.0f + k) * x / (1.0f + k * absf(x));
    float y;
    switch (ftype) {
    case 1: {                                                  /* LP24 */
      float in = x - v->rs * diode(v->s[3]);
      float c1 = v->c1, ca = v->ca;
      float s0 = (in + v->inprev) * ca - c1 * v->s[0]; v->inprev = in;
      float s1_ = (s0 + v->sp[0]) * ca - c1 * v->s[1]; v->sp[0] = s0; v->s[0] = s0;
      float s2_ = (s1_ + v->sp[1]) * ca - c1 * v->s[2]; v->sp[1] = s1_; v->s[1] = s1_;
      float s3 = (s2_ + v->sp[2]) * ca - c1 * v->s[3]; v->sp[2] = s2_; v->s[2] = s2_; v->s[3] = s3;
      if (res > 0.9f) for (int j = 0; j < 4; ++j) v->s[j] = clampf(v->s[j], -20.0f, 20.0f);
      y = v->s[3] * (1.0f + 0.5f * res);
    } break;
    case 4: {                                                  /* diode ladder, 2x */
      float o = 0.0f;
      for (int st = 0; st < 2; ++st) {
        float xin = st == 0 ? x : 0.0f;
        float hp = v->v[3] * v->lk - v->vhp; v->vhp += v->lhpc * hp;
        float fb = hp * v->lhpd, G = v->lG, gh = v->lgh;
        float p1 = v->v[0] + gh * v->v[1];
        float p2 = (v->v[1] + gh * v->v[2]) * v->ld1 + v->le1 * p1;
        float p3 = (v->v[2] + gh * v->v[3]) * v->ld2 + v->le2 * p2;
        float p4 = v->v[3] * v->ld3 + (v->ld3 * gh) * p3;
        float u = diode(xin - fb - G * p4);
        float d0 = u - v->v[0], d1 = v->v[0] - v->v[1], d2 = v->v[1] - v->v[2], d3 = v->v[2] - v->v[3];
        v->v[0] = clampf(v->v[0] + G * (d0 - gh * d1), -15.0f, 15.0f);
        v->v[1] = clampf(v->v[1] + G * (d1 - gh * d2), -15.0f, 15.0f);
        v->v[2] = clampf(v->v[2] + G * (d2 - gh * d3), -15.0f, 15.0f);
        v->v[3] = clampf(v->v[3] + G * d3, -15.0f, 15.0f);
        v->vhp = clampf(v->vhp, -15.0f, 15.0f);
        o = v->v[3];
      }
      y = o * v->lmk;
    } break;
    default: {                                                 /* LP12 / HP12 / BP12: Chamberlin SVF, 2 steps */
      float F = v->svf_f, xin = x * (1.0f - 0.35f * res), R = res - 1.0f;
      v->svf1 += F * v->svf2;
      float hp1 = xin - v->svf1 + R * diode(v->svf2);
      float bp1 = v->svf2 + F * hp1;
      v->svf1 += F * bp1;
      float hp2 = xin - v->svf1 + R * diode(bp1);
      v->svf2 = bp1 + F * hp2;
      if (res > 0.9f) { v->svf1 = clampf(v->svf1, -20.0f, 20.0f); v->svf2 = clampf(v->svf2, -20.0f, 20.0f); }
      y = ftype == 2 ? hp2 : ftype == 3 ? v->svf2 : v->svf1;
    } break;
    }
    float ex = absf(y) - 1.1f;
    lim = lim * 0.995f + (ex > 0.0f ? ex : 0.0f) * 0.005f;
    amp += v->amp_step;
    out[i] += y * v->lim_gain * amp;
  }
  v->ph1 = ph1; v->ph2 = ph2; v->phs = phs; v->amp = amp; v->lim_env = lim;
}

/* ---- notes ---- */
void os1_init(os1_synth *s) {
  for (int i = 0; i < OS1_NPARAM; ++i) s->p[i] = 0.0f;
  for (unsigned i = 0; i < sizeof kDefaults / sizeof kDefaults[0]; ++i)
    if (kDefaults[i].id < OS1_NPARAM) s->p[kDefaults[i].id] = kDefaults[i].v;
  s->bpm = 120.0f; s->bend = 0.0f; s->rng = 0x1234567u; s->nvoices = OS1_MAXV; s->clock = 0;
  for (int i = 0; i < OS1_MAXV; ++i) {
    os1_voice *v = &s->v[i];
    uint8_t *b = (uint8_t *)v;
    for (unsigned j = 0; j < sizeof *v; ++j) b[j] = 0;
    v->note = -1; v->glide = v->target = 440.0f; v->rng = 0x9E3779B9u * (i + 1); v->lim_gain = 1.0f;
  }
  s->sh.lfo_gphase[0] = s->sh.lfo_gphase[1] = 0.0f;
}

int os1_active(const os1_synth *s) {
  int n = 0;
  for (int i = 0; i < s->nvoices; ++i) n += s->v[i].aenv.st != E_IDLE;
  return n;
}

void os1_voice_start(os1_synth *s, int i, float hz, float vel) {
  const float *p = s->p;
  os1_voice *v = &s->v[i];
  int was = v->aenv.st != E_IDLE, mode = (int)p[P_PLAYMODE];
  v->age = ++s->clock; v->held = 1;
  v->target = hz * fexp2(p[P_KEYSHIFT] / 12.0f);
  v->vel = vel;
  v->level = (1.0f - p[P_AMP_VEL] / 127.0f) + vel * (p[P_AMP_VEL] / 127.0f);
  if (!(mode == 2 && was)) {
    env_on(&v->aenv); env_on(&v->fenv);
    v->menv_t = 0.0f;
    v->ph1 = v->ph2 = v->phs = 0.0f;
  }
  if (p[P_PORTA] / 127.0f <= 0.01f || v->glide <= 0.0f || (p[P_PORTA_AUTO] > 0.5f && !was)) v->glide = v->target;
  for (int l = 0; l < 2; ++l)
    if (p[l ? P_LFO2_KEY : P_LFO1_KEY] > 0.5f) { v->lfo_ph[l] = 0.0f; v->lfo_rc[l] = frand(&v->rng); v->lfo_rn[l] = frand(&v->rng); }
  if (!was) { filter_reset(v); v->amp = 0.0f; }
}

void os1_voice_pitch(os1_synth *s, int i, float hz) { s->v[i].target = hz * fexp2(s->p[P_KEYSHIFT] / 12.0f); }

void os1_voice_release(os1_synth *s, int i) { os1_voice *v = &s->v[i]; v->held = 0; env_off(&v->aenv); env_off(&v->fenv); }

void os1_voice_run(os1_synth *s, int i, float *out, int n) {
  os1_voice *v = &s->v[i];
  for (int c = 0; c < n; c += OS1_CR) {
    int m = n - c < OS1_CR ? n - c : OS1_CR;
    voice_control(s, v, c);
    voice_audio(&s->sh, v, out + c, m);
  }
  if (v->aenv.st == E_IDLE) v->amp = 0.0f;
}

void os1_prepare(os1_synth *s) { prepare(s); }

void os1_advance(os1_synth *s, int n) {
  for (int l = 0; l < 2; ++l) {
    float ph = s->sh.lfo_gphase[l] + (float)n * s->sh.lfo_inc[l];
    if (ph >= 1.0f) { s->sh.lfo_grc[l] = s->sh.lfo_grn[l]; s->sh.lfo_grn[l] = frand(&s->rng); }
    s->sh.lfo_gphase[l] = wrap1(ph);
  }
}

void os1_note_on(os1_synth *s, int note, float vel) {
  int mode = (int)s->p[P_PLAYMODE], pick = 0;
  if (mode == 0) {                                 /* poly: the same note, else a free voice, else the oldest */
    uint32_t oldest = 0xFFFFFFFFu;
    pick = -1;
    for (int i = 0; i < s->nvoices && pick < 0; ++i) if (s->v[i].note == note && s->v[i].aenv.st != E_IDLE) pick = i;
    for (int i = 0; i < s->nvoices && pick < 0; ++i) if (s->v[i].aenv.st == E_IDLE) pick = i;
    if (pick < 0) for (int i = 0; i < s->nvoices; ++i) if (s->v[i].age < oldest) { oldest = s->v[i].age; pick = i; }
  }
  s->v[pick].note = note;
  os1_voice_start(s, pick, 440.0f * fexp2((float)(note - 69) / 12.0f), vel);
}

void os1_note_off(os1_synth *s, int note) {
  for (int i = 0; i < s->nvoices; ++i) {
    os1_voice *v = &s->v[i];
    if (v->note == note && v->held) os1_voice_release(s, i);
  }
}

void os1_render(os1_synth *s, float *out, int n) {
  prepare(s);
  for (int i = 0; i < s->nvoices; ++i) {
    os1_voice *v = &s->v[i];
    if (v->aenv.st == E_IDLE && v->amp == 0.0f) continue;
    os1_voice_run(s, i, out, n);
    if (v->aenv.st == E_IDLE) v->note = -1;
  }
  os1_advance(s, n);
}
