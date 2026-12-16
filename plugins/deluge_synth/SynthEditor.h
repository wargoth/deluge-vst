#pragma once

#include "common/param_group_panel.h"
#include "common/ui/seven_seg_display.h"
#include "plugins/deluge_synth/SynthMainView.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <string>
#include <vector>

namespace deluge::vst {

class SynthEditor final : public juce::AudioProcessorEditor,
                          public juce::DragAndDropContainer,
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
	[[nodiscard]] SynthMainView& getMainViewForTesting() noexcept { return *mainView_; }
	[[nodiscard]] const SynthMainView& getMainViewForTesting() const noexcept { return *mainView_; }
	[[nodiscard]] std::vector<std::string> collectUiBoundParamIds() const {
		return mainView_ ? mainView_->collectBoundParameterIds() : std::vector<std::string>{};
	}
	void selectTabForTesting(int tabIndex) {
		if (mainView_) {
			mainView_->selectTab(tabIndex);
		}
	}
	[[nodiscard]] bool isWarningBannerVisibleForTesting() const noexcept { return warningBanner_.isVisible(); }
	[[nodiscard]] juce::String getWarningBannerTextForTesting() const { return warningBanner_.getText(); }

private:
	void timerCallback() override;
	void refreshHeaderAndBanner();
	void drawDelugeLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const;
	void openFileChooser();
	void openPasteXmlDialog();
	void saveXmlFile();
	void copyXmlToClipboard();

	SynthProcessor& processor_;
	DelugeLookAndFeel lookAndFeel_;

	// Top hardware header (68 px)
	juce::Label patchNameLabel_;
	juce::Label firmwareBadgeLabel_;
	juce::ComboBox synthModeCombo_;
	std::unique_ptr<juce::ParameterAttachment> headerSynthModeAtt_;
	juce::Label modCountBadgeLabel_;
	ui::SevenSegDisplay sevenSegDisplay_{4};

	juce::TextButton loadButton_{"Load"};
	juce::TextButton pasteButton_{"Paste"};
	juce::TextButton copyButton_{"Copy"};
	juce::TextButton saveButton_{"Save"};
	juce::TextButton resetButton_{"Init"};

	juce::Label outLevelBadge_;
	StereoLevelMeter levelMeter_{"OUT"};

	// Non-blocking warning / status banner
	juce::Label warningBanner_;
	juce::TextButton dismissWarningButton_{"Dismiss"};

	// 5-tab Deluge workspace
	std::unique_ptr<SynthMainView> mainView_;

	std::unique_ptr<juce::FileChooser> fileChooser_;
	uint64_t lastObservedPresetGen_{0};
	juce::String hoverSevenSegText_;
	int hoverCountdownTicks_{0};
	bool warningDismissed_{false};
	juce::String lastDismissedWarning_;
};

} // namespace deluge::vst
