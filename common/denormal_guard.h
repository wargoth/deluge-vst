#pragma once

#include <cmath>
#include <cstdint>
#include <span>

#include "dsp/stereo_sample.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace deluge::vst {

struct ScopedNoDenormalsGuard {
	juce::ScopedNoDenormals juceGuard;
};

[[nodiscard]] inline float q31ToFloatClamped(int32_t sample) noexcept {
	constexpr float kInvQ31 = 1.0f / 2147483648.0f;
	float v = static_cast<float>(sample) * kInvQ31;
	if (!std::isfinite(v)) {
		return 0.0f;
	}
	return std::clamp(v, -1.0f, 1.0f);
}

[[nodiscard]] inline int32_t floatToQ31Clamped(float sample) noexcept {
	if (!std::isfinite(sample)) {
		return 0;
	}
	const double clamped = std::clamp(static_cast<double>(sample), -1.0, 1.0);
	const double scaled = clamped * 2147483647.0;
	return static_cast<int32_t>(std::llround(scaled));
}

inline void sanitizeAndClampFloatBuffer(float* left, float* right, int numSamples) noexcept {
	for (int i = 0; i < numSamples; ++i) {
		if (left != nullptr) {
			float v = left[i];
			left[i] = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
		}
		if (right != nullptr) {
			float v = right[i];
			right[i] = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
		}
	}
}

} // namespace deluge::vst
