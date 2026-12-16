#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst {

/// Pure-2D hardware-styled LookAndFeel (matte anodized aluminum, silkscreen outlines, cyan/amber accents).
class DelugeLookAndFeel final : public juce::LookAndFeel_V4 {
public:
	DelugeLookAndFeel();
	~DelugeLookAndFeel() override = default;

	void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPosProportional,
	                      float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider) override;

	void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown, int buttonX, int buttonY,
	                  int buttonW, int buttonH, juce::ComboBox& box) override;
	juce::Font getComboBoxFont(juce::ComboBox& box) override;
	void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override;

	void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
	void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
	                       bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
	                       const juce::String& shortcutKeyText, const juce::Drawable* icon,
	                       const juce::Colour* textColour) override;

	void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool shouldDrawButtonAsHighlighted,
	                      bool shouldDrawButtonAsDown) override;

	void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
	                          bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
	juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;

	int getTabButtonOverlap(int tabDepth) override;
	int getTabButtonBestWidth(juce::TabBarButton& button, int tabDepth) override;
	void drawTabButton(juce::TabBarButton& button, juce::Graphics& g, bool isMouseOver, bool isMouseDown) override;
	void drawTabbedButtonBarBackground(juce::TabbedButtonBar& bar, juce::Graphics& g) override;
	void drawTabAreaBehindFrontButton(juce::TabbedButtonBar& bar, juce::Graphics& g, int w, int h) override;

	juce::Label* createSliderTextBox(juce::Slider& slider) override;
};

} // namespace deluge::vst
