<div align="center">

# LHDC V5 Encoder

**The LHDC V5 encoder of Android in plain C: the same streams, byte for byte, and fast enough for 192 kHz / 24-bit / 1000 kbps on one core
of an ESP32.**

[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
![C99](https://img.shields.io/badge/C-C99-blue.svg)
![Platform](https://img.shields.io/badge/platform-ESP32%20%C2%B7%20ARM%20%C2%B7%20RISC--V%20%C2%B7%20PC-red.svg)
![LHDC V5](https://img.shields.io/badge/LHDC%20V5-up%20to%20192%20kHz%20%2F%2024--bit-8A2BE2.svg)
![RAM](https://img.shields.io/badge/RAM-12%20to%2030%20KB-2ea44f.svg)

[Performance](#performance) · [Quick start](#quick-start) · [API](#api) · [Bitrates](#bitrates) · [Building](#building) ·
[Tests](#tests)

</div>

---

## Highlights

| | |
|---|---|
| **Bit-exact** | identical output to the Rust encoder of Android, on the PC and on the ESP32 |
| **All of LHDC V5 (lossy)** | 44.1 / 48 / 96 / 192 kHz, 16 and 24-bit, 64 to 1000 kbps, bitrate changes while it runs |
| **3.4 times faster** | than the first version of this port, on the ESP32 at 192 kHz / 1000 kbps |
| **12 to 30 KB of RAM** | instead of 51 to 117 KB, and no `malloc` if you do not want it |
| **No dependencies** | C99 and nothing else; the ESP32 gets assembly loops with the same results |

A C port of the encoder in AOSP (`system/audio codecs`), as mirrored in
[liblhdc-collections](https://github.com/sprlightning/liblhdc-collections/tree/main/lhdcv5).

> LHDC is a codec of Savitech. This port is for interoperability, research and personal projects. Check the licensing and certification
> requirements before you ship a product that advertises LHDC.

## Performance

Original ESP32 at 240 MHz, one core, everything running from flash, 24-bit music-like signal. Share of one core, first version → now:

| Bitrate | 48 kHz | 96 kHz | 192 kHz |
|---|---|---|---|
| 400 kbps | 56 → **19 %** | 105 → **33 %** | 169 → **56 %** |
| 900 kbps | 62 → **20 %** | 120 → **36 %** | 204 → **61 %** |
| 1000 kbps | 60 → **19 %** | 117 → **34 %** | 225 → **66 %** |

The time per frame varies. The encoder searches for the size of the quantizer step, usually with one to three trials, and in rare cases, when
the signal changes suddenly, with several dozen. At 192 kHz a single frame then takes up to 6.8 ms instead of its 5 ms, so stay a packet
or two ahead.

## Quick start

```c
#include "lhdcv5_enc.h"

lhdcv5_enc_t *encoder = lhdcv5_enc_new(LHDC_VERSION_1);
lhdcv5_enc_init_encoder(encoder,
                        48000,                   /* 44100, 48000, 96000 or 192000 */
                        16,                      /* 16, or 24 = packed, 3 bytes per sample */
                        LHDC_QUALITY_LOW,        /* 400 kbps, see Bitrates */
                        LHDC_MTU_2MBPS,          /* largest packet */
                        LHDC_ENC_INTERVAL_20MS); /* audio per packet */

uint32_t samples;                                /* per channel and frame: 240, 480 or 960 */
lhdcv5_enc_get_block_size(encoder, &samples);

/* One frame of 5 ms per call, interleaved stereo. */
static uint8_t packet[LHDC_MTU_MAX];
uint32_t bytes = 0, frames = 0;
while (read_pcm(pcm, samples)) {
    lhdcv5_enc_encode(encoder, pcm, samples * 2 * 16 / 8, packet, sizeof(packet), &bytes, &frames);
    if (bytes) send_packet(packet, bytes, frames); /* every few calls a packet is complete */
}
lhdcv5_enc_free(encoder);
```

The packets are what goes into the media payload of A2DP. On a PC, the example program encodes a file:

```sh
ffmpeg -i song.flac -f s16le -ac 2 -ar 48000 - | encode_stdin 48000 16 5 > song.lhdc
```

## API

Everything is in [`include/lhdcv5_enc.h`](include/lhdcv5_enc.h).

| Function | What it does |
|---|---|
| `lhdcv5_enc_new`, `lhdcv5_enc_free` | encoder in allocated memory |
| `lhdcv5_enc_context_size`, `lhdcv5_enc_setup_mem` | encoder in memory of your own, aligned to 8 bytes |
| `lhdcv5_enc_init_encoder` | sets the format; can be called again for another one |
| `lhdcv5_enc_get_block_size` | samples per channel that every call takes |
| `lhdcv5_enc_encode` | takes one frame, gives a packet when one is complete |
| `lhdcv5_enc_set_bitrate_index` | changes the bitrate without a gap, once the current packet is out |
| `lhdcv5_enc_set_max_bitrate_index`, `lhdcv5_enc_set_min_bitrate_index` | limits for it |
| `lhdcv5_enc_get_bitrate_index`, `lhdcv5_enc_get_last_bitrate`, `lhdcv5_enc_get_quality_mode` | what is in use |

Compile with `-DLHDCV5_NO_MALLOC` to leave out the first two. The encoder needs about 1.6 KB of stack, and its memory depends on the
highest sample rate you allow at compile time:

| `LHDCV5_MAX_SAMPLE_RATE` | Memory | Sample rates |
|---|---|---|
| `192000` (default) | about 30 KB | all |
| `96000` | about 18 KB | up to 96 kHz |
| `48000` | about 12 KB | 44.1 and 48 kHz |

## Bitrates

| Index | Name | 44.1 kHz | 48 / 96 / 192 kHz |
|---|---|---|---|
| 0 | `LHDC_QUALITY_LOW0` | 64 kbps | 64 kbps |
| 1 | `LHDC_QUALITY_LOW1` | 160 | 160 |
| 2 | `LHDC_QUALITY_LOW2` | 192 | 192 |
| 3 | `LHDC_QUALITY_LOW3` | 240 | 256 |
| 4 | `LHDC_QUALITY_LOW4` | 320 | 320 |
| 5 | `LHDC_QUALITY_LOW` | 400 | 400 |
| 6 | `LHDC_QUALITY_MID` | 480 | 500 |
| 7 | `LHDC_QUALITY_HIGH` | 900 | 900 |
| 8 | `LHDC_QUALITY_HIGH1` | 1000 | 1000 |
| 13 | `LHDC_QUALITY_AUTO` | starts at 400 | starts at 400 |

Indexes 9 to 12 (1100 to 1400 kbps) exist in the interface, but the encoder refuses more than 1000 kbps, as the original does. With `AUTO`
you choose the bitrate yourself while it runs, for example from the length of the Bluetooth queue.

## Building

* **ESP-IDF:** put this folder into `components/lhdcv5_enc` and add `lhdcv5_enc` to the `PRIV_REQUIRES` of your component.
* **PlatformIO:** takes `library.json` as it is.
* **Arduino IDE:** copy `src/*` and `include/lhdcv5_enc.h` into the `src` folder of one library.
* **CMake:** `cmake -B build -DLHDCV5_BUILD_EXAMPLES=ON && cmake --build build`
* **Anything else:** compile the `.c` files in `src` (plus `lhdcv5_kernels_lx6.S` for an ESP32) with `include` in the include path. C99,
  little-endian.

**One thing matters for identical streams:** the compiler must not merge a multiplication and an addition into one instruction, because the
rate control decides with floats. The sources switch this off for GCC, Clang and MSVC. Other compilers may need an option like
`-ffp-contract=off`.

## Tests

| Compared | Result |
|---|---|
| with the Rust original: 12 formats of 500 frames, and 6 streams with bitrate changes | identical |
| with that verified first version: 1032 streams, all sample rates, formats and bitrates, packets of 300 to 8192 bytes, nine kinds of signal | identical |
| 576 long streams with bitrate changes | identical |
| on the ESP32: 260 streams against the PC, and 4812 tests of the assembly loops against the C loops | identical |

`test/ref_encode_c.c` writes the streams for the comparison with the original. `test/trace_encode_c.c` prints checksums of the work buffers,
to find where two builds start to differ.

## Good to know

* Stereo only. For mono, copy the channel.
* 24-bit input is packed: 3 bytes per sample, little-endian.
* After a change to a lower sample rate the stream is that of a new encoder. In the original, high frequencies of the old stream can leak into the
  new one.

## Repository layout

```
include/lhdcv5_enc.h       the interface
src/lhdcv5_api.c           parameters, bitrate, packets
src/lhdcv5_frame.c         one frame: noise shaping, quantizer search, bit stream
src/lhdcv5_transform.c     low-overlap MDCT
src/lhdcv5_kernels.c       the inner loops in C
src/lhdcv5_kernels_lx6.S   the inner loops for the ESP32 (Xtensa LX6)
src/lhdcv5_tables.c        constants
examples/                  command line program
test/                      tools for the comparisons
```

## Related projects

* [LHDC-V5-Decoder](https://github.com/WillyBilly06/LHDC-V5-Decoder): the other direction, 192 kHz on a quarter of an ESP32 core.
* [esp32-hifi-a2dp-sink](https://github.com/WillyBilly06/esp32-hifi-a2dp-sink): a Bluetooth speaker that plays LHDC V5.

## License

Apache-2.0, like the AOSP sources it is derived from ([LICENSE](LICENSE)). The FFT steps in `lhdcv5_kernels.c` and `lhdcv5_kernels_lx6.S` are
derived from KISS FFT (BSD-3-Clause, Copyright (c) 2003-2010 Mark Borgerding).
