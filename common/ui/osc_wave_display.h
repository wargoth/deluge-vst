#pragma once

#include "definitions_cxx.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <span>
#include <vector>

namespace deluge::vst::ui {

/// Pure-2D vector oscillator waveform preview driven by Deluge's basic_waves LUTs,
/// authentic pulse-width / phase-compression self-sync, and FM / RingMod modes.
class OscWaveDisplay final : public juce::Component {
public:
	explicit OscWaveDisplay(juce::Colour waveColour = juce::Colour(0xff38D9FFu));
	~OscWaveDisplay() override = default;

	struct Params {
		OscType oscType{OscType::SAW};
		SynthMode synthMode{SynthMode::SUBTRACTIVE};
		float pulseWidth01{0.5f}; // 0..1 (0.5 = neutral / 50% duty)
		float waveIndex01{0.5f};  // 0..1 wavetable morph position
		float modAmount01{0.0f};  // 0..1 FM mod1/mod2 amount
		float modFeedback01{0.0f};
		float carrierFeedback01{0.0f};
		OscType ringPartnerType{OscType::SINE};
		float ringPartnerPw01{0.5f};
		bool oscSync{false};
	};

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }
	void setWaveColour(juce::Colour col);

	/// Populates `out` with `numSamples` waveform samples across `numCycles` cycles
	/// (guaranteed finite and within [-1.05f, 1.05f], safe across all OscType values).
	static void generateCycleSamples(const Params& params, std::span<float> out, int numCycles = 2);
	static void generateCycleSamples(const Params& params, std::vector<float>& out, int numSamples = 120,
	                                 int numCycles = 2);

	void paint(juce::Graphics& g) override;

private:
	Params params_{};
	juce::Colour waveColour_;
};

} // namespace deluge::vst::ui
