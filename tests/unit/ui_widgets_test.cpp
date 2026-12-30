#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common/param_bridge.h"
#include "common/param_group_panel.h"
#include "common/ui/arp_pattern_display.h"
#include "common/ui/deluge_knob.h"
#include "common/ui/deluge_look_and_feel.h"
#include "common/ui/deluge_theme.h"
#include "common/ui/dx7_algo_scope.h"
#include "common/ui/envelope_graph.h"
#include "common/ui/filter_curve_display.h"
#include "common/ui/fx_visualizers.h"
#include "common/ui/gold_encoder.h"
#include "common/ui/lfo_graph.h"
#include "common/ui/mod_source_pill.h"
#include "common/ui/osc_wave_display.h"
#include "common/ui/rgb_pad_button.h"
#include "common/ui/seven_seg_display.h"
#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "host_shim/vst_sound.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <set>
#include <string>
#include <vector>

namespace {

juce::Image renderToImage(juce::Component& comp, int width = 240, int height = 240) {
	comp.setSize(width, height);
	comp.resized();
	juce::Image img(juce::Image::ARGB, width, height, true);
	juce::Graphics g(img);
	g.fillAll(deluge::vst::ui::Theme::colour(deluge::vst::ui::Theme::kBgChassis));
	comp.paintEntireComponent(g, false);
	return img;
}

int countDifferingPixels(const juce::Image& a, const juce::Image& b) {
	REQUIRE(a.getWidth() == b.getWidth());
	REQUIRE(a.getHeight() == b.getHeight());
	int diff = 0;
	for (int y = 0; y < a.getHeight(); ++y) {
		for (int x = 0; x < a.getWidth(); ++x) {
			if (a.getPixelAt(x, y) != b.getPixelAt(x, y)) {
				++diff;
			}
		}
	}
	return diff;
}

void setParamDenorm(deluge::vst::SynthProcessor& proc, const char* id, float val) {
	auto* param = proc.getApvts().getParameter(id);
	REQUIRE(param != nullptr);
	param->setValueNotifyingHost(param->convertTo0to1(val));
}

void setParamNorm(deluge::vst::SynthProcessor& proc, const char* id, float norm) {
	auto* param = proc.getApvts().getParameter(id);
	REQUIRE(param != nullptr);
	param->setValueNotifyingHost(std::clamp(norm, 0.0f, 1.0f));
}

} // namespace

TEST_CASE("UiWidgetsTest: DelugeTheme PatchSource colors and pure-2D widget pixel diffs", "[ws1][ui][widgets]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;
	using namespace deluge::vst::ui;

	// All 15 PatchSource colors are valid & non-muted, and sentinel values map safely.
	for (int s = 0; s < kNumPatchSources; ++s) {
		const auto src = static_cast<PatchSource>(s);
		REQUIRE(Theme::colourForPatchSource(src) != Theme::colour(Theme::kTextMuted));
		REQUIRE(std::string(Theme::shortLabelForPatchSource(src)) != "--");
		REQUIRE(std::string(Theme::pillNameForPatchSource(src)) != "NONE");
	}
	REQUIRE(Theme::colourForPatchSource(PatchSource::NONE) == Theme::colour(Theme::kTextMuted));
	REQUIRE(Theme::colourForPatchSource(PatchSource::SOON) == Theme::colour(Theme::kTextMuted));
	REQUIRE(Theme::colourForPatchSource(PatchSource::NOT_AVAILABLE) == Theme::colour(Theme::kTextMuted));

	DelugeLookAndFeel laf;

	// 1. DelugeKnob: 0% vs 100% vs modulated vs dimmed
	{
		SynthProcessor proc;
		DelugeKnob knob("LPF FREQ");
		knob.setLookAndFeel(&laf);
		knob.bindParameter(proc.getApvts(), "lpf_freq");

		setParamNorm(proc, "lpf_freq", 0.0f);
		const auto img0 = renderToImage(knob);

		setParamNorm(proc, "lpf_freq", 1.0f);
		const auto img100 = renderToImage(knob);
		REQUIRE(countDifferingPixels(img0, img100) > 40);
		REQUIRE(knob.slider().getTextFromValue(0.652) == "0.65");
		REQUIRE(knob.slider().getTextFromValue(-0.001) == "0.00");

		knob.setModSlots({
		    {PatchSource::ENVELOPE_1, 0.45f, true, true},
		    {PatchSource::LFO_GLOBAL_1, -0.35f, false, true},
		    {PatchSource::VELOCITY, 0.25f, true, true},
		});
		const auto imgMod = renderToImage(knob);
		REQUIRE(countDifferingPixels(img100, imgMod) > 80);

		knob.setDimmedUnavailable(true, "N/A DX7");
		const auto imgDim = renderToImage(knob);
		REQUIRE(countDifferingPixels(imgMod, imgDim) > 100);

		knob.setLookAndFeel(nullptr);
	}

	// 2. GoldEncoder: 0% vs 100% (gold dial + 4-LED ladder)
	{
		SynthProcessor proc;
		GoldEncoder enc("POST LEVEL");
		enc.bindParameter(proc.getApvts(), "volume");

		setParamNorm(proc, "volume", 0.0f);
		const auto img0 = renderToImage(enc);

		setParamNorm(proc, "volume", 1.0f);
		const auto img100 = renderToImage(enc);
		REQUIRE(countDifferingPixels(img0, img100) > 60);
	}

	// 3. RgbPadButton: Off vs Dim vs Lit
	{
		RgbPadButton pad("HOLD", Theme::colour(Theme::kPadAmber), RgbPadButton::InteractionMode::Toggle);
		pad.setPadState(RgbPadButton::PadState::Off);
		const auto imgOff = renderToImage(pad);

		pad.setPadState(RgbPadButton::PadState::Dim);
		const auto imgDim = renderToImage(pad);
		REQUIRE(countDifferingPixels(imgOff, imgDim) > 100);

		pad.setPadState(RgbPadButton::PadState::Lit);
		const auto imgLit = renderToImage(pad);
		REQUIRE(countDifferingPixels(imgDim, imgLit) > 200);
	}

	// 4. SevenSegDisplay: "0000" vs "8888" vs "120."
	{
		SevenSegDisplay seg(4);
		seg.setText("0000");
		const auto img0 = renderToImage(seg, 240, 96);

		seg.setText("8888");
		const auto img8 = renderToImage(seg, 240, 96);
		REQUIRE(countDifferingPixels(img0, img8) > 80);

		seg.setText("120.");
		const auto imgBpm = renderToImage(seg, 240, 96);
		REQUIRE(countDifferingPixels(img8, imgBpm) > 80);
	}

	// 5. ModSourcePill: idle vs active/selected with cable badge & activity bar
	{
		ModSourcePill pill(PatchSource::LFO_GLOBAL_1);
		const auto imgIdle = renderToImage(pill, 120, 36);

		pill.setCableCount(3);
		pill.setActivityLevel(0.85f);
		pill.setSelected(true);
		const auto imgActive = renderToImage(pill, 120, 36);
		REQUIRE(countDifferingPixels(imgIdle, imgActive) > 80);
	}

	// 6. StereoLevelMeter: silence vs hot stereo signal
	{
		StereoLevelMeter meter("OUT");
		meter.setLevels(0.0f, 0.0f);
		const auto imgQuiet = renderToImage(meter, 140, 44);

		meter.setLevels(0.95f, 0.55f);
		const auto imgHot = renderToImage(meter, 140, 44);
		REQUIRE(countDifferingPixels(imgQuiet, imgHot) > 40);
	}

	// 7. LookAndFeel ComboBox / ToggleButton / TextButton / TabbedComponent offscreen render
	{
		juce::ComboBox combo;
		combo.setLookAndFeel(&laf);
		combo.addItemList({"Subtractive", "FM", "RingMod"}, 1);
		combo.setSelectedId(1, juce::dontSendNotification);
		const auto c1 = renderToImage(combo, 160, 36);
		combo.setSelectedId(2, juce::dontSendNotification);
		const auto c2 = renderToImage(combo, 160, 36);
		REQUIRE(countDifferingPixels(c1, c2) > 20);
		combo.setLookAndFeel(nullptr);

		juce::ToggleButton toggle("PING-PONG");
		toggle.setLookAndFeel(&laf);
		toggle.setToggleState(false, juce::dontSendNotification);
		const auto tOff = renderToImage(toggle, 140, 36);
		toggle.setToggleState(true, juce::dontSendNotification);
		const auto tOn = renderToImage(toggle, 140, 36);
		REQUIRE(countDifferingPixels(tOff, tOn) > 40);
		toggle.setLookAndFeel(nullptr);

		juce::TextButton btn("HOLD");
		btn.setLookAndFeel(&laf);
		btn.setClickingTogglesState(true);
		btn.setToggleState(false, juce::dontSendNotification);
		const auto bOff = renderToImage(btn, 100, 32);
		btn.setToggleState(true, juce::dontSendNotification);
		const auto bOn = renderToImage(btn, 100, 32);
		REQUIRE(countDifferingPixels(bOff, bOn) > 30);
		btn.setLookAndFeel(nullptr);

		juce::TabbedComponent tabs(juce::TabbedButtonBar::TabsAtTop);
		tabs.setLookAndFeel(&laf);
		tabs.addTab("SYNTH", Theme::colour(Theme::kBgChassis), new juce::Component(), true);
		tabs.addTab("FX", Theme::colour(Theme::kBgChassis), new juce::Component(), true);
		tabs.setCurrentTabIndex(0);
		const auto tab0 = renderToImage(tabs, 240, 120);
		tabs.setCurrentTabIndex(1);
		const auto tab1 = renderToImage(tabs, 240, 120);
		tabs.setCurrentTabIndex(0);
		const auto imgTabBar = renderToImage(tabs, 420, 120);
		REQUIRE(countDifferingPixels(tab0, tab1) > 40);
		// Verify inactive tab ("FX") text is not occluded by drawTabAreaBehindFrontButton
		bool foundInactiveText = false;
		const juce::Colour textMutedCol = Theme::colour(Theme::kTextMuted);
		for (int x = 80; x < 160 && !foundInactiveText; ++x) {
			for (int y = 4; y < 28; ++y) {
				if (imgTabBar.getPixelAt(x, y) == textMutedCol) {
					foundInactiveText = true;
					break;
				}
			}
		}
		REQUIRE(foundInactiveText);
		tabs.clearTabs();
		tabs.setLookAndFeel(nullptr);
	}

	// 8. DelugeKnob >3 slot truncation + DragAndDropTarget / badge callbacks + DelugeTheme chassis helpers
	{
		DelugeKnob knob("PITCH", true);
		knob.setLookAndFeel(&laf);
		knob.setModSlots({
		    {PatchSource::ENVELOPE_0, 0.3f, true, true},
		    {PatchSource::LFO_GLOBAL_1, -0.4f, true, true},
		    {PatchSource::VELOCITY, 0.5f, false, true},
		    {PatchSource::RANDOM, 0.2f, true, true},
		});
		REQUIRE(knob.getModSlots().size() == 3);
		const auto smallKnobImg = renderToImage(knob, 64, 82);
		REQUIRE(smallKnobImg.isValid());

		bool dropped = false;
		knob.canAcceptModSource = [](PatchSource src) { return src != PatchSource::ENVELOPE_0; };
		knob.onModDrop = [&](PatchSource) { dropped = true; };
		const juce::String disallowedDesc =
		    juce::String(kModSourceDragPrefix) + juce::String(util::to_underlying(PatchSource::ENVELOPE_0));
		knob.itemDropped({disallowedDesc, &knob, {10, 10}});
		REQUIRE_FALSE(dropped);

		const juce::String allowedDesc =
		    juce::String(kModSourceDragPrefix) + juce::String(util::to_underlying(PatchSource::VELOCITY));
		knob.itemDropped({allowedDesc, &knob, {10, 10}});
		REQUIRE(dropped);
		knob.setLookAndFeel(nullptr);

		juce::Image chassis(juce::Image::ARGB, 240, 120, true);
		juce::Graphics cg(chassis);
		cg.fillAll(Theme::colour(Theme::kBgChassis));
		Theme::drawWalnutSideRails(cg, chassis.getBounds().toFloat());
		Theme::drawSilkscreenModuleBox(cg, {24.0f, 8.0f, 192.0f, 104.0f}, "OSC 1");
		Theme::drawSignalFlowArrow(cg, {30.0f, 60.0f}, {90.0f, 60.0f});
		REQUIRE(chassis.getPixelAt(6, 60) != Theme::colour(Theme::kBgChassis));
	}
}

TEST_CASE("UiWidgetsTest: DelugeKnob rebindParameter never clobbers previous parameter", "[ws1][ui][rebind]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;
	using namespace deluge::vst::ui;

	SynthProcessor proc;
	auto& apvts = proc.getApvts();

	auto* env1Atk = apvts.getParameter("env1_attack");
	auto* env2Atk = apvts.getParameter("env2_attack");
	REQUIRE(env1Atk != nullptr);
	REQUIRE(env2Atk != nullptr);

	env1Atk->setValueNotifyingHost(0.25f);
	env2Atk->setValueNotifyingHost(0.80f);

	DelugeKnob knob("ATTACK");
	knob.bindParameter(apvts, "env1_attack");
	REQUIRE(knob.slider().getValue() == Catch::Approx(0.25).margin(1e-4));

	// Rebind to env2_attack: env1_attack must remain exactly 0.25f!
	knob.rebindParameter(apvts, "env2_attack", "ENV2 ATK", false);
	REQUIRE(env1Atk->getValue() == Catch::Approx(0.25f).margin(1e-5f));
	REQUIRE(knob.slider().getValue() == Catch::Approx(0.80).margin(1e-4));

	// Mutating knob slider after rebind must only affect env2_attack, never env1_attack
	knob.slider().setValue(0.62, juce::sendNotificationSync);
	REQUIRE(env1Atk->getValue() == Catch::Approx(0.25f).margin(1e-5f));
	REQUIRE(env2Atk->getValue() == Catch::Approx(0.62f).margin(1e-4f));
}

TEST_CASE("UiWidgetsTest: SynthParamBridge +30 parity (134 params), engine round-trip, notePattern, and DSP effect",
          "[ws1][bridge][parity]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;

	// 1. Descriptor count == 134, unique IDs, exact match with createParameterLayout(), and volume-inspecific helpers
	const auto& descs = SynthParamBridge::getParamDescriptors();
	REQUIRE(descs.size() == 134);
	{
		std::set<std::string> uniqueIds;
		for (const auto& d : descs) {
			REQUIRE(uniqueIds.insert(d.id).second);
		}
	}

	SynthProcessor proc;
	auto& apvts = proc.getApvts();
	for (const auto& d : descs) {
		REQUIRE(apvts.getParameter(d.id) != nullptr);
		REQUIRE(apvts.getRawParameterValue(d.id) != nullptr);
	}

	REQUIRE(SynthParamBridge::resolveModDestParamId("volume", PatchSource::VELOCITY)
	        == deluge::modulation::params::LOCAL_VOLUME);
	REQUIRE(SynthParamBridge::resolveModDestParamId("volume", PatchSource::SIDECHAIN)
	        == deluge::modulation::params::GLOBAL_VOLUME_POST_REVERB_SEND);
	REQUIRE(SynthParamBridge::apvtsIdForPatchedEngineParamId(deluge::modulation::params::LOCAL_VOLUME) == "volume");
	REQUIRE(SynthParamBridge::apvtsIdForPatchedEngineParamId(deluge::modulation::params::GLOBAL_VOLUME_POST_REVERB_SEND)
	        == "volume");

	// 2. Set all 13 new FX parity params + 17 new Arp params + notePattern[16], process audio, export state, reload
	proc.prepareToPlay(44100.0, 64);

	// +13 FX parity
	setParamNorm(proc, "bass_freq", 0.25f);
	setParamNorm(proc, "treble_freq", 0.78f);
	setParamDenorm(proc, "stutter_quantized", 0.0f);
	setParamDenorm(proc, "stutter_reverse", 1.0f);
	setParamDenorm(proc, "stutter_pingpong", 1.0f);
	setParamNorm(proc, "comp_thresh", 0.45f);
	setParamNorm(proc, "comp_ratio", 0.80f);
	setParamNorm(proc, "comp_attack", 0.22f);
	setParamNorm(proc, "comp_release", 0.61f);
	setParamNorm(proc, "comp_hpf", 0.35f);
	setParamNorm(proc, "comp_blend", 0.75f);
	setParamNorm(proc, "sidechain_duck", 0.68f);
	setParamDenorm(proc, "sidechain_sync", 4.0f);
	setParamDenorm(proc, "sidechain_sync_type", 2.0f); // Dotted

	// +17 Arp parity
	setParamDenorm(proc, "arp_mode", 1.0f);
	setParamDenorm(proc, "arp_note_mode", 8.0f); // Pattern
	setParamNorm(proc, "arp_rhythm", 0.30f);
	setParamNorm(proc, "arp_sequence_length", 0.40f);
	setParamNorm(proc, "arp_chord_polyphony", 0.50f);
	setParamNorm(proc, "arp_ratchet_amount", 0.25f);
	setParamDenorm(proc, "arp_step_repeat", 3.0f);
	setParamDenorm(proc, "arp_mpe_velocity", 1.0f); // Aftertouch
	setParamDenorm(proc, "arp_randomizer_lock", 1.0f);
	setParamNorm(proc, "arp_note_prob", 0.85f);
	setParamNorm(proc, "arp_bass_prob", 0.20f);
	setParamNorm(proc, "arp_swap_prob", 0.15f);
	setParamNorm(proc, "arp_glide_prob", 0.10f);
	setParamNorm(proc, "arp_reverse_prob", 0.12f);
	setParamNorm(proc, "arp_chord_prob", 0.18f);
	setParamNorm(proc, "arp_ratchet_prob", 0.22f);
	setParamNorm(proc, "arp_spread_velocity", 0.33f);
	setParamNorm(proc, "arp_spread_gate", 0.44f);
	setParamNorm(proc, "arp_spread_octave", 0.28f);

	std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> customPattern{};
	for (std::size_t i = 0; i < customPattern.size(); ++i) {
		customPattern[i] = static_cast<int8_t>((i * 3u) % (i + 1u));
	}
	proc.setArpNotePattern(customPattern);

	{
		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
		proc.processBlock(audio, midi);
	}

	juce::MemoryBlock state;
	proc.getStateInformation(state);
	proc.releaseResources();

	SynthProcessor proc2;
	proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
	proc2.flushPendingPresetForTesting();

	auto checkApprox = [&](const char* id, float expected, float margin = 0.01f) {
		auto* p = proc2.getApvts().getParameter(id);
		REQUIRE(p != nullptr);
		REQUIRE(p->convertFrom0to1(p->getValue()) == Catch::Approx(expected).margin(margin));
	};

	checkApprox("bass_freq", 0.25f);
	checkApprox("treble_freq", 0.78f);
	checkApprox("stutter_quantized", 0.0f, 0.001f);
	checkApprox("stutter_reverse", 1.0f, 0.001f);
	checkApprox("stutter_pingpong", 1.0f, 0.001f);
	checkApprox("comp_thresh", 0.45f);
	checkApprox("comp_ratio", 0.80f);
	checkApprox("comp_attack", 0.22f);
	checkApprox("comp_release", 0.61f);
	checkApprox("comp_hpf", 0.35f);
	checkApprox("comp_blend", 0.75f);
	checkApprox("sidechain_duck", 0.68f);
	checkApprox("sidechain_sync", 4.0f, 0.01f);
	checkApprox("sidechain_sync_type", 2.0f, 0.01f);

	checkApprox("arp_mode", 1.0f, 0.01f);
	checkApprox("arp_note_mode", 8.0f, 0.01f);
	checkApprox("arp_rhythm", 0.30f);
	checkApprox("arp_sequence_length", 0.40f);
	checkApprox("arp_chord_polyphony", 0.50f);
	checkApprox("arp_ratchet_amount", 0.25f);
	checkApprox("arp_step_repeat", 3.0f, 0.01f);
	checkApprox("arp_mpe_velocity", 1.0f, 0.01f);
	checkApprox("arp_randomizer_lock", 1.0f, 0.001f);
	checkApprox("arp_note_prob", 0.85f);
	checkApprox("arp_bass_prob", 0.20f);
	checkApprox("arp_swap_prob", 0.15f);
	checkApprox("arp_glide_prob", 0.10f);
	checkApprox("arp_reverse_prob", 0.12f);
	checkApprox("arp_chord_prob", 0.18f);
	checkApprox("arp_ratchet_prob", 0.22f);
	checkApprox("arp_spread_velocity", 0.33f);
	checkApprox("arp_spread_gate", 0.44f);
	checkApprox("arp_spread_octave", 0.28f);
	REQUIRE(proc2.getArpNotePattern() == customPattern);

	// 3. Verify compressor and arp_note_prob == 0 actually affect Sound::render() audio
	{
		// arp_note_prob = 0.0 -> Arp drops all notes -> silent output
		SynthProcessor arpSilent;
		arpSilent.prepareToPlay(44100.0, 64);
		setParamDenorm(arpSilent, "arp_mode", 1.0f);
		setParamNorm(arpSilent, "arp_note_prob", 0.0f);

		juce::AudioBuffer<float> buf(2, 64);
		juce::MidiBuffer midiOn;
		midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		juce::MidiBuffer emptyMidi;
		double maxAbs = 0.0;
		for (int b = 0; b < 8; ++b) {
			buf.clear();
			arpSilent.processBlock(buf, b == 0 ? midiOn : emptyMidi);
			for (int i = 0; i < 64; ++i) {
				maxAbs = std::max(maxAbs, static_cast<double>(std::abs(buf.getSample(0, i))));
			}
		}
		REQUIRE(maxAbs < 1e-5);
		arpSilent.releaseResources();
	}

	{
		// arp_rhythm > 0 produces a different rhythmic pattern than arp_rhythm == 0
		auto renderArpRhythm = [](float rhythmNorm) {
			SynthProcessor s;
			s.prepareToPlay(44100.0, 64);
			setParamDenorm(s, "arp_mode", 1.0f);
			setParamNorm(s, "arp_rate", 0.9f);
			setParamNorm(s, "arp_rhythm", rhythmNorm);
			std::vector<float> out;
			juce::AudioBuffer<float> buf(2, 64);
			juce::MidiBuffer midiOn;
			midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
			midiOn.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
			juce::MidiBuffer empty;
			for (int b = 0; b < 120; ++b) {
				buf.clear();
				s.processBlock(buf, b == 0 ? midiOn : empty);
				for (int i = 0; i < 64; ++i) {
					out.push_back(buf.getSample(0, i));
				}
			}
			s.releaseResources();
			return out;
		};
		REQUIRE(renderArpRhythm(0.0f) != renderArpRhythm(0.05f)); // rhythm index 0 ("None") vs index > 0 ("00-")
	}

	{
		// stutter_trig + stutter_reverse alters Synth audio vs dry
		auto renderStutter = [](bool reverse) {
			SynthProcessor s;
			s.prepareToPlay(44100.0, 64);
			setParamNorm(s, "stutter_rate", 0.9f);
			setParamDenorm(s, "stutter_quantized", 0.0f);
			setParamDenorm(s, "stutter_reverse", reverse ? 1.0f : 0.0f);
			std::vector<float> out;
			juce::AudioBuffer<float> buf(2, 64);
			juce::MidiBuffer midiOn;
			midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
			juce::MidiBuffer empty;
			for (int b = 0; b < 120; ++b) {
				if (b == 4) {
					setParamDenorm(s, "stutter_trig", 1.0f);
				}
				buf.clear();
				s.processBlock(buf, b == 0 ? midiOn : empty);
				for (int i = 0; i < 64; ++i) {
					out.push_back(buf.getSample(0, i));
				}
			}
			s.releaseResources();
			return out;
		};
		REQUIRE(renderStutter(false) != renderStutter(true));
	}

	{
		// comp_thresh + comp_ratio alters Synth audio compared to comp_thresh = 0
		auto renderSynth = [](float compThresh, float compRatio) {
			SynthProcessor s;
			s.prepareToPlay(44100.0, 64);
			setParamNorm(s, "comp_thresh", compThresh);
			setParamNorm(s, "comp_ratio", compRatio);
			std::vector<float> out;
			juce::AudioBuffer<float> buf(2, 64);
			for (int b = 0; b < 16; ++b) {
				buf.clear();
				juce::MidiBuffer midi;
				if (b == 0) {
					midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(127)), 0);
				}
				s.processBlock(buf, midi);
				for (int i = 0; i < 64; ++i) {
					out.push_back(buf.getSample(0, i));
				}
			}
			s.releaseResources();
			return out;
		};
		const auto dryOut = renderSynth(0.0f, 0.5f);
		const auto compOut = renderSynth(0.85f, 0.95f);
		REQUIRE(dryOut != compOut);
	}
}

TEST_CASE("UiWidgetsTest: WS2 pure-2D visualizers math, gestures, bounds, and pixel diffs", "[ws2][ui][visualizers]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;
	using namespace deluge::vst::ui;

	// 1. OscWaveDisplay: all OscType values + FM + RINGMOD + extreme PW produce finite samples in [-1.05, 1.05]
	//    and distinct offscreen images for SINE vs SAW vs SQUARE.
	{
		constexpr std::array<OscType, 12> kAllOscTypes{
		    OscType::SINE,        OscType::TRIANGLE, OscType::SQUARE,       OscType::ANALOG_SQUARE,
		    OscType::SAW,         OscType::ANALOG_SAW_2, OscType::WAVETABLE, OscType::SAMPLE,
		    OscType::DX7,         OscType::INPUT_L,  OscType::INPUT_R,      OscType::INPUT_STEREO,
		};
		constexpr std::array<SynthMode, 3> kModes{
		    SynthMode::SUBTRACTIVE,
		    SynthMode::FM,
		    SynthMode::RINGMOD,
		};
		constexpr std::array<float, 3> kPws{0.0f, 0.5f, 1.0f};

		std::vector<float> samples;
		for (OscType ot : kAllOscTypes) {
			for (SynthMode sm : kModes) {
				for (float pw : kPws) {
					OscWaveDisplay::Params p;
					p.oscType = ot;
					p.synthMode = sm;
					p.pulseWidth01 = pw;
					p.waveIndex01 = pw;
					p.modAmount01 = 0.75f;
					p.modFeedback01 = 0.4f;
					p.carrierFeedback01 = 0.3f;
					OscWaveDisplay::generateCycleSamples(p, samples, 120, 2);
					REQUIRE(samples.size() == 120);
					for (float v : samples) {
						REQUIRE(std::isfinite(v));
						REQUIRE(v >= -1.05f);
						REQUIRE(v <= 1.05f);
					}
				}
			}
		}

		OscWaveDisplay oscDisp;
		OscWaveDisplay::Params pSine;
		pSine.oscType = OscType::SINE;
		oscDisp.setParams(pSine);
		const auto imgSine = renderToImage(oscDisp, 240, 240);

		OscWaveDisplay::Params pSaw;
		pSaw.oscType = OscType::SAW;
		oscDisp.setParams(pSaw);
		const auto imgSaw = renderToImage(oscDisp, 240, 240);

		OscWaveDisplay::Params pSq;
		pSq.oscType = OscType::SQUARE;
		oscDisp.setParams(pSq);
		const auto imgSq = renderToImage(oscDisp, 240, 240);

		REQUIRE(countDifferingPixels(imgSine, imgSaw) > 150);
		REQUIRE(countDifferingPixels(imgSaw, imgSq) > 150);
		REQUIRE(countDifferingPixels(imgSine, imgSq) > 150);
	}

	// 2. Dx7AlgoScope: all 32 FmCore::algorithms layout within bounds without OP overlap,
	//    OP1..OP6 click toggles state, and distinct images for Alg #1 vs #5 vs #32 and FM-override badge.
	{
		const juce::Rectangle<float> bounds(0.0f, 0.0f, 220.0f, 120.0f);
		for (int alg = 0; alg < 32; ++alg) {
			const auto layout = Dx7AlgoScope::computeAlgorithmLayout(alg, bounds);
			bool hasCarrier = false;
			for (int i = 0; i < 6; ++i) {
				const auto& r = layout.ops[static_cast<std::size_t>(i)].rect;
				REQUIRE(r.getWidth() > 4.0f);
				REQUIRE(r.getHeight() > 4.0f);
				REQUIRE(bounds.contains(r));
				if (layout.ops[static_cast<std::size_t>(i)].isCarrier) {
					hasCarrier = true;
				}
				for (int j = i + 1; j < 6; ++j) {
					REQUIRE_FALSE(r.intersects(layout.ops[static_cast<std::size_t>(j)].rect));
				}
			}
			REQUIRE(hasCarrier);
			for (const auto& edge : layout.edges) {
				REQUIRE(edge.fromOp >= 1);
				REQUIRE(edge.fromOp <= 6);
				REQUIRE(edge.toOp >= 1);
				REQUIRE(edge.toOp <= 6);
				REQUIRE(edge.fromOp != edge.toOp);
			}
		}

		// Canonical DX7 topology assertions for Alg #1 (idx 0), Alg #4 (idx 3), Alg #6 (idx 5), Alg #16 (idx 15), Alg #32 (idx 31)
		auto edgeSetOf = [](const Dx7AlgoScope::AlgorithmLayout& l) {
			std::set<std::pair<int, int>> s;
			for (const auto& e : l.edges) {
				s.emplace(e.fromOp, e.toOp);
			}
			return s;
		};
		auto carrierCountOf = [](const Dx7AlgoScope::AlgorithmLayout& l) {
			int count = 0;
			for (const auto& op : l.ops) {
				if (op.isCarrier) {
					++count;
				}
			}
			return count;
		};
		{
			// Alg #1: 2 carriers (OP1, OP3), edges 6->5->4->3 and 2->1
			const auto l1 = Dx7AlgoScope::computeAlgorithmLayout(0, bounds);
			REQUIRE(carrierCountOf(l1) == 2);
			REQUIRE(l1.ops[0].isCarrier);
			REQUIRE(l1.ops[2].isCarrier);
			REQUIRE(edgeSetOf(l1) == std::set<std::pair<int, int>>{{6, 5}, {5, 4}, {4, 3}, {2, 1}});
			REQUIRE(l1.ops[5].hasFeedbackIn);
			REQUIRE(l1.ops[5].hasFeedbackOut);

			// Alg #16: 1 carrier (OP1), edges 6->5->1, 4->3->1, 2->1
			const auto l16 = Dx7AlgoScope::computeAlgorithmLayout(15, bounds);
			REQUIRE(carrierCountOf(l16) == 1);
			REQUIRE(l16.ops[0].isCarrier);
			REQUIRE(edgeSetOf(l16) == std::set<std::pair<int, int>>{{6, 5}, {5, 1}, {4, 3}, {3, 1}, {2, 1}});

			// Alg #32: 6 carriers, 0 edges
			const auto l32 = Dx7AlgoScope::computeAlgorithmLayout(31, bounds);
			REQUIRE(carrierCountOf(l32) == 6);
			REQUIRE(l32.edges.empty());

			// Alg #4 (idx 3): multi-op feedback FB_IN on OP6 (0xc1), FB_OUT on OP4 (0x94)
			const auto l4 = Dx7AlgoScope::computeAlgorithmLayout(3, bounds);
			REQUIRE(l4.ops[5].hasFeedbackIn);
			REQUIRE(l4.ops[5].hasFeedbackOut);
			REQUIRE(l4.ops[3].hasFeedbackOut);
			REQUIRE_FALSE(l4.ops[3].hasFeedbackIn);

			// Alg #6 (idx 5): multi-op feedback FB_IN on OP6 (0xc1), FB_OUT on OP5 (0x94)
			const auto l6 = Dx7AlgoScope::computeAlgorithmLayout(5, bounds);
			REQUIRE(l6.ops[5].hasFeedbackIn);
			REQUIRE(l6.ops[5].hasFeedbackOut);
			REQUIRE(l6.ops[4].hasFeedbackOut);
			REQUIRE_FALSE(l6.ops[4].hasFeedbackIn);
		}

		Dx7AlgoScope scope;
		scope.setSize(240, 240);
		uint8_t lastMask = 0x3Fu;
		int callbackCount = 0;
		scope.onOpMaskChanged = [&](uint8_t m) {
			lastMask = m;
			++callbackCount;
		};
		// Click OP1 toggle button at bottom-left of strip
		const juce::MouseEvent clickOp1(juce::Desktop::getInstance().getMainMouseSource(),
		                                juce::Point<float>(16.0f, 228.0f), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
		                                0.0f, 0.0f, &scope, &scope, juce::Time::getCurrentTime(),
		                                juce::Point<float>(16.0f, 228.0f), juce::Time::getCurrentTime(), 1, false);
		scope.mouseDown(clickOp1);
		REQUIRE(callbackCount == 1);
		REQUIRE_FALSE(scope.isOpEnabled(1));
		REQUIRE(lastMask == 0x3Eu);

		scope.setOpMask(0x3Fu);
		scope.setAlgorithm(1);
		const auto imgAlg1 = renderToImage(scope, 240, 240);
		scope.setAlgorithm(5);
		const auto imgAlg5 = renderToImage(scope, 240, 240);
		scope.setAlgorithm(32);
		const auto imgAlg32 = renderToImage(scope, 240, 240);

		REQUIRE(countDifferingPixels(imgAlg1, imgAlg5) > 80);
		REQUIRE(countDifferingPixels(imgAlg5, imgAlg32) > 80);
		REQUIRE(countDifferingPixels(imgAlg1, imgAlg32) > 80);

		scope.setFmModeOverride(true);
		const auto imgOverride = renderToImage(scope, 240, 240);
		REQUIRE(countDifferingPixels(imgAlg32, imgOverride) > 200);
	}

	// 3. FilterCurveDisplay: response math across FilterMode x FilterRoute, gesture begin/end balance, pixel diffs.
	{
		FilterCurveDisplay::Params p;
		p.hpfMode = FilterMode::OFF;
		p.lpfFreq01 = 0.5f;
		p.lpfRes01 = 0.1f;

		p.lpfMode = FilterMode::TRANSISTOR_12DB;
		const float att12 = FilterCurveDisplay::computeMagnitudeDb(p, 15000.0f);
		p.lpfMode = FilterMode::TRANSISTOR_24DB;
		const float att24 = FilterCurveDisplay::computeMagnitudeDb(p, 15000.0f);
		REQUIRE(att24 < att12);

		p.lpfMode = FilterMode::OFF;
		p.hpfMode = FilterMode::HPLADDER;
		p.hpfFreq01 = 0.4f;
		REQUIRE(FilterCurveDisplay::computeMagnitudeDb(p, 60.0f) < -6.0f);

		p.hpfMode = FilterMode::OFF;
		p.lpfMode = FilterMode::SVF_BAND;
		p.lpfFreq01 = 0.5f; // ~632 Hz
		p.lpfRes01 = 0.35f;
		const float bpCenter = FilterCurveDisplay::computeMagnitudeDb(p, FilterCurveDisplay::freqNormToHz(0.5f));
		const float bpLow = FilterCurveDisplay::computeMagnitudeDb(p, 40.0f);
		const float bpHigh = FilterCurveDisplay::computeMagnitudeDb(p, 15000.0f);
		REQUIRE(bpCenter > bpLow + 6.0f);
		REQUIRE(bpCenter > bpHigh + 6.0f);

		p.lpfMode = FilterMode::SVF_NOTCH;
		const float notchCenter = FilterCurveDisplay::computeMagnitudeDb(p, FilterCurveDisplay::freqNormToHz(0.5f));
		const float notchEdge = FilterCurveDisplay::computeMagnitudeDb(p, 40.0f);
		REQUIRE(notchCenter < notchEdge - 6.0f);

		// Series vs Parallel differs when both filters active
		p.lpfMode = FilterMode::TRANSISTOR_24DB;
		p.lpfFreq01 = 0.7f;
		p.hpfMode = FilterMode::HPLADDER;
		p.hpfFreq01 = 0.3f;
		p.route = FilterRoute::HIGH_TO_LOW;
		const float seriesDb = FilterCurveDisplay::computeMagnitudeDb(p, 60.0f);
		p.route = FilterRoute::PARALLEL;
		const float parallelDb = FilterCurveDisplay::computeMagnitudeDb(p, 60.0f);
		REQUIRE(std::abs(seriesDb - parallelDb) > 1.5f);

		// Both OFF -> 0 dB +- 0.1 dB
		p.lpfMode = FilterMode::OFF;
		p.hpfMode = FilterMode::OFF;
		REQUIRE(FilterCurveDisplay::computeMagnitudeDb(p, 1000.0f) == Catch::Approx(0.0f).margin(0.1f));

		// Drag gesture begin/end balance on focusLost and destruction (with real APVTS binding)
		{
			SynthProcessor proc;
			// Declared before flt: its destructor ends an active gesture, which calls back into these.
			int begins = 0;
			int ends = 0;
			FilterCurveDisplay flt;
			flt.setSize(240, 240);
			flt.bindFrequencyParams(proc.getApvts(), "lpf_freq", "hpf_freq");
			flt.onGestureBegin = [&](bool) { ++begins; };
			flt.onGestureEnd = [&](bool) { ++ends; };

			const juce::MouseEvent downEv(juce::Desktop::getInstance().getMainMouseSource(),
			                              juce::Point<float>(160.0f, 120.0f), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
			                              0.0f, 0.0f, &flt, &flt, juce::Time::getCurrentTime(),
			                              juce::Point<float>(160.0f, 120.0f), juce::Time::getCurrentTime(), 1, false);
			flt.mouseDown(downEv);
			flt.mouseDrag(downEv);
			REQUIRE(begins == 1);
			REQUIRE(ends == 0);
			flt.mouseUp(downEv);
			REQUIRE(ends == 1);

			flt.mouseDown(downEv);
			REQUIRE(begins == 2);
			flt.focusLost(juce::Component::focusChangedDirectly);
			REQUIRE(ends == 2);

			flt.mouseDown(downEv);
			REQUIRE(begins == 3);
			// Destruction ends active gesture cleanly
		}

		// Verify all 6 LPF x 4 HPF x 3 Route combinations produce finite magnitude dB
		{
			constexpr std::array<FilterMode, 6> kLpfModes{
			    FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB, FilterMode::TRANSISTOR_24DB_DRIVE,
			    FilterMode::SVF_BAND,        FilterMode::SVF_NOTCH,       FilterMode::OFF,
			};
			constexpr std::array<FilterMode, 4> kHpfModes{
			    FilterMode::SVF_BAND, FilterMode::SVF_NOTCH, FilterMode::HPLADDER, FilterMode::OFF,
			};
			constexpr std::array<FilterRoute, 3> kRoutes{
			    FilterRoute::HIGH_TO_LOW, FilterRoute::LOW_TO_HIGH, FilterRoute::PARALLEL,
			};
			for (FilterMode lm : kLpfModes) {
				for (FilterMode hm : kHpfModes) {
					for (FilterRoute rt : kRoutes) {
						FilterCurveDisplay::Params combo;
						combo.lpfMode = lm;
						combo.hpfMode = hm;
						combo.route = rt;
						combo.lpfFreq01 = 0.65f;
						combo.lpfRes01 = 0.35f;
						combo.hpfFreq01 = 0.25f;
						combo.hpfRes01 = 0.20f;
						for (float hz : {40.0f, 500.0f, 4000.0f, 16000.0f}) {
							REQUIRE(std::isfinite(FilterCurveDisplay::computeMagnitudeDb(combo, hz)));
						}
					}
				}
			}
		}

		FilterCurveDisplay fltVis;
		FilterCurveDisplay::Params pf1;
		pf1.lpfMode = FilterMode::TRANSISTOR_24DB;
		pf1.lpfFreq01 = 0.25f;
		fltVis.setParams(pf1);
		const auto imgF1 = renderToImage(fltVis, 240, 240);

		FilterCurveDisplay::Params pf2 = pf1;
		pf2.lpfFreq01 = 0.85f;
		pf2.lpfRes01 = 0.7f;
		fltVis.setParams(pf2);
		const auto imgF2 = renderToImage(fltVis, 240, 240);
		REQUIRE(countDifferingPixels(imgF1, imgF2) > 120);
	}

	// 4. EnvelopeGraph: monotonic X breakpoints at extremes, gesture balance, pixel diff pluck vs pad
	{
		const juce::Rectangle<float> bounds(0.0f, 0.0f, 240.0f, 120.0f);
		for (const auto& ep : {EnvelopeGraph::Params{0.0f, 0.0f, 0.0f, 0.0f, -1.0f},
		                       EnvelopeGraph::Params{1.0f, 1.0f, 1.0f, 1.0f, 0.5f}}) {
			const auto bp = EnvelopeGraph::computeBreakpoints(ep, bounds);
			REQUIRE(bp.start.x <= bp.attackPeak.x);
			REQUIRE(bp.attackPeak.x <= bp.decaySustain.x);
			REQUIRE(bp.decaySustain.x < bp.sustainEnd.x);
			REQUIRE(bp.sustainEnd.x <= bp.releaseEnd.x);
			REQUIRE(bp.releaseEnd.x <= bounds.getRight());
		}

		{
			EnvelopeGraph env;
			env.setSize(240, 240);
			int begins = 0;
			int ends = 0;
			env.onGestureBegin = [&]() { ++begins; };
			env.onGestureEnd = [&]() { ++ends; };

			const juce::MouseEvent downEv(juce::Desktop::getInstance().getMainMouseSource(),
			                              juce::Point<float>(20.0f, 20.0f), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
			                              0.0f, 0.0f, &env, &env, juce::Time::getCurrentTime(),
			                              juce::Point<float>(20.0f, 20.0f), juce::Time::getCurrentTime(), 1, false);
			env.mouseDown(downEv);
			REQUIRE(begins == 1);
			env.mouseUp(downEv);
			REQUIRE(ends == 1);

			env.mouseDown(downEv);
			REQUIRE(begins == 2);
			env.focusLost(juce::Component::focusChangedDirectly);
			REQUIRE(ends == 2);
		}

		EnvelopeGraph envVis;
		envVis.setParams({0.0f, 0.15f, 0.0f, 0.08f, -1.0f}); // fast pluck
		const auto imgPluck = renderToImage(envVis, 240, 240);
		envVis.setParams({0.85f, 0.65f, 0.85f, 0.90f, -1.0f}); // slow pad
		const auto imgPad = renderToImage(envVis, 240, 240);
		REQUIRE(countDifferingPixels(imgPluck, imgPad) > 150);
	}

	// 5. LfoGraph: distinct images across all 7 LFOType shapes
	{
		constexpr std::array<LFOType, 7> kLfoTypes{
		    LFOType::SINE,           LFOType::TRIANGLE,    LFOType::SQUARE,  LFOType::SAW,
		    LFOType::SAMPLE_AND_HOLD, LFOType::RANDOM_WALK, LFOType::WARBLER,
		};
		LfoGraph lfo;
		std::vector<juce::Image> imgs;
		imgs.reserve(kLfoTypes.size());
		for (LFOType t : kLfoTypes) {
			lfo.setLfoType(t);
			imgs.push_back(renderToImage(lfo, 240, 240));
		}
		for (std::size_t i = 0; i < imgs.size(); ++i) {
			for (std::size_t j = i + 1; j < imgs.size(); ++j) {
				REQUIRE(countDifferingPixels(imgs[i], imgs[j]) > 80);
			}
		}
	}

	// 6. ArpPatternDisplay: step click updates notePattern[16] & fires callback; pixel diffs
	{
		ArpPatternDisplay arp;
		arp.setSize(240, 240);
		ArpPatternDisplay::Params ap;
		ap.noteMode = ArpNoteMode::PATTERN;
		ap.notePattern = {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7};
		ap.activeStepIndex = 0;
		arp.setParams(ap);
		const auto imgBefore = renderToImage(arp, 240, 240);

		int cbCount = 0;
		std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> cbPattern{};
		arp.onPatternChanged = [&](const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>& pat) {
			++cbCount;
			cbPattern = pat;
		};

		const juce::MouseEvent clickStep0(juce::Desktop::getInstance().getMainMouseSource(),
		                                  juce::Point<float>(12.0f, 120.0f), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
		                                  0.0f, 0.0f, &arp, &arp, juce::Time::getCurrentTime(),
		                                  juce::Point<float>(12.0f, 120.0f), juce::Time::getCurrentTime(), 1, false);
		arp.mouseDown(clickStep0);
		arp.mouseUp(clickStep0);
		REQUIRE(cbCount == 1);
		REQUIRE(arp.getNotePattern()[0] == 1);
		REQUIRE(cbPattern[0] == 1);

		arp.setActiveStepIndex(4);
		const auto imgAfter = renderToImage(arp, 240, 240);
		REQUIRE(countDifferingPixels(imgBefore, imgAfter) > 40);

		REQUIRE(ArpPatternDisplay::effectiveSequenceSteps(0) == 16);
		REQUIRE(ArpPatternDisplay::effectiveSequenceSteps(8) == 8);
		REQUIRE(ArpPatternDisplay::effectiveSequenceSteps(50) == 16);
	}

	// 7. EqCurveDisplay & CompScMeter: EQ math, Compressor vs Sidechain modes, GR/duck pixel diffs
	{
		EqCurveDisplay eq;
		EqCurveDisplay::Params epBoost;
		epBoost.bassSigned = 0.8f;
		epBoost.bassFreq01 = 0.4f;
		epBoost.trebleSigned = -0.7f;
		epBoost.trebleFreq01 = 0.6f;
		REQUIRE(EqCurveDisplay::computeResponseDb(epBoost, 80.0f) > 5.0f);
		REQUIRE(EqCurveDisplay::computeResponseDb(epBoost, 10000.0f) < -4.0f);

		eq.setParams({0.0f, 0.5f, 0.0f, 0.5f});
		const auto imgEqFlat = renderToImage(eq, 240, 240);
		eq.setParams(epBoost);
		const auto imgEqBoost = renderToImage(eq, 240, 240);
		REQUIRE(countDifferingPixels(imgEqFlat, imgEqBoost) > 100);

		// EqCurveDisplay drag gesture begin/end balance with APVTS attachment
		{
			SynthProcessor proc;
			EqCurveDisplay eqDrag;
			eqDrag.setSize(240, 240);
			eqDrag.bindParams(proc.getApvts(), "bass", "bass_freq", "treble", "treble_freq");
			int begins = 0;
			int ends = 0;
			eqDrag.onGestureBegin = [&](bool) { ++begins; };
			eqDrag.onGestureEnd = [&](bool) { ++ends; };

			const juce::MouseEvent downEv(juce::Desktop::getInstance().getMainMouseSource(),
			                              juce::Point<float>(40.0f, 80.0f), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
			                              0.0f, 0.0f, &eqDrag, &eqDrag, juce::Time::getCurrentTime(),
			                              juce::Point<float>(40.0f, 80.0f), juce::Time::getCurrentTime(), 1, false);
			eqDrag.mouseDown(downEv);
			REQUIRE(begins == 1);
			eqDrag.mouseUp(downEv);
			REQUIRE(ends == 1);

			eqDrag.mouseDown(downEv);
			REQUIRE(begins == 2);
			eqDrag.focusLost(juce::Component::focusChangedDirectly);
			REQUIRE(ends == 2);
		}

		CompScMeter meter(CompScMeter::Mode::Compressor);
		CompScMeter::Params cp1;
		cp1.compThresh01 = 0.0f;
		cp1.compGrDb = 0.0f;
		meter.setParams(cp1);
		const auto imgCompOff = renderToImage(meter, 240, 240);

		cp1.compThresh01 = 0.75f;
		cp1.compRatio01 = 0.8f;
		cp1.compGrDb = 8.5f;
		meter.setParams(cp1);
		const auto imgCompActive = renderToImage(meter, 240, 240);
		REQUIRE(countDifferingPixels(imgCompOff, imgCompActive) > 100);

		meter.setMode(CompScMeter::Mode::Sidechain);
		cp1.sidechainDuck01 = 0.7f;
		cp1.sidechainDuckGain = 0.35f;
		meter.setParams(cp1);
		const auto imgSc = renderToImage(meter, 240, 240);
		REQUIRE(countDifferingPixels(imgCompActive, imgSc) > 150);
	}
}
