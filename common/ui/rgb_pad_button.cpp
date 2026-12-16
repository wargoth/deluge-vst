#include "common/ui/rgb_pad_button.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst::ui {

RgbPadButton::RgbPadButton(juce::String labelText, juce::Colour padColour, InteractionMode mode)
    : label_(std::move(labelText)), padColour_(padColour), mode_(mode) {}

void RgbPadButton::setPadState(PadState state) {
	if (padState_ != state) {
		padState_ = state;
		repaint();
	}
}

void RgbPadButton::setPadColour(juce::Colour col) {
	if (padColour_ != col) {
		padColour_ = col;
		repaint();
	}
}

void RgbPadButton::setLabelText(const juce::String& label, const juce::String& subLabel) {
	if (label_ != label || subLabel_ != subLabel) {
		label_ = label;
		subLabel_ = subLabel;
		repaint();
	}
}

void RgbPadButton::setPressed(bool pressed) {
	if (pressed_ != pressed) {
		pressed_ = pressed;
		repaint();
	}
}

float RgbPadButton::computeVelocityFromY(float y) const noexcept {
	const float h = std::max(1.0f, static_cast<float>(getHeight()));
	const float norm = 1.0f - std::clamp(y / h, 0.0f, 1.0f);
	return std::clamp(0.25f + norm * 0.75f, 0.25f, 1.0f);
}

void RgbPadButton::paint(juce::Graphics& g) {
	auto bounds = getLocalBounds().toFloat().reduced(1.5f);
	if (pressed_) {
		bounds = bounds.reduced(1.2f);
	}

	if (padState_ == PadState::Lit) {
		// Concentric alpha glow rings (pure 2D, no DropShadow/blur)
		g.setColour(padColour_.withAlpha(0.16f));
		g.fillRoundedRectangle(bounds.expanded(2.0f), Theme::kCornerRadiusPad + 1.5f);
		g.setColour(padColour_.withAlpha(0.28f));
		g.fillRoundedRectangle(bounds.expanded(1.0f), Theme::kCornerRadiusPad + 0.5f);

		const juce::Colour core = padColour_.interpolatedWith(juce::Colours::white, 0.65f);
		const juce::Colour edge = padColour_.darker(0.55f);
		juce::ColourGradient dome(core, bounds.getCentreX(), bounds.getCentreY(),
		                          edge, bounds.getX(), bounds.getY(), true);
		dome.addColour(0.60, padColour_.withAlpha(0.85f));
		g.setGradientFill(dome);
		g.fillRoundedRectangle(bounds, Theme::kCornerRadiusPad);

		g.setColour(padColour_.interpolatedWith(juce::Colours::white, 0.45f));
		g.drawRoundedRectangle(bounds, Theme::kCornerRadiusPad, 1.4f);
	}
	else if (padState_ == PadState::Dim) {
		g.setColour(padColour_.withAlpha(0.18f));
		g.fillRoundedRectangle(bounds, Theme::kCornerRadiusPad);
		g.setColour(padColour_.withAlpha(0.42f));
		g.drawRoundedRectangle(bounds, Theme::kCornerRadiusPad, 1.1f);
	}
	else {
		g.setColour(Theme::colour(Theme::kBgPadOff));
		g.fillRoundedRectangle(bounds, Theme::kCornerRadiusPad);
		g.setColour(Theme::colour(Theme::kSilkLine));
		g.drawRoundedRectangle(bounds, Theme::kCornerRadiusPad, 1.1f);
	}

	if (label_.isNotEmpty() || subLabel_.isNotEmpty()) {
		const juce::Colour textCol = (padState_ == PadState::Lit) ? Theme::colour(0xff0A0D12u)
		                           : (padState_ == PadState::Dim) ? padColour_.interpolatedWith(juce::Colours::white, 0.35f)
		                                                          : Theme::colour(Theme::kTextMuted);
		g.setColour(textCol);
		if (subLabel_.isEmpty()) {
			g.setFont(Theme::makeFont(bounds.getWidth() < 64.0f ? 8.8f : 9.5f, true));
			g.drawFittedText(label_, bounds.reduced(2.0f).toNearestInt(), juce::Justification::centred, 1, 0.72f);
		}
		else {
			auto top = bounds.reduced(2.0f);
			auto bot = top.removeFromBottom(top.getHeight() * 0.44f);
			g.setFont(Theme::makeFont(9.0f, true));
			g.drawText(label_, top, juce::Justification::centred, true);
			g.setFont(Theme::makeFont(8.0f, false, true));
			g.drawText(subLabel_, bot, juce::Justification::centred, true);
		}
	}
}

void RgbPadButton::mouseDown(const juce::MouseEvent& e) {
	if (!isEnabled()) {
		return;
	}
	const float vel = computeVelocityFromY(e.position.y);
	pressed_ = true;
	if (onPressVelocity) {
		onPressVelocity(vel);
	}
	if (mode_ == InteractionMode::Momentary) {
		padState_ = PadState::Lit;
		repaint();
		if (onStateChange) {
			onStateChange(true, vel);
		}
	}
	else {
		padState_ = (padState_ == PadState::Lit) ? PadState::Off : PadState::Lit;
		repaint();
		if (onStateChange) {
			onStateChange(padState_ == PadState::Lit, vel);
		}
	}
}

void RgbPadButton::mouseUp(const juce::MouseEvent& e) {
	if (!pressed_) {
		return;
	}
	pressed_ = false;
	if (mode_ == InteractionMode::Momentary) {
		padState_ = PadState::Off;
		repaint();
		if (onStateChange) {
			onStateChange(false, computeVelocityFromY(e.position.y));
		}
	}
	else {
		repaint();
	}
}

void RgbPadButton::focusLost(FocusChangeType /*cause*/) {
	if (!pressed_) {
		return;
	}
	pressed_ = false;
	if (mode_ == InteractionMode::Momentary) {
		padState_ = PadState::Off;
		repaint();
		if (onStateChange) {
			onStateChange(false, 0.0f);
		}
	}
	else {
		repaint();
	}
}

} // namespace deluge::vst::ui
