# LHDC V5 Encoder — portable C port

A self-contained **C99 port of the LHDC V5 (lossy) Bluetooth audio encoder**, translated
from the Rust implementation that ships in AOSP (`system/audio codecs`, Apache-2.0), as
mirrored in [sprlightning/liblhdc-collections](https://github.com/sprlightning/liblhdc-collections/tree/main/lhdcv5).

**Verified bit-exact against the original Rust encoder**: identical output streams over
hundreds of frames for every supported sample rate (44.1/48/96/192 kHz), both input
formats (S16/S24), multiple bitrate indexes, and mid-stream bitrate switches
(see *Conformance testing* below).

- No OS dependencies, no dynamic allocation required — runs on ESP32, ARM Cortex-M,
  RISC-V, or any little-endian 32/64-bit target with a C99 compiler.
- **Real time on the original ESP32 up to 192 kHz / 24-bit / 1000 kbps on one core**: the
  inner loops are written for its processor (see *Performance*).
- 12 to 30 KB of RAM instead of 51 to 117 KB in the first version of this port.
- No maths library: the transform tables are constants, the same on every platform.
- Public API mirrors the original `lhdcv5_enc_ffi_*` / `lhdcv5BT_*` surface.

> LHDC is a codec by Savitech/HWA. This port is for interoperability, research and
> personal projects; check codec licensing/certification requirements before shipping
> a commercial product that advertises LHDC support.

## Layout

```
include/lhdcv5_enc.h   public API (the only header you include)
src/lhdcv5_api.c       parameters, bitrate control, packet queue
src/lhdcv5_frame.c     one frame: noise shaping, search for the quantizer step, bit stream
src/lhdcv5_transform.c low-overlap MDCT
src/lhdcv5_kernels.c   the inner loops in C
src/lhdcv5_kernels_lx6.S  the inner loops for the Xtensa LX6 (original ESP32)
src/lhdcv5_tables.c    constants
test/ref_encode_c.c    conformance harness (mirrors the Rust ref_encode harness)
test/trace_encode_c.c  hashes of the working buffers, to find where two builds diverge
examples/encode_stdin.c raw PCM -> LHDC command-line example
CMakeLists.txt         plain CMake library + ESP-IDF component (auto-detected)
library.json           PlatformIO manifest
```

## Quick start

```c
#include "lhdcv5_enc.h"

lhdcv5_enc_t *enc = lhdcv5_enc_new(LHDC_VERSION_1);          // or static: see below
lhdcv5_enc_init_encoder(enc,
    48000,                  // 44100 / 48000 / 96000 / 192000
    16,                     // 16 (s16le) or 24 (packed s24le, 3 bytes/sample)
    LHDC_QUALITY_LOW,       // bitrate index: 0..12 or LHDC_QUALITY_AUTO (~400 kbps here)
    LHDC_MTU_2MBPS,         // link MTU in bytes
    LHDC_ENC_INTERVAL_20MS);

uint32_t block;                                 // samples per frame per channel
lhdcv5_enc_get_block_size(enc, &block);         // 240 @44.1/48k, 480 @96k, 960 @192k

// feed exactly one 5 ms frame of interleaved stereo PCM per call:
size_t pcm_bytes = block * 2 * bits / 8;
uint8_t out[4096];
uint32_t written, frames;
lhdcv5_enc_encode(enc, pcm, pcm_bytes, out, sizeof(out), &written, &frames);
// `written` is 0 on most calls; a complete packet (several frames) every Nth call.
```

Encoded packets are what you'd place into A2DP media payloads (the same framing the
original `liblhdcv5.so` produced for the Android Bluetooth stack).

### Static allocation (no malloc)

```c
static uint64_t enc_mem[(LHDCV5-context-size + 7) / 8];   // size via lhdcv5_enc_context_size()
lhdcv5_enc_t *enc = lhdcv5_enc_setup_mem(enc_mem, LHDC_VERSION_1);
```

Compile with `-DLHDCV5_NO_MALLOC` to strip `lhdcv5_enc_new`/`lhdcv5_enc_free` entirely.

### RAM footprint

The encoder context dominates RAM usage. Cap the supported sample rate at compile time
to shrink it:

| `LHDCV5_MAX_SAMPLE_RATE` | context size | supports            |
|--------------------------|--------------|---------------------|
| `192000` (default)       | ~30 KB       | all rates           |
| `96000`                  | ~18 KB       | up to 96 kHz        |
| `48000`                  | ~12 KB       | 44.1 & 48 kHz       |

The encoder also needs about 1.6 KB of stack. The capped builds remain bit-exact for the
rates they support; higher rates are rejected at `init` with an error.

## Performance

Original ESP32 at 240 MHz, one core, everything running from flash. Music-like test signal,
24-bit input, share of one core (first version of this port → now):

| bitrate   | 48 kHz        | 96 kHz         | 192 kHz        |
|-----------|---------------|----------------|----------------|
| 400 kbps  | 56 % → 19 %   | 105 % → 33 %   | 169 % → 56 %   |
| 900 kbps  | 62 % → 20 %   | 120 % → 36 %   | 204 % → 61 %   |
| 1000 kbps | 60 % → 19 %   | 117 % → 34 %   | 225 % → 66 %   |

The time per frame varies with the search for the quantizer step: usually one to three trials
per channel, in rare cases (a sudden change of the signal) several dozen, as in the reference.
At 192 kHz single frames can take longer than their 5 ms (up to 6.8 ms in these streams), so
encode a packet or two ahead.

## Building

**Plain CMake**

```sh
cmake -B build -DLHDCV5_BUILD_EXAMPLES=ON
cmake --build build
```

**ESP-IDF** — copy/submodule this directory into `components/lhdcv5_enc/`; the
`CMakeLists.txt` registers itself as a component automatically. Add
`lhdcv5_enc` to your app's `PRIV_REQUIRES` and include `lhdcv5_enc.h`.

**Arduino / PlatformIO** — PlatformIO picks up `library.json` as-is. For the plain
Arduino IDE, copy `src/*` and `include/lhdcv5_enc.h` into one library `src/` folder.

**Anything else** — compile the `.c` files in `src/` (and `lhdcv5_kernels_lx6.S` for an
Xtensa target) with your toolchain and add `include/` to the include path. C99,
little-endian, no other requirements.

The rate control calculates with single-precision floats, and its decisions end up in the
stream. The compiler must not merge a multiplication and an addition into one instruction:
the sources switch this off for GCC, Clang and MSVC, the CMake file does it as well
(`-ffp-contract=off`), and other compilers may need an option. The first version of this port
did not, so on the ESP32 some of its streams differed from the reference (12 of 68 test
streams); now they are the same there, too.

## Bitrate control

| index | `LHDC_QUALITY_*` | 44.1 kHz | 48/96/192 kHz |
|-------|------------------|----------|----------------|
| 0     | LOW0             | 64       | 64  kbps       |
| 1     | LOW1             | 160      | 160            |
| 2     | LOW2             | 192      | 192            |
| 3     | LOW3             | 240      | 256            |
| 4     | LOW4             | 320      | 320            |
| 5     | LOW              | 400      | 400            |
| 6     | MID              | 480      | 500            |
| 7     | HIGH             | 900      | 900            |
| 8     | HIGH1            | 1000     | 1000           |
| 13    | AUTO             | → starts at LOW (400)   |

`lhdcv5_enc_set_bitrate_index()` switches bitrate seamlessly mid-stream (applied once
the internal frame queue drains). Indexes 9–12 (1100–1400 kbps) are accepted by the
API but the core encoder rejects target bitrates above 1 Mbps at init/switch time —
same behaviour as the Rust original. Adaptive-bitrate policy (reacting to the A2DP
queue depth) lives a layer above this API; see `AOSP/liblhdcv5/src/lhdcv5BT_enc.c` in
the upstream repo for Savitech's reference ABR logic, which maps 1:1 onto this API.

## Conformance testing

`test/ref_encode_c.c` mirrors a Rust harness added to the original crate
(`src/bin/ref_encode.rs` calling `lhdc_api`). Both encode the same deterministic
LCG-generated PCM and dump every `(written_bytes, written_frames, payload)` record.
Results are compared byte-for-byte:

- 12 configurations × 500 frames (2.5 s each): sample rates 44.1/48/96/192 kHz,
  S16 + S24, bitrate indexes 0–13 — **identical output**.
- 6 mid-stream bitrate-switch scenarios — **identical output**.
- RAM-capped builds (`96000`, `48000`) re-verified for their supported rates.

The current version was compared with that verified first version:

- 1032 streams of 1000 frames: all sample rates, both formats, all bitrate indexes, MTUs from
  300 to 8192 bytes, nine kinds of signal (music-like mix, noise, sweep, sine, near silence,
  silence, full-scale squares, clicks, bursts) — **identical output**.
- 576 streams of 9000 frames with bitrate changes on the way — **identical output**.
- On the ESP32 itself: 260 streams, identical to those of the PC, and 4812 tests of the
  assembly loops against the C loops.

## Notes & limitations (inherited from the original)

- Stereo (2-channel) input only; mono sources must be duplicated to L/R.
- 5 ms frame duration only; one frame per `encode` call, exactly `block` samples.
- 24-bit input is *packed* 3-byte little-endian samples (not 4-byte containers).
- Little-endian targets only (compile-time checked where the compiler tells us).
- `lhdcv5_enc_init_encoder()` can be called again on a used context. After a change to a lower
  sample rate the stream is that of a new context (the original lets old high-frequency
  values of the previous stream influence the new one).
- This is the encoder only. A C decoder (`liblhdcv5dec`) already exists upstream —
  see `ESP-IDF/bluedroid/external/liblhdcv5dec/` in the same repository.

## License

Apache-2.0, same as the AOSP sources this is derived from.
The FFT steps in `src/lhdcv5_kernels.c` and `src/lhdcv5_kernels_lx6.S` are derived from
KISS FFT (BSD-3-Clause, Copyright (c) 2003-2010 Mark Borgerding).
