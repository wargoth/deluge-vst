# Upstream Sync & Third-Party Dependencies

## Base DelugeFirmware Revision

- **Upstream repository:** `DelugeFirmware` (Synthstrom Audible)
- **Base branch:** `upstream/release/1.3`
- **Base commit SHA:** `7403ae91a8c9ee5784035c82c90bcbb7cef57391`
- **Base release tag:** `v1.3.0` (`156500e7c4b756840bd4b116e70a3b27c27d64bb`) + the maintenance commits on `release/1.3` up to 2026-12-29 (notably `e567c1c9` in `src/deluge/modulation/arpeggiator.cpp` and `7403ae91a`, which releases envelopes 3 and 4 on note-off)
- **License:** `GPL-3.0-or-later` (see `LICENSE`)

Extracted files and exact source path mappings are tracked in `engine/upstream-manifest.txt`.

## Pinned Third-Party Dependencies

All third-party dependencies are fetched via CMake `FetchContent` using immutable commit SHAs or verified tags. Every dependency license is compatible with `GPL-3.0-or-later`.

| Dependency | Repository | Pinned Tag / Commit | License | Purpose |
|---|---|---|---|---|
| **JUCE** | `https://github.com/juce-framework/JUCE.git` | `8.0.9` (`f72bad64d29715216226685810c5196bd0d79d77`) | AGPLv3 / Commercial (GPLv3-compatible) | VST3 & Standalone plugin framework, 2D UI (`JUCE_WEB_BROWSER=0`, `JUCE_USE_CURL=0`) |
| **argon** | `https://github.com/stellar-aria/argon` | `4b8efc4f4f21595d454e415fb619dd91223c0400` | MIT | NEON/SIMD vector math abstraction used by Deluge DSP |
| **simde** | `https://github.com/simd-everywhere/simde` | `v0.8.2` (`71fd833d9666141edcd1d3c109a80e228303d8d7`) | MIT | Portable SIMD intrinsics fallback for non-ARM targets (`x86_64`) |
| **etl** | `https://github.com/ETLCPP/etl` | `20.40.0` (`c882a9c5004d546bb23bd0f758ae40cd57d1b063`) | MIT | Embedded Template Library containers used by Deluge |
| **Microsoft.GSL** | `https://github.com/microsoft/GSL.git` | `v4.2.2` (`152d6eb989a1ecd23fe9c9cfb2fb8cfc7c0cd0c1`) | MIT | `gsl::span` / safety utilities |
| **r8brain-free-src** | `https://github.com/avaneev/r8brain-free-src.git` | `version-6.5` (`3c930bf6825c0cfea4a813210c83b1a650c820b5`) | MIT (includes `pffft` under FFTPACKv5) | Preallocated sample-rate converter (`hostSR <-> 44100 Hz`) |
| **Catch2** | `https://github.com/catchorg/Catch2.git` | `v3.9.1` (`dfc2dff8d70d083c60c1c6986030e5389a867a93`) | BSL-1.0 | Unit, golden, RT-safety, and sanitizer test suite (`BUILD_TESTING=ON` only) |

### Bundled Upstream DSP Subsets (via `DelugeFirmware` 1.3)
- **Mutable Instruments Reverb** (`dsp/reverb/mutable/`): MIT
- **Dexed / MSFA DX7 engine** (`dsp/dx/`): Apache-2.0

## How Future 1.3.x Updates Are Diffed

1. Fetch updates in the read-only `DelugeFirmware` clone (outside sandbox if needed):
   ```bash
   git -C ../DelugeFirmware fetch upstream
   ```
2. Diff only the extracted engine paths against the recorded base commit:
   ```bash
   git -C ../DelugeFirmware diff 7403ae91a8c9ee5784035c82c90bcbb7cef57391..upstream/release/1.3 -- \
     $(sed '/^#/d;/^$/d' engine/upstream-manifest.txt)
   ```
3. Review each upstream hunk for:
   - New mutable globals or `static` locals (must move onto `EngineContext`),
   - Heap allocations or `FREEZE_WITH_ERROR` on audio paths (must remain RT-safe),
   - 32-bit pointer/alignment assumptions or Argon 4-lane OOB stores.
4. Port relevant bugfixes into `engine/deluge/`, update the base commit SHA in this file and `engine/upstream-manifest.txt`, and re-run `audit-globals.sh`, `linux-asan`, `linux-tsan`, and `linux-release` suites.

### Portable C++23 / Windows Portability Adjustments in `engine/deluge/`

To support native Windows builds (`clang-cl` / UCRT) cleanly alongside Linux/macOS without altering DSP behavior:
- `util/functions.h`: replaced `__builtin_bswap32`/`__builtin_bswap16` with C++23 `std::byteswap`.
- `util/fixedpoint.h` & `util/fast_pythag.cpp`: replaced `__builtin_clz` with C++23 `std::countl_zero`.
- `dsp/reverb/fx_engine.hpp`, `modulation/params/param.cpp`, `util/functions.cpp`: replaced `__builtin_unreachable()` with C++23 `std::unreachable()`.
- `util/functions.cpp`: replaced POSIX `strcasecmp` in `isAudioFilename`/`isAiffFilename` with an ASCII `strCaseEqual` helper reusing `charCaseEqual` (with null guards).
- `dsp/dx/math_lut.cpp`: guarded the legacy `#ifdef _MSC_VER` `exp2` -> `pow` macro with `_MSC_VER < 1800` so modern Windows toolchains use standard C99/C++23 `exp2()`.
- `dsp/dx/env.cpp`: added `#include <algorithm>` for `std::min` under MSVC STL.
- `storage/DX7Cartridge.h`: added `#include <array>` and `#include <cstddef>` for `std::array` and `std::byte`.
- `util/d_stringbuf.h`: added `#include <cctype>` and qualified `std::isspace(static_cast<unsigned char>(...))` (fixes missing UCRT header and negative-`char` UB).
- `dsp/oscillators/basic_waves.cpp`, `dsp/oscillators/oscillator.cpp`, & `processing/vector_rendering_function.h`: replaced `std::pair<Argon<int32_t>, uint32_t>` return + `std::tie(...)` with a 16-byte-aligned `VectorWaveResult` struct + structured bindings (`[valueVec, nextPhase]`), fixing a clang-cl/MSVC ABI crash where `std::pair` collapsed `alignof(Argon<int32_t>)` from 16 to 8 and caused unaligned `movdqa` faults in unoptimized Debug builds.
