#include "common/ui/deluge_look_and_feel.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

namespace Theme = ui::Theme;

DelugeLookAndFeel::DelugeLookAndFeel() {
	setColour(juce::ResizableWindow::backgroundColourId, Theme::colour(Theme::kBgChassis));
	setColour(juce::TextButton::buttonColourId, Theme::colour(Theme::kBgControl));
	setColour(juce::TextButton::buttonOnColourId, Theme::colour(Theme::kPadCyan).withAlpha(0.22f));
	setColour(juce::TextButton::textColourOffId, Theme::colour(Theme::kTextPrimary));
	setColour(juce::TextButton::textColourOnId, Theme::colour(Theme::kPadCyan));
	setColour(juce::ComboBox::backgroundColourId, Theme::colour(Theme::kBgScope));
	setColour(juce::ComboBox::textColourId, Theme::colour(Theme::kTextPrimary));
	setColour(juce::ComboBox::outlineColourId, Theme::colour(Theme::kSilkLine));
	setColour(juce::ComboBox::arrowColourId, Theme::colour(Theme::kTextMuted));
	setColour(juce::PopupMenu::backgroundColourId, Theme::colour(Theme::kBgScope));
	setColour(juce::PopupMenu::textColourId, Theme::colour(Theme::kTextPrimary));
	setColour(juce::PopupMenu::highlightedBackgroundColourId, Theme::colour(Theme::kPadCyan).withAlpha(0.22f));
	setColour(juce::PopupMenu::highlightedTextColourId, Theme::colour(Theme::kPadCyan));
	setColour(juce::Label::textColourId, Theme::colour(Theme::kTextSecondary));
	setColour(juce::TextEditor::backgroundColourId, Theme::colour(Theme::kBgScope));
	setColour(juce::TextEditor::textColourId, Theme::colour(Theme::kTextPrimary));
	setColour(juce::TextEditor::outlineColourId, Theme::colour(Theme::kSilkLine));
	setColour(juce::TabbedComponent::backgroundColourId, Theme::colour(Theme::kBgChassis));
	setColour(juce::TabbedButtonBar::tabOutlineColourId, Theme::colour(Theme::kSilkLine));
	setColour(juce::TabbedButtonBar::frontOutlineColourId, Theme::colour(Theme::kPadCyan));
	setColour(juce::ScrollBar::thumbColourId, Theme::colour(Theme::kSilkBracket));
}

void DelugeLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                                         juce::Slider& slider) {
	const float avail = static_cast<float>(juce::jmin(width, height));
	const float outerR = std::max(8.0f, avail * 0.42f);
	const float capR = outerR * 0.74f;
	const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
	const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
	const float pos = std::clamp(sliderPosProportional, 0.0f, 1.0f);
	const float angle = rotaryStartAngle + pos * (rotaryEndAngle - rotaryStartAngle);
	const bool enabled = slider.isEnabled();
	const float alphaScale = enabled ? 1.0f : 0.38f;

	// Outer scale tick marks
	constexpr int kNumTicks = 9;
	g.setColour(Theme::colour(Theme::kTextMuted).withAlpha(0.45f * alphaScale));
	for (int i = 0; i < kNumTicks; ++i) {
		const float t = static_cast<float>(i) / static_cast<float>(kNumTicks - 1);
		const float ta = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle) - juce::MathConstants<float>::halfPi;
		const float r0 = outerR + 1.5f;
		const float r1 = outerR + ((i == 0 || i == 4 || i == 8) ? 4.0f : 2.8f);
		g.drawLine(cx + r0 * std::cos(ta), cy + r0 * std::sin(ta),
		           cx + r1 * std::cos(ta), cy + r1 * std::sin(ta), 1.0f);
	}

	// Track ring
	{
		juce::Path track;
		track.addCentredArc(cx, cy, outerR, outerR, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
		g.setColour(Theme::colour(Theme::kBgTrack).withAlpha(alphaScale));
		g.strokePath(track, juce::PathStrokeType(Theme::kStrokeArc, juce::PathStrokeType::curved,
		                                         juce::PathStrokeType::rounded));
	}

	// Active value arc (unipolar from start, or bipolar from midpoint if slider minimum < 0 or doubleClickReturnValue == 0.5)
	const bool centered01 = (slider.getMinimum() == 0.0 && slider.getMaximum() == 1.0
	                         && slider.isDoubleClickReturnEnabled()
	                         && std::abs(slider.getDoubleClickReturnValue() - 0.5) < 1e-4);
	const bool bipolar = centered01 || (slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0);
	const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
	const float arcStart = bipolar ? std::min(midAngle, angle) : rotaryStartAngle;
	const float arcEnd = bipolar ? std::max(midAngle, angle) : angle;
	if (std::abs(arcEnd - arcStart) > 0.015f) {
		juce::Path arc;
		arc.addCentredArc(cx, cy, outerR, outerR, 0.0f, arcStart, arcEnd, true);
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(alphaScale));
		g.strokePath(arc, juce::PathStrokeType(Theme::kStrokeArc, juce::PathStrokeType::curved,
		                                         juce::PathStrokeType::rounded));
	}

	// Chamfered matte aluminum knob body
	g.setColour(Theme::colour(Theme::kBgControl).withAlpha(alphaScale));
	g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);
	g.setColour(Theme::colour(Theme::kSilkLine).withAlpha(alphaScale));
	g.drawEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f, 1.0f);

	const float innerR = capR * 0.80f;
	g.setColour(Theme::colour(Theme::kBgControlCap).withAlpha(alphaScale));
	g.fillEllipse(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);

	// Crisp pointer notch
	const float ptrAngle = angle - juce::MathConstants<float>::halfPi;
	const float px0 = cx + (innerR * 0.28f) * std::cos(ptrAngle);
	const float py0 = cy + (innerR * 0.28f) * std::sin(ptrAngle);
	const float px1 = cx + (capR * 0.90f) * std::cos(ptrAngle);
	const float py1 = cy + (capR * 0.90f) * std::sin(ptrAngle);
	g.setColour(Theme::colour(Theme::kTextBright).withAlpha(alphaScale));
	g.drawLine(px0, py0, px1, py1, 2.2f);
}

void DelugeLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                                     int /*buttonX*/, int /*buttonY*/, int /*buttonW*/, int /*buttonH*/,
                                     juce::ComboBox& box) {
	const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width),
	                                           static_cast<float>(height)).reduced(0.5f);
	const bool enabled = box.isEnabled();
	const bool active = isButtonDown || box.isPopupActive();

	g.setColour(Theme::colour(Theme::kBgScope).withAlpha(enabled ? 1.0f : 0.5f));
	g.fillRoundedRectangle(bounds, Theme::kCornerRadiusControl);

	g.setColour(active ? Theme::colour(Theme::kPadCyan)
	                   : Theme::colour(Theme::kSilkLine).withAlpha(enabled ? 1.0f : 0.4f));
	g.drawRoundedRectangle(bounds, Theme::kCornerRadiusControl, 1.0f);

	const float arrowCx = static_cast<float>(width) - 9.0f;
	const float arrowCy = static_cast<float>(height) * 0.5f;
	juce::Path arrow;
	arrow.startNewSubPath(arrowCx - 3.2f, arrowCy - 1.5f);
	arrow.lineTo(arrowCx, arrowCy + 2.2f);
	arrow.lineTo(arrowCx + 3.2f, arrowCy - 1.5f);
	g.setColour((active ? Theme::colour(Theme::kPadCyan) : Theme::colour(Theme::kTextMuted))
	                .withAlpha(enabled ? 1.0f : 0.4f));
	g.strokePath(arrow, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Font DelugeLookAndFeel::getComboBoxFont(juce::ComboBox& box) {
	return Theme::makeFont(std::clamp(static_cast<float>(box.getHeight()) * 0.52f, 9.5f, 12.0f), false, false);
}

void DelugeLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
	label.setBounds(3, 1, std::max(1, box.getWidth() - 18), std::max(1, box.getHeight() - 2));
	label.setFont(getComboBoxFont(box));
	label.setBorderSize(juce::BorderSize<int>(0, 2, 0, 1));
	label.setMinimumHorizontalScale(0.75f);
}

void DelugeLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height) {
	const auto r = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRect(r);
	g.setColour(Theme::colour(Theme::kSilkBracket));
	g.drawRect(r, 1.0f);
}

void DelugeLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                          bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                          const juce::String& text, const juce::String& shortcutKeyText,
                                          const juce::Drawable* /*icon*/, const juce::Colour* textColour) {
	if (isSeparator) {
		auto r = area.reduced(6, 0).toFloat();
		g.setColour(Theme::colour(Theme::kSilkSubtle));
		g.drawLine(r.getX(), r.getCentreY(), r.getRight(), r.getCentreY(), 1.0f);
		return;
	}

	auto r = area.reduced(2, 1);
	if (isHighlighted && isActive) {
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(0.18f));
		g.fillRoundedRectangle(r.toFloat(), 3.0f);
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(0.65f));
		g.drawRoundedRectangle(r.toFloat(), 3.0f, 1.0f);
	}

	juce::Colour fg = (textColour != nullptr) ? *textColour : Theme::colour(Theme::kTextPrimary);
	if (!isActive) {
		fg = Theme::colour(Theme::kTextMuted).withAlpha(0.45f);
	}
	else if (isHighlighted || isTicked) {
		fg = Theme::colour(Theme::kPadCyan);
	}

	auto textArea = r.reduced(8, 0);
	if (isTicked) {
		auto tickRect = textArea.removeFromLeft(12).toFloat();
		g.setColour(Theme::colour(Theme::kPadCyan));
		g.fillEllipse(tickRect.getCentreX() - 2.5f, tickRect.getCentreY() - 2.5f, 5.0f, 5.0f);
	}
	else {
		textArea.removeFromLeft(12);
	}

	if (hasSubMenu) {
		auto subArea = textArea.removeFromRight(12).toFloat();
		juce::Path p;
		p.startNewSubPath(subArea.getCentreX() - 2.0f, subArea.getCentreY() - 3.0f);
		p.lineTo(subArea.getCentreX() + 2.5f, subArea.getCentreY());
		p.lineTo(subArea.getCentreX() - 2.0f, subArea.getCentreY() + 3.0f);
		g.setColour(fg);
		g.strokePath(p, juce::PathStrokeType(1.4f));
	}

	g.setColour(fg);
	g.setFont(Theme::makeFont(12.0f, isTicked));
	g.drawText(text, textArea, juce::Justification::centredLeft, true);

	if (shortcutKeyText.isNotEmpty()) {
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(10.5f, false, true));
		g.drawText(shortcutKeyText, textArea, juce::Justification::centredRight, true);
	}
}

void DelugeLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                         bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) {
	const auto bounds = button.getLocalBounds().toFloat().reduced(1.0f);
	const bool on = button.getToggleState();
	const bool enabled = button.isEnabled();
	const float alpha = enabled ? 1.0f : 0.42f;

	const juce::Colour bg = on ? Theme::colour(Theme::kPadCyan).withAlpha(0.18f * alpha)
	                           : Theme::colour(Theme::kBgScope).withAlpha(alpha);
	const juce::Colour border = on ? Theme::colour(Theme::kPadCyan).withAlpha(alpha)
	                               : (shouldDrawButtonAsHighlighted ? Theme::colour(Theme::kSilkBracket)
	                                                                : Theme::colour(Theme::kSilkLine))
	                                     .withAlpha(alpha);

	g.setColour(bg);
	g.fillRoundedRectangle(bounds, Theme::kCornerRadiusControl);
	if (shouldDrawButtonAsDown) {
		g.setColour(Theme::colour(Theme::kTextBright).withAlpha(0.08f));
		g.fillRoundedRectangle(bounds, Theme::kCornerRadiusControl);
	}
	g.setColour(border);
	g.drawRoundedRectangle(bounds, Theme::kCornerRadiusControl, 1.0f);

	// Mini LED indicator on the left
	auto inner = bounds.reduced(6.0f, 2.0f);
	auto ledArea = inner.removeFromLeft(10.0f);
	const float ledR = 3.2f;
	const float lcx = ledArea.getCentreX();
	const float lcy = ledArea.getCentreY();
	if (on) {
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(0.32f * alpha));
		g.fillEllipse(lcx - ledR * 1.7f, lcy - ledR * 1.7f, ledR * 3.4f, ledR * 3.4f);
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(alpha));
	}
	else {
		g.setColour(Theme::colour(Theme::kBgTrack).withAlpha(alpha));
	}
	g.fillEllipse(lcx - ledR, lcy - ledR, ledR * 2.0f, ledR * 2.0f);

	inner.removeFromLeft(4.0f);
	g.setColour((on ? Theme::colour(Theme::kPadCyan) : Theme::colour(Theme::kTextSecondary)).withAlpha(alpha));
	g.setFont(Theme::makeFont(10.5f, true));
	g.drawText(button.getButtonText(), inner, juce::Justification::centredLeft, true);
}

void DelugeLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                             const juce::Colour& /*backgroundColour*/,
                                             bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) {
	const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
	const bool on = button.getToggleState();
	const bool enabled = button.isEnabled();
	const float alpha = enabled ? 1.0f : 0.42f;

	juce::Colour fill = on ? Theme::colour(Theme::kPadCyan).withAlpha(0.20f)
	                       : Theme::colour(Theme::kBgScope);
	if (shouldDrawButtonAsDown) {
		fill = fill.brighter(0.14f);
	}
	else if (shouldDrawButtonAsHighlighted) {
		fill = fill.brighter(0.07f);
	}
	g.setColour(fill.withAlpha(fill.getFloatAlpha() * alpha));
	g.fillRoundedRectangle(bounds, Theme::kCornerRadiusControl);

	const juce::Colour stroke = on ? Theme::colour(Theme::kPadCyan)
	                               : (shouldDrawButtonAsHighlighted ? Theme::colour(Theme::kPadCyan).withAlpha(0.7f)
	                                                                : Theme::colour(Theme::kSilkLine));
	g.setColour(stroke.withAlpha(stroke.getFloatAlpha() * alpha));
	g.drawRoundedRectangle(bounds, Theme::kCornerRadiusControl, 1.0f);
}

juce::Font DelugeLookAndFeel::getTextButtonFont(juce::TextButton& /*button*/, int buttonHeight) {
	return Theme::makeFont(std::clamp(static_cast<float>(buttonHeight) * 0.46f, 10.0f, 12.0f), true, false);
}

int DelugeLookAndFeel::getTabButtonOverlap(int /*tabDepth*/) {
	return 0;
}

int DelugeLookAndFeel::getTabButtonBestWidth(juce::TabBarButton& button, int /*tabDepth*/) {
	const auto font = Theme::makeFont(11.0f, true);
	const int textW = juce::GlyphArrangement::getStringWidthInt(font, button.getButtonText().toUpperCase());
	return std::max(64, textW + 26);
}

void DelugeLookAndFeel::drawTabButton(juce::TabBarButton& button, juce::Graphics& g, bool isMouseOver,
                                      bool /*isMouseDown*/) {
	const auto r = button.getActiveArea().toFloat().reduced(1.5f, 2.0f);
	const bool front = button.isFrontTab();

	if (front) {
		g.setColour(Theme::colour(Theme::kBgWell));
		g.fillRoundedRectangle(r, Theme::kCornerRadiusControl);
		g.setColour(Theme::colour(Theme::kPadCyan));
		g.drawRoundedRectangle(r, Theme::kCornerRadiusControl, 1.2f);
		g.fillRect(r.getX() + 6.0f, r.getBottom() - 2.5f, std::max(0.0f, r.getWidth() - 12.0f), 2.0f);
	}
	else {
		g.setColour(isMouseOver ? Theme::colour(Theme::kBgControl) : Theme::colour(Theme::kBgScope));
		g.fillRoundedRectangle(r, Theme::kCornerRadiusControl);
		g.setColour(isMouseOver ? Theme::colour(Theme::kSilkBracket) : Theme::colour(Theme::kSilkLine));
		g.drawRoundedRectangle(r, Theme::kCornerRadiusControl, 1.0f);
	}

	g.setColour(front ? Theme::colour(Theme::kPadCyan)
	                  : (isMouseOver ? Theme::colour(Theme::kTextPrimary) : Theme::colour(Theme::kTextMuted)));
	g.setFont(Theme::makeFont(11.0f, true));
	g.drawText(button.getButtonText().toUpperCase(), r, juce::Justification::centred, true);
}

void DelugeLookAndFeel::drawTabbedButtonBarBackground(juce::TabbedButtonBar& bar, juce::Graphics& g) {
	const int w = bar.getWidth();
	const int h = bar.getHeight();
	g.setColour(Theme::colour(Theme::kBgHeader));
	g.fillRect(0, 0, w, h);
	g.setColour(Theme::colour(Theme::kSilkLine));
	if (bar.getOrientation() == juce::TabbedButtonBar::TabsAtTop) {
		g.drawLine(0.0f, static_cast<float>(h) - 0.5f, static_cast<float>(w), static_cast<float>(h) - 0.5f, 1.0f);
	}
}

void DelugeLookAndFeel::drawTabAreaBehindFrontButton(juce::TabbedButtonBar& /*bar*/, juce::Graphics& /*g*/, int /*w*/,
                                                     int /*h*/) {
	// Intentionally empty: behindFrontTab sits in front of inactive TabBarButtons in JUCE's z-order.
	// Painting an opaque background here would cover inactive tabs (MATRIX | FX | ARP | GLB).
}

juce::Label* DelugeLookAndFeel::createSliderTextBox(juce::Slider& slider) {
	auto* l = juce::LookAndFeel_V4::createSliderTextBox(slider);
	l->setFont(Theme::makeFont(10.0f, false, false));
	l->setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
	l->setMinimumHorizontalScale(0.75f);
	return l;
}

} // namespace deluge::vst
