# DelugeVST

**DelugeVST** provides cross-platform **VST3** and **Standalone** ports of the synthesis and multi-effects engines from Synthstrom Audible's [DelugeFirmware](https://github.com/SynthstromAudible/DelugeFirmware) (`release/1.3`).

- **Repository:** <https://github.com/wargoth/deluge-vst>
- **Plugins:** `DelugeSynth` (Instrument) and `DelugeFX` (Audio Multi-Effects)
- **License:** GNU General Public License v3.0 or later (`GPL-3.0-or-later`, see [LICENSE](LICENSE))

---

## Plugins & Architecture

### DelugeSynth (`Instrument|Synth`, 0 in / 2 out)

Polyphonic/monophonic instrument plugin (VST3 + Standalone) built around Deluge's `Sound` engine (`VstSound`):

- **MIDI & Expression:** Note On/Off, Pitch Bend, Channel Aftertouch, Polyphonic Aftertouch, Sustain Pedal (CC64 hold/release), Mod Wheel (CC1), MPE Slide (CC74) and per-channel MPE mode (`mpe_enabled`), CC120 (All Sound Off), and CC123 (All Notes Off).
- **Synthesis Engines:**
  - **Subtractive (VA):** Dual oscillators (`Sine`, `Triangle`, `Square`, `Analog Square`, `Saw`, `Analog Saw`), oscillator sync, pulse width, noise generator, unison (1–8 voices with detune and stereo spread), and portamento.
  - **FM & RingMod:** 2-modulator / 2-carrier FM with feedback and `Mod2 -> Mod1` routing, plus Ring Modulation (`SynthMode`: `Subtractive`, `FM`, `RingMod`).
  - **DX7:** Integrated 6-operator FM engine (MSFA / Dexed) via `OscType::DX7` and a preallocated 64-voice `DxVoice` pool.
- **Filters, Envelopes, LFOs & Mod Matrix:** Dual LPF (`12dB`, `24dB`, `24dB Drive`, `SVF Band`, `SVF Notch`, `Off`) and HPF (`SVF Band`, `SVF Notch`, `HP Ladder`, `Off`) with selectable routing (`High -> Low`, `Low -> High`, `Parallel`), 4 ADSR envelopes, 4 LFOs (7 waveforms + tempo sync on LFO1), arpeggiator (with non-destructive `arp_bypass`), and Deluge patch-cable modulation matrix (`PatchCableSet` / `Patcher`).
- **Built-in Effects:** Wavefold, clipping saturation, Sample Rate Reduction (SRR), Bitcrusher, 2-band EQ, ModFX (`Flanger`, `Chorus`, `Phaser`, `Stereo Chorus`, `Warble`, `Dimension`, `Grain`), tempo-synced Delay, Stutter, Reverb (`Freeverb`, `Mutable`, `Digital`), Compressor, and Output Trim.
- **In-Memory XML Presets:** Load, paste/edit, copy, and save Deluge XML patches (`<sound>` / `<synth>` or DAW state `<delugeVstState>`), plus window-wide `.xml` drag-and-drop and **Reset Init**. Patches referencing external sample or wavetable files display a non-blocking warning banner and preserve their sample paths in saved state without crashing.

### DelugeFX (`Fx|Multi-Effects`, 2 in / 2 out)

Stereo audio multi-effects processor (VST3 + Standalone) wrapping Deluge's `GlobalEffectable` chain (`VstFxHost`) with MIDI input support for sidechain triggering:

1. **Input Trim & Master Bypass:** Input trim (`-24..+24 dB`) into the wet path while keeping a dry reference; `Master Bypass` passes dry audio directly.
2. **Filters:** Dual LPF + HPF (`12dB`, `24dB`, `24dB Drive`, `SVF Band`, `SVF Notch`, `HP Ladder`, `Off`) with `High -> Low`, `Low -> High`, or `Parallel` routing.
3. **Wavefold & Saturation:** Polynomial wavefolder (`wavefold`) and antialiased tanh saturation (`clipping`, 0–15).
4. **SRR & Bitcrusher:** Sample rate reduction (`srr`) and bit-depth reduction (`bitcrush`).
5. **ModFX / Grain:** `Flanger`, `Chorus`, `Phaser`, `Stereo Chorus`, `Warble`, `Dimension`, or `Grain` (with rate, depth, feedback, offset, and Grain-to-Reverb send).
6. **2-Band EQ:** Adjustable Bass and Treble gain and corner frequencies.
7. **Delay:** Free-running or host-tempo-synced delay with feedback, ping-pong, and analog filtering.
8. **Stutter:** Quantized/unquantized stutter loop capture with reverse and ping-pong options.
9. **Reverb:** Mono send + stereo return through `Freeverb`, `Mutable`, or `Digital` models (room size, damping, width, HPF, LPF), plus post-FX volume and pan.
10. **RMS Feedback Compressor:** `RMSFeedbackCompressor` with threshold, ratio, attack, release, internal sidechain HPF, parallel blend, bypass, and live gain-reduction metering (`GR`).
11. **Sidechain Ducking:** Envelope ducking triggered by MIDI Note-On (`sidechain_midi_trig`) and/or the host transport beat grid (`sidechain_sync` with Even/Triplet/Dotted timing).
12. **Output Trim & Dry/Wet Mix:** Output trim (`-24..+24 dB`) and `Dry / Wet` blend against the dry signal (neutral defaults pass audio at unity gain within +/- 0.1 dB and < -90 dB THD).

Supports `.xml` preset loading, saving, drag-and-drop (`<delugeFxPreset>` or `<globalEffectable>` / `<song>`), and **Reset Neutral**.

### Core DSP & Real-Time Safety

- **Fixed 44.1 kHz Internal DSP & Resampling:** Deluge DSP runs at 44,100 Hz in 64-sample chunks via `BlockResampler`. At 44,100 Hz host sample rates, a preallocated ring FIFO maintains 64-sample latency with block-size invariance; at other sample rates (48 / 88.2 / 96 / 192 kHz, etc.), preallocated `r8brain-free-src` (`CDSPResampler24`) instances handle resampling and sample-accurate MIDI timestamp scaling with zero RT allocations.
- **DAW Transport Tempo Sync:** `TransportSync` maps JUCE `AudioPlayHead` BPM, play state, and PPQ position into `EngineContext::transport` (falling back to 120.0 BPM when unavailable).
- **Pure 2D JUCE UI:** Software-rendered dark UI (`DelugeLookAndFeel`, `JUCE_WEB_BROWSER=0`, `JUCE_USE_CURL=0`) for reliable rendering across Windows, Linux, and WSLg (`DelugeSynth`: `680x440`..`1600x1100`, `DelugeFX`: `660x400`..`1600x1100`).
- **Lock-Free & Allocation-Free Audio Thread:** `processBlock` performs zero heap allocations or deallocations (enforced by `RtAllocGuard` tests). XML presets are parsed off-thread and swapped onto the audio thread atomically, with retired snapshots reclaimed on the message thread. `SynthParamBridge` and `FxParamBridge` dirty-track APVTS parameters so untouched XML `q31_t` values remain exact.
- **Per-Instance Isolation:** Each plugin instance owns an isolated `EngineContext` (`ScopedEngineContext`) containing its own 32-voice `Voice` pool, 64-voice `DxVoice` pool, DSP/reverb buffers, `Stutterer`, PRNG state, and `Reverb`.

---

## Installing Prebuilt Releases

Download the Windows, Linux or macOS archive from the [GitHub Releases](https://github.com/wargoth/deluge-vst/releases) page.

### Windows (x64)

1. **Install runtime prerequisite:** Download and install the [Microsoft Visual C++ 2015–2022 Redistributable (x64)](https://aka.ms/vs/17/release/vc_redist.x64.exe).
2. **Install VST3 bundles:** Copy `VST3/DelugeSynth.vst3` and `VST3/DelugeFX.vst3` to either:
   - Per-user (no administrator rights required): `%LOCALAPPDATA%\Programs\Common\VST3\`
   - System-wide (requires administrator): `C:\Program Files\Common Files\VST3\`
3. **Standalone executables:** Extract and run `Standalone/DelugeSynth.exe` or `Standalone/DelugeFX.exe` from any folder.
4. **Windows SmartScreen note:** Release binaries are currently unsigned. If Windows Defender SmartScreen shows an unrecognized-app warning, click **More info** -> **Run anyway** (or right-click the downloaded `.zip` -> **Properties** -> **Unblock** before extracting).

### Linux (x86_64)

1. **Verify runtime shared libraries:** Ensure your distribution provides `fontconfig`, `freetype`, `libasound2` (ALSA), `libstdc++6`, and standard X11/OpenGL runtime libraries (present on most desktop Ubuntu/Debian/Fedora setups; on minimal Debian/Ubuntu installs: `sudo apt-get install -y libfontconfig1 libfreetype6 libasound2t64 libstdc++6 libx11-6`).
2. **Install VST3 bundles:** Copy `VST3/DelugeSynth.vst3` and `VST3/DelugeFX.vst3` to either:
   - Per-user: `~/.vst3/`
   - System-wide: `/usr/local/lib/vst3/`
3. **Standalone executables:** Extract `Standalone/DelugeSynth` and `Standalone/DelugeFX`, ensure execute permissions (`chmod +x`), and launch directly or from a terminal.

### macOS (Apple silicon and Intel)

1. **Install VST3 bundles:** Copy `VST3/DelugeSynth.vst3` and `VST3/DelugeFX.vst3` to either:
   - Per-user: `~/Library/Audio/Plug-Ins/VST3/`
   - System-wide (requires administrator): `/Library/Audio/Plug-Ins/VST3/`
2. **Unblock them:** Release binaries are not signed with an Apple Developer ID or notarized, so macOS blocks them after a download. Allow these two once in Terminal (adjust the path if you installed system-wide):

   ```bash
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/DelugeSynth.vst3 ~/Library/Audio/Plug-Ins/VST3/DelugeFX.vst3
   ```

### Loading Sample Presets

Sample Deluge XML patches are included under `patches/` in release archives (sourced from `tests/fixtures/` in the repository):

- `va_subtractive_lead.xml` — Virtual-analog subtractive lead
- `fm_bass.xml` — 2-modulator / 2-carrier FM bass
- `ringmod_bell.xml` — Ring-modulated metallic bell
- `dx7_epiano.xml` — DX7 electric piano
- `fx_grain_mutable.xml` — Subtractive patch with Grain ModFX and Mutable reverb

In the repository, `tests/fixtures/missing_sample_patch.xml` is also provided as a sample/wavetable fixture demonstrating non-blocking missing-file warnings.

In `DelugeSynth`, load any `.xml` file using **Load XML**, **Paste XML**, or by dragging and dropping the `.xml` file onto the plugin window.

---

## Building from Source

All builds require **CMake 3.25+**, **Ninja**, **Git** (for CMake `FetchContent`), and a 64-bit **C++23** toolchain.

### Linux

Tested on Ubuntu 24.04 (native Linux and WSL2/WSLg) with GCC 13+ or Clang.

1. Install build dependencies (see `scripts/install-linux-deps.sh`):

   ```bash
   sudo apt-get update && sudo apt-get install -y \
     build-essential cmake ninja-build pkg-config git curl xvfb \
     libasound2-dev libfreetype-dev libfontconfig1-dev \
     libx11-dev libxcomposite-dev libxcursor-dev libxext-dev \
     libxinerama-dev libxrandr-dev libxrender-dev \
     libgl1-mesa-dev libgtk-3-dev
   ```

2. Configure, build, and test using a preset from `CMakePresets.json` (`linux-release`, `linux-debug`, `linux-asan`, or `linux-tsan`):

   ```bash
   cmake --preset linux-release
   cmake --build --preset linux-release
   ctest --preset linux-release --output-on-failure
   ```

### Windows (x64)

Windows builds use **Visual Studio 2022 Build Tools** (or Community) with **ClangCL**, **Windows 11 SDK**, **CMake**, and **Ninja** on a short native NTFS path (for example `C:\src\deluge-vst`).

1. Install prerequisites (see [docs/windows-host-test-checklist.md](docs/windows-host-test-checklist.md) for the exact `winget` commands for VS 2022 Build Tools/Community with `VC.Tools.x86.x64`, `Windows11SDK.26100`, `VC.Llvm.Clang`, `VC.Llvm.ClangToolset`, and `VC.ASAN`, plus `Git.Git`, `Kitware.CMake`, and `Ninja-build.Ninja`).
2. Enter the VS 2022 x64 ClangCL developer shell and build (`windows-clangcl-release`, `windows-clangcl-debug`, or `windows-clangcl-asan`):

   ```powershell
   . .\scripts\windows\enter-dev-env.ps1
   cmake --preset windows-clangcl-release
   cmake --build --preset windows-clangcl-release
   ctest --preset windows-clangcl-release --output-on-failure
   ```

### macOS

A `macos-release` preset is defined in `CMakePresets.json` (Ninja, Universal `arm64;x86_64`, `CMAKE_OSX_DEPLOYMENT_TARGET=12.0`):

```bash
cmake --preset macos-release
cmake --build --preset macos-release
ctest --preset macos-release --output-on-failure
```

> **Note:** CI builds `macos-release` and runs the tests on Apple silicon. Treat macOS support as experimental.

---

## Testing & Validation

GitHub Actions (`.github/workflows/build.yml`) builds and tests Linux, Windows and macOS on every push and pull request and keeps the zips. Pushing a `v*` tag puts them into a draft release.

The repository uses a three-tier verification pipeline:

### Tier 1 — Unit, Golden Render, RT-Safety & Sanitizers (CTest)

CTest executes six Catch2 test binaries (`deluge_vst_smoke_tests`, `deluge_core_ws1_tests`, `deluge_core_ws2_tests`, `deluge_core_ws3_tests`, `deluge_synth_ws4_tests`, `deluge_fx_ws5_tests`) covering:

- Multi-instance `EngineContext` isolation and `RtAllocGuard` zero-allocation enforcement (`operator new` / `delete` traps)
- XML in-memory serializer/deserializer round-trips and missing-sample warning preservation
- `BlockResampler` sample-rate/block-size invariance and `TransportSync` tempo-synced delay accuracy
- `DelugeSynth` golden audio rendering, CC64 sustain, MPE expression, bit-identical state recall, and editor smoke checks
- `DelugeFX` unity-gain / `< -90 dB` THD checks, all FX stages, compressor/sidechain behavior, and editor smoke checks

Run with sanitizers via presets:

- **ASan + UBSan (Linux) / ASan (Windows):** `linux-asan` or `windows-clangcl-asan` (enables `DELUGE_DSP_BOUNDS_CHECK=1`).
- **TSan (Linux):** `linux-tsan` (launches non-GUI tests under `setarch <arch> -R` for Linux ASLR compatibility).

### Tier 2 — VST3 Validation & Global Symbol Audit

1. **Global mutable symbol audit** on `deluge_core` (fails on disallowed non-const globals):

   ```bash
   # Linux / macOS
   scripts/audit-globals.sh build/linux-release/engine/libdeluge_core.a
   ```

   ```powershell
   # Windows (inside enter-dev-env.ps1)
   pwsh scripts/windows/audit-globals.ps1 build/windows-clangcl-release/engine/deluge_core.lib
   ```

2. **Build/fetch validators** (Steinberg VST3 SDK `validator` `v3.8.1_build_84`, Tracktion `pluginval` `v1.0.4`, and optionally JUCE `AudioPluginHost` via `--with-host` / `-WithHost`):

   ```bash
   # Linux / macOS
   scripts/build-validators.sh --with-host
   scripts/run-vst3-validation.sh linux-release
   ```

   ```powershell
   # Windows
   pwsh scripts/windows/build-validators.ps1 -WithHost
   pwsh scripts/windows/run-vst3-validation.ps1 windows-clangcl-release
   ```

   `run-vst3-validation.sh` and `run-vst3-validation.ps1` run the Steinberg `validator`, Tracktion `pluginval` at strictness level 5 (`--strictness-level 5`, under `xvfb-run` on Linux), and `deluge_vst3_smoke_host` against `DelugeSynth.vst3`, `DelugeFX.vst3`, and `tests/fixtures/`.

   To validate external `.vstpreset` files against `DelugeSynth.vst3` directly, run `deluge_vst3_smoke_host [--no-gui] [--allow-silent] --verify-vstpreset <DelugeSynth.vst3> <preset1.vstpreset> [...]`.

### Tier 3 — Interactive Host Testing

Use the host launch helpers and checklists to verify plugin discovery, 2D UI resizing/DPI scaling, preset drag-and-drop, tempo sync, Synth -> FX routing, DAW project recall, and multi-instance isolation:

- **Linux / WSLg:** [docs/linux-host-test-checklist.md](docs/linux-host-test-checklist.md) and `scripts/test-in-host.sh` (`--install`, `--host audiopluginhost|carla|reaper|none`)
- **Windows:** [docs/windows-host-test-checklist.md](docs/windows-host-test-checklist.md) and `scripts/windows/test-in-host.ps1` (`-Install`, `-SystemInstall`, `-UseJunction`, `-Host audiopluginhost|reaper|standalone-synth|standalone-fx|none`)

---

## Upstream Sync & License

- **Upstream Base:** Synced from Synthstrom Audible `DelugeFirmware` `upstream/release/1.3` (`631805445ea8b9ce4f722a7890d69318f221df5f`: `v1.3.0` + 16 maintenance commits). See [UPSTREAM_SYNC.md](UPSTREAM_SYNC.md) and `engine/upstream-manifest.txt` for tracked source mappings, C++23/Windows portability adjustments, and the diffing procedure for future `1.3.x` updates.
- **Third-Party Dependencies (all GPL-3.0-compatible, pinned via CMake `FetchContent`):**
  - `JUCE` `8.0.9` (AGPLv3 / Commercial)
  - `argon` (MIT)
  - `simde` `v0.8.2` (MIT)
  - `etl` `20.40.0` (MIT)
  - `Microsoft.GSL` `v4.2.2` (MIT)
  - `r8brain-free-src` `version-6.5` (MIT, includes `pffft` under FFTPACKv5)
  - `Catch2` `v3.9.1` (BSL-1.0, tests only when `BUILD_TESTING=ON`)
  - Bundled upstream DSP subsets via DelugeFirmware 1.3: Mutable Instruments Reverb (MIT) and Dexed / MSFA DX7 engine (Apache-2.0)
- **License:** Distributed under **GPL-3.0-or-later**. See [LICENSE](LICENSE).
