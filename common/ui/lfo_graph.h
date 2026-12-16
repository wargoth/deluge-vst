#pragma once

#include "definitions_cxx.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui {

/// Pure-2D vector LFO waveform visualizer covering all 7 Deluge `LFOType`s
/// plus optional live phase cursor (static waveform when unpatched/inactive).
class LfoGraph final : public juce::Component {
public:
	explicit LfoGraph(juce::Colour waveColour = juce::Colour(0xff4CD964u));
	~LfoGraph() override = default;

	void setLfoType(LFOType type);
	[[nodiscard]] LFOType getLfoType() const noexcept { return type_; }

	/// Sets normalized [0..1] live phase cursor, or < 0 to hide cursor.
	void setLivePhase(float phase01OrNegative);
	[[nodiscard]] float getLivePhase() const noexcept { return livePhase01_; }

	void setWaveColour(juce::Colour col);

	[[nodiscard]] static float evaluateShape(LFOType type, float phase01) noexcept;

	void paint(juce::Graphics& g) override;

private:
	LFOType type_{LFOType::TRIANGLE};
	float livePhase01_{-1.0f};
	juce::Colour waveColour_;
};

} // namespace deluge::vst::ui
