#pragma once

#include "common/param_group_panel.h"
#include "common/ui/gold_encoder.h"
#include "common/ui/seven_seg_display.h"
#include "plugins/deluge_fx/FxProcessor.h"
#include "plugins/deluge_fx/FxRackView.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <string>
#include <vector>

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

	// Programmatic test accessors
	void refreshForTesting() { timerCallback(); }
	[[nodiscard]] std::vector<std::string> collectUiBoundParamIds() const;
	[[nodiscard]] FxRackView& getRackViewForTesting() noexcept { return *rackView_; }
	[[nodiscard]] const FxRackView& getRackViewForTesting() const noexcept { return *rackView_; }

private:
	void timerCallback() override;
	void drawDelugeFxLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const;
	void openFileChooser();
	void saveXmlFile();

	FxProcessor& processor_;
	DelugeLookAndFeel lookAndFeel_;

	// Top Hardware Header (68 px)
	juce::Label titleLabel_;
	juce::Label subtitleBadge_;

	ui::GoldEncoder postLevelEncoder_{"POST LEVEL", false};
	ui::GoldEncoder panEncoder_{"PAN", true};

	ui::SevenSegDisplay bpmSevenSeg_{4};
	ui::SevenSegDisplay grSevenSeg_{4};
	StereoLevelMeter outMeter_{"OUT"};

	juce::TextButton loadButton_{"Load FX XML"};
	juce::TextButton saveButton_{"Save FX XML"};

	// Single 2x5 10-Stage Rack View (Viewport-wrapped below 960x560)
	std::unique_ptr<FxRackView> rackView_;

	std::unique_ptr<juce::FileChooser> fileChooser_;
	uint64_t lastObservedPresetGen_{0};
	juce::String transientSevenSegText_;
	int transientCountdownTicks_{0};
};

} // namespace deluge::vst
