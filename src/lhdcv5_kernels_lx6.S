/* LHDC V5 encoder: inner loops for the Xtensa LX6 (ESP32). Same results as the portable versions in lhdcv5_kernels.c.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * LX6 timing used here: one instruction per cycle; a load is usable 3 cycles later, a product 2; a taken branch costs 3 to 4 cycles.
 * Everything runs from flash through the instruction cache. */
#if defined(__XTENSA__)
    .text

/* out:lo = a b - c d (64 bits) */
.macro  MULSUB out, lo, a, b, c, d, t
    mulsh   \out, \a, \b
    mulsh   \t, \c, \d
    mull    \lo, \a, \b
    sub     \out, \out, \t
    mull    \t, \c, \d
    bgeu    \lo, \t, .Lms\@
    addi    \out, \out, -1
.Lms\@:
    sub     \lo, \lo, \t
.endm
/* out:lo = a b + c d */
.macro  MULADD out, lo, a, b, c, d, t
    mulsh   \out, \a, \b
    mulsh   \t, \c, \d
    mull    \lo, \a, \b
    add     \out, \out, \t
    mull    \t, \c, \d
    add     \lo, \lo, \t
    bgeu    \lo, \t, .Lma\@
    addi    \out, \out, 1
.Lma\@:
.endm
/* (rr, ri) = (x at p + off, halved sh times) turned by the angle at w + woff; the shift amount is 30 */
.macro  TURN rr, ri, p, off, w, woff, sh, xr, xi, c, s, lo, t
    l32i    \xr, \p, \off
    l32i    \xi, \p, \off + 4
    l32i    \c, \w, \woff
    srai    \xr, \xr, \sh
    l32i    \s, \w, \woff + 4
    srai    \xi, \xi, \sh
    MULSUB  \rr, \lo, \xr, \c, \xi, \s, \t
    src     \rr, \rr, \lo
    addi    \rr, \rr, 1
    MULADD  \ri, \lo, \xr, \s, \xi, \c, \t
    src     \ri, \ri, \lo
    srai    \rr, \rr, 1
    addi    \ri, \ri, 1
    srai    \ri, \ri, 1
.endm

/* void lv5e_fold(const int32_t *in, int32_t *past, const int32_t *window, int n, int32_t *out) */
    .align  4
    .global lv5e_fold
    .type   lv5e_fold, @function
lv5e_fold:
    entry   a1, 48
    s32i    a0, a1, 0
    s32i    a3, a1, 4
    s32i    a6, a1, 8
    movi    a7, 5
    quou    a7, a5, a7              /* half = n / 5 */
    s32i    a7, a1, 12
    addx2   a8, a7, a7              /* 2 flat = 3 half */
    addx4   a9, a8, a2              /* last = in + 2 flat */
    addx4   a10, a7, a6             /* out + half */
    s32i    a9, a1, 16
    srli    a8, a8, 1
    mov     a11, a9
    loop    a8, .Lfold_flat         /* out[half + i] = -last[-1 - i] */
    l32i    a12, a11, -4
    l32i    a13, a11, -8
    addi    a11, a11, -8
    neg     a12, a12
    neg     a13, a13
    s32i    a12, a10, 0
    s32i    a13, a10, 4
    addi    a10, a10, 8
.Lfold_flat:
    ssai    31
    addx4   a2, a7, a9              /* last + half: up */
    addi    a9, a2, -4              /* down */
    addx4   a5, a7, a4              /* window + half: up */
    addi    a8, a5, -4              /* down */
    loop    a7, .Lfold_new          /* out[i] = -(last[half - 1 - i] w[half + i] + last[half + i] w[half - 1 - i]) >> 31 */
    l32i    a10, a9, 0
    l32i    a11, a2, 0
    l32i    a12, a5, 0
    neg     a10, a10
    l32i    a13, a8, 0
    neg     a11, a11
    addi    a9, a9, -4
    addi    a2, a2, 4
    addi    a5, a5, 4
    addi    a8, a8, -4
    MULADD  a14, a15, a10, a12, a11, a13, a0
    src     a14, a14, a15
    s32i    a14, a6, 0
    addi    a6, a6, 4
.Lfold_new:
    l32i    a6, a1, 8
    slli    a9, a7, 4
    add     a6, a6, a9              /* out + 4 half */
    addx8   a9, a7, a3
    addi    a9, a9, -4              /* past + 2 half - 1 */
    addx8   a8, a7, a4
    addi    a8, a8, -4              /* window + 2 half - 1 */
    loop    a7, .Lfold_old          /* (past[i] w[i] - past[2 half - 1 - i] w[2 half - 1 - i]) >> 31 */
    l32i    a10, a3, 0
    l32i    a12, a4, 0
    l32i    a11, a9, 0
    l32i    a13, a8, 0
    addi    a3, a3, 4
    addi    a4, a4, 4
    addi    a9, a9, -4
    addi    a8, a8, -4
    MULSUB  a14, a15, a10, a12, a11, a13, a0
    src     a14, a14, a15
    s32i    a14, a6, 0
    addi    a6, a6, 4
.Lfold_old:
    l32i    a3, a1, 4
    l32i    a9, a1, 16
    loop    a7, .Lfold_keep
    l32i    a10, a9, 0
    l32i    a11, a9, 4
    addi    a9, a9, 8
    s32i    a10, a3, 0
    s32i    a11, a3, 4
    addi    a3, a3, 8
.Lfold_keep:
    l32i    a0, a1, 0
    retw
    .size   lv5e_fold, . - lv5e_fold

/* void lv5e_turn_in(const int32_t *x, const int32_t *pre, const uint8_t *order, int groups, int32_t *y) */
    .align  4
    .literal_position
    .global lv5e_turn_in
    .type   lv5e_turn_in, @function
lv5e_turn_in:
    entry   a1, 96
    s32i    a0, a1, 0
    slli    a7, a5, 3               /* step of the inputs: 2 groups words */
    s32i    a5, a1, 4               /* groups left */
    s32i    a2, a1, 8
    s32i    a4, a1, 12
    s32i    a7, a1, 16
    slli    a8, a7, 2
    add     a8, a8, a7
    addi    a8, a8, -4
    add     a8, a8, a2
    s32i    a8, a1, 20              /* the last input */
    movi    a5, 1717986916          /* 4 / 5 */
.Lin_group:
    l32i    a4, a1, 12
    l32i    a2, a1, 8
    l8ui    a8, a4, 0
    addi    a4, a4, 1
    s32i    a4, a1, 12
    l32i    a4, a1, 20
    slli    a8, a8, 3
    add     a2, a2, a8              /* x + 2 order: up */
    sub     a4, a4, a8              /* last - 2 order: down */
    movi    a8, 5
    ssai    31
    loop    a8, .Lin_turned
    l32i    a8, a2, 0
    l32i    a9, a4, 0
    l32i    a10, a3, 0
    l32i    a11, a3, 4
    add     a2, a2, a7
    sub     a4, a4, a7
    addi    a3, a3, 8
    MULSUB  a12, a14, a8, a10, a9, a11, a15
    src     a12, a12, a14
    MULADD  a13, a14, a9, a10, a8, a11, a15
    src     a13, a13, a14
    mulsh   a12, a12, a5            /* (v / 5 + 1/2) */
    mulsh   a13, a13, a5
    addi    a12, a12, 1
    addi    a13, a13, 1
    srai    a12, a12, 1
    srai    a13, a13, 1
    s32i    a12, a6, 0
    s32i    a13, a6, 4
    addi    a6, a6, 8
.Lin_turned:

/* The five values: p = a1 + a4, u = a1 - a4, q = a2 + a3, v = a2 - a3. A rounded product with a cosine or sine f is ((4 f v) / 2^32 + 1) / 2:
 * the high half of a product with the fraction of 4 f, plus the integer part of 4 f times v. */
    addi    a6, a6, -40
    l32i    a8, a6, 8               /* a1 */
    l32i    a9, a6, 12
    l32i    a10, a6, 32             /* a4 */
    l32i    a11, a6, 36
    l32i    a12, a6, 16             /* a2 */
    l32i    a13, a6, 20
    l32i    a14, a6, 24             /* a3 */
    l32i    a15, a6, 28
    add     a0, a8, a10             /* p */
    sub     a8, a8, a10             /* u */
    add     a10, a9, a11
    sub     a9, a9, a11
    add     a11, a12, a14           /* q */
    sub     a12, a12, a14           /* v */
    add     a14, a13, a15
    sub     a13, a13, a15
    s32i    a8, a1, 24              /* ur */
    s32i    a9, a1, 28              /* ui */
    s32i    a12, a1, 32             /* vr */
    s32i    a13, a1, 36             /* vi */
    movi    a15, 1640531528         /* 4 cos 144 = -2 - 1 + this, 4 cos 72 = 1 - this (in 2^-32) */
    neg     a4, a15
/* real: a0 = p, a11 = q; imaginary: a10 = p, a14 = q */
.macro  WAVE p, q, at               /* a0 + p + q; w1 = a0 + p cos 72 + q cos 144; w2 = a0 + p cos 144 + q cos 72 */
    mulsh   a8, \p, a4
    mulsh   a9, \q, a15
    mulsh   a12, \p, a15
    mulsh   a13, \q, a4
    add     a8, a8, \p
    sub     a9, a9, \q
    sub     a12, a12, \p
    add     a13, a13, \q
    sub     a9, a9, \q
    sub     a12, a12, \p
    addi    a8, a8, 1
    addi    a13, a13, 1
    addi    a9, a9, 1
    addi    a12, a12, 1
    srai    a8, a8, 1
    srai    a9, a9, 1
    srai    a12, a12, 1
    srai    a13, a13, 1
    add     a8, a8, a9
    l32i    a9, a6, \at
    add     a12, a12, a13
    add     \p, \p, \q
    add     a8, a8, a9
    add     a12, a12, a9
    add     \p, \p, a9
    s32i    a8, a1, 40 + \at
    s32i    a12, a1, 48 + \at
    s32i    \p, a6, \at
.endm
    WAVE    a0, a11, 0
    WAVE    a10, a14, 4
    movi    a15, 420421328          /* 2 - 4 sin 72 */
    movi    a4, -754069572          /* 1 - 4 sin 144, below 0 */
    l32i    a0, a1, 24              /* ur */
    l32i    a10, a1, 28             /* ui */
    l32i    a11, a1, 32             /* vr */
    l32i    a14, a1, 36             /* vi */
.macro  SINES u, v                  /* a8 = -(u sin 72), a9 = -(v sin 144), a12 = -(u sin 144), a13 = -(v sin 72) */
    mulsh   a8, \u, a15
    mulsh   a9, \v, a4
    mulsh   a12, \u, a4
    mulsh   a13, \v, a15
    sub     a8, a8, \u
    sub     a9, a9, \v
    sub     a12, a12, \u
    sub     a13, a13, \v
    sub     a8, a8, \u
    sub     a13, a13, \v
    addi    a8, a8, 1
    addi    a9, a9, 1
    addi    a12, a12, 1
    addi    a13, a13, 1
    srai    a8, a8, 1
    srai    a9, a9, 1
    srai    a12, a12, 1
    srai    a13, a13, 1
.endm
    SINES   a10, a14                /* zr1 = a8 + a9, zr2 = a13 - a12 */
    add     a8, a8, a9
    sub     a9, a13, a12
    l32i    a10, a1, 40             /* w1r */
    l32i    a12, a1, 48             /* w2r */
    sub     a13, a10, a8
    add     a10, a10, a8
    add     a14, a12, a9
    sub     a12, a12, a9
    s32i    a13, a6, 8
    s32i    a10, a6, 32
    s32i    a14, a6, 16
    s32i    a12, a6, 24
    SINES   a0, a11                 /* zi1 = -(a8 + a9), zi2 = a12 - a13 */
    add     a8, a8, a9
    sub     a9, a12, a13
    l32i    a10, a1, 44             /* w1i */
    l32i    a12, a1, 52             /* w2i */
    add     a13, a10, a8
    sub     a10, a10, a8
    add     a14, a12, a9
    sub     a12, a12, a9
    s32i    a13, a6, 12
    s32i    a10, a6, 36
    s32i    a14, a6, 20
    s32i    a12, a6, 28
    addi    a6, a6, 40
    l32i    a8, a1, 4
    addi    a8, a8, -1
    s32i    a8, a1, 4
    beqz    a8, .Lin_end
    j       .Lin_group
.Lin_end:
    l32i    a0, a1, 0
    retw
    .size   lv5e_turn_in, . - lv5e_turn_in

/* void lv5e_step3(int32_t *y, const int32_t *twiddle, int groups) */
    .align  4
    .literal_position
    .global lv5e_step3
    .type   lv5e_step3, @function
lv5e_step3:
    entry   a1, 48
    s32i    a0, a1, 0
    s32i    a4, a1, 4
    ssai    30
    movi    a0, -1431655768         /* 4/3 - 1 */
    movi    a15, 1150833020         /* 2 - 4 sin 60 */
.L3_group:
    movi    a4, 5
    loop    a4, .L3_end
    l32i    a5, a2, 40              /* b / 3 */
    l32i    a6, a2, 44
    mulsh   a7, a5, a0
    mulsh   a8, a6, a0
    l32i    a9, a2, 80              /* c / 3 */
    l32i    a10, a2, 84
    add     a5, a5, a7
    add     a6, a6, a8
    mulsh   a7, a9, a0
    mulsh   a8, a10, a0
    addi    a5, a5, 1
    addi    a6, a6, 1
    add     a9, a9, a7
    add     a10, a10, a8
    srai    a5, a5, 1
    srai    a6, a6, 1
    addi    a9, a9, 1
    addi    a10, a10, 1
    srai    a9, a9, 1
    srai    a10, a10, 1
    l32i    a7, a3, 0
    l32i    a8, a3, 4
    MULSUB  a11, a13, a5, a7, a6, a8, a14
    src     a11, a11, a13
    MULADD  a12, a13, a5, a8, a6, a7, a14
    src     a12, a12, a13
    l32i    a7, a3, 8
    l32i    a8, a3, 12
    addi    a11, a11, 1
    addi    a12, a12, 1
    srai    a11, a11, 1             /* b */
    srai    a12, a12, 1
    MULSUB  a5, a13, a9, a7, a10, a8, a14
    src     a5, a5, a13
    MULADD  a6, a13, a9, a8, a10, a7, a14
    src     a6, a6, a13
    addi    a5, a5, 1
    addi    a6, a6, 1
    srai    a5, a5, 1               /* c */
    srai    a6, a6, 1
    add     a7, a11, a5             /* p */
    sub     a11, a11, a5
    add     a8, a12, a6
    sub     a12, a12, a6
    l32i    a5, a2, 0
    l32i    a6, a2, 4
    mulsh   a9, a11, a15
    mulsh   a10, a12, a15
    mulsh   a13, a5, a0
    mulsh   a14, a6, a0
    sub     a9, a9, a11
    sub     a10, a10, a12
    sub     a9, a9, a11
    sub     a10, a10, a12
    add     a5, a5, a13
    add     a6, a6, a14
    addi    a9, a9, 1
    addi    a10, a10, 1
    addi    a5, a5, 1
    addi    a6, a6, 1
    srai    a9, a9, 1               /* d */
    srai    a10, a10, 1
    srai    a5, a5, 1               /* a / 3 */
    srai    a6, a6, 1
    add     a11, a5, a7
    add     a12, a6, a8
    srai    a7, a7, 1
    srai    a8, a8, 1
    s32i    a11, a2, 0
    s32i    a12, a2, 4
    sub     a5, a5, a7              /* w */
    sub     a6, a6, a8
    add     a11, a5, a10
    sub     a12, a6, a9
    sub     a5, a5, a10
    add     a6, a6, a9
    s32i    a11, a2, 80
    s32i    a12, a2, 84
    s32i    a5, a2, 40
    s32i    a6, a2, 44
    addi    a3, a3, 16
    addi    a2, a2, 8
.L3_end:
    l32i    a4, a1, 4
    addi    a3, a3, -80
    addi    a2, a2, 80
    addi    a4, a4, -1
    s32i    a4, a1, 4
    beqz    a4, .L3_done
    j       .L3_group
.L3_done:
    l32i    a0, a1, 0
    retw
    .size   lv5e_step3, . - lv5e_step3

/* void lv5e_step2(int32_t *y, const int32_t *twiddle, int groups) */
    .align  4
    .global lv5e_step2
    .type   lv5e_step2, @function
lv5e_step2:
    entry   a1, 32
    ssai    30
.L2_group:
    movi    a5, 15
    loop    a5, .L2_end
    TURN    a13, a14, a2, 120, a3, 0, 1, a5, a6, a7, a8, a9, a10
    l32i    a11, a2, 0
    l32i    a12, a2, 4
    addi    a3, a3, 8
    srai    a11, a11, 1
    srai    a12, a12, 1
    sub     a5, a11, a13
    sub     a6, a12, a14
    add     a11, a11, a13
    add     a12, a12, a14
    s32i    a5, a2, 120
    s32i    a6, a2, 124
    s32i    a11, a2, 0
    s32i    a12, a2, 4
    addi    a2, a2, 8
.L2_end:
    addi    a3, a3, -120
    addi    a2, a2, 120
    addi    a4, a4, -1
    bnez    a4, .L2_group
    retw
    .size   lv5e_step2, . - lv5e_step2

/* void lv5e_step4(int32_t *y, const int32_t *twiddle, int groups, int m) */
.macro  STEP4 m
.L4_\m:                              /* a2: angles, a3: y + 2 m, a4: y */
    movi    a13, \m
    loop    a13, .L4_end\m
    TURN    a5, a6, a3, 0, a2, 8, 2, a7, a8, a9, a10, a11, a12      /* c */
    l32i    a13, a4, 0
    l32i    a14, a4, 4
    srai    a13, a13, 2
    srai    a14, a14, 2
    add     a7, a13, a5             /* f = a + c */
    add     a8, a14, a6
    sub     a13, a13, a5            /* e = a - c */
    sub     a14, a14, a6
    s32i    a7, a4, 0
    s32i    a8, a4, 4
    TURN    a5, a6, a4, 8 * \m, a2, 0, 2, a7, a8, a9, a10, a11, a12     /* b */
    TURN    a0, a4, a3, 8 * \m, a2, 16, 2, a7, a8, a9, a10, a11, a12    /* d */
    add     a7, a5, a0              /* p = b + d */
    sub     a5, a5, a0              /* q = b - d */
    add     a8, a6, a4
    sub     a6, a6, a4
    l32i    a4, a1, 8
    l32i    a9, a4, 0
    l32i    a10, a4, 4
    addi    a2, a2, 24
    add     a11, a9, a7
    add     a12, a10, a8
    sub     a9, a9, a7
    sub     a10, a10, a8
    s32i    a11, a4, 0
    s32i    a12, a4, 4
    s32i    a9, a3, 0
    s32i    a10, a3, 4
    add     a11, a13, a6
    sub     a12, a14, a5
    sub     a13, a13, a6
    add     a14, a14, a5
    s32i    a11, a4, 8 * \m
    s32i    a12, a4, 8 * \m + 4
    s32i    a13, a3, 8 * \m
    s32i    a14, a3, 8 * \m + 4
    addi    a4, a4, 8
    addi    a3, a3, 8
    s32i    a4, a1, 8
.L4_end\m:
    l32i    a5, a1, 4
    movi    a6, 24 * \m
    addi    a5, a5, -1
    s32i    a5, a1, 4
    beqz    a5, .L4_done\m
    sub     a2, a2, a6
    add     a4, a4, a6
    add     a3, a3, a6
    s32i    a4, a1, 8
    j       .L4_\m
.L4_done\m:
    l32i    a0, a1, 0
    retw
.endm
    .align  4
    .global lv5e_step4
    .type   lv5e_step4, @function
lv5e_step4:
    entry   a1, 48
    s32i    a0, a1, 0
    s32i    a4, a1, 4
    s32i    a2, a1, 8
    slli    a6, a5, 4
    mov     a4, a2
    mov     a2, a3
    add     a3, a4, a6
    ssai    30
    movi    a6, 30
    beq     a5, a6, .L4_30
    movi    a6, 60
    beq     a5, a6, .L4_60j
    bgeu    a5, a6, .L4_120j
    j       .L4_15
.L4_60j:
    j       .L4_60
.L4_120j:
    j       .L4_120
    STEP4   30
    STEP4   120
    STEP4   60
    STEP4   15
    .size   lv5e_step4, . - lv5e_step4

/* void lv5e_turn_out(const int32_t *y, const int32_t *post, int n, int shift, int32_t *out)
 * out = floor(floor(x / 2^shift) 15 / 2^19) of the turned values: with x / 2^shift = 2^19 q + r this is 15 q + floor(15 r / 2^19). */
.macro  SCALE_7 hi, lo
    src     \hi, \hi, \lo           /* the shift amount is 26 */
    slli    \lo, \lo, 6
    srli    \lo, \lo, 13
.endm
.macro  SCALE_15 hi, lo
    src     \lo, \hi, \lo           /* the shift amount is 15 */
    srai    \hi, \hi, 2
    slli    \lo, \lo, 13
    srli    \lo, \lo, 13
.endm
.macro  TURN_OUT shift
    loop    a4, .Lout_\shift
    l32i    a7, a2, 0
    l32i    a8, a2, 4
    l32i    a9, a3, 0
    l32i    a10, a3, 4
    neg     a8, a8
    addi    a2, a2, 8
    addi    a3, a3, 8
    MULADD  a11, a12, a7, a9, a8, a10, a15
    SCALE_\shift a11, a12
    MULSUB  a13, a14, a8, a9, a7, a10, a15
    SCALE_\shift a13, a14
    mull    a11, a11, a0
    mull    a12, a12, a0
    mull    a13, a13, a0
    mull    a14, a14, a0
    srli    a12, a12, 19
    add     a11, a11, a12
    srli    a14, a14, 19
    add     a13, a13, a14
    s32i    a11, a6, 0
    s32i    a13, a5, 0
    addi    a6, a6, 8
    addi    a5, a5, -8
.Lout_\shift:
    l32i    a0, a1, 0
    retw
.endm
    .align  4
    .global lv5e_turn_out
    .type   lv5e_turn_out, @function
lv5e_turn_out:
    entry   a1, 32
    s32i    a0, a1, 0
    mov     a7, a5
    addx4   a5, a4, a6
    addi    a5, a5, -4              /* out + n - 1 */
    srli    a4, a4, 1
    movi    a0, 15
    bnei    a7, 7, .Lout_16bit
    ssai    26
    TURN_OUT 7
.Lout_16bit:
    ssai    15
    TURN_OUT 15
    .size   lv5e_turn_out, . - lv5e_turn_out

/* uint32_t lv5e_energy(const int32_t *x, int n) */
    .align  4
    .global lv5e_energy
    .type   lv5e_energy, @function
lv5e_energy:
    entry   a1, 32
    movi    a4, 0
    ssai    31
    bbci    a3, 0, .Len_even
    l32i    a5, a2, 0
    addi    a2, a2, 4
    mull    a6, a5, a5
    mulsh   a7, a5, a5
    src     a4, a7, a6
.Len_even:
    srai    a3, a3, 1
    loopgtz a3, .Len_end
    l32i    a5, a2, 0
    l32i    a8, a2, 4
    addi    a2, a2, 8
    mull    a6, a5, a5
    mulsh   a7, a5, a5
    mull    a9, a8, a8
    mulsh   a10, a8, a8
    src     a6, a7, a6
    add     a4, a4, a6
    src     a9, a10, a9
    add     a4, a4, a9
.Len_end:
    mov     a2, a4
    retw
    .size   lv5e_energy, . - lv5e_energy

/* uint32_t lv5e_gain(int32_t *x, int n, int32_t k) */
    .align  4
    .global lv5e_gain
    .type   lv5e_gain, @function
lv5e_gain:
    entry   a1, 32
    movi    a5, 0
    ssai    26
    bbci    a3, 0, .Lga_even
    l32i    a6, a2, 0
    mull    a7, a6, a4
    mulsh   a8, a6, a4
    src     a6, a8, a7
    s32i    a6, a2, 0
    addi    a2, a2, 4
    abs     a5, a6
.Lga_even:
    srai    a3, a3, 1
    loopgtz a3, .Lga_end
    l32i    a6, a2, 0
    l32i    a9, a2, 4
    mull    a7, a6, a4
    mulsh   a8, a6, a4
    mull    a10, a9, a4
    mulsh   a11, a9, a4
    src     a6, a8, a7
    src     a9, a11, a10
    s32i    a6, a2, 0
    s32i    a9, a2, 4
    abs     a6, a6
    abs     a9, a9
    maxu    a5, a5, a6
    addi    a2, a2, 8
    maxu    a5, a5, a9
.Lga_end:
    mov     a2, a5
    retw
    .size   lv5e_gain, . - lv5e_gain

/* int32_t lv5e_quantize(const int32_t *x, int32_t *q, int n, uint32_t level4, uint32_t threshold) */
    .align  4
    .global lv5e_quantize
    .type   lv5e_quantize, @function
lv5e_quantize:
    entry   a1, 32
    addx4   a2, a4, a2
    addi    a2, a2, -4
    movi    a7, 0                   /* number of values with a sign */
    movi    a10, 0
    loopgtz a4, .Lqu_end
    l32i    a8, a2, 0
    addi    a2, a2, -4
    s32i    a10, a3, 0
    abs     a8, a8
    add     a8, a8, a8
    bltu    a8, a6, .Lqu_next
    muluh   a9, a8, a5
    addi    a7, a7, 1
    addi    a9, a9, 1
    srli    a9, a9, 1
    s32i    a9, a3, 0
.Lqu_next:
    addi    a3, a3, 4
.Lqu_end:
    mov     a2, a7
    retw
    .size   lv5e_quantize, . - lv5e_quantize

/* int lv5e_choose_predictor(const int32_t *q, int n, int32_t start)
 * a5 slow, a4 fast (both + 64), a7 and a6 their errors, a9 width of the value before, + 64 */
    .align  4
    .global lv5e_choose_predictor
    .type   lv5e_choose_predictor, @function
lv5e_choose_predictor:
    entry   a1, 32
    addi    a4, a4, 64
    mov     a5, a4
    movi    a6, 0
    movi    a7, 0
    movi    a8, 4160
    l32i    a9, a2, 0
    addi    a2, a2, 4
    addi    a3, a3, -1
    nsau    a9, a9
    slli    a9, a9, 7
    sub     a9, a8, a9
    loopgtz a3, .Lch_end
    l32i    a10, a2, 0
    sub     a11, a9, a4
    sub     a12, a9, a5
    addx4   a11, a11, a11
    srai    a12, a12, 3
    srai    a11, a11, 3
    nsau    a10, a10
    add     a5, a5, a12
    add     a4, a4, a11
    slli    a10, a10, 7
    addi    a2, a2, 4
    sub     a9, a8, a10
    sub     a11, a4, a9
    sub     a12, a5, a9
    srai    a13, a11, 31
    srai    a14, a12, 31
    xor     a11, a11, a13
    xor     a12, a12, a14
    add     a6, a6, a11
    add     a7, a7, a12
.Lch_end:
    movi    a2, 1
    movi    a3, 0
    sub     a6, a6, a7
    movltz  a2, a3, a6
    retw
    .size   lv5e_choose_predictor, . - lv5e_choose_predictor

/* a6 = predictor + 64 after a value with a11 leading zeros; a10 = 4160 */
.macro  PREDICT fast
    slli    a11, a11, 7
    sub     a11, a10, a11
    sub     a11, a11, a6
.if \fast
    addx4   a11, a11, a11
.endif
    srai    a11, a11, 3
    add     a6, a6, a11
.endm

/* void lv5e_count_run(const int32_t *q, int n, lv5e_run_t *s, const uint32_t (*symbols)[2]) */
.macro  COUNT_RUN fast
    loopgtz a3, .Lco_end\fast
    l32i    a11, a2, 0
    extui   a12, a6, 7, 5           /* r */
    addi    a2, a2, 4
    ssr     a12
    srl     a13, a11                /* quotient */
    add     a7, a7, a12
    nsau    a11, a11
    bgeui   a13, 32, .Lco_big\fast
    addx8   a13, a13, a5
    l32i    a14, a13, 0
    l32i    a15, a13, 4
.Lco_join\fast:
    PREDICT \fast
    add     a8, a8, a14
    add     a9, a9, a15
.Lco_end\fast:
    s32i    a6, a4, 0
    s32i    a7, a4, 12
    l32i    a0, a1, 0
    s32i    a8, a4, 16
    s32i    a9, a4, 20
    retw
.Lco_big\fast:                      /* count two bits at a time */
    l32i    a12, a4, 8
    movi    a14, 1024
    movi    a15, 0
    beqz    a12, 1f
    extui   a14, a13, 0, 1
    srli    a13, a13, 1
    j       2f
1:  addi    a13, a13, -2
2:  l32i    a0, a4, 24
    s32i    a7, a1, 4
3:  extui   a12, a13, 0, 2
    addi    a0, a0, 1
    srli    a7, a12, 1
    srli    a13, a13, 2
    sub     a12, a12, a7            /* number of ones */
    addi    a15, a15, 2
    slli    a7, a12, 16
    sub     a15, a15, a12
    add     a15, a15, a7
    bgeui   a13, 4, 3b
    l32i    a7, a1, 4
    s32i    a0, a4, 24
    addi    a13, a13, -1
    slli    a13, a13, 16
    add     a15, a15, a13
    addi    a15, a15, 1
    j       .Lco_join\fast
.endm
    .align  4
    .global lv5e_count_run
    .type   lv5e_count_run, @function
lv5e_count_run:
    entry   a1, 32
    s32i    a0, a1, 0
    l32i    a11, a4, 4
    l32i    a6, a4, 0
    l32i    a7, a4, 12
    l32i    a8, a4, 16
    l32i    a9, a4, 20
    movi    a10, 4160
    beqz    a11, .Lco_fast
    COUNT_RUN 0
.Lco_fast:
    COUNT_RUN 1
    .size   lv5e_count_run, . - lv5e_count_run

/* void lv5e_low_symbols(const int32_t *q, uint8_t *r, uint8_t *symbols, int n, lv5e_run_t *s) */
.macro  LOW_SYMBOLS fast, behind
    loopgtz a5, .Llo_end\fast\behind
    l32i    a11, a2, 0
    extui   a12, a6, 7, 5
    addi    a2, a2, 4
    ssr     a12
    s8i     a12, a3, 0
    srl     a13, a11
    nsau    a11, a11
    addi    a3, a3, 1
.if \behind
    extui   a13, a13, 0, 1
.else
    minu    a13, a13, a8
.endif
    PREDICT \fast
    s8i     a13, a4, 0
    addi    a4, a4, 1
.Llo_end\fast\behind:
    s32i    a6, a7, 0
    retw
.endm
    .align  4
    .global lv5e_low_symbols
    .type   lv5e_low_symbols, @function
lv5e_low_symbols:
    entry   a1, 32
    mov     a7, a6
    l32i    a11, a7, 4
    l32i    a12, a7, 8
    l32i    a6, a7, 0
    movi    a10, 4160
    movi    a8, 2
    beqz    a11, .Llo_fast
    bnez    a12, .Llo_slow_behind
    LOW_SYMBOLS 0, 0
.Llo_slow_behind:
    LOW_SYMBOLS 0, 1
.Llo_fast:
    bnez    a12, .Llo_fast_behind
    LOW_SYMBOLS 1, 0
.Llo_fast_behind:
    LOW_SYMBOLS 1, 1
    .size   lv5e_low_symbols, . - lv5e_low_symbols

/* uint8_t *lv5e_high_symbols(lv5e_values_t *v, uint8_t *symbols, const uint8_t *limit, int behind) */
    .align  4
    .literal_position
    .global lv5e_high_symbols
    .type   lv5e_high_symbols, @function
lv5e_high_symbols:
    entry   a1, 32
    l32i    a6, a2, 0               /* q */
    l32i    a7, a2, 4               /* r */
    l32i    a8, a2, 8               /* n */
    movi    a12, 0x01010101
    movi    a13, 2
.Lhi_next:
    beqz    a8, .Lhi_end
    bgeu    a3, a4, .Lhi_end
.Lhi_value:
    l32i    a9, a6, 0
    l8ui    a10, a7, 0
    addi    a6, a6, 4
    addi    a7, a7, 1
    ssr     a10
    addi    a8, a8, -1
    srl     a9, a9
    bnez    a5, .Lhi_behind
    bgeui   a9, 2, .Lhi_more
    bnez    a8, .Lhi_value          /* 0 or 1: nothing to add */
    j       .Lhi_end
.Lhi_behind:
    srli    a9, a9, 1
    j       .Lhi_code
.Lhi_more:
    addi    a9, a9, -2
.Lhi_code:
    bgeui   a9, 4, .Lhi_big
.Lhi_rest:                          /* a9 ones, a zero when there are less than three */
    slli    a10, a9, 3
    ssl     a10
    srl     a11, a12
    s32i    a11, a3, 0
    addi    a9, a9, 1
    movi    a10, 3
    minu    a9, a9, a10
    add     a3, a3, a9
    j       .Lhi_next
.Lhi_big:
    extui   a10, a9, 1, 1
    extui   a11, a9, 0, 1
    srli    a9, a9, 2
    s8i     a13, a3, 0
    s8i     a10, a3, 1
    s8i     a11, a3, 2
    addi    a3, a3, 3
    bgeui   a9, 4, .Lhi_big
    addi    a9, a9, -1
    j       .Lhi_rest
.Lhi_end:
    s32i    a6, a2, 0
    s32i    a7, a2, 4
    s32i    a8, a2, 8
    mov     a2, a3
    retw
    .size   lv5e_high_symbols, . - lv5e_high_symbols

/* void lv5e_fac_run(lv5e_fac_t *f, const uint8_t *s, int n, int window)
 * a2 range  a5 low  a6 c1  a7 c2  a8 freq  a9 room  a3 symbols  a10 oldest symbol  a13 out  a12 1  a4 a11 a14 a15 scratch */
    .align  4
    .literal_position
    .global lv5e_fac_run
    .type   lv5e_fac_run, @function
lv5e_fac_run:
    entry   a1, 48
    s32i    a0, a1, 0
    s32i    a2, a1, 4
    l32i    a6, a2, 28              /* c3 */
    l32i    a7, a2, 32              /* total */
    l32i    a8, a2, 36              /* scale */
    l32i    a13, a2, 8              /* out */
    s32i    a7, a1, 12
    s32i    a8, a1, 16
    mov     a0, a6                  /* c3 */
    sub     a10, a3, a5
    l32i    a5, a2, 0
    l32i    a6, a2, 20
    l32i    a7, a2, 24
    l32i    a8, a2, 12
    l32i    a9, a2, 16
    l32i    a2, a2, 4
    movi    a12, 1
    loopgtz a4, .Lfa_end
    l8ui    a15, a10, 0             /* the symbol that leaves the window */
    l8ui    a14, a3, 0
    srli    a4, a2, 15              /* part = range >> 15 */
    ssa8b   a15
    sll     a15, a12                /* 1 << 8 old */
    sub     a8, a8, a15
    add     a9, a9, a15
    bnez    a14, .Lfa_not0
    mull    a2, a4, a6              /* 0: range = part c1 */
    addi    a8, a8, 1
    addi    a9, a9, -1
    addi    a3, a3, 1
    bbci    a9, 7, .Lfa_model
.Lfa_byte:
    extui   a4, a2, 24, 8
    addi    a10, a10, 1
    bnez    a4, .Lfa_next
    srli    a4, a5, 24
    slli    a5, a5, 8
    s8i     a4, a13, 0
    slli    a2, a2, 8
    addi    a13, a13, 1
.Lfa_next:
    nop
.Lfa_end:
    l32i    a4, a1, 4
    l32i    a10, a1, 12
    l32i    a11, a1, 16
    s32i    a5, a4, 0
    s32i    a2, a4, 4
    s32i    a13, a4, 8
    s32i    a8, a4, 12
    s32i    a9, a4, 16
    s32i    a6, a4, 20
    s32i    a7, a4, 24
    s32i    a0, a4, 28
    s32i    a10, a4, 32
    s32i    a11, a4, 36
    l32i    a0, a1, 0
    retw

.Lfa_not0:
    mull    a2, a4, a7              /* part c2 */
    addi    a3, a3, 1
    bnei    a14, 1, .Lfa_2
    mull    a14, a4, a6             /* 1: from part c1 to part c2 */
    addmi   a8, a8, 256
    add     a5, a5, a14
    sub     a2, a2, a14
    addmi   a9, a9, -256
    bltu    a5, a14, .Lfa_carry1
.Lfa_carried1:
    bbci    a9, 15, .Lfa_model
    j       .Lfa_byte
.Lfa_2:
    add     a5, a5, a2              /* 2: from part c2 to part c3 */
    mull    a14, a4, a0
    slli    a4, a12, 16
    add     a8, a8, a4
    sub     a9, a9, a4
    bltu    a5, a2, .Lfa_carry2
.Lfa_carried2:
    sub     a2, a14, a2
    bbci    a9, 23, .Lfa_model
    j       .Lfa_byte
.macro  CARRY
    addi    a11, a13, -1
9:  l8ui    a15, a11, 0
    addi    a15, a15, 1
    s8i     a15, a11, 0
    addi    a11, a11, -1
    bbsi    a15, 8, 9b
.endm
.Lfa_carry1:
    CARRY
    j       .Lfa_carried1
.Lfa_carry2:
    CARRY
    j       .Lfa_carried2

.Lfa_model:                         /* new limits f + (f >> 5) and cumulative table */
    extui   a4, a8, 0, 8
    extui   a14, a8, 8, 8
    extui   a15, a8, 16, 8
    l32i    a6, a1, 12
    l32i    a7, a1, 16
    add     a14, a14, a4
    add     a15, a15, a14
    beq     a6, a15, .Lfa_table
    slli    a6, a12, 31             /* the total only changes while the window fills up */
    quou    a7, a6, a15
    s32i    a15, a1, 12
    s32i    a7, a1, 16
    mull    a0, a15, a7
    extui   a0, a0, 16, 16
.Lfa_table:
    mull    a6, a4, a7
    mull    a7, a14, a7
    srli    a4, a8, 5
    movi    a14, 0x00070707
    movi    a15, 0x007F7F7F
    extui   a6, a6, 16, 16
    extui   a7, a7, 16, 16
    and     a4, a4, a14
    add     a9, a4, a15
    j       .Lfa_byte
    .size   lv5e_fac_run, . - lv5e_fac_run

/* void lv5e_put_values(lv5e_writer_t *w, const int32_t *q, const uint8_t *r, const int32_t *x, int n) */
    .align  4
    .global lv5e_put_values
    .type   lv5e_put_values, @function
lv5e_put_values:
    entry   a1, 32
    l32i    a7, a2, 4               /* bits */
    l32i    a8, a2, 8               /* number of them */
    l32i    a9, a2, 0               /* out */
    movi    a10, 1
    slli    a10, a10, 31
    loopgtz a6, .Lpu_end
    l32i    a11, a3, 0
    l8ui    a12, a4, 0
    l32i    a13, a5, 0
    addi    a3, a3, 4
    beqz    a11, .Lpu_zero
    ssr     a12
    sll     a14, a11                /* the lowest r bits at the top */
    and     a13, a13, a10
    srl     a13, a13                /* the sign behind them */
    addi    a12, a12, 1
    or      a14, a14, a13
    ssr     a8
    srl     a13, a14
    add     a12, a12, a8
    or      a7, a7, a13
    bgeui   a12, 32, .Lpu_word
    mov     a8, a12
.Lpu_next:
    addi    a4, a4, 1
    addi    a5, a5, -4
.Lpu_end:
    s32i    a7, a2, 4
    s32i    a8, a2, 8
    s32i    a9, a2, 0
    retw
.Lpu_zero:                          /* r zeros */
    movi    a14, 0
    add     a12, a12, a8
    bgeui   a12, 32, .Lpu_word
    mov     a8, a12
    j       .Lpu_next
.Lpu_word:
    ssai    8                       /* store big-endian */
    srli    a13, a7, 16
    src     a13, a13, a7
    src     a13, a13, a13
    src     a13, a7, a13
    s32i    a13, a9, 0
    addi    a9, a9, 4
    movi    a7, 0
    ssr     a8
    sll     a13, a14                /* the rest: a14 << (32 - old number) */
    movnez  a7, a13, a8
    addi    a8, a12, -32
    j       .Lpu_next
    .size   lv5e_put_values, . - lv5e_put_values
#endif
