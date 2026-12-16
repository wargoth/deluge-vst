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
| 2 | **UI Open, Hardware Skin & Resize (WSLg)** | Open both plugin editors; verify permanent walnut side cheeks on both `DelugeSynth` and `DelugeFX`; drag corner resizer across `680x440`..`1920x1200` (Synth, default `1160x740`) and `660x400`..`1920x1200` (FX, default `1080x640`); switch all 5 Synth tabs (`SYNTH \| MATRIX \| FX \| ARP \| GLB`) and inspect `DelugeFX` red 7-seg readout + `POST LEVEL` & `PAN` Gold Encoders. | Pure 2D software UI renders crisply with permanent walnut cheeks; resizing (including viewport scroll fallback at min size) and tab switching never freeze X11/Wayland or clip controls. | [ ] |
| 3 | **XML Preset Load / Paste / Drag-Drop & 6-Op DX7 Scope** | In `DelugeSynth`, load fixtures from `tests/fixtures/` (`va_subtractive_lead.xml`, `fm_bass.xml`, `ringmod_bell.xml`, `dx7_epiano.xml`, `missing_sample_patch.xml`) via **Load XML**, **Paste XML**, and window-wide `.xml` drag-and-drop. On `dx7_epiano.xml`, inspect the 6-Op `DX7` scope (`FmCore::algorithms[32]`, OP1–OP6 toggles), `AMP MOD` label, dimmed `WAVE`, then toggle `synth_mode` to `FM` and back. | Patch name, firmware badge, and SynthMode badge update; `DX7` shows algorithm routing, `AMP MOD`, and dimmed `WAVE` (`FM` mode shows FM override badge); `missing_sample_patch.xml` shows non-blocking warning banner and does not crash. | [ ] |
| 4 | **Playback, Meters, Mod Drag-Drop & Matrix Grid** | Play chords/notes via virtual MIDI keyboard; drag inline `ENV 1–4`, `LFO 1–4`, `EXPRESSION` (`VEL`/`NOTE`/`AT`/`X`/`Y`/`RND`/`SC`), and `SC` mod pills onto knobs, drag knob `[1][2][3]` badges to scale depth, right-click/Alt-click badge to remove, and test the `MATRIX` 15×8 RGB pad grid (click, Shift-click flip, `CLR`); hold Sustain (CC64) and pitch bend. | Audible polyphonic audio; voice counter, 7-seg readout, and stereo LED meters respond; knob mod arcs/badges and 15×8 Matrix RGB pads update smoothly with zero clicks or dropouts. | [ ] |
| 5 | **Synth -> FX Signal Chain & 2×5 10-Stage Rack Parity** | Wire `MIDI Input -> DelugeSynth.vst3 -> DelugeFX.vst3 -> Audio Output`; compare `DelugeSynth` `FX` tab against `DelugeFX` (`1. DUAL FILTER` .. `10. SIDECHAIN DUCK`). | Neutral `DelugeFX` passes Synth audio at ~0 dB unity gain with working `OUT` LED meters; both editors display matching 2×5 10-stage signal chains, 10-stage live LEDs, and separated `COMPRESSOR` & `SIDECHAIN DUCK` cards. | [ ] |
| 6 | **Tempo Sync, Grain, Stutter, Reverb & 25-Param Arp** | Set host transport BPM (e.g. 90 & 140 BPM); enable tempo-synced `Delay` (`1/8` / `1/4`), switch `ModFX` to `Grain`, hold `STUTTER` (`HOLD` pad + `QUANTIZED`/`REVERSE`/`PING-PONG`), switch `Reverb Model` (`Freeverb`/`Mutable`/`Digital`); on Synth `ARP` tab enable `arp_mode`, edit the 16-step clickable `notePattern` sequencer, and adjust probability/ratchet/spread knobs. | Delay & Sidechain sync track host BPM; Grain/Stutter/Reverb switch without clicks or crashes; 25-param Community Firmware `ARP` tab and 16-step `notePattern` sequencer drive live arpeggio output. | [ ] |
| 7 | **Project Save & Recall** | Tweak parameters and load a non-default XML patch in `DelugeSynth` and custom FX settings in `DelugeFX`; save host project/graph, quit host, relaunch host, and reopen project. | Exact patch XML, knob positions, Reverb model, and sonic output are recalled identically. | [ ] |
| 8 | **Multi-Instance Isolation** | Instantiate 2+ simultaneous `DelugeSynth.vst3` plugins with distinct patches (e.g. `dx7_epiano.xml` and `va_subtractive_lead.xml`) and 2 `DelugeFX.vst3` instances; play both simultaneously. | Zero cross-talk, shared-buffer corruption, or crashes; audio remains clean per instance. | [ ] |

---

## Sign-Off

- **AudioPluginHost:** Date / Build SHA / Tester: `____________________`
- **Carla / REAPER Linux:** Date / Build SHA / Tester: `____________________`
