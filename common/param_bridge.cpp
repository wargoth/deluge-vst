#include "common/param_bridge.h"

#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "model/model_stack.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace deluge::vst {

namespace params = deluge::modulation::params;

namespace {

constexpr float kDirtyEpsilon = 1e-6f;

const juce::StringArray kSynthModeChoices{"Subtractive", "FM", "RingMod"};
const juce::StringArray kPolyphonyChoices{"Auto", "Poly", "Mono", "Legato", "Choke"};
const juce::StringArray kOscTypeChoices{
    "Sine", "Triangle", "Square", "Analog Square", "Saw", "Analog Saw", "Wavetable", "Sample", "DX7",
};
const juce::StringArray kLpfModeChoices{"12dB", "24dB", "24dB Drive", "SVF Band", "SVF Notch", "Off"};
const juce::StringArray kHpfModeChoices{"SVF Band", "SVF Notch", "HP Ladder", "Off"};
const juce::StringArray kFilterRouteChoices{"High -> Low", "Low -> High", "Parallel"};
const juce::StringArray kModFxTypeChoices{
    "Off", "Flanger", "Chorus", "Phaser", "Stereo Chorus", "Warble", "Dimension", "Grain",
};
const juce::StringArray kReverbModelChoices{"Freeverb", "Mutable", "Digital"};
const juce::StringArray kLfoTypeChoices{"Sine", "Triangle", "Square", "Saw", "S&H", "Random Walk", "Warbler"};
const juce::StringArray kSyncTypeChoices{"Even", "Triplet", "Dotted"};
const juce::StringArray kSyncLevelChoices{
    "Off", "2 Bars", "Whole", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64", "1/128",
};
const juce::StringArray kArpModeChoices{"Off", "Arp"};
const juce::StringArray kArpNoteModeChoices{
    "Up", "Down", "Up/Down", "Random", "Walk 1", "Walk 2", "Walk 3", "As Played", "Pattern",
};
const juce::StringArray kArpOctaveModeChoices{"Up", "Down", "Up/Down", "Alternate", "Random"};
const juce::StringArray kArpMpeVelocityChoices{"Off", "Aftertouch", "MPE Y"};

int lpfModeToChoiceIndex(FilterMode mode) noexcept {
	switch (mode) {
	case FilterMode::TRANSISTOR_12DB:
		return 0;
	case FilterMode::TRANSISTOR_24DB:
		return 1;
	case FilterMode::TRANSISTOR_24DB_DRIVE:
		return 2;
	case FilterMode::SVF_BAND:
		return 3;
	case FilterMode::SVF_NOTCH:
		return 4;
	case FilterMode::OFF:
	default:
		return 5;
	}
}

FilterMode choiceIndexToLpfMode(int idx) noexcept {
	switch (idx) {
	case 0:
		return FilterMode::TRANSISTOR_12DB;
	case 1:
		return FilterMode::TRANSISTOR_24DB;
	case 2:
		return FilterMode::TRANSISTOR_24DB_DRIVE;
	case 3:
		return FilterMode::SVF_BAND;
	case 4:
		return FilterMode::SVF_NOTCH;
	default:
		return FilterMode::OFF;
	}
}

int hpfModeToChoiceIndex(FilterMode mode) noexcept {
	switch (mode) {
	case FilterMode::SVF_BAND:
		return 0;
	case FilterMode::SVF_NOTCH:
		return 1;
	case FilterMode::HPLADDER:
		return 2;
	case FilterMode::OFF:
	default:
		return 3;
	}
}

FilterMode choiceIndexToHpfMode(int idx) noexcept {
	switch (idx) {
	case 0:
		return FilterMode::SVF_BAND;
	case 1:
		return FilterMode::SVF_NOTCH;
	case 2:
		return FilterMode::HPLADDER;
	default:
		return FilterMode::OFF;
	}
}

int syncTypeToIndex(SyncType t) noexcept {
	switch (t) {
	case SYNC_TYPE_TRIPLET:
		return 1;
	case SYNC_TYPE_DOTTED:
		return 2;
	case SYNC_TYPE_EVEN:
	default:
		return 0;
	}
}

SyncType indexToSyncType(int idx) noexcept {
	switch (idx) {
	case 1:
		return SYNC_TYPE_TRIPLET;
	case 2:
		return SYNC_TYPE_DOTTED;
	default:
		return SYNC_TYPE_EVEN;
	}
}

int arpMpeToIndex(ArpMpeModSource src) noexcept {
	switch (src) {
	case ArpMpeModSource::OFF:
		return 0;
	case ArpMpeModSource::AFTERTOUCH:
		return 1;
	case ArpMpeModSource::MPE_Y:
		return 2;
	}
	return 0;
}

ArpMpeModSource indexToArpMpe(int idx) noexcept {
	switch (idx) {
	case 1:
		return ArpMpeModSource::AFTERTOUCH;
	case 2:
		return ArpMpeModSource::MPE_Y;
	case 0:
	default:
		return ArpMpeModSource::OFF;
	}
}

int oscTypeToChoiceIndex(OscType t) noexcept {
	const int raw = static_cast<int>(t);
	return std::clamp(raw, 0, kOscTypeChoices.size() - 1);
}

OscType choiceIndexToOscType(int idx) noexcept {
	return static_cast<OscType>(std::clamp(idx, 0, kOscTypeChoices.size() - 1));
}

void setPatchedParamDirect(VstSound& sound, ParamManagerForTimeline& pm, Song& song, int32_t paramId,
                           int32_t newValue) {
	auto* patched = pm.getPatchedParamSet();
	auto* summary = pm.getPatchedParamSetSummary();
	const int32_t oldValue = patched->getValue(paramId);
	if (oldValue == newValue) {
		return;
	}
	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
	auto* msParam = ms->addParam(patched, summary, paramId, &patched->params[paramId]);
	patched->params[paramId].setCurrentValueWithNoReversionOrRecording(msParam, newValue);
}

void setUnpatchedParamDirect(ModControllableAudio& target, ParamManagerForTimeline& pm, Song& song, int32_t paramId,
                             int32_t newValue) {
	auto* unpatched = pm.getUnpatchedParamSet();
	auto* summary = pm.getUnpatchedParamSetSummary();
	const int32_t oldValue = unpatched->getValue(paramId);
	if (oldValue == newValue) {
		return;
	}
	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &target, nullptr, &pm);
	auto* msParam = ms->addParam(unpatched, summary, paramId, &unpatched->params[paramId]);
	unpatched->params[paramId].setCurrentValueWithNoReversionOrRecording(msParam, newValue);
}

void addNormParam(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& out, const char* id, const char* name,
                  float defaultVal, bool bipolar = false) {
	const float minV = bipolar ? -1.0f : 0.0f;
	out.push_back(std::make_unique<juce::AudioParameterFloat>(
	    juce::ParameterID{id, 1}, name, juce::NormalisableRange<float>(minV, 1.0f, 0.0f), defaultVal));
}

void addIntParam(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& out, const char* id, const char* name,
                 int minV, int maxV, int defaultVal) {
	out.push_back(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{id, 1}, name, minV, maxV, defaultVal));
}

void addChoiceParam(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& out, const char* id, const char* name,
                    const juce::StringArray& choices, int defaultIdx) {
	out.push_back(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, name, choices, defaultIdx));
}

void addBoolParam(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& out, const char* id, const char* name,
                  bool defaultVal) {
	out.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id, 1}, name, defaultVal));
}

} // namespace

// ============================================================================
// SynthParamBridge
// ============================================================================

const std::vector<ParamDescriptorMeta>& SynthParamBridge::getParamDescriptors() {
	static const std::vector<ParamDescriptorMeta> kDescriptors = {
	    // Osc & Mix
	    {"synth_mode", "Synth Mode", "Osc & Mix", ParamControlKind::ComboChoice},
	    {"polyphony", "Polyphony", "Osc & Mix", ParamControlKind::ComboChoice},
	    {"osc1_type", "Osc 1 Type", "Osc & Mix", ParamControlKind::ComboChoice},
	    {"osc1_vol", "Osc 1 Vol", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc1_pw", "Osc 1 PW", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc1_wave", "Osc 1 Wave", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc1_transpose", "Osc 1 Semi", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc1_cents", "Osc 1 Cents", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc2_type", "Osc 2 Type", "Osc & Mix", ParamControlKind::ComboChoice},
	    {"osc2_vol", "Osc 2 Vol", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc2_pw", "Osc 2 PW", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc2_wave", "Osc 2 Wave", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc2_transpose", "Osc 2 Semi", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc2_cents", "Osc 2 Cents", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"osc_sync", "Osc Sync", "Osc & Mix", ParamControlKind::ToggleBool},
	    {"noise_vol", "Noise", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"unison_num", "Unison", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"unison_detune", "Detune", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"unison_spread", "Spread", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mod1_vol", "FM Mod 1 Amt", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mod1_fb", "FM Mod 1 FB", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mod2_vol", "FM Mod 2 Amt", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mod2_fb", "FM Mod 2 FB", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"car1_fb", "Car 1 FB", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"car2_fb", "Car 2 FB", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mod2_to_mod1", "Mod2->Mod1", "Osc & Mix", ParamControlKind::ToggleBool},
	    {"volume", "Volume", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"pan", "Pan", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"pitch", "Master Pitch", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"portamento", "Glide", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"wavefold", "Wavefold", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"clipping", "Saturation", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"output_trim", "Output Trim", "Osc & Mix", ParamControlKind::RotaryFloat},
	    {"mpe_enabled", "MPE Mode", "Osc & Mix", ParamControlKind::ToggleBool},

	    // Filter & Env
	    {"lpf_mode", "LPF Mode", "Filter & Env", ParamControlKind::ComboChoice},
	    {"lpf_freq", "LPF Freq", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"lpf_res", "LPF Res", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"lpf_morph", "LPF Morph", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"hpf_mode", "HPF Mode", "Filter & Env", ParamControlKind::ComboChoice},
	    {"hpf_freq", "HPF Freq", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"hpf_res", "HPF Res", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"hpf_morph", "HPF Morph", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"filter_route", "Filter Route", "Filter & Env", ParamControlKind::ComboChoice},
	    {"env1_attack", "Env1 Attack", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env1_decay", "Env1 Decay", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env1_sustain", "Env1 Sustain", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env1_release", "Env1 Release", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env2_attack", "Env2 Attack", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env2_decay", "Env2 Decay", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env2_sustain", "Env2 Sustain", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env2_release", "Env2 Release", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env3_attack", "Env3 Attack", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env3_decay", "Env3 Decay", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env3_sustain", "Env3 Sustain", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env3_release", "Env3 Release", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env4_attack", "Env4 Attack", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env4_decay", "Env4 Decay", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env4_sustain", "Env4 Sustain", "Filter & Env", ParamControlKind::RotaryFloat},
	    {"env4_release", "Env4 Release", "Filter & Env", ParamControlKind::RotaryFloat},

	    // LFO & Arp
	    {"lfo1_type", "LFO1 Shape", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo1_rate", "LFO1 Rate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"lfo1_sync", "LFO1 Sync", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo1_sync_type", "LFO1 Type", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo2_type", "LFO2 Shape", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo2_rate", "LFO2 Rate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"lfo3_type", "LFO3 Shape", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo3_rate", "LFO3 Rate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"lfo4_type", "LFO4 Shape", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"lfo4_rate", "LFO4 Rate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_bypass", "Arp Bypass", "LFO & Arp", ParamControlKind::ToggleBool},
	    {"arp_mode", "Arp Mode", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_note_mode", "Arp Pattern", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_oct_mode", "Arp Oct Mode", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_octaves", "Arp Octaves", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_rate", "Arp Rate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_gate", "Arp Gate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_sync", "Arp Sync", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_sync_type", "Arp Sync Type", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_rhythm", "Arp Rhythm", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_sequence_length", "Arp Seq Length", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_chord_polyphony", "Arp Chord Poly", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_ratchet_amount", "Arp Ratchet Amt", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_step_repeat", "Arp Step Repeat", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_mpe_velocity", "Arp MPE Velocity", "LFO & Arp", ParamControlKind::ComboChoice},
	    {"arp_randomizer_lock", "Arp Rand Lock", "LFO & Arp", ParamControlKind::ToggleBool},
	    {"arp_note_prob", "Arp Note Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_bass_prob", "Arp Bass Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_swap_prob", "Arp Swap Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_glide_prob", "Arp Glide Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_reverse_prob", "Arp Reverse Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_chord_prob", "Arp Chord Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_ratchet_prob", "Arp Ratchet Prob", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_spread_velocity", "Arp Spread Vel", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_spread_gate", "Arp Spread Gate", "LFO & Arp", ParamControlKind::RotaryFloat},
	    {"arp_spread_octave", "Arp Spread Oct", "LFO & Arp", ParamControlKind::RotaryFloat},

	    // FX & Reverb
	    {"modfx_type", "ModFX Type", "FX & Reverb", ParamControlKind::ComboChoice},
	    {"modfx_rate", "ModFX Rate", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"modfx_depth", "ModFX Depth", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"modfx_feedback", "ModFX Feedback", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"modfx_offset", "ModFX Offset", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"delay_rate", "Delay Rate", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"delay_feedback", "Delay Feedback", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"delay_pingpong", "Delay PingPong", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"delay_analog", "Delay Analog", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"delay_sync", "Delay Sync", "FX & Reverb", ParamControlKind::ComboChoice},
	    {"delay_sync_type", "Delay Sync Type", "FX & Reverb", ParamControlKind::ComboChoice},
	    {"reverb_model", "Reverb Model", "FX & Reverb", ParamControlKind::ComboChoice},
	    {"reverb_amount", "Reverb Send", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"reverb_room", "Reverb Room", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"reverb_damp", "Reverb Damp", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"reverb_width", "Reverb Width", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"reverb_hpf", "Reverb HPF", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"reverb_lpf", "Reverb LPF", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"srr", "Sample Rate Red", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"bitcrush", "Bitcrush", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"bass", "EQ Bass", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"bass_freq", "EQ Bass Freq", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"treble", "EQ Treble", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"treble_freq", "EQ Treble Freq", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"stutter_rate", "Stutter Rate", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"stutter_trig", "Stutter Hold", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"stutter_quantized", "Stutter Quantized", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"stutter_reverse", "Stutter Reverse", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"stutter_pingpong", "Stutter PingPong", "FX & Reverb", ParamControlKind::ToggleBool},
	    {"comp_thresh", "Comp Thresh", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"comp_ratio", "Comp Ratio", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"comp_attack", "Comp Attack", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"comp_release", "Comp Release", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"comp_hpf", "Comp HPF", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"comp_blend", "Comp Blend", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"sidechain_duck", "Sidechain Duck", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"sidechain_shape", "Sidechain Shape", "FX & Reverb", ParamControlKind::RotaryFloat},
	    {"sidechain_sync", "Sidechain Sync", "FX & Reverb", ParamControlKind::ComboChoice},
	    {"sidechain_sync_type", "Sidechain Sync Type", "FX & Reverb", ParamControlKind::ComboChoice},
	};
	return kDescriptors;
}

juce::AudioProcessorValueTreeState::ParameterLayout SynthParamBridge::createParameterLayout() {
	std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
	p.reserve(136);

	addChoiceParam(p, "synth_mode", "Synth Mode", kSynthModeChoices, 0);
	addChoiceParam(p, "polyphony", "Polyphony", kPolyphonyChoices, 1);
	addChoiceParam(p, "osc1_type", "Osc 1 Type", kOscTypeChoices, 4);
	addNormParam(p, "osc1_vol", "Osc 1 Volume", 1.0f);
	addNormParam(p, "osc1_pw", "Osc 1 PW", 0.5f);
	addNormParam(p, "osc1_wave", "Osc 1 Wave Index", 0.5f);
	addIntParam(p, "osc1_transpose", "Osc 1 Transpose", -48, 48, 0);
	addIntParam(p, "osc1_cents", "Osc 1 Cents", -50, 50, 0);

	addChoiceParam(p, "osc2_type", "Osc 2 Type", kOscTypeChoices, 2);
	addNormParam(p, "osc2_vol", "Osc 2 Volume", 0.78f);
	addNormParam(p, "osc2_pw", "Osc 2 PW", 0.5f);
	addNormParam(p, "osc2_wave", "Osc 2 Wave Index", 0.5f);
	addIntParam(p, "osc2_transpose", "Osc 2 Transpose", -48, 48, -12);
	addIntParam(p, "osc2_cents", "Osc 2 Cents", -50, 50, 0);

	addBoolParam(p, "osc_sync", "Oscillator Sync", false);
	addNormParam(p, "noise_vol", "Noise Volume", 0.0f);
	addIntParam(p, "unison_num", "Unison Voices", 1, 8, 1);
	addIntParam(p, "unison_detune", "Unison Detune", 0, 50, 8);
	addIntParam(p, "unison_spread", "Unison Spread", 0, 50, 0);

	addNormParam(p, "mod1_vol", "FM Mod 1 Amount", 0.0f);
	addNormParam(p, "mod1_fb", "FM Mod 1 Feedback", 0.0f);
	addNormParam(p, "mod2_vol", "FM Mod 2 Amount", 0.0f);
	addNormParam(p, "mod2_fb", "FM Mod 2 Feedback", 0.0f);
	addNormParam(p, "car1_fb", "Carrier 1 Feedback", 0.0f);
	addNormParam(p, "car2_fb", "Carrier 2 Feedback", 0.0f);
	addBoolParam(p, "mod2_to_mod1", "FM Mod2 -> Mod1", false);

	addNormParam(p, "volume", "Sound Volume", 0.8125f);
	addNormParam(p, "pan", "Pan", 0.0f, true);
	addNormParam(p, "pitch", "Master Pitch", 0.5f);
	addNormParam(p, "portamento", "Portamento", 0.0f);
	addNormParam(p, "wavefold", "Wavefold", 0.0f);
	addIntParam(p, "clipping", "Saturation", 0, 15, 0);
	p.push_back(std::make_unique<juce::AudioParameterFloat>(
	    juce::ParameterID{"output_trim", 1}, "Output Trim (dB)", juce::NormalisableRange<float>(-24.0f, 12.0f, 0.0f),
	    0.0f));
	addBoolParam(p, "mpe_enabled", "MPE Mode", false);

	addChoiceParam(p, "lpf_mode", "LPF Mode", kLpfModeChoices, 1);
	addNormParam(p, "lpf_freq", "LPF Frequency", 0.65f);
	addNormParam(p, "lpf_res", "LPF Resonance", 0.1f);
	addNormParam(p, "lpf_morph", "LPF Morph / Drive", 0.0f);
	addChoiceParam(p, "hpf_mode", "HPF Mode", kHpfModeChoices, 2);
	addNormParam(p, "hpf_freq", "HPF Frequency", 0.0f);
	addNormParam(p, "hpf_res", "HPF Resonance", 0.0f);
	addNormParam(p, "hpf_morph", "HPF Morph / FM", 0.0f);
	addChoiceParam(p, "filter_route", "Filter Routing", kFilterRouteChoices, 0);

	addNormParam(p, "env1_attack", "Env 1 Attack", 0.0f);
	addNormParam(p, "env1_decay", "Env 1 Decay", 0.9f);
	addNormParam(p, "env1_sustain", "Env 1 Sustain", 1.0f);
	addNormParam(p, "env1_release", "Env 1 Release", 0.04f);

	addNormParam(p, "env2_attack", "Env 2 Attack", 0.14f);
	addNormParam(p, "env2_decay", "Env 2 Decay", 0.14f);
	addNormParam(p, "env2_sustain", "Env 2 Sustain", 0.5f);
	addNormParam(p, "env2_release", "Env 2 Release", 0.9f);

	addNormParam(p, "env3_attack", "Env 3 Attack", 0.0f);
	addNormParam(p, "env3_decay", "Env 3 Decay", 0.0f);
	addNormParam(p, "env3_sustain", "Env 3 Sustain", 1.0f);
	addNormParam(p, "env3_release", "Env 3 Release", 0.0f);

	addNormParam(p, "env4_attack", "Env 4 Attack", 0.0f);
	addNormParam(p, "env4_decay", "Env 4 Decay", 0.0f);
	addNormParam(p, "env4_sustain", "Env 4 Sustain", 1.0f);
	addNormParam(p, "env4_release", "Env 4 Release", 0.0f);

	addChoiceParam(p, "lfo1_type", "LFO 1 Shape", kLfoTypeChoices, 1);
	addNormParam(p, "lfo1_rate", "LFO 1 Rate", 0.6f);
	addChoiceParam(p, "lfo1_sync", "LFO 1 Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "lfo1_sync_type", "LFO 1 Sync Type", kSyncTypeChoices, 0);
	addChoiceParam(p, "lfo2_type", "LFO 2 Shape", kLfoTypeChoices, 1);
	addNormParam(p, "lfo2_rate", "LFO 2 Rate", 0.5f);
	addChoiceParam(p, "lfo3_type", "LFO 3 Shape", kLfoTypeChoices, 1);
	addNormParam(p, "lfo3_rate", "LFO 3 Rate", 0.6f);
	addChoiceParam(p, "lfo4_type", "LFO 4 Shape", kLfoTypeChoices, 1);
	addNormParam(p, "lfo4_rate", "LFO 4 Rate", 0.5f);

	addBoolParam(p, "arp_bypass", "Arp Bypass", false);
	addChoiceParam(p, "arp_mode", "Arp Mode", kArpModeChoices, 0);
	addChoiceParam(p, "arp_note_mode", "Arp Note Mode", kArpNoteModeChoices, 0);
	addChoiceParam(p, "arp_oct_mode", "Arp Octave Mode", kArpOctaveModeChoices, 0);
	addIntParam(p, "arp_octaves", "Arp Octaves", 1, 8, 2);
	addNormParam(p, "arp_rate", "Arp Rate", 0.5f);
	addNormParam(p, "arp_gate", "Arp Gate", 0.5f);
	addChoiceParam(p, "arp_sync", "Arp Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "arp_sync_type", "Arp Sync Type", kSyncTypeChoices, 0);
	addNormParam(p, "arp_rhythm", "Arp Rhythm", 0.0f);
	addNormParam(p, "arp_sequence_length", "Arp Seq Length", 0.0f);
	addNormParam(p, "arp_chord_polyphony", "Arp Chord Polyphony", 0.0f);
	addNormParam(p, "arp_ratchet_amount", "Arp Ratchet Amount", 0.0f);
	addIntParam(p, "arp_step_repeat", "Arp Step Repeat", 1, 8, 1);
	addChoiceParam(p, "arp_mpe_velocity", "Arp MPE Velocity", kArpMpeVelocityChoices, 0);
	addBoolParam(p, "arp_randomizer_lock", "Arp Randomizer Lock", false);
	addNormParam(p, "arp_note_prob", "Arp Note Probability", 1.0f);
	addNormParam(p, "arp_bass_prob", "Arp Bass Probability", 0.0f);
	addNormParam(p, "arp_swap_prob", "Arp Swap Probability", 0.0f);
	addNormParam(p, "arp_glide_prob", "Arp Glide Probability", 0.0f);
	addNormParam(p, "arp_reverse_prob", "Arp Reverse Probability", 0.0f);
	addNormParam(p, "arp_chord_prob", "Arp Chord Probability", 0.0f);
	addNormParam(p, "arp_ratchet_prob", "Arp Ratchet Probability", 0.0f);
	addNormParam(p, "arp_spread_velocity", "Arp Spread Velocity", 0.0f);
	addNormParam(p, "arp_spread_gate", "Arp Spread Gate", 0.0f);
	addNormParam(p, "arp_spread_octave", "Arp Spread Octave", 0.0f);

	addChoiceParam(p, "modfx_type", "ModFX Type", kModFxTypeChoices, 0);
	addNormParam(p, "modfx_rate", "ModFX Rate", 0.5f);
	addNormParam(p, "modfx_depth", "ModFX Depth", 0.5f);
	addNormParam(p, "modfx_feedback", "ModFX Feedback", 0.5f);
	addNormParam(p, "modfx_offset", "ModFX Offset", 0.5f);

	addNormParam(p, "delay_rate", "Delay Rate", 0.5f);
	addNormParam(p, "delay_feedback", "Delay Feedback", 0.0f);
	addBoolParam(p, "delay_pingpong", "Delay Ping-Pong", true);
	addBoolParam(p, "delay_analog", "Delay Analog", false);
	addChoiceParam(p, "delay_sync", "Delay Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "delay_sync_type", "Delay Sync Type", kSyncTypeChoices, 0);

	addChoiceParam(p, "reverb_model", "Reverb Model", kReverbModelChoices, 1);
	addNormParam(p, "reverb_amount", "Reverb Amount", 0.0f);
	addNormParam(p, "reverb_room", "Reverb Room Size", 0.6f);
	addNormParam(p, "reverb_damp", "Reverb Damping", 0.72f);
	addNormParam(p, "reverb_width", "Reverb Width", 1.0f);
	addNormParam(p, "reverb_hpf", "Reverb HPF", 0.0f);
	addNormParam(p, "reverb_lpf", "Reverb LPF", 1.0f);

	addNormParam(p, "srr", "Sample Rate Reduction", 0.0f);
	addNormParam(p, "bitcrush", "Bitcrushing", 0.0f);
	addNormParam(p, "bass", "EQ Bass", 0.0f, true);
	addNormParam(p, "bass_freq", "EQ Bass Freq", 0.5f);
	addNormParam(p, "treble", "EQ Treble", 0.0f, true);
	addNormParam(p, "treble_freq", "EQ Treble Freq", 0.5f);
	addNormParam(p, "stutter_rate", "Stutter Rate", 0.5f);
	addBoolParam(p, "stutter_trig", "Stutter Hold", false);
	addBoolParam(p, "stutter_quantized", "Stutter Quantized", true);
	addBoolParam(p, "stutter_reverse", "Stutter Reverse", false);
	addBoolParam(p, "stutter_pingpong", "Stutter Ping-Pong", false);
	addNormParam(p, "comp_thresh", "Compressor Threshold", 0.0f);
	addNormParam(p, "comp_ratio", "Compressor Ratio", 0.5f);
	addNormParam(p, "comp_attack", "Compressor Attack", 0.04f);
	addNormParam(p, "comp_release", "Compressor Release", 0.04f);
	addNormParam(p, "comp_hpf", "Compressor SC HPF", 0.0f);
	addNormParam(p, "comp_blend", "Compressor Blend", 1.0f);
	addNormParam(p, "sidechain_duck", "Sidechain Duck Amount", 0.0f);
	addNormParam(p, "sidechain_shape", "Sidechain Shape", 0.36f);
	addChoiceParam(p, "sidechain_sync", "Sidechain Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "sidechain_sync_type", "Sidechain Sync Type", kSyncTypeChoices, 0);

	return {p.begin(), p.end()};
}

void SynthParamBridge::bind(juce::AudioProcessorValueTreeState& apvts) {
	params_.clear();
	const auto& descs = getParamDescriptors();
	params_.reserve(descs.size());

	struct Mapping {
		const char* id;
		bool isPatched;
		bool isUnpatched;
		int32_t engineId;
		bool bipolarSigned;
	};
	static constexpr Mapping kParamMap[] = {
	    {"osc1_vol", true, false, params::LOCAL_OSC_A_VOLUME, false},
	    {"osc1_pw", true, false, params::LOCAL_OSC_A_PHASE_WIDTH, false},
	    {"osc1_wave", true, false, params::LOCAL_OSC_A_WAVE_INDEX, false},
	    {"osc2_vol", true, false, params::LOCAL_OSC_B_VOLUME, false},
	    {"osc2_pw", true, false, params::LOCAL_OSC_B_PHASE_WIDTH, false},
	    {"osc2_wave", true, false, params::LOCAL_OSC_B_WAVE_INDEX, false},
	    {"noise_vol", true, false, params::LOCAL_NOISE_VOLUME, false},
	    {"mod1_vol", true, false, params::LOCAL_MODULATOR_0_VOLUME, false},
	    {"mod1_fb", true, false, params::LOCAL_MODULATOR_0_FEEDBACK, false},
	    {"mod2_vol", true, false, params::LOCAL_MODULATOR_1_VOLUME, false},
	    {"mod2_fb", true, false, params::LOCAL_MODULATOR_1_FEEDBACK, false},
	    {"car1_fb", true, false, params::LOCAL_CARRIER_0_FEEDBACK, false},
	    {"car2_fb", true, false, params::LOCAL_CARRIER_1_FEEDBACK, false},
	    {"volume", true, false, params::GLOBAL_VOLUME_POST_FX, false},
	    {"pan", true, false, params::LOCAL_PAN, true},
	    {"pitch", true, false, params::LOCAL_PITCH_ADJUST, false},
	    {"portamento", false, true, params::UNPATCHED_PORTAMENTO, false},
	    {"wavefold", true, false, params::LOCAL_FOLD, false},
	    {"lpf_freq", true, false, params::LOCAL_LPF_FREQ, false},
	    {"lpf_res", true, false, params::LOCAL_LPF_RESONANCE, false},
	    {"lpf_morph", true, false, params::LOCAL_LPF_MORPH, false},
	    {"hpf_freq", true, false, params::LOCAL_HPF_FREQ, false},
	    {"hpf_res", true, false, params::LOCAL_HPF_RESONANCE, false},
	    {"hpf_morph", true, false, params::LOCAL_HPF_MORPH, false},
	    {"env1_attack", true, false, params::LOCAL_ENV_0_ATTACK, false},
	    {"env1_decay", true, false, params::LOCAL_ENV_0_DECAY, false},
	    {"env1_sustain", true, false, params::LOCAL_ENV_0_SUSTAIN, false},
	    {"env1_release", true, false, params::LOCAL_ENV_0_RELEASE, false},
	    {"env2_attack", true, false, params::LOCAL_ENV_1_ATTACK, false},
	    {"env2_decay", true, false, params::LOCAL_ENV_1_DECAY, false},
	    {"env2_sustain", true, false, params::LOCAL_ENV_1_SUSTAIN, false},
	    {"env2_release", true, false, params::LOCAL_ENV_1_RELEASE, false},
	    {"env3_attack", true, false, params::LOCAL_ENV_2_ATTACK, false},
	    {"env3_decay", true, false, params::LOCAL_ENV_2_DECAY, false},
	    {"env3_sustain", true, false, params::LOCAL_ENV_2_SUSTAIN, false},
	    {"env3_release", true, false, params::LOCAL_ENV_2_RELEASE, false},
	    {"env4_attack", true, false, params::LOCAL_ENV_3_ATTACK, false},
	    {"env4_decay", true, false, params::LOCAL_ENV_3_DECAY, false},
	    {"env4_sustain", true, false, params::LOCAL_ENV_3_SUSTAIN, false},
	    {"env4_release", true, false, params::LOCAL_ENV_3_RELEASE, false},
	    {"lfo1_rate", true, false, params::GLOBAL_LFO_FREQ_1, false},
	    {"lfo2_rate", true, false, params::LOCAL_LFO_LOCAL_FREQ_1, false},
	    {"lfo3_rate", true, false, params::GLOBAL_LFO_FREQ_2, false},
	    {"lfo4_rate", true, false, params::LOCAL_LFO_LOCAL_FREQ_2, false},
	    {"arp_rate", true, false, params::GLOBAL_ARP_RATE, false},
	    {"arp_gate", false, true, params::UNPATCHED_ARP_GATE, false},
	    {"arp_rhythm", false, true, params::UNPATCHED_ARP_RHYTHM, false},
	    {"arp_sequence_length", false, true, params::UNPATCHED_ARP_SEQUENCE_LENGTH, false},
	    {"arp_chord_polyphony", false, true, params::UNPATCHED_ARP_CHORD_POLYPHONY, false},
	    {"arp_ratchet_amount", false, true, params::UNPATCHED_ARP_RATCHET_AMOUNT, false},
	    {"arp_note_prob", false, true, params::UNPATCHED_NOTE_PROBABILITY, false},
	    {"arp_bass_prob", false, true, params::UNPATCHED_ARP_BASS_PROBABILITY, false},
	    {"arp_swap_prob", false, true, params::UNPATCHED_ARP_SWAP_PROBABILITY, false},
	    {"arp_glide_prob", false, true, params::UNPATCHED_ARP_GLIDE_PROBABILITY, false},
	    {"arp_reverse_prob", false, true, params::UNPATCHED_REVERSE_PROBABILITY, false},
	    {"arp_chord_prob", false, true, params::UNPATCHED_ARP_CHORD_PROBABILITY, false},
	    {"arp_ratchet_prob", false, true, params::UNPATCHED_ARP_RATCHET_PROBABILITY, false},
	    {"arp_spread_velocity", false, true, params::UNPATCHED_SPREAD_VELOCITY, false},
	    {"arp_spread_gate", false, true, params::UNPATCHED_ARP_SPREAD_GATE, false},
	    {"arp_spread_octave", false, true, params::UNPATCHED_ARP_SPREAD_OCTAVE, false},
	    {"modfx_rate", true, false, params::GLOBAL_MOD_FX_RATE, false},
	    {"modfx_depth", true, false, params::GLOBAL_MOD_FX_DEPTH, false},
	    {"modfx_feedback", false, true, params::UNPATCHED_MOD_FX_FEEDBACK, false},
	    {"modfx_offset", false, true, params::UNPATCHED_MOD_FX_OFFSET, false},
	    {"delay_rate", true, false, params::GLOBAL_DELAY_RATE, false},
	    {"delay_feedback", true, false, params::GLOBAL_DELAY_FEEDBACK, false},
	    {"reverb_amount", true, false, params::GLOBAL_REVERB_AMOUNT, false},
	    {"srr", false, true, params::UNPATCHED_SAMPLE_RATE_REDUCTION, false},
	    {"bitcrush", false, true, params::UNPATCHED_BITCRUSHING, false},
	    {"bass", false, true, params::UNPATCHED_BASS, true},
	    {"bass_freq", false, true, params::UNPATCHED_BASS_FREQ, false},
	    {"treble", false, true, params::UNPATCHED_TREBLE, true},
	    {"treble_freq", false, true, params::UNPATCHED_TREBLE_FREQ, false},
	    {"stutter_rate", false, true, params::UNPATCHED_STUTTER_RATE, false},
	    {"sidechain_shape", false, true, params::UNPATCHED_SIDECHAIN_SHAPE, false},
	};

	for (const auto& d : descs) {
		BoundParam bp;
		bp.id = d.id;
		bp.rawValue = apvts.getRawParameterValue(d.id);
		bp.lastApplied = (bp.rawValue != nullptr) ? bp.rawValue->load(std::memory_order_relaxed) : 0.0f;
		bp.isDiscrete = (d.controlKind != ParamControlKind::RotaryFloat);
		for (const auto& m : kParamMap) {
			if (std::strcmp(d.id, m.id) == 0) {
				bp.isPatched = m.isPatched;
				bp.isUnpatched = m.isUnpatched;
				bp.engineParamId = m.engineId;
				bp.isBipolarSigned = m.bipolarSigned;
				break;
			}
		}
		params_.push_back(std::move(bp));
	}
	pendingPresetValues_ = std::vector<std::atomic<float>>(params_.size());
	for (std::size_t i = 0; i < params_.size(); ++i) {
		pendingPresetValues_[i].store(params_[i].lastApplied, std::memory_order_relaxed);
	}
}

void SynthParamBridge::applyDirtyParamsToEngine(VstSound& sound, ParamManagerForTimeline& pm, EngineContext& ctx,
                                                Song& song, bool& mpeEnabledOut, float& outputTrimDbOut,
                                                bool& arpBypassOut, bool& stutterTriggerOut) {
	bool ignored = false;
	applyDirtyParamsToEngine(sound, pm, ctx, song, mpeEnabledOut, outputTrimDbOut, arpBypassOut, stutterTriggerOut,
	                         ignored);
}

void SynthParamBridge::applyDirtyParamsToEngine(VstSound& sound, ParamManagerForTimeline& pm, EngineContext& ctx,
                                                Song& song, bool& mpeEnabledOut, float& outputTrimDbOut,
                                                bool& arpBypassOut, bool& stutterTriggerOut,
                                                bool& patchingInvalidatedOut) {
	patchingInvalidatedOut = false;
	const uint64_t targetGen = presetGeneration_.load(std::memory_order_acquire);
	const uint64_t syncedGen = syncedGeneration_.load(std::memory_order_acquire);
	if (isSyncingFromPreset_.load(std::memory_order_acquire) || syncedGen != targetGen) {
		return;
	}
	if (audioAcknowledgedGen_ != syncedGen) {
		for (std::size_t i = 0; i < params_.size(); ++i) {
			params_[i].lastApplied = pendingPresetValues_[i].load(std::memory_order_relaxed);
		}
		audioAcknowledgedGen_ = syncedGen;
	}

	// Update expectedLpfChoicePreSync_ / expectedHpfChoicePreSync_ when synth_mode changes;
	// if lpf_mode/hpf_mode were already iterated earlier in the loop, this still suppresses stale pre-sync
	// values on subsequent audio blocks until syncModeFiltersToApvtsOnMessageThread() updates rawValue.
	for (auto& bp : params_) {
		if (bp.rawValue == nullptr) {
			continue;
		}
		const float newVal = bp.rawValue->load(std::memory_order_relaxed);
		if (std::abs(newVal - bp.lastApplied) <= kDirtyEpsilon) {
			continue;
		}
		const int intVal = static_cast<int>(std::lround(newVal));
		const std::string_view id(bp.id);

		if (id == "lpf_mode") {
			if (expectedLpfChoicePreSync_ >= 0 && hasPendingModeSync() && intVal == expectedLpfChoicePreSync_) {
				continue;
			}
			expectedLpfChoicePreSync_ = -1;
			bp.lastApplied = newVal;
			const FilterMode nextMode = choiceIndexToLpfMode(intVal);
			if (sound.lpfMode != nextMode) {
				sound.lpfMode = nextMode;
				patchingInvalidatedOut = true;
			}
			continue;
		}
		if (id == "hpf_mode") {
			if (expectedHpfChoicePreSync_ >= 0 && hasPendingModeSync() && intVal == expectedHpfChoicePreSync_) {
				continue;
			}
			expectedHpfChoicePreSync_ = -1;
			bp.lastApplied = newVal;
			const FilterMode nextMode = choiceIndexToHpfMode(intVal);
			if (sound.hpfMode != nextMode) {
				sound.hpfMode = nextMode;
				patchingInvalidatedOut = true;
			}
			continue;
		}
		bp.lastApplied = newVal;

		if (bp.isPatched && bp.engineParamId >= 0) {
			const int32_t q = bp.isBipolarSigned ? signedNormalizedToQ31(newVal) : normalizedToQ31(newVal);
			if (bp.engineParamId == params::LOCAL_OSC_A_VOLUME || bp.engineParamId == params::LOCAL_OSC_B_VOLUME
			    || bp.engineParamId == params::LOCAL_NOISE_VOLUME
			    || bp.engineParamId == params::LOCAL_MODULATOR_0_VOLUME
			    || bp.engineParamId == params::LOCAL_MODULATOR_1_VOLUME
			    || bp.engineParamId == params::LOCAL_CARRIER_0_FEEDBACK
			    || bp.engineParamId == params::LOCAL_CARRIER_1_FEEDBACK
			    || bp.engineParamId == params::LOCAL_MODULATOR_0_FEEDBACK
			    || bp.engineParamId == params::LOCAL_MODULATOR_1_FEEDBACK) {
				auto* patched = pm.getPatchedParamSet();
				const bool hadBefore = patched->params[bp.engineParamId].containsSomething(-2147483648);
				setPatchedParamDirect(sound, pm, song, bp.engineParamId, q);
				const bool hasNow = patched->params[bp.engineParamId].containsSomething(-2147483648);
				if (hadBefore != hasNow) {
					patchingInvalidatedOut = true;
				}
			}
			else {
				setPatchedParamDirect(sound, pm, song, bp.engineParamId, q);
			}
			continue;
		}
		if (bp.isUnpatched && bp.engineParamId >= 0) {
			const int32_t q = bp.isBipolarSigned ? signedNormalizedToQ31(newVal) : normalizedToQ31(newVal);
			setUnpatchedParamDirect(sound, pm, song, bp.engineParamId, q);
			continue;
		}

		if (id == "synth_mode") {
			const auto mode = static_cast<SynthMode>(std::clamp(intVal, 0, kNumSynthModes - 1));
			if (sound.synthMode != mode) {
				sound.setSynthMode(mode, &song);
				// Sound::setSynthMode() toggles lpfMode / hpfMode when entering or leaving FM.
				// Never mutate APVTS rawValue (ParameterAdapter::unnormalisedValue) on the audio thread
				// (doing so suppresses APVTS::Listener & ValueTree needsUpdate flushing). Instead pack the new
				// filter choices into pendingModeState_ for message-thread setValueNotifyingHost(), and suppress
				// stale pre-sync APVTS values for lpf_mode/hpf_mode in applyDirtyParamsToEngine() until synced.
				const uint32_t lpfIdx = static_cast<uint32_t>(lpfModeToChoiceIndex(sound.lpfMode)) & 0xFFu;
				const uint32_t hpfIdx = static_cast<uint32_t>(hpfModeToChoiceIndex(sound.hpfMode)) & 0xFFu;
				for (auto& other : params_) {
					if (other.rawValue == nullptr) {
						continue;
					}
					if (other.id == "lpf_mode") {
						expectedLpfChoicePreSync_ = static_cast<int>(std::lround(other.rawValue->load(std::memory_order_relaxed)));
						other.lastApplied = static_cast<float>(lpfIdx);
					}
					else if (other.id == "hpf_mode") {
						expectedHpfChoicePreSync_ = static_cast<int>(std::lround(other.rawValue->load(std::memory_order_relaxed)));
						other.lastApplied = static_cast<float>(hpfIdx);
					}
				}
				modeSyncSeq_ = static_cast<uint16_t>((modeSyncSeq_ + 1u) & 0x7FFFu);
				const uint32_t packed = 0x80000000u | (static_cast<uint32_t>(modeSyncSeq_) << 16)
				                        | (hpfIdx << 8) | lpfIdx;
				pendingModeState_.store(packed, std::memory_order_release);
				ModelStackStorage msStorage;
				auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
				pm.getPatchCableSet()->setupPatching(
				    ms->addParamCollectionAndId(pm.getPatchCableSet(), pm.getPatchCableSetSummary(), 0));
				sound.patcher.performInitialPatching(sound, pm);
				sound.reassessRenderSkippingStatus(ms->addSoundFlags());
				patchingInvalidatedOut = true;
			}
		}
		else if (id == "polyphony") {
			sound.polyphonic = static_cast<PolyphonyMode>(std::clamp(intVal, 0, kNumPolyphonyModes - 1));
		}
		else if (id == "osc1_type") {
			// Unlike Source::setOscTypeRtSafe() (which clears mismatched ranges for non-preserving transitions),
			// keep loaded sample/wavetable `ranges` intact across osc-type toggles so toggling e.g. SAMPLE -> SAW -> SAMPLE
			// preserves the patch's sample/wavetable ranges without reallocating on the RT audio thread.
			const OscType t = choiceIndexToOscType(intVal);
			if (sound.sources[0].oscType != t) {
				sound.killAllVoices();
				if (t == OscType::SAMPLE || t == OscType::WAVETABLE) {
					// Never free or reallocate MultiRangeArray on the RT audio thread;
					// only switch to SAMPLE/WAVETABLE if ranges are already loaded for that type.
					const uint32_t expectedSize = (t == OscType::SAMPLE) ? sizeof(MultisampleRange) : sizeof(MultiWaveTableRange);
					if (sound.sources[0].ranges.getNumElements() > 0 && sound.sources[0].ranges.elementSize == expectedSize) {
						sound.sources[0].oscType = t;
						patchingInvalidatedOut = true;
					}
				}
				else if (t == OscType::DX7) {
					// DxPatch must be preallocated off-thread (e.g. VstSound / preset load); never allocate on RT.
					if (sound.sources[0].dxPatch != nullptr) {
						sound.sources[0].oscType = t;
						patchingInvalidatedOut = true;
					}
				}
				else {
					sound.sources[0].oscType = t;
					patchingInvalidatedOut = true;
				}
			}
		}
		else if (id == "osc2_type") {
			// Preserve loaded sample/wavetable `ranges` across osc-type toggles (same rationale as osc1_type).
			const OscType t = choiceIndexToOscType(intVal);
			if (sound.sources[1].oscType != t) {
				sound.killAllVoices();
				if (t == OscType::SAMPLE || t == OscType::WAVETABLE) {
					const uint32_t expectedSize = (t == OscType::SAMPLE) ? sizeof(MultisampleRange) : sizeof(MultiWaveTableRange);
					if (sound.sources[1].ranges.getNumElements() > 0 && sound.sources[1].ranges.elementSize == expectedSize) {
						sound.sources[1].oscType = t;
						patchingInvalidatedOut = true;
					}
				}
				else if (t == OscType::DX7) {
					if (sound.sources[1].dxPatch != nullptr) {
						sound.sources[1].oscType = t;
						patchingInvalidatedOut = true;
					}
				}
				else {
					sound.sources[1].oscType = t;
					patchingInvalidatedOut = true;
				}
			}
		}
		else if (id == "osc1_transpose") {
			sound.sources[0].transpose = static_cast<int16_t>(std::clamp(intVal, -48, 48));
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.recalculateAllVoicePhaseIncrements(ms->addSoundFlags());
		}
		else if (id == "osc2_transpose") {
			sound.sources[1].transpose = static_cast<int16_t>(std::clamp(intVal, -48, 48));
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.recalculateAllVoicePhaseIncrements(ms->addSoundFlags());
		}
		else if (id == "osc1_cents") {
			sound.sources[0].setCents(std::clamp(intVal, -50, 50));
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.recalculateAllVoicePhaseIncrements(ms->addSoundFlags());
		}
		else if (id == "osc2_cents") {
			sound.sources[1].setCents(std::clamp(intVal, -50, 50));
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.recalculateAllVoicePhaseIncrements(ms->addSoundFlags());
		}
		else if (id == "osc_sync") {
			const bool nextSync = (intVal != 0);
			if (sound.oscillatorSync != nextSync) {
				sound.oscillatorSync = nextSync;
				patchingInvalidatedOut = true;
			}
		}
		else if (id == "unison_num") {
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.setNumUnison(std::clamp(intVal, 1, kMaxNumVoicesUnison), ms->addSoundFlags());
		}
		else if (id == "unison_detune") {
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.setUnisonDetune(std::clamp(intVal, 0, kMaxUnisonDetune), ms->addSoundFlags());
		}
		else if (id == "unison_spread") {
			sound.setUnisonStereoSpread(std::clamp(intVal, 0, kMaxUnisonStereoSpread));
		}
		else if (id == "mod2_to_mod1") {
			sound.modulator1ToModulator0 = (intVal != 0);
		}
		else if (id == "clipping") {
			sound.clippingAmount = static_cast<uint8_t>(std::clamp(intVal, 0, 15));
		}
		else if (id == "output_trim") {
			outputTrimDbOut = std::clamp(newVal, -24.0f, 12.0f);
		}
		else if (id == "mpe_enabled") {
			mpeEnabledOut = (intVal != 0);
		}
		else if (id == "filter_route") {
			sound.filterRoute = static_cast<FilterRoute>(std::clamp(intVal, 0, kNumFilterRoutes - 1));
		}
		else if (id == "lfo1_type") {
			sound.lfoConfig[LFO1_ID].waveType = static_cast<LFOType>(std::clamp(intVal, 0, kNumLFOTypes - 1));
		}
		else if (id == "lfo2_type") {
			sound.lfoConfig[LFO2_ID].waveType = static_cast<LFOType>(std::clamp(intVal, 0, kNumLFOTypes - 1));
		}
		else if (id == "lfo3_type") {
			sound.lfoConfig[LFO3_ID].waveType = static_cast<LFOType>(std::clamp(intVal, 0, kNumLFOTypes - 1));
		}
		else if (id == "lfo4_type") {
			sound.lfoConfig[LFO4_ID].waveType = static_cast<LFOType>(std::clamp(intVal, 0, kNumLFOTypes - 1));
		}
		else if (id == "lfo1_sync") {
			const auto nextSync = static_cast<SyncLevel>(std::clamp(intVal, 0, MAX_SYNC_LEVEL));
			if (sound.lfoConfig[LFO1_ID].syncLevel != nextSync) {
				sound.lfoConfig[LFO1_ID].syncLevel = nextSync;
				sound.resyncGlobalLFOs();
				patchingInvalidatedOut = true;
			}
		}
		else if (id == "lfo1_sync_type") {
			sound.lfoConfig[LFO1_ID].syncType = indexToSyncType(intVal);
			sound.resyncGlobalLFOs();
		}
		else if (id == "arp_bypass") {
			const bool nextBypass = (intVal != 0);
			if (nextBypass != arpBypassOut) {
				arpBypassOut = nextBypass;
				ModelStackStorage msStorage;
				auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
				sound.reassessRenderSkippingStatus(ms->addSoundFlags());
			}
		}
		else if (id == "arp_mode") {
			sound.arpSettings.mode = (intVal != 0) ? ArpMode::ARP : ArpMode::OFF;
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
			sound.reassessRenderSkippingStatus(ms->addSoundFlags());
		}
		else if (id == "arp_note_mode") {
			sound.arpSettings.noteMode = static_cast<ArpNoteMode>(std::clamp(intVal, 0, 8));
		}
		else if (id == "arp_oct_mode") {
			sound.arpSettings.octaveMode = static_cast<ArpOctaveMode>(std::clamp(intVal, 0, 4));
		}
		else if (id == "arp_octaves") {
			sound.arpSettings.numOctaves = static_cast<uint8_t>(std::clamp(intVal, 1, 8));
		}
		else if (id == "arp_sync") {
			sound.arpSettings.syncLevel = static_cast<SyncLevel>(std::clamp(intVal, 0, MAX_SYNC_LEVEL));
		}
		else if (id == "arp_sync_type") {
			sound.arpSettings.syncType = indexToSyncType(intVal);
		}
		else if (id == "arp_step_repeat") {
			sound.arpSettings.numStepRepeats = static_cast<uint8_t>(std::clamp(intVal, 1, 8));
		}
		else if (id == "arp_mpe_velocity") {
			sound.arpSettings.mpeVelocity = indexToArpMpe(intVal);
		}
		else if (id == "arp_randomizer_lock") {
			sound.arpSettings.randomizerLock = (intVal != 0);
		}
		else if (id == "modfx_type") {
			sound.setModFXType(static_cast<ModFXType>(std::clamp(intVal, 0, kNumModFXTypes - 1)));
		}
		else if (id == "delay_pingpong") {
			sound.delay.pingPong = (intVal != 0);
		}
		else if (id == "delay_analog") {
			sound.delay.analog = (intVal != 0);
		}
		else if (id == "delay_sync") {
			sound.delay.syncLevel = static_cast<SyncLevel>(std::clamp(intVal, 0, MAX_SYNC_LEVEL));
		}
		else if (id == "delay_sync_type") {
			sound.delay.syncType = indexToSyncType(intVal);
		}
		else if (id == "reverb_model") {
			const auto model = static_cast<deluge::dsp::Reverb::Model>(std::clamp(intVal, 0, 2));
			if (ctx.reverb.getModel() != model) {
				ctx.reverb.setModel(model);
			}
		}
		else if (id == "reverb_room") {
			ctx.reverb.setRoomSize(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_damp") {
			ctx.reverb.setDamping(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_width") {
			ctx.reverb.setWidth(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_hpf") {
			ctx.reverb.setHPF(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_lpf") {
			ctx.reverb.setLPF(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "stutter_trig") {
			const bool want = (intVal != 0);
			if (want != stutterTriggerOut) {
				stutterTriggerOut = want;
				if (want) {
					sound.beginStutter(&pm);
				}
				else {
					sound.endStutter(&pm);
				}
				ModelStackStorage msStorage;
				auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
				sound.reassessRenderSkippingStatus(ms->addSoundFlags());
			}
		}
		else if (id == "comp_thresh") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			setUnpatchedParamDirect(sound, pm, song, params::UNPATCHED_COMPRESSOR_THRESHOLD, q);
			sound.compressor.setThreshold(q);
		}
		else if (id == "comp_ratio") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			sound.compressor.setRatio(q);
		}
		else if (id == "comp_attack") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			sound.compressor.setAttack(q);
		}
		else if (id == "comp_release") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			sound.compressor.setRelease(q);
		}
		else if (id == "comp_hpf") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			sound.compressor.setSidechain(q);
		}
		else if (id == "comp_blend") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			sound.compressor.setBlend(q);
		}
		else if (id == "stutter_quantized") {
			sound.stutterConfig.quantized = (intVal != 0);
		}
		else if (id == "stutter_reverse") {
			sound.stutterConfig.reversed = (intVal != 0);
		}
		else if (id == "stutter_pingpong") {
			sound.stutterConfig.pingPong = (intVal != 0);
		}
		else if (id == "sidechain_duck") {
			const float clampedDuck = std::clamp(newVal, 0.0f, 1.0f);
			sound.sideChainSendLevel =
			    (clampedDuck <= 0.0f)
			        ? 0
			        : std::clamp<int32_t>(static_cast<int32_t>(std::llround(clampedDuck * 2147483647.0)), 0, 2147483647);
		}
		else if (id == "sidechain_sync") {
			sound.sidechain.syncLevel = static_cast<SyncLevel>(std::clamp(intVal, 0, MAX_SYNC_LEVEL));
		}
		else if (id == "sidechain_sync_type") {
			sound.sidechain.syncType = indexToSyncType(intVal);
		}
	}
}

void SynthParamBridge::snapshotFromEngine(const VstSound& sound, ParamManagerForTimeline& pm,
                                            const EngineContext& ctx, bool mpeEnabled, float outputTrimDb,
                                            bool arpBypass, bool stutterTrigger) noexcept {
	auto* patched = pm.getPatchedParamSet();
	auto* unpatched = pm.getUnpatchedParamSet();
	auto& mutableReverb = const_cast<deluge::dsp::Reverb&>(ctx.reverb);
	auto& mutableComp = const_cast<RMSFeedbackCompressor&>(sound.compressor);

	for (std::size_t i = 0; i < params_.size(); ++i) {
		auto& bp = params_[i];
		float v = bp.lastApplied;
		if (bp.isPatched && bp.engineParamId >= 0) {
			const int32_t q = patched->getValue(bp.engineParamId);
			v = bp.isBipolarSigned ? q31ToSignedNormalized(q) : q31ToNormalized(q);
		}
		else if (bp.isUnpatched && bp.engineParamId >= 0) {
			const int32_t q = unpatched->getValue(bp.engineParamId);
			v = bp.isBipolarSigned ? q31ToSignedNormalized(q) : q31ToNormalized(q);
		}
		else {
			const std::string_view id(bp.id);
			if (id == "synth_mode") {
				v = static_cast<float>(util::to_underlying(sound.synthMode));
			}
			else if (id == "polyphony") {
				v = static_cast<float>(util::to_underlying(sound.polyphonic));
			}
			else if (id == "osc1_type") {
				v = static_cast<float>(oscTypeToChoiceIndex(sound.sources[0].oscType));
			}
			else if (id == "osc2_type") {
				v = static_cast<float>(oscTypeToChoiceIndex(sound.sources[1].oscType));
			}
			else if (id == "osc1_transpose") {
				v = static_cast<float>(std::clamp<int>(sound.sources[0].transpose, -48, 48));
			}
			else if (id == "osc2_transpose") {
				v = static_cast<float>(std::clamp<int>(sound.sources[1].transpose, -48, 48));
			}
			else if (id == "osc1_cents") {
				v = static_cast<float>(std::clamp<int>(sound.sources[0].cents, -50, 50));
			}
			else if (id == "osc2_cents") {
				v = static_cast<float>(std::clamp<int>(sound.sources[1].cents, -50, 50));
			}
			else if (id == "osc_sync") {
				v = sound.oscillatorSync ? 1.0f : 0.0f;
			}
			else if (id == "unison_num") {
				v = static_cast<float>(std::clamp<int>(sound.numUnison, 1, kMaxNumVoicesUnison));
			}
			else if (id == "unison_detune") {
				v = static_cast<float>(std::clamp<int>(sound.unisonDetune, 0, kMaxUnisonDetune));
			}
			else if (id == "unison_spread") {
				v = static_cast<float>(std::clamp<int>(sound.unisonStereoSpread, 0, kMaxUnisonStereoSpread));
			}
			else if (id == "mod2_to_mod1") {
				v = sound.modulator1ToModulator0 ? 1.0f : 0.0f;
			}
			else if (id == "clipping") {
				v = static_cast<float>(std::clamp<int>(sound.clippingAmount, 0, 15));
			}
			else if (id == "output_trim") {
				v = outputTrimDb;
			}
			else if (id == "mpe_enabled") {
				v = mpeEnabled ? 1.0f : 0.0f;
			}
			else if (id == "lpf_mode") {
				v = static_cast<float>(lpfModeToChoiceIndex(sound.lpfMode));
			}
			else if (id == "hpf_mode") {
				v = static_cast<float>(hpfModeToChoiceIndex(sound.hpfMode));
			}
			else if (id == "filter_route") {
				v = static_cast<float>(util::to_underlying(sound.filterRoute));
			}
			else if (id == "lfo1_type") {
				v = static_cast<float>(util::to_underlying(sound.lfoConfig[LFO1_ID].waveType));
			}
			else if (id == "lfo2_type") {
				v = static_cast<float>(util::to_underlying(sound.lfoConfig[LFO2_ID].waveType));
			}
			else if (id == "lfo3_type") {
				v = static_cast<float>(util::to_underlying(sound.lfoConfig[LFO3_ID].waveType));
			}
			else if (id == "lfo4_type") {
				v = static_cast<float>(util::to_underlying(sound.lfoConfig[LFO4_ID].waveType));
			}
			else if (id == "lfo1_sync") {
				v = static_cast<float>(std::clamp<int>(sound.lfoConfig[LFO1_ID].syncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "lfo1_sync_type") {
				v = static_cast<float>(syncTypeToIndex(sound.lfoConfig[LFO1_ID].syncType));
			}
			else if (id == "arp_bypass") {
				v = arpBypass ? 1.0f : 0.0f;
			}
			else if (id == "arp_mode") {
				v = (sound.arpSettings.mode != ArpMode::OFF) ? 1.0f : 0.0f;
			}
			else if (id == "arp_note_mode") {
				v = static_cast<float>(util::to_underlying(sound.arpSettings.noteMode));
			}
			else if (id == "arp_oct_mode") {
				v = static_cast<float>(util::to_underlying(sound.arpSettings.octaveMode));
			}
			else if (id == "arp_octaves") {
				v = static_cast<float>(std::clamp<int>(sound.arpSettings.numOctaves, 1, 8));
			}
			else if (id == "arp_sync") {
				v = static_cast<float>(std::clamp<int>(sound.arpSettings.syncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "arp_sync_type") {
				v = static_cast<float>(syncTypeToIndex(sound.arpSettings.syncType));
			}
			else if (id == "arp_step_repeat") {
				v = static_cast<float>(std::clamp<int>(sound.arpSettings.numStepRepeats, 1, 8));
			}
			else if (id == "arp_mpe_velocity") {
				v = static_cast<float>(arpMpeToIndex(sound.arpSettings.mpeVelocity));
			}
			else if (id == "arp_randomizer_lock") {
				v = sound.arpSettings.randomizerLock ? 1.0f : 0.0f;
			}
			else if (id == "modfx_type") {
				v = static_cast<float>(util::to_underlying(sound.modFXType_));
			}
			else if (id == "delay_pingpong") {
				v = sound.delay.pingPong ? 1.0f : 0.0f;
			}
			else if (id == "delay_analog") {
				v = sound.delay.analog ? 1.0f : 0.0f;
			}
			else if (id == "delay_sync") {
				v = static_cast<float>(std::clamp<int>(sound.delay.syncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "delay_sync_type") {
				v = static_cast<float>(syncTypeToIndex(sound.delay.syncType));
			}
			else if (id == "reverb_model") {
				v = static_cast<float>(util::to_underlying(mutableReverb.getModel()));
			}
			else if (id == "reverb_room") {
				v = mutableReverb.getRoomSize();
			}
			else if (id == "reverb_damp") {
				v = mutableReverb.getDamping();
			}
			else if (id == "reverb_width") {
				v = mutableReverb.getWidth();
			}
			else if (id == "reverb_hpf") {
				v = mutableReverb.getHPF();
			}
			else if (id == "reverb_lpf") {
				v = mutableReverb.getLPF();
			}
			else if (id == "stutter_trig") {
				v = stutterTrigger ? 1.0f : 0.0f;
			}
			else if (id == "stutter_quantized") {
				v = sound.stutterConfig.quantized ? 1.0f : 0.0f;
			}
			else if (id == "stutter_reverse") {
				v = sound.stutterConfig.reversed ? 1.0f : 0.0f;
			}
			else if (id == "stutter_pingpong") {
				v = sound.stutterConfig.pingPong ? 1.0f : 0.0f;
			}
			else if (id == "comp_thresh") {
				const int32_t q = unpatched->getValue(params::UNPATCHED_COMPRESSOR_THRESHOLD);
				v = static_cast<float>(std::clamp<double>(static_cast<double>(q) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_ratio") {
				v = static_cast<float>(
				    std::clamp<double>(static_cast<double>(mutableComp.getRatio()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_attack") {
				v = static_cast<float>(
				    std::clamp<double>(static_cast<double>(mutableComp.getAttack()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_release") {
				v = static_cast<float>(
				    std::clamp<double>(static_cast<double>(mutableComp.getRelease()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_hpf") {
				v = static_cast<float>(
				    std::clamp<double>(static_cast<double>(mutableComp.getSidechain()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_blend") {
				v = static_cast<float>(
				    std::clamp<double>(static_cast<double>(mutableComp.getBlend()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "sidechain_duck") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(std::max<int32_t>(0, sound.sideChainSendLevel)) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "sidechain_sync") {
				v = static_cast<float>(std::clamp<int>(sound.sidechain.syncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "sidechain_sync_type") {
				v = static_cast<float>(syncTypeToIndex(sound.sidechain.syncType));
			}
		}

		pendingPresetValues_[i].store(v, std::memory_order_relaxed);
		// Keep lastApplied on the audio thread equal to the current APVTS value until
		// syncSnapshotToApvtsOnMessageThread() completes for this generation, so stale APVTS
		// values never overwrite loaded XML q31_t values before the async sync runs.
		if (bp.rawValue != nullptr) {
			bp.lastApplied = bp.rawValue->load(std::memory_order_relaxed);
		}
	}

	pendingModeState_.store(0u, std::memory_order_release);
	presetGeneration_.fetch_add(1, std::memory_order_release);
}

void SynthParamBridge::syncSnapshotToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts) {
	isSyncingFromPreset_.store(true, std::memory_order_release);
	const uint64_t targetGen = presetGeneration_.load(std::memory_order_acquire);
	for (std::size_t i = 0; i < params_.size(); ++i) {
		if (auto* param = apvts.getParameter(params_[i].id)) {
			const float targetVal = pendingPresetValues_[i].load(std::memory_order_relaxed);
			const float norm = param->convertTo0to1(targetVal);
			if (std::abs(param->getValue() - norm) > kDirtyEpsilon) {
				param->setValueNotifyingHost(norm);
			}
		}
	}
	pendingModeState_.store(0u, std::memory_order_release);
	syncedGeneration_.store(targetGen, std::memory_order_release);
	isSyncingFromPreset_.store(false, std::memory_order_release);
}

void SynthParamBridge::syncModeFiltersToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts) {
	const uint32_t prev = pendingModeState_.load(std::memory_order_acquire);
	if ((prev & 0x80000000u) == 0u) {
		return;
	}
	const float lpfChoice = static_cast<float>(prev & 0xFFu);
	const float hpfChoice = static_cast<float>((prev >> 8) & 0xFFu);
	if (auto* p = apvts.getParameter("lpf_mode")) {
		const float norm = p->convertTo0to1(lpfChoice);
		if (std::abs(p->getValue() - norm) > kDirtyEpsilon) {
			p->setValueNotifyingHost(norm);
		}
	}
	if (auto* p = apvts.getParameter("hpf_mode")) {
		const float norm = p->convertTo0to1(hpfChoice);
		if (std::abs(p->getValue() - norm) > kDirtyEpsilon) {
			p->setValueNotifyingHost(norm);
		}
	}
	// Clear pending bit only if audio thread has not queued a newer mode transition while we notified host.
	uint32_t expected = prev;
	(void)pendingModeState_.compare_exchange_strong(expected, prev & 0x7FFFFFFFu, std::memory_order_acq_rel);
}

int32_t SynthParamBridge::patchedEngineParamIdForApvtsId(std::string_view apvtsId) noexcept {
	struct PatchedEntry {
		std::string_view id;
		int32_t engineParamId;
	};
	static constexpr PatchedEntry kPatchedTable[] = {
	    {"osc1_vol", params::LOCAL_OSC_A_VOLUME},
	    {"osc1_pw", params::LOCAL_OSC_A_PHASE_WIDTH},
	    {"osc1_wave", params::LOCAL_OSC_A_WAVE_INDEX},
	    {"osc2_vol", params::LOCAL_OSC_B_VOLUME},
	    {"osc2_pw", params::LOCAL_OSC_B_PHASE_WIDTH},
	    {"osc2_wave", params::LOCAL_OSC_B_WAVE_INDEX},
	    {"noise_vol", params::LOCAL_NOISE_VOLUME},
	    {"mod1_vol", params::LOCAL_MODULATOR_0_VOLUME},
	    {"mod1_fb", params::LOCAL_MODULATOR_0_FEEDBACK},
	    {"mod2_vol", params::LOCAL_MODULATOR_1_VOLUME},
	    {"mod2_fb", params::LOCAL_MODULATOR_1_FEEDBACK},
	    {"car1_fb", params::LOCAL_CARRIER_0_FEEDBACK},
	    {"car2_fb", params::LOCAL_CARRIER_1_FEEDBACK},
	    {"volume", params::GLOBAL_VOLUME_POST_FX},
	    {"pan", params::LOCAL_PAN},
	    {"pitch", params::LOCAL_PITCH_ADJUST},
	    {"wavefold", params::LOCAL_FOLD},
	    {"lpf_freq", params::LOCAL_LPF_FREQ},
	    {"lpf_res", params::LOCAL_LPF_RESONANCE},
	    {"lpf_morph", params::LOCAL_LPF_MORPH},
	    {"hpf_freq", params::LOCAL_HPF_FREQ},
	    {"hpf_res", params::LOCAL_HPF_RESONANCE},
	    {"hpf_morph", params::LOCAL_HPF_MORPH},
	    {"env1_attack", params::LOCAL_ENV_0_ATTACK},
	    {"env1_decay", params::LOCAL_ENV_0_DECAY},
	    {"env1_sustain", params::LOCAL_ENV_0_SUSTAIN},
	    {"env1_release", params::LOCAL_ENV_0_RELEASE},
	    {"env2_attack", params::LOCAL_ENV_1_ATTACK},
	    {"env2_decay", params::LOCAL_ENV_1_DECAY},
	    {"env2_sustain", params::LOCAL_ENV_1_SUSTAIN},
	    {"env2_release", params::LOCAL_ENV_1_RELEASE},
	    {"env3_attack", params::LOCAL_ENV_2_ATTACK},
	    {"env3_decay", params::LOCAL_ENV_2_DECAY},
	    {"env3_sustain", params::LOCAL_ENV_2_SUSTAIN},
	    {"env3_release", params::LOCAL_ENV_2_RELEASE},
	    {"env4_attack", params::LOCAL_ENV_3_ATTACK},
	    {"env4_decay", params::LOCAL_ENV_3_DECAY},
	    {"env4_sustain", params::LOCAL_ENV_3_SUSTAIN},
	    {"env4_release", params::LOCAL_ENV_3_RELEASE},
	    {"lfo1_rate", params::GLOBAL_LFO_FREQ_1},
	    {"lfo2_rate", params::LOCAL_LFO_LOCAL_FREQ_1},
	    {"lfo3_rate", params::GLOBAL_LFO_FREQ_2},
	    {"lfo4_rate", params::LOCAL_LFO_LOCAL_FREQ_2},
	    {"arp_rate", params::GLOBAL_ARP_RATE},
	    {"modfx_rate", params::GLOBAL_MOD_FX_RATE},
	    {"modfx_depth", params::GLOBAL_MOD_FX_DEPTH},
	    {"delay_rate", params::GLOBAL_DELAY_RATE},
	    {"delay_feedback", params::GLOBAL_DELAY_FEEDBACK},
	    {"reverb_amount", params::GLOBAL_REVERB_AMOUNT},
	};
	for (const auto& entry : kPatchedTable) {
		if (entry.id == apvtsId) {
			return entry.engineParamId;
		}
	}
	return -1;
}

std::string_view SynthParamBridge::apvtsIdForPatchedEngineParamId(int32_t engineParamId) noexcept {
	switch (engineParamId) {
	case params::LOCAL_OSC_A_VOLUME:
		return "osc1_vol";
	case params::LOCAL_OSC_A_PHASE_WIDTH:
		return "osc1_pw";
	case params::LOCAL_OSC_A_WAVE_INDEX:
		return "osc1_wave";
	case params::LOCAL_OSC_B_VOLUME:
		return "osc2_vol";
	case params::LOCAL_OSC_B_PHASE_WIDTH:
		return "osc2_pw";
	case params::LOCAL_OSC_B_WAVE_INDEX:
		return "osc2_wave";
	case params::LOCAL_NOISE_VOLUME:
		return "noise_vol";
	case params::LOCAL_MODULATOR_0_VOLUME:
		return "mod1_vol";
	case params::LOCAL_MODULATOR_0_FEEDBACK:
		return "mod1_fb";
	case params::LOCAL_MODULATOR_1_VOLUME:
		return "mod2_vol";
	case params::LOCAL_MODULATOR_1_FEEDBACK:
		return "mod2_fb";
	case params::LOCAL_CARRIER_0_FEEDBACK:
		return "car1_fb";
	case params::LOCAL_CARRIER_1_FEEDBACK:
		return "car2_fb";
	case params::GLOBAL_VOLUME_POST_FX:
	case params::GLOBAL_VOLUME_POST_REVERB_SEND:
	case params::LOCAL_VOLUME:
		return "volume";
	case params::LOCAL_PAN:
		return "pan";
	case params::LOCAL_PITCH_ADJUST:
		return "pitch";
	case params::LOCAL_FOLD:
		return "wavefold";
	case params::LOCAL_LPF_FREQ:
		return "lpf_freq";
	case params::LOCAL_LPF_RESONANCE:
		return "lpf_res";
	case params::LOCAL_LPF_MORPH:
		return "lpf_morph";
	case params::LOCAL_HPF_FREQ:
		return "hpf_freq";
	case params::LOCAL_HPF_RESONANCE:
		return "hpf_res";
	case params::LOCAL_HPF_MORPH:
		return "hpf_morph";
	case params::LOCAL_ENV_0_ATTACK:
		return "env1_attack";
	case params::LOCAL_ENV_0_DECAY:
		return "env1_decay";
	case params::LOCAL_ENV_0_SUSTAIN:
		return "env1_sustain";
	case params::LOCAL_ENV_0_RELEASE:
		return "env1_release";
	case params::LOCAL_ENV_1_ATTACK:
		return "env2_attack";
	case params::LOCAL_ENV_1_DECAY:
		return "env2_decay";
	case params::LOCAL_ENV_1_SUSTAIN:
		return "env2_sustain";
	case params::LOCAL_ENV_1_RELEASE:
		return "env2_release";
	case params::LOCAL_ENV_2_ATTACK:
		return "env3_attack";
	case params::LOCAL_ENV_2_DECAY:
		return "env3_decay";
	case params::LOCAL_ENV_2_SUSTAIN:
		return "env3_sustain";
	case params::LOCAL_ENV_2_RELEASE:
		return "env3_release";
	case params::LOCAL_ENV_3_ATTACK:
		return "env4_attack";
	case params::LOCAL_ENV_3_DECAY:
		return "env4_decay";
	case params::LOCAL_ENV_3_SUSTAIN:
		return "env4_sustain";
	case params::LOCAL_ENV_3_RELEASE:
		return "env4_release";
	case params::GLOBAL_LFO_FREQ_1:
		return "lfo1_rate";
	case params::LOCAL_LFO_LOCAL_FREQ_1:
		return "lfo2_rate";
	case params::GLOBAL_LFO_FREQ_2:
		return "lfo3_rate";
	case params::LOCAL_LFO_LOCAL_FREQ_2:
		return "lfo4_rate";
	case params::GLOBAL_ARP_RATE:
		return "arp_rate";
	case params::GLOBAL_MOD_FX_RATE:
		return "modfx_rate";
	case params::GLOBAL_MOD_FX_DEPTH:
		return "modfx_depth";
	case params::GLOBAL_DELAY_RATE:
		return "delay_rate";
	case params::GLOBAL_DELAY_FEEDBACK:
		return "delay_feedback";
	case params::GLOBAL_REVERB_AMOUNT:
		return "reverb_amount";
	default:
		return {};
	}
}

int32_t SynthParamBridge::resolveModDestParamId(std::string_view apvtsId, PatchSource source) noexcept {
	const int32_t base = patchedEngineParamIdForApvtsId(apvtsId);
	if (isVolumeModDestination(base)) {
		return resolveVolumeModDestination(source);
	}
	return base;
}

int32_t SynthParamBridge::resolveVolumeModDestination(PatchSource source) noexcept {
	return (source == PatchSource::SIDECHAIN) ? static_cast<int32_t>(params::GLOBAL_VOLUME_POST_REVERB_SEND)
	                                          : static_cast<int32_t>(params::LOCAL_VOLUME);
}

bool SynthParamBridge::isVolumeModDestination(int32_t engineParamId) noexcept {
	return engineParamId == params::GLOBAL_VOLUME_POST_FX || engineParamId == params::LOCAL_VOLUME
	       || engineParamId == params::GLOBAL_VOLUME_POST_REVERB_SEND;
}

std::string_view SynthParamBridge::patchSourceShortName(PatchSource source) noexcept {
	static_assert(kNumPatchSources == 15, "SynthParamBridge::patchSourceShortName expects 15 PatchSources");
	switch (source) {
	case PatchSource::LFO_GLOBAL_1:
		return "LFO1";
	case PatchSource::LFO_GLOBAL_2:
		return "LFO3";
	case PatchSource::SIDECHAIN:
		return "SC";
	case PatchSource::ENVELOPE_0:
		return "ENV1";
	case PatchSource::ENVELOPE_1:
		return "ENV2";
	case PatchSource::ENVELOPE_2:
		return "ENV3";
	case PatchSource::ENVELOPE_3:
		return "ENV4";
	case PatchSource::LFO_LOCAL_1:
		return "LFO2";
	case PatchSource::LFO_LOCAL_2:
		return "LFO4";
	case PatchSource::X:
		return "X";
	case PatchSource::Y:
		return "Y";
	case PatchSource::AFTERTOUCH:
		return "AT";
	case PatchSource::VELOCITY:
		return "VEL";
	case PatchSource::NOTE:
		return "NOTE";
	case PatchSource::RANDOM:
		return "RND";
	case PatchSource::NONE:
	case PatchSource::SOON:
	case PatchSource::NOT_AVAILABLE:
		return "--";
	}
	return "--";
}

std::string_view SynthParamBridge::patchDestinationDisplayName(int32_t engineParamId) noexcept {
	switch (engineParamId) {
	case params::LOCAL_OSC_A_VOLUME:
		return "Osc 1 Vol";
	case params::LOCAL_OSC_B_VOLUME:
		return "Osc 2 Vol";
	case params::LOCAL_VOLUME:
		return "Volume (Local)";
	case params::LOCAL_NOISE_VOLUME:
		return "Noise Vol";
	case params::LOCAL_MODULATOR_0_VOLUME:
		return "FM Mod 1 Amt";
	case params::LOCAL_MODULATOR_1_VOLUME:
		return "FM Mod 2 Amt";
	case params::LOCAL_FOLD:
		return "Wavefold";
	case params::LOCAL_MODULATOR_0_FEEDBACK:
		return "FM Mod 1 FB";
	case params::LOCAL_MODULATOR_1_FEEDBACK:
		return "FM Mod 2 FB";
	case params::LOCAL_CARRIER_0_FEEDBACK:
		return "Car 1 FB";
	case params::LOCAL_CARRIER_1_FEEDBACK:
		return "Car 2 FB";
	case params::LOCAL_LPF_RESONANCE:
		return "LPF Res";
	case params::LOCAL_HPF_RESONANCE:
		return "HPF Res";
	case params::LOCAL_ENV_0_SUSTAIN:
		return "Env1 Sustain";
	case params::LOCAL_ENV_1_SUSTAIN:
		return "Env2 Sustain";
	case params::LOCAL_ENV_2_SUSTAIN:
		return "Env3 Sustain";
	case params::LOCAL_ENV_3_SUSTAIN:
		return "Env4 Sustain";
	case params::LOCAL_LPF_MORPH:
		return "LPF Morph";
	case params::LOCAL_HPF_MORPH:
		return "HPF Morph";
	case params::LOCAL_OSC_A_PHASE_WIDTH:
		return "Osc 1 PW";
	case params::LOCAL_OSC_B_PHASE_WIDTH:
		return "Osc 2 PW";
	case params::LOCAL_OSC_A_WAVE_INDEX:
		return "Osc 1 Wave";
	case params::LOCAL_OSC_B_WAVE_INDEX:
		return "Osc 2 Wave";
	case params::LOCAL_PAN:
		return "Pan";
	case params::LOCAL_LPF_FREQ:
		return "LPF Freq";
	case params::LOCAL_PITCH_ADJUST:
		return "Master Pitch";
	case params::LOCAL_OSC_A_PITCH_ADJUST:
		return "Osc 1 Pitch";
	case params::LOCAL_OSC_B_PITCH_ADJUST:
		return "Osc 2 Pitch";
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
		return "FM Mod 1 Pitch";
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
		return "FM Mod 2 Pitch";
	case params::LOCAL_HPF_FREQ:
		return "HPF Freq";
	case params::LOCAL_LFO_LOCAL_FREQ_1:
		return "LFO2 Rate";
	case params::LOCAL_LFO_LOCAL_FREQ_2:
		return "LFO4 Rate";
	case params::LOCAL_ENV_0_ATTACK:
		return "Env1 Attack";
	case params::LOCAL_ENV_1_ATTACK:
		return "Env2 Attack";
	case params::LOCAL_ENV_2_ATTACK:
		return "Env3 Attack";
	case params::LOCAL_ENV_3_ATTACK:
		return "Env4 Attack";
	case params::LOCAL_ENV_0_DECAY:
		return "Env1 Decay";
	case params::LOCAL_ENV_1_DECAY:
		return "Env2 Decay";
	case params::LOCAL_ENV_2_DECAY:
		return "Env3 Decay";
	case params::LOCAL_ENV_3_DECAY:
		return "Env4 Decay";
	case params::LOCAL_ENV_0_RELEASE:
		return "Env1 Release";
	case params::LOCAL_ENV_1_RELEASE:
		return "Env2 Release";
	case params::LOCAL_ENV_2_RELEASE:
		return "Env3 Release";
	case params::LOCAL_ENV_3_RELEASE:
		return "Env4 Release";
	case params::GLOBAL_VOLUME_POST_FX:
		return "Volume (Post-FX)";
	case params::GLOBAL_VOLUME_POST_REVERB_SEND:
		return "Volume (Sidechain)";
	case params::GLOBAL_REVERB_AMOUNT:
		return "Reverb Send";
	case params::GLOBAL_MOD_FX_DEPTH:
		return "ModFX Depth";
	case params::GLOBAL_DELAY_FEEDBACK:
		return "Delay Feedback";
	case params::GLOBAL_DELAY_RATE:
		return "Delay Rate";
	case params::GLOBAL_MOD_FX_RATE:
		return "ModFX Rate";
	case params::GLOBAL_LFO_FREQ_1:
		return "LFO1 Rate";
	case params::GLOBAL_LFO_FREQ_2:
		return "LFO3 Rate";
	case params::GLOBAL_ARP_RATE:
		return "Arp Rate";
	default:
		return "Unknown";
	}
}

// ============================================================================
// FxParamBridge
// ============================================================================

const std::vector<ParamDescriptorMeta>& FxParamBridge::getParamDescriptors() {
	static const std::vector<ParamDescriptorMeta> kDescriptors = {
	    // Top bar & master
	    {"input_trim", "Input Trim", "Master", ParamControlKind::RotaryFloat},
	    {"output_trim", "Output Trim", "Master", ParamControlKind::RotaryFloat},
	    {"dry_wet", "Dry / Wet", "Master", ParamControlKind::RotaryFloat},
	    {"master_bypass", "Bypass", "Master", ParamControlKind::ToggleBool},
	    {"fx_volume", "Post Volume", "Master", ParamControlKind::RotaryFloat},
	    {"fx_pan", "Pan", "Master", ParamControlKind::RotaryFloat},

	    // Filters & Dirt
	    {"lpf_mode", "LPF Mode", "Filters & Dirt", ParamControlKind::ComboChoice},
	    {"lpf_freq", "LPF Freq", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"lpf_res", "LPF Res", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"lpf_morph", "LPF Morph", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"hpf_mode", "HPF Mode", "Filters & Dirt", ParamControlKind::ComboChoice},
	    {"hpf_freq", "HPF Freq", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"hpf_res", "HPF Res", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"hpf_morph", "HPF Morph", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"filter_route", "Filter Route", "Filters & Dirt", ParamControlKind::ComboChoice},
	    {"wavefold", "Wavefold", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"clipping", "Saturation", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"srr", "Sample Rate Red", "Filters & Dirt", ParamControlKind::RotaryFloat},
	    {"bitcrush", "Bitcrush", "Filters & Dirt", ParamControlKind::RotaryFloat},

	    // ModFX & Grain
	    {"modfx_type", "ModFX Type", "ModFX & Grain", ParamControlKind::ComboChoice},
	    {"modfx_rate", "ModFX Rate", "ModFX & Grain", ParamControlKind::RotaryFloat},
	    {"modfx_depth", "ModFX Depth", "ModFX & Grain", ParamControlKind::RotaryFloat},
	    {"modfx_feedback", "ModFX Feedback", "ModFX & Grain", ParamControlKind::RotaryFloat},
	    {"modfx_offset", "ModFX Offset", "ModFX & Grain", ParamControlKind::RotaryFloat},

	    // EQ & Delay
	    {"bass", "EQ Bass", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"treble", "EQ Treble", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"bass_freq", "Bass Freq", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"treble_freq", "Treble Freq", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"delay_rate", "Delay Rate", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"delay_amount", "Delay Feedback", "EQ & Delay", ParamControlKind::RotaryFloat},
	    {"delay_pingpong", "Ping-Pong", "EQ & Delay", ParamControlKind::ToggleBool},
	    {"delay_analog", "Analog", "EQ & Delay", ParamControlKind::ToggleBool},
	    {"delay_sync", "Delay Sync", "EQ & Delay", ParamControlKind::ComboChoice},
	    {"delay_sync_type", "Sync Type", "EQ & Delay", ParamControlKind::ComboChoice},

	    // Stutter, Reverb & Comp
	    {"stutter_trig", "Stutter Hold", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"stutter_rate", "Stutter Rate", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"stutter_quantized", "Stutter Quant", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"stutter_reverse", "Stutter Rev", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"stutter_pingpong", "Stutter PP", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"reverb_model", "Reverb Model", "Stutter, Reverb & Comp", ParamControlKind::ComboChoice},
	    {"reverb_amount", "Reverb Send", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"reverb_room", "Reverb Room", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"reverb_damp", "Reverb Damp", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"reverb_width", "Reverb Width", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"reverb_hpf", "Reverb HPF", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"reverb_lpf", "Reverb LPF", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_bypass", "Comp Bypass", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"comp_thresh", "Comp Thresh", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_ratio", "Comp Ratio", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_attack", "Comp Attack", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_release", "Comp Release", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_hpf", "Comp SC HPF", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"comp_blend", "Comp Blend", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"sidechain_duck", "SC Duck Amt", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"sidechain_shape", "SC Shape", "Stutter, Reverb & Comp", ParamControlKind::RotaryFloat},
	    {"sidechain_midi_trig", "SC MIDI Trig", "Stutter, Reverb & Comp", ParamControlKind::ToggleBool},
	    {"sidechain_sync", "SC Sync", "Stutter, Reverb & Comp", ParamControlKind::ComboChoice},
	    {"sidechain_sync_type", "SC Sync Type", "Stutter, Reverb & Comp", ParamControlKind::ComboChoice},
	};
	return kDescriptors;
}

juce::AudioProcessorValueTreeState::ParameterLayout FxParamBridge::createParameterLayout() {
	std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
	p.reserve(64);

	p.push_back(std::make_unique<juce::AudioParameterFloat>(
	    juce::ParameterID{"input_trim", 1}, "Input Trim (dB)", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.0f),
	    0.0f));
	p.push_back(std::make_unique<juce::AudioParameterFloat>(
	    juce::ParameterID{"output_trim", 1}, "Output Trim (dB)", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.0f),
	    0.0f));
	addNormParam(p, "dry_wet", "Dry / Wet", 1.0f);
	addBoolParam(p, "master_bypass", "Master Bypass", false);
	addNormParam(p, "fx_volume", "Post Volume", 0.5f);
	addNormParam(p, "fx_pan", "Pan", 0.0f, true);

	addChoiceParam(p, "lpf_mode", "LPF Mode", kLpfModeChoices, 1);
	addNormParam(p, "lpf_freq", "LPF Frequency", 1.0f);
	addNormParam(p, "lpf_res", "LPF Resonance", 0.0f);
	addNormParam(p, "lpf_morph", "LPF Morph", 0.0f);
	addChoiceParam(p, "hpf_mode", "HPF Mode", kHpfModeChoices, 2);
	addNormParam(p, "hpf_freq", "HPF Frequency", 0.0f);
	addNormParam(p, "hpf_res", "HPF Resonance", 0.0f);
	addNormParam(p, "hpf_morph", "HPF Morph", 0.0f);
	addChoiceParam(p, "filter_route", "Filter Route", kFilterRouteChoices, 0);
	addNormParam(p, "wavefold", "Wavefold", 0.0f);
	addIntParam(p, "clipping", "Saturation", 0, 15, 0);
	addNormParam(p, "srr", "Sample Rate Reduction", 0.0f);
	addNormParam(p, "bitcrush", "Bitcrushing", 0.0f);

	addChoiceParam(p, "modfx_type", "ModFX Type", kModFxTypeChoices, 0);
	addNormParam(p, "modfx_rate", "ModFX Rate", 0.375f);
	addNormParam(p, "modfx_depth", "ModFX Depth", 0.5f);
	addNormParam(p, "modfx_feedback", "ModFX Feedback", 0.0f);
	addNormParam(p, "modfx_offset", "ModFX Offset", 0.5f);

	addNormParam(p, "bass", "EQ Bass", 0.0f, true);
	addNormParam(p, "treble", "EQ Treble", 0.0f, true);
	addNormParam(p, "bass_freq", "EQ Bass Freq", 0.5f);
	addNormParam(p, "treble_freq", "EQ Treble Freq", 0.5f);
	addNormParam(p, "delay_rate", "Delay Rate", 0.5f);
	addNormParam(p, "delay_amount", "Delay Feedback", 0.0f);
	addBoolParam(p, "delay_pingpong", "Delay Ping-Pong", true);
	addBoolParam(p, "delay_analog", "Delay Analog", false);
	addChoiceParam(p, "delay_sync", "Delay Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "delay_sync_type", "Delay Sync Type", kSyncTypeChoices, 0);

	addBoolParam(p, "stutter_trig", "Stutter Trigger", false);
	addNormParam(p, "stutter_rate", "Stutter Rate", 0.5f);
	addBoolParam(p, "stutter_quantized", "Stutter Quantized", true);
	addBoolParam(p, "stutter_reverse", "Stutter Reverse", false);
	addBoolParam(p, "stutter_pingpong", "Stutter Ping-Pong", false);

	addChoiceParam(p, "reverb_model", "Reverb Model", kReverbModelChoices, 1);
	addNormParam(p, "reverb_amount", "Reverb Send", 0.0f);
	addNormParam(p, "reverb_room", "Reverb Room Size", 0.6f);
	addNormParam(p, "reverb_damp", "Reverb Damping", 0.72f);
	addNormParam(p, "reverb_width", "Reverb Width", 1.0f);
	addNormParam(p, "reverb_hpf", "Reverb HPF", 0.0f);
	addNormParam(p, "reverb_lpf", "Reverb LPF", 1.0f);

	addBoolParam(p, "comp_bypass", "Compressor Bypass", false);
	addNormParam(p, "comp_thresh", "Compressor Threshold", 0.0f);
	addNormParam(p, "comp_ratio", "Compressor Ratio", 0.5f);
	addNormParam(p, "comp_attack", "Compressor Attack", 0.04f);
	addNormParam(p, "comp_release", "Compressor Release", 0.04f);
	addNormParam(p, "comp_hpf", "Compressor SC HPF", 0.0f);
	addNormParam(p, "comp_blend", "Compressor Blend", 1.0f);

	addNormParam(p, "sidechain_duck", "Sidechain Duck Amount", 0.0f);
	addNormParam(p, "sidechain_shape", "Sidechain Shape", 0.36f);
	addBoolParam(p, "sidechain_midi_trig", "Sidechain MIDI Trigger", false);
	addChoiceParam(p, "sidechain_sync", "Sidechain Sync", kSyncLevelChoices, 0);
	addChoiceParam(p, "sidechain_sync_type", "Sidechain Sync Type", kSyncTypeChoices, 0);

	return {p.begin(), p.end()};
}

void FxParamBridge::bind(juce::AudioProcessorValueTreeState& apvts) {
	params_.clear();
	const auto& descs = getParamDescriptors();
	params_.reserve(descs.size());

	struct Mapping {
		const char* id;
		int32_t unpatchedId;
		bool bipolarSigned;
	};
	static constexpr Mapping kUnpatchedMap[] = {
	    {"fx_volume", params::UNPATCHED_VOLUME, false},
	    {"fx_pan", params::UNPATCHED_PAN, true},
	    {"lpf_freq", params::UNPATCHED_LPF_FREQ, false},
	    {"lpf_res", params::UNPATCHED_LPF_RES, false},
	    {"lpf_morph", params::UNPATCHED_LPF_MORPH, false},
	    {"hpf_freq", params::UNPATCHED_HPF_FREQ, false},
	    {"hpf_res", params::UNPATCHED_HPF_RES, false},
	    {"hpf_morph", params::UNPATCHED_HPF_MORPH, false},
	    {"srr", params::UNPATCHED_SAMPLE_RATE_REDUCTION, false},
	    {"bitcrush", params::UNPATCHED_BITCRUSHING, false},
	    {"modfx_rate", params::UNPATCHED_MOD_FX_RATE, false},
	    {"modfx_depth", params::UNPATCHED_MOD_FX_DEPTH, false},
	    {"modfx_feedback", params::UNPATCHED_MOD_FX_FEEDBACK, false},
	    {"modfx_offset", params::UNPATCHED_MOD_FX_OFFSET, false},
	    {"bass", params::UNPATCHED_BASS, true},
	    {"treble", params::UNPATCHED_TREBLE, true},
	    {"bass_freq", params::UNPATCHED_BASS_FREQ, false},
	    {"treble_freq", params::UNPATCHED_TREBLE_FREQ, false},
	    {"delay_rate", params::UNPATCHED_DELAY_RATE, false},
	    {"delay_amount", params::UNPATCHED_DELAY_AMOUNT, false},
	    {"stutter_rate", params::UNPATCHED_STUTTER_RATE, false},
	    {"reverb_amount", params::UNPATCHED_REVERB_SEND_AMOUNT, false},
	    {"sidechain_shape", params::UNPATCHED_SIDECHAIN_SHAPE, false},
	};

	for (const auto& d : descs) {
		BoundParam bp;
		bp.id = d.id;
		bp.rawValue = apvts.getRawParameterValue(d.id);
		bp.lastApplied = (bp.rawValue != nullptr) ? bp.rawValue->load(std::memory_order_relaxed) : 0.0f;
		for (const auto& m : kUnpatchedMap) {
			if (std::strcmp(d.id, m.id) == 0) {
				bp.isUnpatched = true;
				bp.engineParamId = m.unpatchedId;
				bp.isBipolarSigned = m.bipolarSigned;
				break;
			}
		}
		params_.push_back(std::move(bp));
	}
	pendingPresetValues_ = std::vector<std::atomic<float>>(params_.size());
	for (std::size_t i = 0; i < params_.size(); ++i) {
		pendingPresetValues_[i].store(params_[i].lastApplied, std::memory_order_relaxed);
	}
}

void FxParamBridge::applyDirtyParamsToEngine(GlobalEffectable& fx, ParamManagerForTimeline& pm, EngineContext& ctx,
                                             FxRuntimeSettings& runtime) {
	const uint64_t targetGen = presetGeneration_.load(std::memory_order_acquire);
	const uint64_t syncedGen = syncedGeneration_.load(std::memory_order_acquire);
	if (isSyncingFromPreset_.load(std::memory_order_acquire) || syncedGen != targetGen) {
		return;
	}
	if (audioAcknowledgedGen_ != syncedGen) {
		for (std::size_t i = 0; i < params_.size(); ++i) {
			params_[i].lastApplied = pendingPresetValues_[i].load(std::memory_order_relaxed);
		}
		audioAcknowledgedGen_ = syncedGen;
	}

	auto* unpatched = pm.getUnpatchedParamSet();
	for (auto& bp : params_) {
		if (bp.rawValue == nullptr) {
			continue;
		}
		const float newVal = bp.rawValue->load(std::memory_order_relaxed);
		if (std::abs(newVal - bp.lastApplied) <= kDirtyEpsilon) {
			continue;
		}
		bp.lastApplied = newVal;

		if (bp.isUnpatched && bp.engineParamId >= 0) {
			const int32_t q = bp.isBipolarSigned ? signedNormalizedToQ31(newVal) : normalizedToQ31(newVal);
			unpatched->params[bp.engineParamId].setCurrentValueBasicForSetup(q);
			continue;
		}

		const int intVal = static_cast<int>(std::lround(newVal));
		const std::string_view id(bp.id);

		if (id == "input_trim") {
			runtime.inputTrimDb = std::clamp(newVal, -24.0f, 24.0f);
		}
		else if (id == "output_trim") {
			runtime.outputTrimDb = std::clamp(newVal, -24.0f, 24.0f);
		}
		else if (id == "dry_wet") {
			runtime.dryWet = std::clamp(newVal, 0.0f, 1.0f);
		}
		else if (id == "master_bypass") {
			runtime.masterBypass = (intVal != 0);
		}
		else if (id == "lpf_mode") {
			fx.lpfMode = choiceIndexToLpfMode(intVal);
		}
		else if (id == "hpf_mode") {
			fx.hpfMode = choiceIndexToHpfMode(intVal);
		}
		else if (id == "filter_route") {
			fx.filterRoute = static_cast<FilterRoute>(std::clamp(intVal, 0, kNumFilterRoutes - 1));
		}
		else if (id == "wavefold") {
			runtime.wavefold = std::clamp(newVal, 0.0f, 1.0f);
		}
		else if (id == "clipping") {
			runtime.clippingAmount = std::clamp(intVal, 0, 15);
			fx.clippingAmount = static_cast<uint8_t>(runtime.clippingAmount);
		}
		else if (id == "modfx_type") {
			fx.modFXType_ = static_cast<ModFXType>(std::clamp(intVal, 0, kNumModFXTypes - 1));
		}
		else if (id == "delay_pingpong") {
			fx.delay.pingPong = (intVal != 0);
		}
		else if (id == "delay_analog") {
			fx.delay.analog = (intVal != 0);
		}
		else if (id == "delay_sync") {
			fx.delay.syncLevel = static_cast<SyncLevel>(std::clamp(intVal, 0, MAX_SYNC_LEVEL));
		}
		else if (id == "delay_sync_type") {
			fx.delay.syncType = indexToSyncType(intVal);
		}
		else if (id == "stutter_trig") {
			const bool want = (intVal != 0);
			if (want != runtime.stutterTrigger) {
				runtime.stutterTrigger = want;
				fx.stutterConfig.useSongStutter = false;
				if (want) {
					(void)ctx.stutterer.beginStutter(&fx, &pm, fx.stutterConfig, ctx.song.getInputTickMagnitude(),
					                                 ctx.transport.timePerInternalTickInverse);
				}
				else {
					ctx.stutterer.endStutter(&pm);
				}
			}
		}
		else if (id == "stutter_quantized") {
			fx.stutterConfig.quantized = (intVal != 0);
		}
		else if (id == "stutter_reverse") {
			fx.stutterConfig.reversed = (intVal != 0);
		}
		else if (id == "stutter_pingpong") {
			fx.stutterConfig.pingPong = (intVal != 0);
		}
		else if (id == "reverb_model") {
			const auto model = static_cast<deluge::dsp::Reverb::Model>(std::clamp(intVal, 0, 2));
			if (ctx.reverb.getModel() != model) {
				ctx.reverb.setModel(model);
			}
		}
		else if (id == "reverb_room") {
			ctx.reverb.setRoomSize(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_damp") {
			ctx.reverb.setDamping(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_width") {
			ctx.reverb.setWidth(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_hpf") {
			ctx.reverb.setHPF(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "reverb_lpf") {
			ctx.reverb.setLPF(std::clamp(newVal, 0.0f, 1.0f));
		}
		else if (id == "comp_bypass") {
			runtime.compBypass = (intVal != 0);
		}
		else if (id == "comp_thresh") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			unpatched->params[params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(q);
			fx.compressor.setThreshold(q);
		}
		else if (id == "comp_ratio") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			fx.compressor.setRatio(q);
		}
		else if (id == "comp_attack") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			fx.compressor.setAttack(q);
		}
		else if (id == "comp_release") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			fx.compressor.setRelease(q);
		}
		else if (id == "comp_hpf") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			fx.compressor.setSidechain(q);
		}
		else if (id == "comp_blend") {
			const int32_t q = std::clamp<int32_t>(
			    static_cast<int32_t>(std::llround(std::clamp(newVal, 0.0f, 1.0f) * 2147483647.0)), 0, 2147483647);
			fx.compressor.setBlend(q);
		}
		else if (id == "sidechain_duck") {
			runtime.sidechainDuckAmount = std::clamp(newVal, 0.0f, 1.0f);
			const int32_t q = (runtime.sidechainDuckAmount <= 0.0f) ? -2147483648
			                                                        : normalizedToQ31(runtime.sidechainDuckAmount);
			unpatched->params[params::UNPATCHED_SIDECHAIN_VOLUME].setCurrentValueBasicForSetup(q);
		}
		else if (id == "sidechain_midi_trig") {
			runtime.sidechainMidiDuckEnabled = (intVal != 0);
		}
		else if (id == "sidechain_sync") {
			runtime.sidechainSyncLevel = std::clamp(intVal, 0, MAX_SYNC_LEVEL);
			fx.sidechain.syncLevel = static_cast<SyncLevel>(runtime.sidechainSyncLevel);
		}
		else if (id == "sidechain_sync_type") {
			runtime.sidechainSyncType = std::clamp(intVal, 0, 2);
			fx.sidechain.syncType = indexToSyncType(runtime.sidechainSyncType);
		}
	}
}

void FxParamBridge::snapshotFromEngine(const GlobalEffectable& fx, ParamManagerForTimeline& pm,
                                         const EngineContext& ctx, const FxRuntimeSettings& runtime) noexcept {
	auto* unpatched = pm.getUnpatchedParamSet();
	auto& mutableReverb = const_cast<deluge::dsp::Reverb&>(ctx.reverb);
	auto& mutableComp = const_cast<RMSFeedbackCompressor&>(fx.compressor);

	for (std::size_t i = 0; i < params_.size(); ++i) {
		auto& bp = params_[i];
		float v = bp.lastApplied;
		if (bp.isUnpatched && bp.engineParamId >= 0) {
			const int32_t q = unpatched->getValue(bp.engineParamId);
			v = bp.isBipolarSigned ? q31ToSignedNormalized(q) : q31ToNormalized(q);
		}
		else {
			const std::string_view id(bp.id);
			if (id == "input_trim") {
				v = runtime.inputTrimDb;
			}
			else if (id == "output_trim") {
				v = runtime.outputTrimDb;
			}
			else if (id == "dry_wet") {
				v = runtime.dryWet;
			}
			else if (id == "master_bypass") {
				v = runtime.masterBypass ? 1.0f : 0.0f;
			}
			else if (id == "lpf_mode") {
				v = static_cast<float>(lpfModeToChoiceIndex(fx.lpfMode));
			}
			else if (id == "hpf_mode") {
				v = static_cast<float>(hpfModeToChoiceIndex(fx.hpfMode));
			}
			else if (id == "filter_route") {
				v = static_cast<float>(util::to_underlying(fx.filterRoute));
			}
			else if (id == "wavefold") {
				v = runtime.wavefold;
			}
			else if (id == "clipping") {
				v = static_cast<float>(runtime.clippingAmount);
			}
			else if (id == "modfx_type") {
				v = static_cast<float>(util::to_underlying(fx.modFXType_));
			}
			else if (id == "delay_pingpong") {
				v = fx.delay.pingPong ? 1.0f : 0.0f;
			}
			else if (id == "delay_analog") {
				v = fx.delay.analog ? 1.0f : 0.0f;
			}
			else if (id == "delay_sync") {
				v = static_cast<float>(std::clamp<int>(fx.delay.syncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "delay_sync_type") {
				v = static_cast<float>(syncTypeToIndex(fx.delay.syncType));
			}
			else if (id == "stutter_trig") {
				v = runtime.stutterTrigger ? 1.0f : 0.0f;
			}
			else if (id == "stutter_quantized") {
				v = fx.stutterConfig.quantized ? 1.0f : 0.0f;
			}
			else if (id == "stutter_reverse") {
				v = fx.stutterConfig.reversed ? 1.0f : 0.0f;
			}
			else if (id == "stutter_pingpong") {
				v = fx.stutterConfig.pingPong ? 1.0f : 0.0f;
			}
			else if (id == "reverb_model") {
				v = static_cast<float>(util::to_underlying(mutableReverb.getModel()));
			}
			else if (id == "reverb_room") {
				v = mutableReverb.getRoomSize();
			}
			else if (id == "reverb_damp") {
				v = mutableReverb.getDamping();
			}
			else if (id == "reverb_width") {
				v = mutableReverb.getWidth();
			}
			else if (id == "reverb_hpf") {
				v = mutableReverb.getHPF();
			}
			else if (id == "reverb_lpf") {
				v = mutableReverb.getLPF();
			}
			else if (id == "comp_bypass") {
				v = runtime.compBypass ? 1.0f : 0.0f;
			}
			else if (id == "comp_thresh") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getThreshold()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_ratio") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getRatio()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_attack") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getAttack()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_release") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getRelease()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_hpf") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getSidechain()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "comp_blend") {
				v = static_cast<float>(std::clamp<double>(
				    static_cast<double>(mutableComp.getBlend()) / 2147483647.0, 0.0, 1.0));
			}
			else if (id == "sidechain_duck") {
				v = runtime.sidechainDuckAmount;
			}
			else if (id == "sidechain_midi_trig") {
				v = runtime.sidechainMidiDuckEnabled ? 1.0f : 0.0f;
			}
			else if (id == "sidechain_sync") {
				v = static_cast<float>(std::clamp(runtime.sidechainSyncLevel, 0, MAX_SYNC_LEVEL));
			}
			else if (id == "sidechain_sync_type") {
				v = static_cast<float>(std::clamp(runtime.sidechainSyncType, 0, 2));
			}
		}

		pendingPresetValues_[i].store(v, std::memory_order_relaxed);
		if (bp.rawValue != nullptr) {
			bp.lastApplied = bp.rawValue->load(std::memory_order_relaxed);
		}
	}

	presetGeneration_.fetch_add(1, std::memory_order_release);
}

void FxParamBridge::syncSnapshotToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts) {
	isSyncingFromPreset_.store(true, std::memory_order_release);
	const uint64_t targetGen = presetGeneration_.load(std::memory_order_acquire);
	for (std::size_t i = 0; i < params_.size(); ++i) {
		if (auto* param = apvts.getParameter(params_[i].id)) {
			const float targetVal = pendingPresetValues_[i].load(std::memory_order_relaxed);
			const float norm = param->convertTo0to1(targetVal);
			if (std::abs(param->getValue() - norm) > kDirtyEpsilon) {
				param->setValueNotifyingHost(norm);
			}
		}
	}
	syncedGeneration_.store(targetGen, std::memory_order_release);
	isSyncingFromPreset_.store(false, std::memory_order_release);
}

} // namespace deluge::vst
