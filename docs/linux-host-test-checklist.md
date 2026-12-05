# Linux / WSLg Interactive VST3 Host Test Checklist (WS6.3)

Run interactive GUI and audio verification in at least two Linux VST3 hosts:
1. **JUCE `AudioPluginHost`** (built locally via `scripts/build-validators.sh --with-host`)
2. **Carla** (`sudo apt-get install -y carla`) or **REAPER Linux** (native `x86_64` tarball)

## Launch & Environment Setup

Verify WSLg display and PulseAudio environment (`scripts/test-in-host.sh` sets these defaults automatically):

```bash
# Symlink both bundles into ~/.vst3/ for standard host auto-discovery and launch AudioPluginHost:
scripts/test-in-host.sh --install --host audiopluginhost

# Or launch AudioPluginHost without touching ~/.vst3/ (add the printed build paths manually in Plugin List -> Options):
scripts/test-in-host.sh --host audiopluginhost

# Launch Carla after symlinking into ~/.vst3/:
scripts/test-in-host.sh --install --host carla
```

WSLg environment variables:
- `DISPLAY=:0`
- `WAYLAND_DISPLAY=wayland-0`
- `PULSE_SERVER=unix:/mnt/wslg/PulseServer`

---

## Verification Checklist

| # | Check | Procedure | Pass Criteria | Status |
|---|---|---|---|---|
| 1 | **Plugin Discovery** | Scan VST3 plugins in host (`Options -> Edit the List of Available Plug-ins...` in `AudioPluginHost`, or `~/.vst3/` scan in Carla/REAPER). | Both `DelugeSynth` (`Instrument\|Synth`, 0 in / 2 out, MIDI in) and `DelugeFX` (`Fx\|Multi-Effects`, 2 in / 2 out) appear cleanly without scan errors. | [ ] |
| 2 | **UI Open & Resize (WSLg)** | Open both plugin editors; drag corner resizer between min/max bounds (`680x440`..`1600x1100` for Synth; FX min/max); switch all tabs. | Pure 2D software UI renders crisply; resizing and tab switching never freeze X11/Wayland or clip controls. | [ ] |
| 3 | **XML Preset Load / Paste / Drag-Drop** | In `DelugeSynth`, load fixtures from `tests/fixtures/` (`va_subtractive_lead.xml`, `fm_bass.xml`, `ringmod_bell.xml`, `dx7_epiano.xml`, `missing_sample_patch.xml`) via **Load XML**, **Paste XML**, and window-wide `.xml` drag-and-drop. | Patch name, firmware badge, and SynthMode badge update; playing MIDI produces expected timbre; `missing_sample_patch.xml` shows non-blocking warning banner and does not crash. | [ ] |
| 4 | **Playback, Meters & Live Automation** | Play chords/notes via virtual MIDI keyboard / controller; adjust Cutoff, Resonance, Env Attack/Release, ModFX, Reverb, Output Trim; hold Sustain (CC64) and pitch bend. | Audible polyphonic audio; voice counter and stereo output meters respond; parameter edits & host automation move smoothly with zero clicks or dropouts. | [ ] |
| 5 | **Synth -> FX Signal Chain** | Wire `MIDI Input -> DelugeSynth.vst3 -> DelugeFX.vst3 -> Audio Output`. | Neutral `DelugeFX` passes Synth audio at ~0 dB unity gain with working In/Out meters. | [ ] |
| 6 | **Tempo Sync, Grain, Stutter & Reverb Models** | Set host transport BPM (e.g. 90 & 140 BPM); enable tempo-synced `Delay` (`1/8` / `1/4`), switch `ModFX` to `Grain`, trigger `Stutter`, and switch `Reverb Model` live between `Freeverb`, `Mutable`, and `Digital`. | Delay echo spacing tracks host BPM; Grain/Stutter engage without clicks or crashes; live Reverb model switching causes zero audio glitches. | [ ] |
| 7 | **Project Save & Recall** | Tweak parameters and load a non-default XML patch in `DelugeSynth` and custom FX settings in `DelugeFX`; save host project/graph, quit host, relaunch host, and reopen project. | Exact patch XML, knob positions, Reverb model, and sonic output are recalled identically. | [ ] |
| 8 | **Multi-Instance Isolation** | Instantiate 2+ simultaneous `DelugeSynth.vst3` plugins with distinct patches (e.g. `dx7_epiano.xml` and `va_subtractive_lead.xml`) and 2 `DelugeFX.vst3` instances; play both simultaneously. | Zero cross-talk, shared-buffer corruption, or crashes; audio remains clean per instance. | [ ] |

---

## Sign-Off

- **AudioPluginHost:** Date / Build SHA / Tester: `____________________`
- **Carla / REAPER Linux:** Date / Build SHA / Tester: `____________________`
