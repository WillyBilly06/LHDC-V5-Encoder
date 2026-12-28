/* LHDC V5 encoder: one frame. Per channel: transform, noise shaping, search for the quantizer step, bit stream.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0 */
#include "lhdcv5_int.h"

static inline int32_t mul31(int32_t a, int64_t b) { return (int32_t)((a * b) >> 31); }

/* ------------------------------------------------ noise shaping ------------------------------------------------ */

static int32_t log2_q8(uint32_t v) {
  int w;
  if (v < 64) return lv5e_log2[v];
  w = lv5e_width(v);
  return lv5e_log2[v >> (w - 6)] + ((w - 1) << 8);
}

/* Weighted mean of five neighbours (0.1, 0.2, 0.4, 0.2, 0.1; other weights at both ends), every product rounded down. */
static void smooth(const int32_t *x, int32_t *y, int n) {
  enum { W1 = 214748364, W2 = 429496729, W3 = 644245094, W4 = 858993459, W7 = 1503238553 };
  int i;
  y[0] = mul31(W7, x[0]) + mul31(W2, x[1]) + mul31(W1, x[2]);
  y[1] = mul31(W3, x[0]) + mul31(W4, x[1]) + mul31(W2, x[2]) + mul31(W1, x[3]);
  for (i = 2; i < n - 2; i++) y[i] = mul31(W1, (int64_t)x[i - 2] + x[i + 2]) + mul31(W4, x[i]) + mul31(W2, (int64_t)x[i - 1] + x[i + 1]);
  y[n - 2] = mul31(W3, x[n - 1]) + mul31(W4, x[n - 2]) + mul31(W2, x[n - 3]) + mul31(W1, x[n - 4]);
  y[n - 1] = mul31(W7, x[n - 1]) + mul31(W2, x[n - 2]) + mul31(W1, x[n - 3]);
}

static const int16_t step_table[64] = {
    6, 13, 19, 26, 32, 38, 45, 51, 58, 64, 77, 90, 102, 115, 128, 141, 154, 166, 186, 205, 224, 243, 262, 282, 301, 326, 352, 378, 403, 429,
    461, 493, 525, 557, 595, 634, 672, 717, 762, 813, 870, 934, 1005, 1082, 1165, 1254, 1350, 1453, 1562, 1677, 1798, 1926, 2061, 2202, 2349,
    2502, 2662, 2829, 3002, 3187, 3386, 3603, 3840, 4096};
enum { FIRST_STEP = 8, LAST_STEP = 22, NO_SHAPING = 23 };

/* The curve goes up or down by an adaptive step from band to band: one bit each. y: the curve as the decoder gets it. Returns the first step. */
static int code_curve(const int32_t *x, int32_t *y, int n, uint8_t *down) {
  const int32_t slope = x[1] < 0 ? -x[1] : x[1];
  int step = FIRST_STEP, first, run = 1, i;
  while (step <= LAST_STEP && step_table[step] < slope) step++;
  if (step > FIRST_STEP) step--;
  first = step;
  y[0] = x[0];
  for (i = 0; i < n - 1; i++) {
    down[i] = x[i + 1] < y[i];
    if (i > 0) {
      if (down[i] == down[i - 1]) {
        step += ++run;
        if (step > 63) step = 63;
      } else {
        step = (step * 3 + 2) >> 2;
        run = 1;
      }
    }
    y[i + 1] = y[i] + (down[i] ? -step_table[step] : step_table[step]);
  }
  return first;
}

/* Applies the gains to x; returns the first step of the curve, or NO_SHAPING, the direction bits and the largest magnitude. */
static int shape(lv5e_core_t *e, int32_t *x, uint8_t *down, uint32_t *top) {
  const lv5e_bands_t *const b = e->bands;
  const int num = b->num;
  int32_t v[LV5E_BANDS], w[LV5E_BANDS], sum = 0, floor_energy, floor_log, mean = 0;
  int s, first;
  for (s = 0; s < num; s++) {                         /* energies; the bands may go beyond the spectrum */
    const int end = b->limit[s + 1] < e->n ? b->limit[s + 1] : e->n;
    const int32_t energy = (int32_t)lv5e_energy(x + b->limit[s], end - b->limit[s]);
    v[s] = (int32_t)(((int64_t)energy * b->scale[s]) >> b->energy_shift);
    sum = (int32_t)((uint32_t)sum + (uint32_t)v[s]);
  }
  smooth(v, w, num);
  floor_energy = mul31(mul31(sum, b->inv_num), 214748);
  if (floor_energy < 1) floor_energy = 1;
  floor_log = (log2_q8((uint32_t)floor_energy) + 31 * 256) >> 1;
  for (s = 0; s < num; s++) {
    v[s] = w[s] < floor_energy ? floor_log : (log2_q8((uint32_t)w[s]) + 31 * 256) >> 1;
    mean += v[s];
  }
  mean = mul31(mean, b->inv_num);
  if (mean < 4250 && e->cutoff > 480) {               /* quiet: no shaping */
    memset(down, 0, (size_t)num - 1);
    *top = lv5e_gain(x, e->n, 1 << 26);
    return NO_SHAPING;
  }
  smooth(v, w, num);
  w[0] = mul31(b->strength, (int64_t)w[0] - mean);
  for (s = 1; s < num; s++) w[s] = mul31(b->strength, (int64_t)w[s] - mean) - w[0];
  w[0] = 0;
  first = code_curve(w, v, num, down);

  /* The decoder removes the mean and smoothes the curve once more; the gains here are the inverse of its gains. */
  sum = v[0];
  for (s = 1; s < num; s++) sum += v[s];
  v[0] = mul31(-sum, b->inv_num);
  for (s = 1; s < num; s++) v[s] += v[0];
  w[0] = v[0];
  sum = v[0] + v[1] + v[2] + v[3];
  w[1] = (sum + 2) >> 2;
  for (s = 2; s < num - 2; s++) {
    sum += v[s + 2] - v[s - 2];
    w[s] = (sum + 2) >> 2;
  }
  w[s] = mul31(sum - v[s - 2], 715827882);
  w[s + 1] = v[s];

  *top = 0;
  for (s = 0; s < num && b->limit[s] < e->n; s++) {
    const int end = b->limit[s + 1] < e->n ? b->limit[s + 1] : e->n;
    const int32_t g = -(w[s] < -2560 ? -2560 : w[s] > 1024 ? 1024 : w[s]);
    const float gain = g >= 0 ? (float)lv5e_pow2[g >> 4] * 0.0000009536743f : (float)lv5e_pow2[(2575 + g) >> 4] * 0.0000000009313226f;
    const uint32_t largest = lv5e_gain(x + b->limit[s], end - b->limit[s], (int32_t)(gain * 67108864.0f));
    if (largest > *top) *top = largest;
  }
  return first;
}

/* ------------------------------------------------ quantizer step ------------------------------------------------ */

enum { LEVELS = 512, LEVEL_LINEAR = LEVELS - 8 };

static float power_of_2(float x) {                    /* 0 <= x <= 30 */
  const float z = x - (float)(int32_t)x;
  union { uint32_t u; float f; } v;
  v.u = (uint32_t)(8388608.0f * (x + 121.274055f + 27.728024f / (4.8425255f - z) - 1.4901291f * z));
  return v.f;
}
/* factor for step number i: finer and finer from 1 on */
static float level_factor(const lv5e_core_t *e, int32_t i) {
  if (i > e->level_start) {
    float x = (float)((i < LEVEL_LINEAR ? i : LEVEL_LINEAR) - e->level_start) * e->level_jump + (float)e->level_start;
    x += (float)((i > LEVEL_LINEAR ? i : LEVEL_LINEAR) - LEVEL_LINEAR);
    return 1.0f / power_of_2(x < 30.0f ? x : 30.0f);
  }
  return 1.0f / (float)(1 << i);
}

/* The values of one trial end at e->a[e->cutoff]. */
typedef struct {
  int32_t valid, coded;                               /* number of values; how many of them have a sign bit */
  int32_t start, slow, split;                         /* start of the predictor, its kind, last value before the split */
  int32_t plane, coder_bits;                          /* bits of the mantissa plane, estimated bits of the symbols */
} trial_t;

static float symbol_bits(uint32_t count, uint32_t inverse) {
  union { float f; uint32_t u; } v;
  v.f = (float)(count * inverse) * (1.0f / 65536.0f);
  return 126.942696f - (float)v.u * 1.1920929e-7f;
}
static int32_t stream_bits(uint32_t n0, uint32_t n1, uint32_t n2, uint32_t base) {
  const uint32_t b0 = base & 255, b1 = base >> 8 & 255, b2 = base >> 16, inverse = 0x10000u / (n0 + n1 + n2 + b0 + b1 + b2);
  float sum = (float)n0 * symbol_bits(n0 + b0, inverse);
  sum += (float)n1 * symbol_bits(n1 + b1, inverse);
  sum += (float)n2 * symbol_bits(n2 + b2, inverse);
  return (int32_t)sum;
}
enum { START_LOW = 54 | 12 << 8 | 1 << 16, START_HIGH = 90 | 16 << 8 | 1 << 16 };   /* frequencies at the start of the two streams */

/* Bits for the values. The split: the last coefficients (bands->tail) may use the short code for large values. It starts behind the first
 * quotient above 1 there, not counting the first of them. */
static int32_t estimate(const lv5e_core_t *e, trial_t *t) {
  const int n = t->valid, last = n > e->bands->tail ? n - e->bands->tail : 0;
  const int32_t *const q = e->a + e->cutoff - n;
  lv5e_run_t s;
  uint32_t low1, low2, high0, high1, high2;
  int i;
  t->start = 0;
  if (n == 0) {                                       /* drop_values() found no other way */
    t->slow = 1;
    t->split = t->plane = t->coder_bits = 0;
    return t->coded;
  }
  if (e->start_bits) {
    t->start = lv5e_width((uint32_t)q[0]) << 7;
    if (t->start > 15 << 7) t->start = 15 << 7;
  }
  t->slow = e->bytes < 200 ? lv5e_choose_predictor(q, n, t->start) : 1;
  memset(&s, 0, sizeof(s));
  s.p = t->start + 64;
  s.slow = t->slow;
  t->split = n;
  lv5e_count_run(q, last, &s, lv5e_symbols[0]);
  for (i = last; i < n; i++) {
    const uint32_t twos = s.sum0 >> 10 & 1023;
    lv5e_count_run(q + i, 1, &s, lv5e_symbols[0]);
    if ((s.sum0 >> 10 & 1023) != twos) {
      t->split = i;
      if (i > last) {
        s.behind = 1;
        lv5e_count_run(q + i + 1, n - 1 - i, &s, lv5e_symbols[1]);
        break;
      }
    }
  }
  if (n <= e->bands->tail && t->split == n) t->split = 0;
  if (t->split <= last) s.sum1 += (uint32_t)(n - 1 - t->split);   /* behind the split, but at most 1: just the end marks */
  low1 = s.sum0 & 1023; low2 = s.sum0 >> 10 & 1023;
  high0 = s.sum1 & 0xffff; high1 = s.sum1 >> 16; high2 = (s.sum0 >> 20) + s.twos;
  t->coder_bits = (int32_t)((uint32_t)e->estimate_scale *
      (uint32_t)(stream_bits((uint32_t)n - low1 - low2, low1, low2, START_LOW) + stream_bits(high0, high1, high2, START_HIGH))) >> 16;
  t->plane = s.plane;
  return t->plane + t->coded + t->coder_bits;
}

static int32_t try_level(lv5e_core_t *e, int32_t level, trial_t *t) {
  const float factor = level_factor(e, level);
  const uint32_t factor30 = (uint32_t)(int32_t)(factor * 1073741824.0f);
  int32_t first = 0;
  t->coded = lv5e_quantize(e->b, e->a, e->cutoff, factor30 >> 30 ? 0xffffffffu : factor30 << 2, (uint32_t)(int64_t)(1.0f / factor));
  while (first < e->cutoff && e->a[first] == 0) first++;
  t->valid = first == e->cutoff ? 0 : e->cutoff - (first & ~1);
  if (t->valid < 4) t->valid = 4;
  return estimate(e, t);
}

/* Secant search from the step of the last frame; the bit stream depends on every trial. */
static void search_level(lv5e_core_t *e, int c, int32_t lowest, trial_t *t) {
  float slope = e->level_step[c];
  int32_t too_fine = -1, coarse = LEVELS - 1, level = e->level[c], last_level, bits = 0;
  /* too_fine: highest step number known to need too many bits; coarse: lowest one known to leave bits unused */
  if (level < lowest) level = lowest;
  last_level = level;
  for (;;) {
    const int32_t last_bits = bits;
    bits = try_level(e, level, t);
    if (bits > e->target) {
      too_fine = level;
      if (too_fine == coarse - 1) {
        level = coarse;
        try_level(e, level, t);
        break;
      }
    } else {
      if (bits >= e->target_low || level <= lowest) break;
      coarse = level;
      if (level > e->level_start + 1) {
        if (coarse == too_fine + 1) break;
      } else {
        level--;
        continue;
      }
    }
    if (level != last_level) {
      const int32_t db = last_bits - bits, dl = level - last_level;
      const float keep = slope * 0.8f, now = dl > 0 ? (float)(db / dl) * 0.2f : (float)(-db / -dl) * 0.2f;
      slope = now + keep;
    }
    last_level = level;
    {
      const float step = (float)(bits - e->target) / slope;
      /* a step outside the range of an integer counts as negative, as the conversion of the reference does on its usual platforms */
      level += step > -65536.0f && step < 65536.0f ? (int32_t)step : step >= 65536.0f && step < 2147483648.0f ? 65536 : -65536;
    }
    if (level == last_level) level += bits < e->target ? -1 : 1;
    if (level <= e->level_start) level = e->level_start + 1;
    if (level > coarse) level = coarse - 1;
    else if (level <= too_fine) level = too_fine + 1;
  }
  e->level[c] = level;
  e->level_step[c] = slope;
}

/* ------------------------------------------------ bit stream ------------------------------------------------ */

static void store(lv5e_writer_t *w, int bytes) {
  uint8_t *out = (uint8_t *)w->out;
  for (; bytes > 0; bytes--, w->bits <<= 8) *out++ = (uint8_t)(w->bits >> 24);
}
static void put(lv5e_writer_t *w, uint32_t v, int n) {/* 1 <= n <= 32, v < 2^n */
  const int over = w->n + n - 32;
  if (over < 0) {
    w->bits |= v << -over;
    w->n += n;
  } else {
    w->bits |= v >> over;
    store(w, 4);
    w->out++;
    w->bits = over ? v << (32 - over) : 0;
    w->n = over;
  }
}

/* The symbols on their way to the range coder: the last ones stay in front of the new ones for the model. */
enum { CHUNK = 128 };
typedef struct {
  lv5e_fac_t coder;
  const uint8_t *end;
  uint8_t s[LV5E_WINDOW_MAX + CHUNK + 64];
} stream_t;
static int code_chunk(stream_t *s, int n, int window) {
  if (s->end - s->coder.out < n) return -1;
  lv5e_fac_run(&s->coder, s->s + LV5E_WINDOW_MAX, n, window);
  memmove(s->s, s->s + n, LV5E_WINDOW_MAX);
  return 0;
}

/* Range-coded part: low symbols of all values, then the high ones. Returns the number of bytes in e->fac, or -1. */
static int code_symbols(lv5e_core_t *e, const trial_t *t) {
  const int32_t *const q = e->a + e->cutoff - t->valid;
  const int n = t->valid, before = t->split < n ? t->split + 1 : n;         /* number of values up to the split */
  stream_t s;
  lv5e_run_t run;
  uint32_t add;
  int i, k, part;
  s.coder.low = 0;
  s.coder.range = 0xffffffffu;
  s.coder.out = e->fac;
  s.end = e->fac + LV5E_FAC_BYTES;

  lv5e_fac_model(&s.coder, START_LOW);
  memset(s.s, 3, LV5E_WINDOW_MAX);
  run.p = t->start + 64;
  run.slow = t->slow;
  for (i = 0; i < n; i += k) {
    run.behind = i >= before;
    k = (run.behind ? n : before) - i;
    if (k > CHUNK) k = CHUNK;
    lv5e_low_symbols(q + i, e->r + i, s.s + LV5E_WINDOW_MAX, k, &run);
    if (code_chunk(&s, k, e->bands->window[0]) != 0) return -1;
  }
  lv5e_fac_model(&s.coder, START_HIGH);
  memset(s.s, 3, LV5E_WINDOW_MAX);
  k = 0;
  for (part = 0; part < 2; part++) {
    lv5e_values_t v = {q + (part ? before : 0), e->r + (part ? before : 0), part ? n - before : before};
    while (v.n) {
      k = (int)(lv5e_high_symbols(&v, s.s + LV5E_WINDOW_MAX + k, s.s + LV5E_WINDOW_MAX + CHUNK, part) - s.s) - LV5E_WINDOW_MAX;
      if (k >= CHUNK) {
        if (code_chunk(&s, k, e->bands->window[1]) != 0) return -1;
        k = 0;
      }
    }
  }
  if (code_chunk(&s, k, e->bands->window[1]) != 0) return -1;

  /* enough bytes to tell the last symbol */
  add = s.coder.range <= 0x2000000u ? 0x800000u : 0x1000000u;
  s.coder.low += add;
  if (s.coder.low < add) {
    uint8_t *b = s.coder.out;
    while (++*--b == 0) { }
  }
  *s.coder.out++ = (uint8_t)(s.coder.low >> 24);
  if (add == 0x800000u) *s.coder.out++ = (uint8_t)(s.coder.low >> 16);
  return (int)(s.coder.out - e->fac);
}

/* Writes one channel. *fac_bits: bits of the range-coded part. Returns 0, or -1 when the values need more bits than there are. */
static int write_slice(lv5e_core_t *e, int c, int first_step, const uint8_t *down, const trial_t *t, int32_t *fac_bits) {
  const int32_t *const q = e->a + e->cutoff - t->valid;
  const int n = t->valid, coder_bytes = code_symbols(e, t);
  lv5e_writer_t w = {e->slice[c], 0, 0};
  int32_t used = t->plane + t->coded, i;
  uint32_t factor30;

  put(&w, (uint32_t)e->level[c], 10);
  put(&w, (uint32_t)(first_step - FIRST_STEP), 4);
  for (i = 0; i < e->bands->num - 1; i++) put(&w, down[i], 1);
  put(&w, (uint32_t)((n >> 1) - 1) & ((1u << e->length_bits) - 1), e->length_bits);
  put(&w, (uint32_t)t->slow, 1);
  if (e->start_bits) put(&w, n ? e->r[0] : 0, e->start_bits);
  if (coder_bytes < 0 || e->head_bits + 8 * coder_bytes + used > 32 * (LV5E_SLICE_WORDS - 2)) return -1;
  for (i = 0; i + 4 <= coder_bytes; i += 4) put(&w, (uint32_t)e->fac[i] << 24 | (uint32_t)e->fac[i + 1] << 16 | (uint32_t)e->fac[i + 2] << 8 | e->fac[i + 3], 32);
  for (; i < coder_bytes; i++) put(&w, e->fac[i], 8);
  *fac_bits = 8 * coder_bytes;
  lv5e_put_values(&w, q, e->r, e->b + n - 1, n);
  if (used < 24) {
    if (24 - used) put(&w, 0, 24 - used);
    used = 24;
  }
  used += *fac_bits;
  if (used > e->target) return -1;

  /* room for one more bit of precision, from the lowest frequency on: was the value rounded up? */
  factor30 = (uint32_t)(int32_t)(level_factor(e, e->level[c]) * 1073741824.0f);
  for (i = n - 1; i >= 0 && used < e->target; i--) {
    if (q[i]) {
      const int32_t x = e->b[n - 1 - i];
      put(&w, (uint32_t)(q[i] - (int32_t)(((int64_t)(x < 0 ? -(int64_t)x : x) * factor30) >> 30)) & 1, 1);
      used++;
    }
  }
  used += e->head_bits;
  for (; used + 8 < 8 * e->bytes; used += 8) put(&w, 0, 8);
  if (w.n & 7) put(&w, 0, 8);
  store(&w, (w.n + 7) >> 3);
  return 0;
}

/* Gives up the highest values until the estimated excess is gone. */
static void drop_values(lv5e_core_t *e, trial_t *t, int32_t fac_bits) {
  const int32_t *q = e->a + e->cutoff - t->valid;
  const uint8_t *r = e->r;
  int32_t excess = fac_bits - t->coder_bits, credit = 0;
  do {
    const int coded = (q[0] != 0) + (q[1] != 0);
    credit += coded == 2 ? 40 : coded ? 24 : 8;
    t->coded -= coded;
    excess -= coded + r[0] + r[1];
    t->valid -= 2;
    q += 2;
    r += 2;
  } while (excess > credit >> 4 && t->valid > 0);
  estimate(e, t);
}

/* The first 8 bytes of a slice are masked and permuted, in one of two orders. */
static void scramble(uint8_t *b) {
  static const uint8_t mask[8] = {0xff, 0xe7, 0x7a, 0xb3, 0xda, 0xe5, 0xcd, 0x73}, order[2][8] = {{4, 0, 1, 5, 7, 3, 2, 6}, {6, 3, 7, 0, 2, 1, 4, 5}};
  const uint8_t *const from = order[b[8] & 1];
  uint8_t x[8];
  int i;
  for (i = 0; i < 8; i++) x[i] = b[i] ^ mask[i];
  for (i = 0; i < 8; i++) b[i] = x[from[i]];
}

void lv5e_core_encode(lv5e_core_t *e, const uint8_t *pcm, uint8_t *out) {
  const int n = e->n, step = e->bits == 24 ? 6 : 4;
  int c, i;
  *out++ = (uint8_t)e->bytes;
  *out++ = (uint8_t)(e->bytes >> 8 | LHDC_VERSION_1 << 2);
  for (c = 0; c < 2; c++) {
    const uint8_t *p = pcm + c * step / 2;
    uint8_t down[LV5E_BANDS];
    int32_t fac_bits = 0;
    uint32_t top;
    trial_t t;
    int first_step;
    if (step == 6)
      for (i = 0; i < n; i++, p += 6) e->a[i] = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 1;
    else
      for (i = 0; i < n; i++, p += 4) e->a[i] = (int32_t)((uint32_t)p[0] << 16 | (uint32_t)p[1] << 24) >> 1;
    lv5e_transform(&e->tables, n, e->bits, e->a, e->past[c], e->b);
    first_step = shape(e, e->b, down, &top);
    /* 24 bits: the first quantizer step is only there for magnitudes that do not need it to stay in range */
    search_level(e, c, e->bits == 24 && (float)top > 1073741824.0f, &t);
    while (write_slice(e, c, first_step, down, &t, &fac_bits) != 0) drop_values(e, &t, fac_bits);
    scramble((uint8_t *)e->slice[c]);
    memcpy(out, e->slice[c], (size_t)e->bytes);
    out += e->bytes;
  }
}

/* ------------------------------------------------ setup ------------------------------------------------ */

int lv5e_core_frame_bytes(const lv5e_core_t *e) { return 2 + 2 * e->bytes; }

static float level_range(int bits, int rate, int bytes) {
  float top, low;
  if (bits == 24) {
    top = rate <= 48000 ? 26.2f : 25.7f;
    low = rate <= 48000 ? 16.4f : rate == 96000 ? 20.75f : 24.42f;
  } else {
    if (rate > 48000) return 30.0f;
    top = rate == 48000 ? 26.18f : 26.15f;
    low = rate == 48000 ? 16.32f : 16.42f;
  }
  {
    const float slope = (top - low) / 575.0f, drop = slope * (float)(bytes - 50);
    return top - drop;
  }
}

static int set_bytes(lv5e_core_t *e, int bytes) {
  static const struct { int16_t bytes, cutoff; } limit[18] = {{25, 60}, {30, 60}, {34, 60}, {36, 70}, {38, 80}, {40, 200}, {42, 200}, {44, 200},
      {46, 240}, {48, 240}, {50, 240}, {60, 240}, {70, 240}, {80, 300}, {90, 420}, {100, 420}, {110, 480}, {500, 960}};
  float range;
  int i = 0, c;
  if (bytes < 15 || bytes > 2000) return -1;
  while (i < 17 && bytes > limit[i].bytes) i++;
  e->cutoff = limit[i].cutoff < e->n ? limit[i].cutoff : e->n;
  range = level_range(e->bits, e->rate, bytes);
  e->level_start = (int32_t)(range / (e->bits == 24 ? 4.0f : 2.5f));
  e->level_jump = (range - (float)e->level_start) / (float)(LEVEL_LINEAR - e->level_start - 1);
  e->bands = bytes >= 75 ? &lv5e_bands_480 : bytes >= 60 ? &lv5e_bands_481 : &lv5e_bands_482;
#if LV5E_RATE_MAX >= 96000
  if (e->rate == 96000) e->bands = &lv5e_bands_960;
#endif
#if LV5E_RATE_MAX >= 192000
  if (e->rate == 192000) e->bands = &lv5e_bands_1920;
#endif
  e->start_bits = bytes < 160 ? 0 : 4;
  for (c = 0; c < 2; c++) {
    e->level[c] *= e->bytes / bytes;
    if (e->level[c] >= LEVELS) e->level[c] = LEVELS - 1;
  }
  e->bytes = bytes;
  e->head_bits = 1 + 1 + 9 + 4 + e->length_bits + e->bands->num - 1 + e->start_bits;
  e->target = 8 * bytes - e->head_bits;
  e->target_low = e->target * 90 / 100;
  if (e->target - e->target_low < 24) e->target_low = e->target - 24;
  if (e->bits == 16) e->estimate_scale = bytes <= 125 ? 69468 - ((69468 - 65864) * (bytes - 50) + 32) / (125 - 50) : 66192;
  else e->estimate_scale = bytes <= 120 ? 68812 - ((68812 - 65536) * (bytes - 50) + 35) / (120 - 50) : 65536;
  return 0;
}

static int slice_bytes(uint32_t rate, uint32_t bitrate) { return (int)(rate == 44100 ? bitrate * 50 / 147000 : bitrate / 3200); }

int lv5e_core_init(lv5e_core_t *e, uint32_t rate, uint32_t bits, uint32_t bitrate) {
  if (bitrate > 1000000 || rate > LV5E_RATE_MAX) return -1;
  e->rate = (int32_t)rate;
  e->bits = (int32_t)bits;
  e->n = rate == 44100 ? 240 : (int32_t)rate / 200;
  e->length_bits = lv5e_width((uint32_t)e->n) - 1;
  if (set_bytes(e, slice_bytes(rate, bitrate)) != 0) return -1;
  e->level_step[0] = e->level_step[1] = 17.0f;
  lv5e_transform_init(&e->tables, e->n, e->bits);
  return 0;
}

int lv5e_core_set_bitrate(lv5e_core_t *e, uint32_t bitrate) { return bitrate > 1000000 ? -1 : set_bytes(e, slice_bytes((uint32_t)e->rate, bitrate)); }
