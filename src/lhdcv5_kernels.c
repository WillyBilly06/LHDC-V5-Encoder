/* LHDC V5 encoder: the inner loops, portable versions. On the ESP32 lhdcv5_kernels_lx6.S replaces most of them.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 * The FFT follows the steps and roundings of KISS FFT (BSD-3-Clause, Copyright (c) 2003-2010 Mark Borgerding). */
#include "lhdcv5_int.h"

#if !LV5E_LX6 || defined(LV5E_REF)

/* ------------------------------------------------ transform ------------------------------------------------ */

/* (a b - c d) >> 31, without and with rounding */
#define CROSS(a, b, c, d) ((int32_t)(((int64_t)(a) * (b) - (int64_t)(c) * (d)) >> 31))
#define CROSS_R(a, b, c, d) ((int32_t)(((int64_t)(a) * (b) - (int64_t)(c) * (d) + (1 << 30)) >> 31))
#define MUL_R(a, b) ((int32_t)(((int64_t)(a) * (b) + (1 << 30)) >> 31))
typedef struct { int32_t r, i; } cpx_t;

/* Window and fold n new and 2n/5 old samples into n values. */
void lv5e_fold(const int32_t *in, int32_t *past, const int32_t *window, int n, int32_t *out) {
  const int half = n / 5, overlap = 2 * half, flat = 3 * n / 10, mid = n / 2;
  const int32_t *const last = in + n - overlap;       /* the new overlap */
  int i;
  for (i = 0; i < flat; i++) {
    out[half + i] = -last[-1 - i];
    out[mid + i] = -in[flat - 1 - i];
  }
  for (i = 0; i < half; i++) {
    out[i] = (int32_t)((-(int64_t)last[half - 1 - i] * window[half + i] - (int64_t)last[half + i] * window[half - 1 - i]) >> 31);
    out[mid + flat + i] = CROSS(past[i], window[i], past[overlap - 1 - i], window[overlap - 1 - i]);
  }
  memcpy(past, last, (size_t)overlap * sizeof(int32_t));
}

/* Rotation, reordering and the first FFT step (radix 5, no twiddles). m groups. */
void lv5e_turn_in(const int32_t *x, const int32_t *pre, const uint8_t *order, int m, int32_t *out) {
  cpx_t *y = (cpx_t *)out;
  static const int32_t c1 = 663608942, s1 = -2042378316, c2 = -1737350766, s2 = -1262259217;
  const int last = 10 * m - 1;
  int g, j;
  for (g = 0; g < m; g++, y += 5) {
    cpx_t a[5], p, q, u, v, w, z;
    for (j = 0; j < 5; j++) {
      const int k = order[g] + j * m;
      const int32_t re = x[2 * k], im = x[last - 2 * k], c = *pre++, s = *pre++;
      a[j].r = MUL_R(CROSS(re, c, im, s), 2147483647 / 5);
      a[j].i = MUL_R((int32_t)(((int64_t)im * c + (int64_t)re * s) >> 31), 2147483647 / 5);
    }
    p.r = a[1].r + a[4].r; p.i = a[1].i + a[4].i; u.r = a[1].r - a[4].r; u.i = a[1].i - a[4].i;
    q.r = a[2].r + a[3].r; q.i = a[2].i + a[3].i; v.r = a[2].r - a[3].r; v.i = a[2].i - a[3].i;
    y[0].r = a[0].r + p.r + q.r; y[0].i = a[0].i + p.i + q.i;
    w.r = a[0].r + MUL_R(p.r, c1) + MUL_R(q.r, c2); w.i = a[0].i + MUL_R(p.i, c1) + MUL_R(q.i, c2);
    z.r = MUL_R(u.i, s1) + MUL_R(v.i, s2); z.i = -MUL_R(u.r, s1) - MUL_R(v.r, s2);
    y[1].r = w.r - z.r; y[1].i = w.i - z.i; y[4].r = w.r + z.r; y[4].i = w.i + z.i;
    w.r = a[0].r + MUL_R(p.r, c2) + MUL_R(q.r, c1); w.i = a[0].i + MUL_R(p.i, c2) + MUL_R(q.i, c1);
    z.r = -MUL_R(u.i, s2) + MUL_R(v.i, s1); z.i = MUL_R(u.r, s2) - MUL_R(v.r, s1);
    y[2].r = w.r + z.r; y[2].i = w.i + z.i; y[3].r = w.r - z.r; y[3].i = w.i - z.i;
  }
}

static inline cpx_t turn(const cpx_t *x, const int32_t *t) {
  cpx_t y;
  y.r = CROSS_R(x->r, t[0], x->i, t[1]);
  y.i = (int32_t)(((int64_t)x->r * t[1] + (int64_t)x->i * t[0] + (1 << 30)) >> 31);
  return y;
}
/* radix 3 on `groups` groups of 3 x 5 values */
void lv5e_step3(int32_t *x, const int32_t *twiddle, int groups) {
  cpx_t *y = (cpx_t *)x;
  static const int32_t s = -1859775393;               /* -sin(60 degrees) */
  int k;
  for (; groups; groups--, y += 10)
    for (k = 0; k < 5; k++, y++) {
      cpx_t a = {MUL_R(y[0].r, 2147483647 / 3), MUL_R(y[0].i, 2147483647 / 3)}, b = {MUL_R(y[5].r, 2147483647 / 3), MUL_R(y[5].i, 2147483647 / 3)},
            c = {MUL_R(y[10].r, 2147483647 / 3), MUL_R(y[10].i, 2147483647 / 3)}, p, d, w;
      b = turn(&b, twiddle + 4 * k); c = turn(&c, twiddle + 4 * k + 2);
      p.r = b.r + c.r; p.i = b.i + c.i;
      d.r = MUL_R(b.r - c.r, s); d.i = MUL_R(b.i - c.i, s);
      w.r = a.r - (p.r >> 1); w.i = a.i - (p.i >> 1);
      y[0].r = a.r + p.r; y[0].i = a.i + p.i;
      y[10].r = w.r + d.i; y[10].i = w.i - d.r;
      y[5].r = w.r - d.i; y[5].i = w.i + d.r;
    }
}
/* radix 2 on groups of 2 x 15 values */
void lv5e_step2(int32_t *x, const int32_t *twiddle, int groups) {
  cpx_t *y = (cpx_t *)x;
  int k;
  for (; groups; groups--, y += 15)
    for (k = 0; k < 15; k++, y++) {
      const cpx_t b = {y[15].r >> 1, y[15].i >> 1}, t = turn(&b, twiddle + 2 * k), a = {y[0].r >> 1, y[0].i >> 1};
      y[15].r = a.r - t.r; y[15].i = a.i - t.i;
      y[0].r = a.r + t.r; y[0].i = a.i + t.i;
    }
}
/* radix 4 on groups of 4 x m values */
void lv5e_step4(int32_t *x, const int32_t *twiddle, int groups, int m) {
  cpx_t *y = (cpx_t *)x;
  int k;
  for (; groups; groups--, y += 3 * m)
    for (k = 0; k < m; k++, y++) {
      const cpx_t a = {y[0].r >> 2, y[0].i >> 2}, b = {y[m].r >> 2, y[m].i >> 2}, c = {y[2 * m].r >> 2, y[2 * m].i >> 2}, d = {y[3 * m].r >> 2, y[3 * m].i >> 2};
      const cpx_t tb = turn(&b, twiddle + 6 * k), tc = turn(&c, twiddle + 6 * k + 2), td = turn(&d, twiddle + 6 * k + 4);
      const cpx_t e = {a.r - tc.r, a.i - tc.i}, f = {a.r + tc.r, a.i + tc.i}, p = {tb.r + td.r, tb.i + td.i}, q = {tb.r - td.r, tb.i - td.i};
      y[0].r = f.r + p.r; y[0].i = f.i + p.i;
      y[2 * m].r = f.r - p.r; y[2 * m].i = f.i - p.i;
      y[m].r = e.r + q.i; y[m].i = e.i - q.r;
      y[3 * m].r = e.r - q.i; y[3 * m].i = e.i + q.r;
    }
}

/* Last rotation. Together with the scale of the table this is floor(floor(x / 2^shift) 15 / 2^19). */
static inline int32_t scale(int64_t x, int shift) { return (int32_t)((x >> shift) * 15 >> 19); }
void lv5e_turn_out(const int32_t *x, const int32_t *post, int n, int shift, int32_t *out) {
  const cpx_t *y = (const cpx_t *)x;
  int i;
  for (i = 0; i < n / 2; i++, y++, post += 2) {
    out[2 * i] = scale((int64_t)y->r * post[0] - (int64_t)y->i * post[1], shift);
    out[n - 1 - 2 * i] = scale(-((int64_t)y->i * post[0] + (int64_t)y->r * post[1]), shift);
  }
}

/* ------------------------------------------------ quantization ------------------------------------------------ */

uint32_t lv5e_energy(const int32_t *x, int n) {
  uint32_t sum = 0;
  for (; n > 0; n--, x++) sum += (uint32_t)(((int64_t)*x * *x) >> 31);
  return sum;
}

uint32_t lv5e_gain(int32_t *x, int n, int32_t k) {
  uint32_t top = 0;
  for (; n > 0; n--, x++) {
    const int32_t v = (int32_t)(((int64_t)*x * k) >> 26);
    const uint32_t a = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    *x = v;
    if (a > top) top = a;
  }
  return top;
}

int32_t lv5e_quantize(const int32_t *x, int32_t *q, int n, uint32_t level4, uint32_t threshold) {
  int32_t coded = 0;
  while (n--) {
    const int32_t v = x[n];
    const uint32_t twice = 2 * (v < 0 ? 0u - (uint32_t)v : (uint32_t)v);
    if (twice >= threshold) {
      *q++ = (int32_t)(((uint32_t)(((uint64_t)twice * level4) >> 32) + 1) >> 1);
      coded++;
    } else {
      *q++ = 0;
    }
  }
  return coded;
}

static inline int32_t predict(int32_t p, uint32_t q, int slow) {
  const int32_t d = (lv5e_width(q) << 7) + 64 - p;
  return p + (slow ? d >> 3 : (5 * d) >> 3);
}

int lv5e_choose_predictor(const int32_t *q, int n, int32_t start) {
  int32_t slow = start + 64, fast = start + 64, slow_error = 0, fast_error = 0;
  for (; n > 1; n--, q++) {
    const int32_t now = (lv5e_width((uint32_t)q[1]) << 7) + 64;
    int32_t d;
    fast = predict(fast, (uint32_t)q[0], 0);
    slow = predict(slow, (uint32_t)q[0], 1);
    d = fast - now; fast_error += d ^ (d >> 31);
    d = slow - now; slow_error += d ^ (d >> 31);
  }
  return slow_error <= fast_error;
}

void lv5e_count_run(const int32_t *q, int n, lv5e_run_t *s, const uint32_t (*symbols)[2]) {
  for (; n > 0; n--, q++) {
    const int r = (int)(s->p >> 7);
    uint32_t v = (uint32_t)*q >> r;
    s->plane += r;
    s->p = predict(s->p, (uint32_t)*q, s->slow);
    if (v < 32) {
      s->sum0 += symbols[v][0];
      s->sum1 += symbols[v][1];
    } else {
      s->sum0 += s->behind ? v & 1 : 1 << 10;
      v = s->behind ? v >> 1 : v - 2;
      do {
        const uint32_t ones = (v >> 1 & 1) + (v & 1);
        s->twos++;
        s->sum1 += ones << 16 | (2 - ones);
        v >>= 2;
      } while (v >= 4);
      s->sum1 += (v - 1) << 16 | 1;
    }
  }
}

void lv5e_low_symbols(const int32_t *q, uint8_t *r, uint8_t *symbols, int n, lv5e_run_t *s) {
  for (; n > 0; n--, q++) {
    const int b = (int)(s->p >> 7);
    const uint32_t v = (uint32_t)*q >> b;
    *r++ = (uint8_t)b;
    *symbols++ = (uint8_t)(s->behind ? v & 1 : v < 2 ? v : 2);
    s->p = predict(s->p, (uint32_t)*q, s->slow);
  }
}

uint8_t *lv5e_high_symbols(lv5e_values_t *w, uint8_t *symbols, const uint8_t *limit, int behind) {
  while (w->n > 0 && symbols < limit) {
    uint32_t v = (uint32_t)*w->q++ >> *w->r++;
    w->n--;
    if (behind) v >>= 1;
    else if (v > 1) v -= 2;
    else continue;
    if (v >= 4) {
      do {
        *symbols++ = 2;
        *symbols++ = (uint8_t)(v >> 1 & 1);
        *symbols++ = (uint8_t)(v & 1);
        v >>= 2;
      } while (v >= 4);
      v--;
    }
    symbols[0] = v > 0;
    symbols[1] = v > 1;
    symbols[2] = v > 2;
    symbols += v < 3 ? v + 1 : 3;
  }
  return symbols;
}

#endif

/* ------------------------------------------------ range coder ------------------------------------------------ */

void lv5e_fac_model(lv5e_fac_t *f, uint32_t freq) {
  const uint32_t a = freq & 255, b = a + (freq >> 8 & 255), c = b + (freq >> 16 & 255);
  f->freq = freq;
  f->room = 0x7f7f7f + (freq >> 5 & 0x070707);
  f->total = c;
  f->scale = 0x80000000u / c;
  f->c1 = (a * f->scale) >> 16;
  f->c2 = (b * f->scale) >> 16;
  f->c3 = (c * f->scale) >> 16;
}

#if !LV5E_LX6 || defined(LV5E_REF)
void lv5e_fac_run(lv5e_fac_t *f, const uint8_t *s, int n, int window) {
  for (; n > 0; n--, s++) {
    const int c = 8 * *s, old = 8 * s[-window];
    const uint32_t part = f->range >> 15, from = c == 0 ? 0 : part * (c == 8 ? f->c1 : f->c2);
    f->low += from;
    if (f->low < from) {                              /* carry */
      uint8_t *p = f->out;
      while (++*--p == 0) { }
    }
    f->range = part * (c == 0 ? f->c1 : c == 8 ? f->c2 : f->c3) - from;
    if (f->range < 0x1000000u) {                      /* a symbol shrinks the range by less than 2^8 */
      *f->out++ = (uint8_t)(f->low >> 24);
      f->low <<= 8;
      f->range <<= 8;
    }
    f->freq += (1u << c) - (1u << old);
    f->room -= (1u << c) - (1u << old);
    if (!(f->room >> c & 128)) lv5e_fac_model(f, f->freq & 0xffffff);
  }
}

/* ------------------------------------------------ bit plane ------------------------------------------------ */

void lv5e_put_values(lv5e_writer_t *w, const int32_t *q, const uint8_t *r, const int32_t *x, int n) {
  for (; n > 0; n--, q++, r++, x--) {
    const int len = *r + (*q != 0);
    uint32_t v;
    if (!len) continue;
    v = *r ? (uint32_t)*q << (32 - *r) : 0;           /* at the top of the word */
    if (*q && *x < 0) v |= 0x80000000u >> *r;
    w->bits |= v >> w->n;
    if (w->n + len >= 32) {
      uint8_t *const out = (uint8_t *)w->out++;
      out[0] = (uint8_t)(w->bits >> 24); out[1] = (uint8_t)(w->bits >> 16); out[2] = (uint8_t)(w->bits >> 8); out[3] = (uint8_t)w->bits;
      w->bits = w->n ? v << (32 - w->n) : 0;
      w->n -= 32;
    }
    w->n += len;
  }
}
#endif
