/* Internal-state tracing harness: prints per-frame hashes of the encoder's
 * working buffers, useful for pinpointing where two builds diverge.
 * usage: trace_encode_c <sample rate> <16|24> <bitrate in bit/s> <frames> */
#include <stdio.h>
#include <stdlib.h>

#include "lhdcv5_int.h"

static uint64_t fnv(const void *data, size_t len) {
  const uint8_t *p = (const uint8_t *)data;
  uint64_t h = 0xcbf29ce484222325ULL;
  while (len--) {
    h ^= *p++;
    h *= 0x100000001b3ULL;
  }
  return h;
}

static lv5e_core_t core;

int main(int argc, char **argv) {
  static uint8_t pcm[LV5E_N_MAX * 6], out[2 + 2 * LV5E_SLICE_WORDS * 4];
  uint32_t lcg = 0x12345678u;
  int bits, frames, f;
  if (argc < 5) {
    fprintf(stderr, "usage: %s <sample rate> <16|24> <bitrate in bit/s> <frames>\n", argv[0]);
    return 1;
  }
  bits = atoi(argv[2]);
  frames = atoi(argv[4]);
  if (lv5e_core_init(&core, (uint32_t)atoi(argv[1]), (uint32_t)bits, (uint32_t)atoi(argv[3])) != 0) {
    fprintf(stderr, "init failed\n");
    return 1;
  }
  for (f = 0; f < frames; f++) {
    const size_t bytes = (size_t)core.n * 2 * (size_t)bits / 8;
    size_t i;
    for (i = 0; i < bytes; i++) {
      lcg = lcg * 1664525u + 1013904223u;
      pcm[i] = (uint8_t)(lcg >> 24);
    }
    lv5e_core_encode(&core, pcm, out);
    /* a and b hold the quantized values and the coefficients of the second channel */
    printf("f=%d hash=%016llx coefficients=%016llx quantized=%016llx plane=%016llx level=%d %d slope=%.9g %.9g\n", f,
           (unsigned long long)fnv(out, (size_t)lv5e_core_frame_bytes(&core)),
           (unsigned long long)fnv(core.b, (size_t)core.n * 4), (unsigned long long)fnv(core.a, (size_t)core.cutoff * 4),
           (unsigned long long)fnv(core.r, (size_t)core.cutoff), (int)core.level[0], (int)core.level[1],
           (double)core.level_step[0], (double)core.level_step[1]);
  }
  return 0;
}
