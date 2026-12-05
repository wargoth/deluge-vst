#include "common/transport_sync.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

void TransportSync::applyPositionInfo(const juce::AudioPlayHead::PositionInfo* posInfo,
                                      TransportState& state) noexcept {
	double bpm = kFallbackBpm;
	double ppq = state.ppqPosition;
	bool playing = false;

	if (posInfo != nullptr) {
		if (const auto optBpm = posInfo->getBpm(); optBpm.hasValue() && std::isfinite(*optBpm) && *optBpm > 0.0) {
			bpm = *optBpm;
		}
		if (const auto optPpq = posInfo->getPpqPosition(); optPpq.hasValue() && std::isfinite(*optPpq)) {
			ppq = std::max(0.0, *optPpq);
		}
		playing = posInfo->getIsPlaying();
	}

	// Internal Deluge engine always operates at 44,100 Hz.
	state.sampleRate = 44100.0;
	state.ppqPosition = ppq;
	state.isPlaying = playing;
	state.setBpm(bpm);
	state.lastSwungTickActioned = static_cast<int64_t>(ppq * 96.0);
}

void TransportSync::syncFromPlayHead(juce::AudioPlayHead* playHead, TransportState& state) noexcept {
	if (playHead == nullptr) {
		applyPositionInfo(nullptr, state);
		return;
	}
	const auto posInfo = playHead->getPosition();
	applyPositionInfo(posInfo.hasValue() ? &(*posInfo) : nullptr, state);
}

} // namespace deluge::vst
