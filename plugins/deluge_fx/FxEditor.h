#pragma once

#include "common/param_group_panel.h"
#include "plugins/deluge_fx/FxProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace deluge::vst {

class FxEditor final : public juce::AudioProcessorEditor,
                       public juce::FileDragAndDropTarget,
                       private juce::Timer {
public:
	explicit FxEditor(FxProcessor& processor);
	~FxEditor() override;

	void paint(juce::Graphics& g) override;
	void resized() override;

	bool isInterestedInFileDrag(const juce::StringArray& files) override;
	void filesDropped(const juce::StringArray& files, int x, int y) override;
	void refreshForTesting() { timerCallback(); }

private:
	void timerCallback() override;
	void openFileChooser();
	void saveXmlFile();

	FxProcessor& processor_;
	DelugeLookAndFeel lookAndFeel_;

	// Top bar
	StereoLevelMeter inMeter_{"IN"};
	StereoLevelMeter outMeter_{"OUT"};

	juce::Slider inputTrimSlider_;
	juce::Slider outputTrimSlider_;
	juce::Slider dryWetSlider_;
	juce::Label inputTrimLabel_;
	juce::Label outputTrimLabel_;
	juce::Label dryWetLabel_;
	juce::ToggleButton bypassButton_{"Master Bypass"};
	juce::Label bpmLabel_;
	juce::Label grLabel_;

	juce::TextButton loadButton_{"Load FX XML"};
	juce::TextButton saveButton_{"Save FX XML"};
	juce::TextButton resetButton_{"Reset Neutral"};

	std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> inTrimAtt_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> outTrimAtt_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> dryWetAtt_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAtt_;

	// Declarative tabs
	juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};
	std::unique_ptr<juce::FileChooser> fileChooser_;
	uint64_t lastObservedPresetGen_{0};
};

} // namespace deluge::vst
