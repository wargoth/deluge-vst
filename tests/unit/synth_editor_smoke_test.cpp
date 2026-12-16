#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common/param_bridge.h"
#include "common/ui/deluge_theme.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "plugins/deluge_synth/SynthEditor.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string readSynthFixture(const char* name) {
	std::ifstream in(std::filesystem::path(DELUGE_VST_FIXTURES_DIR) / name, std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

void assertVisibleChildBoundsInvariant(juce::Component& root, const juce::Component* topEditor) {
	for (int i = 0; i < root.getNumChildComponents(); ++i) {
		auto* child = root.getChildComponent(i);
		if (child == nullptr || !child->isVisible()) {
			continue;
		}
		if (auto* vp = dynamic_cast<juce::Viewport*>(child)) {
			REQUIRE(vp->getWidth() > 0);
			REQUIRE(vp->getHeight() > 0);
			if (auto* viewed = vp->getViewedComponent()) {
				REQUIRE(viewed->getWidth() > 0);
				REQUIRE(viewed->getHeight() > 0);
				assertVisibleChildBoundsInvariant(*viewed, viewed);
			}
			continue;
		}
		// Skip ScrollBar internals when hidden/zero-size, check only visible regular components
		if (dynamic_cast<juce::ScrollBar*>(child) != nullptr) {
			continue;
		}
		const auto b = child->getBounds();
		INFO("tab=" << child->getName() << " x=" << b.getX() << " y=" << b.getY()
		            << " w=" << b.getWidth() << " h=" << b.getHeight()
		            << " parent=" << root.getWidth() << "x" << root.getHeight());
		REQUIRE(b.getWidth() > 0);
		REQUIRE(b.getHeight() > 0);
		if (topEditor != nullptr && &root != topEditor) {
			REQUIRE(b.getX() >= 0);
			REQUIRE(b.getY() >= 0);
			REQUIRE(b.getRight() <= root.getWidth());
			REQUIRE(b.getBottom() <= root.getHeight());
		}
		assertVisibleChildBoundsInvariant(*child, topEditor);
	}
}

juce::Image paintEditorOffscreen(deluge::vst::SynthEditor& editor, int width, int height) {
	editor.setSize(width, height);
	editor.resized();
	juce::Image img(juce::Image::ARGB, width, height, true);
	juce::Graphics g(img);
	editor.paintEntireComponent(g, false);
	return img;
}

void setParamDenorm(deluge::vst::SynthProcessor& proc, const char* id, float val) {
	auto* p = proc.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(p->convertTo0to1(val));
}

void setParamNorm(deluge::vst::SynthProcessor& proc, const char* id, float norm) {
	auto* p = proc.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(std::clamp(norm, 0.0f, 1.0f));
}

} // namespace

TEST_CASE("SynthEditorSmokeTest: 5 tabs, 132/132 UI param coverage, bounds invariants, DX7, Matrix, Arp, Warnings",
          "[ws4][gui]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;
	namespace params = deluge::modulation::params;

	auto proc = std::make_unique<SynthProcessor>();
	proc->prepareToPlay(44100.0, 64);

	std::unique_ptr<juce::AudioProcessorEditor> editor(proc->createEditor());
	REQUIRE(editor != nullptr);

	auto* synthEditor = dynamic_cast<SynthEditor*>(editor.get());
	REQUIRE(synthEditor != nullptr);
	auto& mainView = synthEditor->getMainViewForTesting();

	// 1. Exact 5 tabs only: SYNTH, MATRIX, FX, ARP, GLB (no ALL tab)
	{
		auto& tabs = mainView.getTabbedComponent();
		REQUIRE(tabs.getNumTabs() == 5);
		REQUIRE(tabs.getTabNames() == juce::StringArray({"SYNTH", "MATRIX", "FX", "ARP", "GLB"}));
	}

	// 2. Exact 132/132 UI-exposed APVTS parameter coverage (arp_bypass & output_trim hidden in APVTS)
	{
		const auto& allDescs = SynthParamBridge::getParamDescriptors();
		REQUIRE(allDescs.size() == 134);
		REQUIRE(proc->getApvts().getParameter("arp_bypass") != nullptr);
		REQUIRE(proc->getApvts().getParameter("output_trim") != nullptr);

		const auto boundIds = synthEditor->collectUiBoundParamIds();
		std::set<std::string> boundSet(boundIds.begin(), boundIds.end());
		REQUIRE(boundIds.size() == 132);
		REQUIRE(boundSet.size() == 132);
		REQUIRE_FALSE(boundSet.contains("arp_bypass"));
		REQUIRE_FALSE(boundSet.contains("output_trim"));

		for (const auto& d : allDescs) {
			const std::string id(d.id);
			if (id == "arp_bypass" || id == "output_trim") {
				REQUIRE_FALSE(boundSet.contains(id));
			}
			else {
				REQUIRE(boundSet.contains(id));
			}
		}
	}

	// 3. Exercise all 5 tabs + offscreen paintEntireComponent() + recursive child-bounds invariants
	//    across 680x440, 820x560, 1160x740, and 1600x1000
	const std::array<std::pair<int, int>, 4> kSizes = {{
	    {680, 440},
	    {820, 560},
	    {1160, 740},
	    {1600, 1000},
	}};
	for (int tab = 0; tab < 5; ++tab) {
		synthEditor->selectTabForTesting(tab);
		for (const auto& [w, h] : kSizes) {
			INFO("Tab index: " << tab << " size=" << w << "x" << h);
			const auto img = paintEditorOffscreen(*synthEditor, w, h);
			REQUIRE(img.isValid());
			assertVisibleChildBoundsInvariant(*synthEditor, synthEditor);
			// Verify permanent walnut cheeks are painted on left & right edges
			REQUIRE(img.getPixelAt(4, h / 2) != ui::Theme::colour(ui::Theme::kBgChassis));
			REQUIRE(img.getPixelAt(w - 5, h / 2) != ui::Theme::colour(ui::Theme::kBgChassis));
		}
	}
	synthEditor->selectTabForTesting(SynthMainView::TabSynth);
	synthEditor->setSize(1160, 740);

	// 4. Mode switching (SUBTRACTIVE / FM / RINGMOD) + OscType::DX7 (AMP MOD + dimmed WAVE + FM override badge)
	{
		const std::string dx7Xml = readSynthFixture("dx7_epiano.xml");
		synthEditor->loadXmlString(dx7Xml, "DX7 EPiano");
		proc->flushPendingPresetForTesting();
		synthEditor->refreshForTesting();

		// Subtractive + Osc1 == DX7 -> DX7 scope active, osc1_pw relabeled "AMP MOD", osc1_wave dimmed
		REQUIRE(mainView.isOsc1Dx7ScopeVisible());
		REQUIRE(mainView.isOsc1AmpModRelabeled());
		REQUIRE(mainView.isOsc1WaveDimmed());
		REQUIRE_FALSE(mainView.isOsc1Dx7FmOverrideActive());
		REQUIRE_FALSE(mainView.isFmStripVisible());

		// Switch synth_mode to FM -> FM strips visible, FM override badge shown, AMP MOD reverts to PW
		setParamDenorm(*proc, "synth_mode", 1.0f);
		{
			juce::AudioBuffer<float> audio(2, 64);
			juce::MidiBuffer midi;
			proc->processBlock(audio, midi);
		}
		synthEditor->refreshForTesting();
		REQUIRE(mainView.isFmStripVisible());
		REQUIRE(mainView.isOsc1Dx7FmOverrideActive());
		REQUIRE_FALSE(mainView.isOsc1Dx7ScopeVisible());
		REQUIRE_FALSE(mainView.isOsc1AmpModRelabeled());
		REQUIRE_FALSE(mainView.isOsc1WaveDimmed());

		// Verify bounds invariant in FM + DX7 override mode across min/default sizes
		for (const auto& [w, h] : {std::pair{680, 440}, std::pair{1160, 740}}) {
			const auto img = paintEditorOffscreen(*synthEditor, w, h);
			REQUIRE(img.isValid());
			assertVisibleChildBoundsInvariant(*synthEditor, synthEditor);
		}

		// Switch to RINGMOD
		setParamDenorm(*proc, "synth_mode", 2.0f);
		{
			juce::AudioBuffer<float> audio(2, 64);
			juce::MidiBuffer midi;
			proc->processBlock(audio, midi);
		}
		synthEditor->refreshForTesting();
		REQUIRE_FALSE(mainView.isFmStripVisible());
		REQUIRE(mainView.isOsc1Dx7ScopeVisible());

		// Switch back to SUBTRACTIVE & VA Lead
		const std::string vaXml = readSynthFixture("va_subtractive_lead.xml");
		synthEditor->loadXmlString(vaXml, "VA Lead");
		proc->flushPendingPresetForTesting();
		synthEditor->refreshForTesting();
		REQUIRE_FALSE(mainView.isOsc1Dx7ScopeVisible());
		REQUIRE_FALSE(mainView.isOsc1AmpModRelabeled());
		REQUIRE_FALSE(mainView.isOsc1WaveDimmed());

		// Toggle osc1_type = DX7 while ALREADY in FM mode -> osc1Dx7FmNote_ must become visible with non-zero bounds
		// (Use a separate scope or restore synth_mode afterward so step 5 ModMatrixPanel runs in SUBTRACTIVE mode!)
		setParamDenorm(*proc, "synth_mode", 1.0f);
		{
			juce::AudioBuffer<float> audio(2, 64);
			juce::MidiBuffer midi;
			proc->processBlock(audio, midi);
		}
		synthEditor->refreshForTesting();
		REQUIRE(mainView.isFmStripVisible());
		REQUIRE_FALSE(mainView.isOsc1Dx7FmOverrideActive());

		setParamDenorm(*proc, "osc1_type", 8.0f); // DX7
		{
			juce::AudioBuffer<float> audio(2, 64);
			juce::MidiBuffer midi;
			proc->processBlock(audio, midi);
		}
		synthEditor->refreshForTesting();
		REQUIRE(mainView.isOsc1Dx7FmOverrideActive());
		const auto noteBounds = mainView.getOsc1Dx7FmNoteForTesting().getBounds();
		REQUIRE(noteBounds.getWidth() > 0);
		REQUIRE(noteBounds.getHeight() > 0);
		assertVisibleChildBoundsInvariant(*synthEditor, synthEditor);

		// Restore VA Lead (SUBTRACTIVE) for subsequent ModMatrixPanel & FX tests
		synthEditor->loadXmlString(vaXml, "VA Lead");
		proc->flushPendingPresetForTesting();
		synthEditor->refreshForTesting();
	}

	// 5. ModMatrixPanel + DelugeKnob callbacks: add, edit, toggle polarity, grid click, delete
	{
		synthEditor->selectTabForTesting(SynthMainView::TabMatrix);
		auto& matrix = mainView.getModMatrixPanel();
		const int initialRows = matrix.getRowCount();

		REQUIRE(matrix.addCableForTesting(PatchSource::LFO_LOCAL_1, "pan", 32.0f));
		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer empty;
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();

		const int afterAddRows = matrix.getRowCount();
		REQUIRE(afterAddRows == initialRows + 1);

		// Find added LFO_LOCAL_1 -> LOCAL_PAN row and edit depth + toggle polarity
		const auto snap = proc->getPatchCableBridge().readSnapshot();
		int panRow = -1;
		for (int i = 0; i < static_cast<int>(snap.numCables); ++i) {
			const ParamDescriptor d(static_cast<int32_t>(snap.cables[static_cast<std::size_t>(i)].destinationDescriptor));
			if (snap.cables[static_cast<std::size_t>(i)].source == PatchSource::LFO_LOCAL_1
			    && d.isJustAParam() && d.getJustTheParam() == params::LOCAL_PAN) {
				panRow = i;
				break;
			}
		}
		REQUIRE(panRow >= 0);
		REQUIRE(matrix.editCableDepthForTesting(panRow, -40.0f));
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();

		REQUIRE(matrix.toggleCablePolarityForTesting(panRow));
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();

		// DelugeKnob drag-drop & badge depth edit on lpf_freq
		auto& lpfKnob = mainView.getLpfFreqKnob();
		const juce::String dragDesc =
		    juce::String(ui::kModSourceDragPrefix) + juce::String(util::to_underlying(PatchSource::RANDOM));
		lpfKnob.itemDropped({dragDesc, &lpfKnob, {10, 10}});
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
		REQUIRE_FALSE(lpfKnob.getModSlots().empty());

		// Delete via ModMatrixPanel UI button callback (tests row pool UAF-safety under ASan)
		REQUIRE(matrix.triggerRowPolButtonForTesting(panRow));
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
		const int beforeDel = matrix.getRowCount();
		REQUIRE(matrix.triggerRowDeleteButtonForTesting(0));
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
		REQUIRE(matrix.getRowCount() == beforeDel - 1);
		assertVisibleChildBoundsInvariant(*synthEditor, synthEditor);

		// Matrix 16x8 pad grid click + Shift-click + CLR column
		REQUIRE(matrix.clickGridCellForTesting(0, util::to_underlying(PatchSource::VELOCITY), false, false));
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
		REQUIRE(matrix.clickGridCellForTesting(0, util::to_underlying(PatchSource::VELOCITY), true, false)); // flip
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
		REQUIRE(matrix.clickGridCellForTesting(0, kNumPatchSources, false, false)); // CLR LPF Freq
		proc->processBlock(audio, empty);
		synthEditor->refreshForTesting();
	}

	// 6. notePattern[16] edits via ArpPatternDisplay + 13 FX parity & 17 Arp params + stutter_trig momentary hold
	{
		synthEditor->selectTabForTesting(SynthMainView::TabArp);
		auto& arpDisp = mainView.getArpPatternDisplay();
		const auto beforePat = proc->getArpNotePattern();
		const juce::MouseEvent clickStep2(juce::Desktop::getInstance().getMainMouseSource(),
		                                  juce::Point<float>(arpDisp.getWidth() * 0.16f, arpDisp.getHeight() * 0.5f),
		                                  juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &arpDisp, &arpDisp,
		                                  juce::Time::getCurrentTime(),
		                                  juce::Point<float>(arpDisp.getWidth() * 0.16f, arpDisp.getHeight() * 0.5f),
		                                  juce::Time::getCurrentTime(), 1, false);
		arpDisp.mouseDown(clickStep2);
		arpDisp.mouseUp(clickStep2);
		REQUIRE(proc->getArpNotePattern() != beforePat);

		// Drive FX parity + Arp params and verify stage active mask updates
		synthEditor->selectTabForTesting(SynthMainView::TabFx);
		setParamNorm(*proc, "wavefold", 0.5f);
		setParamNorm(*proc, "bass", 0.7f);
		setParamNorm(*proc, "bass_freq", 0.35f);
		setParamNorm(*proc, "treble", -0.5f);
		setParamNorm(*proc, "treble_freq", 0.72f);
		setParamDenorm(*proc, "stutter_quantized", 0.0f);
		setParamDenorm(*proc, "stutter_reverse", 1.0f);
		setParamDenorm(*proc, "stutter_pingpong", 1.0f);
		setParamNorm(*proc, "comp_thresh", 0.55f);
		setParamNorm(*proc, "comp_ratio", 0.75f);
		setParamNorm(*proc, "comp_attack", 0.25f);
		setParamNorm(*proc, "comp_release", 0.45f);
		setParamNorm(*proc, "comp_hpf", 0.30f);
		setParamNorm(*proc, "comp_blend", 0.85f);
		setParamNorm(*proc, "sidechain_duck", 0.65f);
		setParamDenorm(*proc, "sidechain_sync", 4.0f);
		setParamDenorm(*proc, "sidechain_sync_type", 1.0f);

		setParamDenorm(*proc, "arp_mode", 1.0f);
		setParamNorm(*proc, "arp_rhythm", 0.25f);
		setParamNorm(*proc, "arp_sequence_length", 0.5f);
		setParamNorm(*proc, "arp_chord_polyphony", 0.4f);
		setParamNorm(*proc, "arp_ratchet_amount", 0.3f);
		setParamDenorm(*proc, "arp_step_repeat", 2.0f);
		setParamDenorm(*proc, "arp_mpe_velocity", 2.0f);
		setParamDenorm(*proc, "arp_randomizer_lock", 1.0f);
		setParamNorm(*proc, "arp_note_prob", 0.9f);
		setParamNorm(*proc, "arp_bass_prob", 0.2f);
		setParamNorm(*proc, "arp_swap_prob", 0.1f);
		setParamNorm(*proc, "arp_glide_prob", 0.1f);
		setParamNorm(*proc, "arp_reverse_prob", 0.1f);
		setParamNorm(*proc, "arp_chord_prob", 0.2f);
		setParamNorm(*proc, "arp_ratchet_prob", 0.2f);
		setParamNorm(*proc, "arp_spread_velocity", 0.3f);
		setParamNorm(*proc, "arp_spread_gate", 0.3f);
		setParamNorm(*proc, "arp_spread_octave", 0.2f);

		// Momentary stutter HOLD press & release
		auto& holdPad = mainView.getStutterHoldPad();
		const juce::MouseEvent holdDown(juce::Desktop::getInstance().getMainMouseSource(),
		                                juce::Point<float>(holdPad.getWidth() * 0.5f, holdPad.getHeight() * 0.5f),
		                                juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &holdPad, &holdPad,
		                                juce::Time::getCurrentTime(),
		                                juce::Point<float>(holdPad.getWidth() * 0.5f, holdPad.getHeight() * 0.5f),
		                                juce::Time::getCurrentTime(), 1, false);
		holdPad.mouseDown(holdDown);
		REQUIRE(proc->getApvts().getRawParameterValue("stutter_trig")->load() >= 0.5f);
		holdPad.mouseUp(holdDown);
		REQUIRE(proc->getApvts().getRawParameterValue("stutter_trig")->load() < 0.5f);

		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		proc->processBlock(audio, midi);
		synthEditor->refreshForTesting();
		const uint16_t stageMask = mainView.getLastStageActiveMask();
		REQUIRE((stageMask & (1u << 1)) != 0u); // Drive & Fold
		REQUIRE((stageMask & (1u << 4)) != 0u); // 2-Band EQ
		REQUIRE((stageMask & (1u << 8)) != 0u); // Compressor
		REQUIRE((stageMask & (1u << 9)) != 0u); // Sidechain Duck
	}

	// 7. Warning banner on missing-sample XML & malformed XML
	{
		const std::string missingXml = readSynthFixture("missing_sample_patch.xml");
		synthEditor->loadXmlString(missingXml, "Missing Sample");
		proc->flushPendingPresetForTesting();
		synthEditor->refreshForTesting();
		REQUIRE(synthEditor->isWarningBannerVisibleForTesting());
		REQUIRE(synthEditor->getWarningBannerTextForTesting().containsIgnoreCase("Missing"));

		const std::string badXml = readSynthFixture("malformed_truncated.xml");
		synthEditor->loadXmlString(badXml, "Broken");
		synthEditor->refreshForTesting();
		REQUIRE(synthEditor->isWarningBannerVisibleForTesting());
		REQUIRE(synthEditor->getWarningBannerTextForTesting().containsIgnoreCase("XML Error"));
	}

	// 8. DX7 pending telemetry retention while audio is idle + dynamic ENV/LFO switching + ASan safe teardown
	{
		const std::string dx7Xml = readSynthFixture("dx7_epiano.xml");
		synthEditor->loadXmlString(dx7Xml, "DX7 Idle");
		proc->flushPendingPresetForTesting();
		proc->setDx7EngineMode(0, 2);
		proc->setDx7OpMask(0, 0x2Au);
		proc->setDx7Feedback(0, 6);
		synthEditor->refreshForTesting();
		const auto dxIdle = proc->getDx7Telemetry(0);
		REQUIRE(dxIdle.engineMode == 2);
		REQUIRE(dxIdle.opMask == 0x2Au);
		REQUIRE(dxIdle.feedback == 6);
	}

	mainView.selectEnvTabForTesting(2);
	REQUIRE(mainView.getActiveEnvIndex() == 2);
	mainView.selectLfoTabForTesting(3);
	REQUIRE(mainView.getActiveLfoIndex() == 3);
	(void)paintEditorOffscreen(*synthEditor, 1160, 740);

	editor.reset();
	proc->releaseResources();
	proc.reset();
}
