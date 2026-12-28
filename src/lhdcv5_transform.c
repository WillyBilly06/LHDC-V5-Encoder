/* LHDC V5 encoder: low-overlap MDCT in 32-bit integers.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 * The loops are in lhdcv5_kernels.c. */
#include "lhdcv5_int.h"

/* order in which the groups of the first step take their inputs */
static const uint8_t order_120[24] = {0, 8, 16, 4, 12, 20, 1, 9, 17, 5, 13, 21, 2, 10, 18, 6, 14, 22, 3, 11, 19, 7, 15, 23};
#if LV5E_RATE_MAX >= 96000
static const uint8_t order_240[48] = {0, 16, 32, 4, 20, 36, 8, 24, 40, 12, 28, 44, 1, 17, 33, 5, 21, 37, 9, 25, 41, 13, 29, 45,
    2, 18, 34, 6, 22, 38, 10, 26, 42, 14, 30, 46, 3, 19, 35, 7, 23, 39, 11, 27, 43, 15, 31, 47};
#endif
#if LV5E_RATE_MAX >= 192000
static const uint8_t order_480[96] = {0, 32, 64, 16, 48, 80, 4, 36, 68, 20, 52, 84, 8, 40, 72, 24, 56, 88, 12, 44, 76, 28, 60, 92,
    1, 33, 65, 17, 49, 81, 5, 37, 69, 21, 53, 85, 9, 41, 73, 25, 57, 89, 13, 45, 77, 29, 61, 93,
    2, 34, 66, 18, 50, 82, 6, 38, 70, 22, 54, 86, 10, 42, 74, 26, 58, 90, 14, 46, 78, 30, 62, 94,
    3, 35, 67, 19, 51, 83, 7, 39, 71, 23, 55, 87, 11, 43, 75, 27, 59, 91, 15, 47, 79, 31, 63, 95};
#endif

static const uint8_t *order(int n) {
#if LV5E_RATE_MAX >= 96000
  if (n == 480) return order_240;
#endif
#if LV5E_RATE_MAX >= 192000
  if (n == 960) return order_480;
#endif
  (void)n;
  return order_120;
}

/* The rotations of a step of radix `radix` on groups of radix x m values. */
static int32_t *twiddles(int32_t *to, int radix, int m) {
  int k, j;
  for (k = 0; k < m; k++)
    for (j = 1; j < radix; j++) {
      *to++ = lv5e_fft_twiddle[2 * (j * k * (480 / (radix * m)))];
      *to++ = lv5e_fft_twiddle[2 * (j * k * (480 / (radix * m))) + 1];
    }
  return to;
}

void lv5e_transform_init(lv5e_transform_t *t, int n, int bits) {
  const int32_t *pre = lv5e_pre_240, *post = bits == 16 ? lv5e_post16_240 : lv5e_post24_240, *window = lv5e_window_240;
  const uint8_t *const from = order(n);
  int32_t *w = t->twiddle;
  int g, j;
#if LV5E_RATE_MAX >= 96000
  if (n == 480) { pre = lv5e_pre_480; post = bits == 16 ? lv5e_post16_480 : lv5e_post24_480; window = lv5e_window_480; }
#endif
#if LV5E_RATE_MAX >= 192000
  if (n == 960) { pre = lv5e_pre_960; post = bits == 16 ? lv5e_post16_960 : lv5e_post24_960; window = lv5e_window_960; }
#endif
  memcpy(t->post, post, (size_t)n * sizeof(int32_t));
  memcpy(t->window, window, (size_t)(n * 2 / 5) * sizeof(int32_t));
  for (g = 0; g < n / 10; g++)
    for (j = 0; j < 5; j++) memcpy(t->pre + 10 * g + 2 * j, pre + 2 * (from[g] + j * (n / 10)), 2 * sizeof(int32_t));
  w = twiddles(w, 3, 5);
  w = n == 480 ? twiddles(w, 4, 15) : twiddles(w, 2, 15);
  if (n == 960) w = twiddles(w, 4, 30);
  twiddles(w, 4, n / 8);
}

void lv5e_transform(const lv5e_transform_t *t, int n, int bits, int32_t *in, int32_t *past, int32_t *out) {
  const int32_t *w = t->twiddle;
  int32_t *const y = in;
  lv5e_fold(in, past, t->window, n, out);
  lv5e_turn_in(out, t->pre, order(n), n / 10, y);
  lv5e_step3(y, w, n / 30);
  w += 4 * 5;
  if (n == 480) {
    lv5e_step4(y, w, 4, 15);
    w += 6 * 15;
  } else {
    lv5e_step2(y, w, n / 60);
    w += 2 * 15;
  }
  if (n == 960) {
    lv5e_step4(y, w, 4, 30);
    w += 6 * 30;
  }
  lv5e_step4(y, w, 1, n / 8);
  lv5e_turn_out(y, t->post, n, 31 - bits, out);
}
