#pragma once

#include "host_shim/engine_context.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace deluge::vst {

/// Maps JUCE AudioPlayHead::PositionInfo into EngineContext::TransportState.
/// Runs lock-free and allocation-free on the audio thread.
class TransportSync {
public:
	static constexpr double kFallbackBpm = 120.0;

	/// Updates `state` from `posInfo` (if provided). Falls back to 120.0 BPM when
	/// BPM is absent, non-finite, or <= 0.
	static void applyPositionInfo(const juce::AudioPlayHead::PositionInfo* posInfo,
	                              TransportState& state) noexcept;

	/// Overload taking an AudioPlayHead* (reads getPosition() safely on audio thread).
	static void syncFromPlayHead(juce::AudioPlayHead* playHead, TransportState& state) noexcept;

	/// Keeps `chunkPpq`, the beat position a processor advances per internal chunk, in step with the host.
	/// Call once per processBlock() after syncFromPlayHead(). While playing, `chunkPpq` is left to run freely and is only
	/// moved to the host position on a start or a jump, so resampler framing never looks like a seek.
	/// If the host reports no beat position, only a start resyncs.
	/// Returns true when the caller must forget its last sync step: on a start, a jump, or whenever stopped.
	[[nodiscard]] static bool resyncChunkPosition(const TransportState& state, double& chunkPpq,
	                                              bool& wasPlaying) noexcept;
};

} // namespace deluge::vst
