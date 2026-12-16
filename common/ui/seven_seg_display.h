#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui {

/// Pure-2D vector 4- or 6-character red 7-segment LED display with dim unlit ghost segments.
class SevenSegDisplay final : public juce::Component {
public:
	explicit SevenSegDisplay(int numDigits = 4);
	~SevenSegDisplay() override = default;

	void setText(const juce::String& text);
	[[nodiscard]] const juce::String& getText() const noexcept { return text_; }

	void setNumDigits(int numDigits);
	[[nodiscard]] int getNumDigits() const noexcept { return numDigits_; }

	void paint(juce::Graphics& g) override;

private:
	int numDigits_{4};
	juce::String text_{"0000"};
};

} // namespace deluge::vst::ui
