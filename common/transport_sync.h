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
};

} // namespace deluge::vst
