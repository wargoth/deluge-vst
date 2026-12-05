#pragma once

#include "common/param_group_panel.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace deluge::vst {

class SynthEditor final : public juce::AudioProcessorEditor,
                          public juce::FileDragAndDropTarget,
                          private juce::Timer {
public:
	explicit SynthEditor(SynthProcessor& processor);
	~SynthEditor() override;

	void paint(juce::Graphics& g) override;
	void resized() override;

	bool isInterestedInFileDrag(const juce::StringArray& files) override;
	void filesDropped(const juce::StringArray& files, int x, int y) override;

	// Programmatic actions exposed for UI buttons & smoke tests
	void loadXmlString(const juce::String& xml, const juce::String& patchName = {});
	void refreshForTesting() { timerCallback(); }

private:
	void timerCallback() override;
	void refreshStatusBanner();
	void openFileChooser();
	void openPasteXmlDialog();
	void saveXmlFile();
	void copyXmlToClipboard();

	SynthProcessor& processor_;
	DelugeLookAndFeel lookAndFeel_;

	// Top bar
	juce::Label patchNameLabel_;
	juce::Label firmwareBadgeLabel_;
	juce::Label synthModeBadgeLabel_;
	juce::Label voiceCounterLabel_;
	StereoLevelMeter levelMeter_{"OUT"};

	juce::TextButton loadButton_{"Load XML"};
	juce::TextButton pasteButton_{"Paste XML"};
	juce::TextButton copyButton_{"Copy XML"};
	juce::TextButton saveButton_{"Save XML"};
	juce::TextButton resetButton_{"Reset Init"};

	// Non-blocking warning / status banner
	juce::Label warningBanner_;

	// Declarative tabs
	juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};
	std::unique_ptr<juce::FileChooser> fileChooser_;
	uint64_t lastObservedPresetGen_{0};
};

} // namespace deluge::vst
