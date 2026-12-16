#pragma once

#include <cstdint>
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui {

/// Translucent frosted Deluge RGB silicone pad with off/dim/lit/pressed states,
/// concentric pure-2D alpha glow (no DropShadow/blur), momentary or toggle mode,
/// and optional velocity-by-Y callback.
class RgbPadButton final : public juce::Component {
public:
	enum class PadState : uint8_t {
		Off = 0,
		Dim = 1,
		Lit = 2,
	};

	enum class InteractionMode : uint8_t {
		Toggle = 0,
		Momentary = 1,
	};

	explicit RgbPadButton(juce::String labelText = {}, juce::Colour padColour = juce::Colour(0xff38D9FFu),
	                      InteractionMode mode = InteractionMode::Toggle);
	~RgbPadButton() override = default;

	void setPadState(PadState state);
	[[nodiscard]] PadState getPadState() const noexcept { return padState_; }

	void setPadColour(juce::Colour col);
	[[nodiscard]] juce::Colour getPadColour() const noexcept { return padColour_; }

	void setLabelText(const juce::String& label, const juce::String& subLabel = {});
	void setInteractionMode(InteractionMode mode) noexcept { mode_ = mode; }
	void setPressed(bool pressed);
	[[nodiscard]] bool isPressed() const noexcept { return pressed_; }

	/// Fired in Toggle mode on click (`newLit == (padState == Lit)`), or in Momentary mode on press/release.
	std::function<void(bool active, float velocity01)> onStateChange;
	/// Optional velocity-by-Y callback fired on mouseDown (1.0 = top, 0.25 = bottom).
	std::function<void(float velocity01)> onPressVelocity;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;
	void focusLost(FocusChangeType cause) override;

private:
	[[nodiscard]] float computeVelocityFromY(float y) const noexcept;

	juce::String label_;
	juce::String subLabel_;
	juce::Colour padColour_;
	PadState padState_{PadState::Off};
	InteractionMode mode_{InteractionMode::Toggle};
	bool pressed_{false};
};

} // namespace deluge::vst::ui
