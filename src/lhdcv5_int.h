/* LHDC V5 encoder: internal definitions.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef LHDCV5_INT_H
#define LHDCV5_INT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "lhdcv5_enc.h"

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "lhdcv5_enc requires a little-endian target"
#endif

/* The rate control uses single-precision arithmetic with one rounding per operation: a multiplication and an addition must not be merged
 * into one instruction, or the streams change. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

#ifndef LHDCV5_MAX_SAMPLE_RATE
#define LHDCV5_MAX_SAMPLE_RATE 192000
#endif
#if LHDCV5_MAX_SAMPLE_RATE == 44100 || LHDCV5_MAX_SAMPLE_RATE == 48000
#define LV5E_RATE_MAX 48000
#elif LHDCV5_MAX_SAMPLE_RATE == 96000
#define LV5E_RATE_MAX 96000
#elif LHDCV5_MAX_SAMPLE_RATE == 192000
#define LV5E_RATE_MAX 192000
#else
#error "LHDCV5_MAX_SAMPLE_RATE must be 44100, 48000, 96000 or 192000"
#endif

#define LV5E_N_MAX (LV5E_RATE_MAX / 200)              /* samples per channel in a frame of 5 ms */
#define LV5E_OVERLAP_MAX (LV5E_N_MAX * 2 / 5)
#define LV5E_BANDS 32
#define LV5E_SLICE_WORDS 171                          /* one channel of a frame */
#define LV5E_FAC_BYTES (LV5E_SLICE_WORDS * 4 + 16)
#define LV5E_QUEUE_BYTES 4096                         /* four frames of at most 1022 bytes */
#define LV5E_WINDOW_MAX 96                            /* symbols the adaptive model looks back */

#if defined(__XTENSA__)
#define LV5E_LX6 1
#else
#define LV5E_LX6 0
#endif

/* ------------------------------------------------ tables ------------------------------------------------ */

typedef struct {
  uint8_t num, energy_shift;
  uint16_t tail;                                      /* the last coefficients, whose large values may use the short code */
  uint8_t window[2];                                  /* model windows of the two symbol streams */
  int32_t inv_num, strength;
  uint16_t limit[LV5E_BANDS + 1];
  int32_t scale[LV5E_BANDS];
} lv5e_bands_t;
extern const lv5e_bands_t lv5e_bands_480, lv5e_bands_481, lv5e_bands_482, lv5e_bands_960, lv5e_bands_1920;
extern const int32_t lv5e_fft_twiddle[720], lv5e_pow2[161];
extern const uint16_t lv5e_log2[64];
extern const int32_t lv5e_pre_240[240], lv5e_post16_240[240], lv5e_post24_240[240], lv5e_window_240[96];
extern const int32_t lv5e_pre_480[480], lv5e_post16_480[480], lv5e_post24_480[480], lv5e_window_480[192];
extern const int32_t lv5e_pre_960[960], lv5e_post16_960[960], lv5e_post24_960[960], lv5e_window_960[384];

/* ------------------------------------------------ transform ------------------------------------------------ */

/* Tables for the current sample rate, in RAM and in the order in which the loops read them: they are read completely for every channel of
 * every frame. */
typedef struct {
  int32_t pre[LV5E_N_MAX], twiddle[LV5E_N_MAX], post[LV5E_N_MAX], window[LV5E_OVERLAP_MAX];
} lv5e_transform_t;
void lv5e_transform_init(lv5e_transform_t *t, int n, int bits);
/* in: n samples at 2^30 full scale (overwritten: work space); past: the last 2n/5 samples of the frame before, updated; out: n coefficients */
void lv5e_transform(const lv5e_transform_t *t, int n, int bits, int32_t *in, int32_t *past, int32_t *out);

/* ------------------------------------------------ kernels ------------------------------------------------ */

/* The steps of the transform; y holds n / 2 complex values. */
void lv5e_fold(const int32_t *in, int32_t *past, const int32_t *window, int n, int32_t *out);
void lv5e_turn_in(const int32_t *x, const int32_t *pre, const uint8_t *order, int groups, int32_t *y);
void lv5e_step3(int32_t *y, const int32_t *twiddle, int groups);
void lv5e_step2(int32_t *y, const int32_t *twiddle, int groups);
void lv5e_step4(int32_t *y, const int32_t *twiddle, int groups, int m);
void lv5e_turn_out(const int32_t *y, const int32_t *post, int n, int shift, int32_t *out);

/* returns the sum of x^2 / 2^31, every term rounded down */
uint32_t lv5e_energy(const int32_t *x, int n);
/* x = x k / 2^26, rounded down; returns the largest magnitude */
uint32_t lv5e_gain(int32_t *x, int n, int32_t k);

/* q[i] = |x[n - 1 - i]| * level, rounded, or 0 below the threshold; returns the number of values at or above it */
int32_t lv5e_quantize(const int32_t *x, int32_t *q, int n, uint32_t level4, uint32_t threshold);

/* Coding of the quantized values, highest frequency first. A predictor follows their bit widths: p += (width - p) / 8 (slow) or
 * (width - p) 5 / 8 (fast), with 7 fractional bits. The lowest r = round(p) bits go to the mantissa plane, the quotient v = q >> r becomes
 * symbols 0 .. 2 in two streams:
 *   low    v up to 1, or 2 for more                        behind the split: v & 1
 *   high   v - 2 when there is more                        behind the split: v >> 1
 * A number in the high stream is coded two bits at a time as 2, bit, bit; the rest (0 .. 3) as ones, ended by a zero when it is below 3. */
typedef struct {
  int32_t p;                                          /* predictor + 1/2 */
  int32_t slow, behind;                               /* kind of predictor; behind the split */
  int32_t plane;                                      /* sum of r */
  uint32_t sum0, sum1, twos;                          /* low 1 | low 2 << 10 | high 2 << 20; high 0 | high 1 << 16; more high 2 */
} lv5e_run_t;
/* counts the symbols of n values; symbols: lv5e_symbols[behind] */
void lv5e_count_run(const int32_t *q, int n, lv5e_run_t *s, const uint32_t (*symbols)[2]);
extern const uint32_t lv5e_symbols[2][32][2];
/* returns 1 when the slow predictor fits at least as well as the fast one */
int lv5e_choose_predictor(const int32_t *q, int n, int32_t start);
/* low symbols and r of n values */
void lv5e_low_symbols(const int32_t *q, uint8_t *r, uint8_t *symbols, int n, lv5e_run_t *s);
/* high symbols: takes values until they are used up or `limit` is reached (at most 63 symbols behind it); returns the end of the symbols */
typedef struct { const int32_t *q; const uint8_t *r; int32_t n; } lv5e_values_t;
uint8_t *lv5e_high_symbols(lv5e_values_t *v, uint8_t *symbols, const uint8_t *limit, int behind);

/* Range coder with an adaptive model that counts the symbols of a sliding window. The packed fields hold 8 bits per symbol; room is
 * 127 + (limit - frequency): its top bit clears when the frequency reaches the limit and the model must be scaled again. */
typedef struct {
  uint32_t low, range;
  uint8_t *out;
  uint32_t freq, room, c1, c2, c3, total, scale;
} lv5e_fac_t;
void lv5e_fac_model(lv5e_fac_t *f, uint32_t freq);
/* s: symbols; the `window` symbols before them must be in place (3 = none). Writes at most one byte per symbol. */
void lv5e_fac_run(lv5e_fac_t *f, const uint8_t *s, int n, int window);

/* Big-endian bits, stored a word at a time: when a slice is given up and written again, an unfinished word must leave no trace. */
typedef struct { uint32_t *out; uint32_t bits; int32_t n; } lv5e_writer_t; /* n < 32 waiting bits at the top of `bits` */
/* the r lowest bits of every value and, unless it is 0, the sign of its coefficient; x: coefficient of the first value, the others below it */
void lv5e_put_values(lv5e_writer_t *w, const int32_t *q, const uint8_t *r, const int32_t *x, int n);

/* ------------------------------------------------ encoder ------------------------------------------------ */

typedef struct {
  int32_t past[2][LV5E_OVERLAP_MAX];
  int32_t a[LV5E_N_MAX], b[LV5E_N_MAX];               /* a: samples, spectrum before the last rotation, quantized values; b: coefficients */
  lv5e_transform_t tables;
  uint32_t slice[2][LV5E_SLICE_WORDS];                /* a byte that a frame does not write keeps its old value: part of the stream */
  uint8_t fac[LV5E_FAC_BYTES], r[LV5E_N_MAX];         /* range coder output; mantissa bits per value */
  const lv5e_bands_t *bands;
  float level_step[2], level_jump;
  int32_t level[2], level_start;                      /* quantizer step of the last frame per channel */
  int32_t n, rate, bits, bytes, cutoff;               /* samples per channel, sample rate, bits per sample, bytes per channel, coefficients in use */
  int32_t length_bits, start_bits, head_bits, target, target_low, estimate_scale;
} lv5e_core_t;

int lv5e_core_init(lv5e_core_t *e, uint32_t rate, uint32_t bits, uint32_t bitrate);
int lv5e_core_set_bitrate(lv5e_core_t *e, uint32_t bitrate);
int lv5e_core_frame_bytes(const lv5e_core_t *e);
/* pcm: one frame, interleaved; out: lv5e_core_frame_bytes() bytes */
void lv5e_core_encode(lv5e_core_t *e, const uint8_t *pcm, uint8_t *out);

static inline int lv5e_width(uint32_t v) {            /* number of significant bits */
#if defined(__GNUC__)
  return v ? 32 - __builtin_clz(v) : 0;
#else
  int n = 0;
  while (v) { n++; v >>= 1; }
  return n;
#endif
}
#endif
