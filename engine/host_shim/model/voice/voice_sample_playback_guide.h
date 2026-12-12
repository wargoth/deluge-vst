#pragma once

#include "definitions_cxx.hpp"
#include "model/sample/sample_playback_guide.h"
#include <cstdint>

class Sample;
class Source;
class VoiceSample;

class VoiceSamplePlaybackGuide final : public SamplePlaybackGuide {
public:
	bool noteOffReceived{false};
	bool hasLoopEndPoint{false};
	int64_t startFrame{0};
	int64_t endFrame{0};
	int64_t loopStartFrame{0};
	int64_t loopEndFrame{0};
	uint32_t startPlaybackAtByte{0};
	uint32_t endPlaybackAtByte{0};
	uint32_t loopStartPlaybackAtByte{0};
	uint32_t loopEndPlaybackAtByte{0};
	int32_t playDirection{1};

	void setupPlaybackBounds(bool reversed);
	[[nodiscard]] LoopType getLoopingType(const Source& source) const;
	[[nodiscard]] int32_t getSyncedNumSamplesIn() const { return 0; }
	[[nodiscard]] int32_t getNumSamplesLaggingBehindSync(VoiceSample*) const { return 0; }
	[[nodiscard]] uint32_t adjustPitchToCorrectDriftFromSync(VoiceSample*, uint32_t p) const { return p; }
};

