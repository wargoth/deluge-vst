#include <catch2/catch_test_macros.hpp>

#include "plugins/deluge_fx/FxEditor.h"
#include "plugins/deluge_fx/FxProcessor.h"
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>

TEST_CASE("FxEditorSmokeTest: create, resize, exercise controls, pump loop, destroy cleanly", "[ws5][gui]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	auto proc = std::make_unique<deluge::vst::FxProcessor>();
	proc->prepareToPlay(44100.0, 64);

	std::unique_ptr<juce::AudioProcessorEditor> editor(proc->createEditor());
	REQUIRE(editor != nullptr);

	auto* fxEditor = dynamic_cast<deluge::vst::FxEditor*>(editor.get());
	REQUIRE(fxEditor != nullptr);

	fxEditor->setBounds(0, 0, 760, 480);
	fxEditor->setSize(900, 560);
	fxEditor->setSize(700, 440);

	if (auto* p = proc->getApvts().getParameter("dry_wet")) {
		p->setValueNotifyingHost(0.65f);
	}
	if (auto* p = proc->getApvts().getParameter("modfx_type")) {
		p->setValueNotifyingHost(p->convertTo0to1(4.0f));
	}
	if (auto* p = proc->getApvts().getParameter("reverb_amount")) {
		p->setValueNotifyingHost(0.4f);
	}

	juce::AudioBuffer<float> audio(2, 64);
	for (int i = 0; i < 64; ++i) {
		audio.setSample(0, i, 0.25f);
		audio.setSample(1, i, -0.25f);
	}
	juce::MidiBuffer midi;
	proc->processBlock(audio, midi);

	proc->flushPendingPresetForTesting();
	fxEditor->refreshForTesting();
	fxEditor->repaint();

	editor.reset();
	proc->releaseResources();
	proc.reset();
}
