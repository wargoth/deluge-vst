#pragma once

#include "deluge/dsp/interpolate/interpolate.h"
#include <cstdint>

class SampleLowLevelReader {
public:
	SampleLowLevelReader() = default;

	[[nodiscard]] static int32_t getWhichKernel(uint32_t phaseIncrement) noexcept {
		if (phaseIncrement < 17268826u) {
			return 0; // Allows up to half a semitone up
		}
		int32_t whichKernel = 1;
		while (phaseIncrement >= 32599202u) { // 11.5 semitones up
			phaseIncrement >>= 1;
			whichKernel += 2;
			if (whichKernel == 5) {
				break;
			}
		}
		if (phaseIncrement >= 23051117u) { // 5.5 semitones up
			whichKernel++;
		}
		return whichKernel;
	}

	deluge::dsp::Interpolator interpolator_{};
	int64_t currentFramePos{0};
	uint32_t oscPos{0};
	bool playingLoopEndActive{false};
	bool lastRenderUsedLinear{false};
	bool lastRenderWasResampled{false};
	bool lastRenderLooping{false};
	bool interpolatorNeedsReprime{false};
};

