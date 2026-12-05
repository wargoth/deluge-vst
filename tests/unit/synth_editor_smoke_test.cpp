#include <catch2/catch_test_macros.hpp>

#include "plugins/deluge_synth/SynthEditor.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <filesystem>
#include <fstream>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <sstream>

namespace {
std::string readSynthFixture(const char* name) {
	std::ifstream in(std::filesystem::path(DELUGE_VST_FIXTURES_DIR) / name, std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}
} // namespace

TEST_CASE("SynthEditorSmokeTest: construct, resize, load XML, edit params, pump loop, destroy cleanly",
          "[ws4][gui]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	auto proc = std::make_unique<deluge::vst::SynthProcessor>();
	proc->prepareToPlay(44100.0, 64);

	std::unique_ptr<juce::AudioProcessorEditor> editor(proc->createEditor());
	REQUIRE(editor != nullptr);

	auto* synthEditor = dynamic_cast<deluge::vst::SynthEditor*>(editor.get());
	REQUIRE(synthEditor != nullptr);

	synthEditor->setBounds(0, 0, 820, 560);
	synthEditor->setSize(960, 640);
	synthEditor->setSize(760, 500);

	const std::string xml = readSynthFixture("va_subtractive_lead.xml");
	synthEditor->loadXmlString(xml, "VA Lead");

	juce::AudioBuffer<float> audio(2, 64);
	juce::MidiBuffer midi;
	midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
	proc->processBlock(audio, midi);

	if (auto* p = proc->getApvts().getParameter("lpf_freq")) {
		p->setValueNotifyingHost(0.42f);
	}
	if (auto* p = proc->getApvts().getParameter("reverb_model")) {
		p->setValueNotifyingHost(1.0f);
	}

	// Exercise timer refresh + paint without modal loops
	proc->flushPendingPresetForTesting();
	synthEditor->refreshForTesting();
	synthEditor->repaint();

	// Destroy editor before processor cleanly
	editor.reset();
	proc->releaseResources();
	proc.reset();
}
