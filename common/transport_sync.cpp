#include "common/transport_sync.h"
#include "common/block_resampler.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

void TransportSync::applyPositionInfo(const juce::AudioPlayHead::PositionInfo* posInfo,
                                      TransportState& state) noexcept {
	double bpm = kFallbackBpm;
	double ppq = state.ppqPosition;
	bool hasPpq = false;
	bool playing = false;

	if (posInfo != nullptr) {
		if (const auto optBpm = posInfo->getBpm(); optBpm.hasValue() && std::isfinite(*optBpm) && *optBpm > 0.0) {
			bpm = *optBpm;
		}
		if (const auto optPpq = posInfo->getPpqPosition(); optPpq.hasValue() && std::isfinite(*optPpq)) {
			ppq = std::max(0.0, *optPpq);
			hasPpq = true;
		}
		playing = posInfo->getIsPlaying();
	}

	// Internal Deluge engine always operates at 44,100 Hz.
	state.sampleRate = 44100.0;
	state.ppqPosition = ppq;
	state.hasHostPpq = hasPpq;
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

bool TransportSync::resyncChunkPosition(const TransportState& state, double& chunkPpq, bool& wasPlaying) noexcept {
	const bool started = state.isPlaying && !wasPlaying;
	wasPlaying = state.isPlaying;
	if (!state.isPlaying) {
		return true;
	}
	const double ppq = state.ppqPosition;
	// Allow for normal BlockResampler 64-sample internal chunking / resampler framing lead (up to ~256 internal
	// samples) so steady-state callbacks at 48 kHz or odd block sizes never look like a backward seek, while capping
	// well below a 1/16-note loop (0.25 beats) even at large host buffer sizes.
	const double chunkLeadPpq = (256.0 / BlockResampler::kInternalSampleRate) * (state.bpm / 60.0);
	const double tolerancePpq = std::clamp(chunkLeadPpq, 0.02, 0.12);
	const bool jumpedBackward = state.hasHostPpq && (ppq + tolerancePpq) < chunkPpq;
	const bool jumpedForward = state.hasHostPpq && (ppq - chunkPpq) > 0.25;
	if (started || jumpedBackward || jumpedForward || !std::isfinite(chunkPpq)) {
		chunkPpq = ppq;
		return true;
	}
	return false;
}

} // namespace deluge::vst
