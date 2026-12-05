#pragma once

#include "common/param_bridge.h"
#include <atomic>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace deluge::vst {

/// Lightweight pure-2D software-rendered stereo peak/RMS level meter.
class StereoLevelMeter final : public juce::Component {
public:
	explicit StereoLevelMeter(juce::String titleText = "OUT");
	~StereoLevelMeter() override = default;

	void setLevels(float leftLinear, float rightLinear) noexcept;
	void paint(juce::Graphics& g) override;

private:
	juce::String title_;
	float leftDb_{-60.0f};
	float rightDb_{-60.0f};
};

/// Clean flat dark LookAndFeel using pure 2D JUCE software rendering (WSLg-safe).
class DelugeLookAndFeel final : public juce::LookAndFeel_V4 {
public:
	DelugeLookAndFeel();
	~DelugeLookAndFeel() override = default;

	void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPosProportional,
	                      float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider) override;
};

/// Declarative parameter grid panel built from `{paramId, label, kind}` descriptors.
/// Automatically handles rotary knobs, combo boxes, and toggle buttons with APVTS attachments
/// inside a Viewport when needed.
class ParamGroupPanel final : public juce::Component {
public:
	ParamGroupPanel(juce::AudioProcessorValueTreeState& apvts,
	                const std::vector<ParamDescriptorMeta>& items);
	~ParamGroupPanel() override;

	void resized() override;
	void paint(juce::Graphics& g) override;

	[[nodiscard]] int getControlCount() const noexcept { return static_cast<int>(controls_.size()); }

private:
	struct ControlCell : public juce::Component {
		ParamControlKind kind{ParamControlKind::RotaryFloat};
		juce::Label label;
		std::unique_ptr<juce::Slider> slider;
		std::unique_ptr<juce::ComboBox> combo;
		std::unique_ptr<juce::ToggleButton> toggle;
		std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sliderAtt;
		std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> comboAtt;
		std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> buttonAtt;

		void resized() override;
	};

	class GridContainer : public juce::Component {
	public:
		std::vector<ControlCell*> cells;
		void resized() override;
	};

	juce::Viewport viewport_;
	GridContainer grid_;
	std::vector<std::unique_ptr<ControlCell>> controls_;
};

/// Utility to open a modal XML paste/edit dialog without blocking the audio thread.
class XmlPasteModalContent final : public juce::Component {
public:
	XmlPasteModalContent(juce::String initialXml, std::function<void(const juce::String&)> onApply);
	~XmlPasteModalContent() override = default;

	void resized() override;

private:
	juce::TextEditor editor_;
	juce::TextButton applyButton_{"Apply XML"};
	juce::TextButton cancelButton_{"Cancel"};
	std::function<void(const juce::String&)> onApply_;
};

} // namespace deluge::vst
