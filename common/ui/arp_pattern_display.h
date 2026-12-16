#pragma once

#include "definitions_cxx.hpp"
#include "modulation/arpeggiator.h"
#include <array>
#include <cstdint>
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui {

/// Pure-2D interactive 16-step arpeggiator `notePattern[16]` sequencer bar graph
/// with `sequenceLength` (0..50), `octaves`, `gate`, `noteMode`, and live `activeStepIndex` highlight.
class ArpPatternDisplay final : public juce::Component {
public:
	static constexpr int kNumSteps = static_cast<int>(PATTERN_MAX_BUFFER_SIZE); // 16
	static constexpr int kMaxPatternValue = 7; // 0..7 note order slot

	struct Params {
		std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> notePattern{0, 1, 2, 3, 1, 2, 4, 3, 0, 2, 1, 4, 3, 5, 2, 1};
		int sequenceLength{0}; // 0 = free/full (all 16 steps active), 1..50 = truncated sequence length
		int octaves{2};        // 1..8
		float gate01{0.5f};    // 0..1
		ArpNoteMode noteMode{ArpNoteMode::UP};
		int activeStepIndex{-1}; // -1 = inactive, 0..15 = live step highlight
	};

	ArpPatternDisplay();
	~ArpPatternDisplay() override = default;

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }

	void setNotePattern(const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>& pattern);
	[[nodiscard]] const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>& getNotePattern() const noexcept {
		return params_.notePattern;
	}

	void setActiveStepIndex(int stepIndex);

	/// Fired when the user clicks/drags a step bar to edit `notePattern[16]`.
	std::function<void(const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>&)> onPatternChanged;

	[[nodiscard]] int hitTestStep(juce::Point<float> pos) const noexcept;
	[[nodiscard]] static int effectiveSequenceSteps(int sequenceLength0To50) noexcept;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;

private:
	[[nodiscard]] juce::Rectangle<float> gridArea() const noexcept;
	void applyStepEditAt(int stepIndex, float y, bool incrementOnClick);

	Params params_{};
	int dragStep_{-1};
	bool dragged_{false};
};

} // namespace deluge::vst::ui
