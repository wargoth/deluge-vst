# Windows Native Build & Interactive Host Test Checklist

This checklist covers native x64 Windows toolchain setup, NTFS cloning, building/validating from the Windows CLI without opening the Visual Studio IDE, Standalone `.exe` smoke checks, and Tier 3 interactive VST3 host verification in:
1. **JUCE `AudioPluginHost.exe`** (built locally via `scripts/windows/build-validators.ps1 -WithHost`)
2. **REAPER Windows** (`x64`) or another Windows DAW (Ableton Live, Cubase, Studio One, Bitwig)

---

## 1. Prerequisites (`winget`) & NTFS Workspace Setup

Install Visual Studio 2022 Build Tools (headless CLI) or Visual Studio 2022 Community with C++ Desktop, Windows 11 SDK, VS-bundled **ClangCL**, and **ASan**, plus standalone `Git`, `CMake`, and `Ninja`, in an **elevated PowerShell** window:

```powershell
# Option A (Recommended — headless CLI Build Tools, no VS IDE):
winget install --id Microsoft.VisualStudio.2022.BuildTools --exact --accept-package-agreements --accept-source-agreements `
  --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --add Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset --add Microsoft.VisualStudio.Component.VC.CMake.Project --add Microsoft.VisualStudio.Component.VC.ASAN --includeRecommended"

# Option B (Alternative — full Visual Studio 2022 Community IDE + same C++ / ClangCL components):
# winget install --id Microsoft.VisualStudio.2022.Community --exact --accept-package-agreements --accept-source-agreements `
#   --override "--wait --passive --add Microsoft.VisualStudio.Workload.NativeDesktop --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --add Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset --add Microsoft.VisualStudio.Component.VC.CMake.Project --add Microsoft.VisualStudio.Component.VC.ASAN --includeRecommended"

winget install --id Git.Git --exact --accept-package-agreements --accept-source-agreements
winget install --id Kitware.CMake --exact --accept-package-agreements --accept-source-agreements
winget install --id Ninja-build.Ninja --exact --accept-package-agreements --accept-source-agreements
```

Clone onto a **short native NTFS path** (avoids 9P overhead over `\\wsl.localhost` and Windows `MAX_PATH` issues with nested `FetchContent`/VST3 directories):

```powershell
New-Item -ItemType Directory -Force C:\src | Out-Null
git clone \\wsl.localhost\<Distro>\home\<user>\path\to\deluge-vst C:\src\deluge-vst
Set-Location C:\src\deluge-vst

# Sync subsequent commits from WSL:
git -C C:\src\deluge-vst pull --ff-only
```

*(Note: `scripts/windows/build-validators.ps1` downloads prebuilt `pluginval_Windows.zip` (`v1.0.4`) and clones `steinbergmedia/vst3sdk` (`v3.8.1_build_84`) using `git`. If `Git.Git` is not installed on Windows, pre-populate `build\tools\vst3sdk-src` with its submodules `base`, `pluginterfaces`, and `public.sdk` before running `build-validators.ps1`.)*

---

## 2. Developer Shell, Build, Tier 1 Tests & Tier 2 Validation

Dot-source `enter-dev-env.ps1` in each new PowerShell session to enter the VS 2022 x64 DevShell (`INCLUDE`, `LIB`, `PATH` for `clang-cl`, `llvm-nm`, `cmake`, `ninja`, and ASan runtime DLLs):

```powershell
. .\scripts\windows\enter-dev-env.ps1

# Configure & build Release (repeat with windows-clangcl-debug and windows-clangcl-asan as needed):
cmake --preset windows-clangcl-release
cmake --build --preset windows-clangcl-release
ctest --preset windows-clangcl-release --output-on-failure

# Global-symbol audit on deluge_core.lib:
pwsh scripts/windows/audit-globals.ps1 build/windows-clangcl-release/engine/deluge_core.lib

# Build Tier 2 validators + JUCE AudioPluginHost.exe and run Tier 2 validation:
pwsh scripts/windows/build-validators.ps1 -WithHost
pwsh scripts/windows/run-vst3-validation.ps1 windows-clangcl-release
```

---

## 3. Audio Setup (WASAPI / ASIO) & Standalone `.exe` Smoke Checks

Before testing in a DAW, verify Windows audio and Standalone apps (`DelugeSynth.exe` / `DelugeFX.exe`):

1. Configure **Windows Audio (WASAPI Shared/Exclusive)** or your **ASIO** interface driver at `44100 Hz` or `48000 Hz`, `128`–`512` sample buffer.
2. Launch Standalone Synth and FX:
   ```powershell
   pwsh scripts/windows/test-in-host.ps1 -Host standalone-synth
   pwsh scripts/windows/test-in-host.ps1 -Host standalone-fx
   ```
3. In `DelugeSynth.exe`: open **Options -> Audio/MIDI Settings**, select WASAPI/ASIO output and a MIDI input (or play the on-screen/computer keyboard), load `tests\fixtures\va_subtractive_lead.xml`, and verify crisp 2D UI rendering and clean audio output.
4. In `DelugeFX.exe`: open **Options -> Audio/MIDI Settings**, enable audio input/output (watch for feedback on speakers if mic input is active; use headphones or line-in), confirm meters and LPF/Reverb controls respond smoothly.

---

## 4. VST3 Installation & Host Launch

- **Per-user VST3 path (no Admin required):** `%LOCALAPPDATA%\Programs\Common\VST3\`
- **System-wide VST3 path (requires elevated PowerShell):** `C:\Program Files\Common Files\VST3\`

```powershell
# Copy both .vst3 bundles into %LOCALAPPDATA%\Programs\Common\VST3\ and launch AudioPluginHost.exe:
pwsh scripts/windows/test-in-host.ps1 -Install -Host audiopluginhost

# Or create NTFS directory junctions (no Admin required) and launch REAPER:
pwsh scripts/windows/test-in-host.ps1 -Install -UseJunction -Host reaper

# Or install system-wide (from elevated PowerShell) for hosts that only scan C:\Program Files\Common Files\VST3\:
pwsh scripts/windows/test-in-host.ps1 -SystemInstall -Host none
```

*(Note: In `AudioPluginHost.exe`, if you do not pass `-Install`, open **Options -> Edit the List of Available Plug-ins... -> Options -> Scan for new or updated VST3 plug-ins...** and add the build artefact paths printed by `test-in-host.ps1`.)*

---

## 5. Verification Checklist

| # | Check | Procedure | Pass Criteria | Status |
|---|---|---|---|---|
| 1 | **Plugin Discovery** | Scan VST3 plugins in host (`Options -> Edit the List of Available Plug-ins...` in `AudioPluginHost.exe`, or VST3 rescan in REAPER/DAW). | Both `DelugeSynth` (`Instrument\|Synth`, 0 in / 2 out, MIDI in) and `DelugeFX` (`Fx\|Multi-Effects`, 2 in / 2 out) appear cleanly without scan errors or missing DLL popups. | [ ] |
| 2 | **UI Open, DPI & Resize** | Open both plugin editors; drag corner resizer between min/max bounds (`680x440`..`1600x1100` for Synth; `660x400`..`1600x1100` for FX); switch all tabs; test Windows DPI scaling (100% / 125% / 150%). | Pure 2D software UI renders crisply; resizing, DPI scaling, and tab switching never freeze the Win32 message loop or clip controls. | [ ] |
| 3 | **XML Preset Load / Paste / Drag-Drop** | In `DelugeSynth`, load fixtures from `tests\fixtures\` (`va_subtractive_lead.xml`, `fm_bass.xml`, `ringmod_bell.xml`, `dx7_epiano.xml`, `missing_sample_patch.xml`) via **Load XML**, **Paste XML**, and Explorer `.xml` drag-and-drop. | Patch name, firmware badge, and SynthMode badge update; playing MIDI produces expected timbre; `missing_sample_patch.xml` shows non-blocking warning banner and does not crash. | [ ] |
| 4 | **Playback, Meters & Live Automation** | Play chords/notes via MIDI controller / virtual keyboard; adjust Cutoff, Resonance, Env Attack/Release, ModFX, Reverb, Output Trim; hold Sustain (CC64) and pitch bend. | Audible polyphonic WASAPI/ASIO audio; voice counter and stereo output meters respond; parameter edits & host automation move smoothly with zero clicks or dropouts. | [ ] |
| 5 | **Synth -> FX Signal Chain** | Wire `MIDI Input -> DelugeSynth.vst3 -> DelugeFX.vst3 -> Audio Output`. | Neutral `DelugeFX` passes Synth audio at ~0 dB unity gain with working In/Out meters. | [ ] |
| 6 | **Tempo Sync, Grain, Stutter & Reverb Models** | Set host transport BPM (e.g. 90 & 140 BPM); enable tempo-synced `Delay` (`1/8` / `1/4`), switch `ModFX` to `Grain`, trigger `Stutter`, and switch `Reverb Model` live between `Freeverb`, `Mutable`, and `Digital`. | Delay echo spacing tracks host BPM; Grain/Stutter engage without clicks or crashes; live Reverb model switching causes zero audio glitches. | [ ] |
| 7 | **Project Save & Recall** | Tweak parameters and load a non-default XML patch in `DelugeSynth` and custom FX settings in `DelugeFX`; save host project/graph, quit host, relaunch host, and reopen project. | Exact patch XML, knob positions, Reverb model, and sonic output are recalled identically. | [ ] |
| 8 | **Multi-Instance Isolation** | Instantiate 2+ simultaneous `DelugeSynth.vst3` plugins with distinct patches (e.g. `dx7_epiano.xml` and `va_subtractive_lead.xml`) and 2 `DelugeFX.vst3` instances; play both simultaneously. | Zero cross-talk, shared-buffer corruption, or crashes; audio remains clean per instance. | [ ] |

---

## Sign-Off

- **AudioPluginHost.exe:** Date / Build SHA / Tester: `____________________`
- **REAPER Windows / DAW:** Date / Build SHA / Tester: `____________________`
