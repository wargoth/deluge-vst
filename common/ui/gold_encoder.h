#pragma once

#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace deluge::vst::ui {

/// Brushed metallic gold Deluge rotary encoder with adjacent 4-LED amber/orange indicator ladder
/// and APVTS SliderAttachment.
class GoldEncoder final : public juce::Component {
public:
	GoldEncoder(juce::String labelText, bool bipolar = false);
	~GoldEncoder() override;

	void bindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId);
	void clearBinding();

	void setValueFormatter(std::function<juce::String(double)> formatter);

	juce::Slider& slider() noexcept { return slider_; }
	const juce::Slider& slider() const noexcept { return slider_; }

	void paint(juce::Graphics& g) override;
	void resized() override;

private:
	class GoldDialLookAndFeel final : public juce::LookAndFeel_V4 {
	public:
		void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPosProportional,
		                      float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider) override;
	};

	juce::String labelText_;
	bool bipolar_{false};
	std::function<juce::String(double)> formatter_;
	GoldDialLookAndFeel goldLaf_;
	juce::Slider slider_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
};

} // namespace deluge::vst::ui
