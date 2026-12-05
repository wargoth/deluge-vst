#pragma once
#include "definitions_cxx.hpp"
#include "model/sample/sample_playback_guide.h"
class Sample;
class Source;
class VoiceSample;
class VoiceSamplePlaybackGuide final : public SamplePlaybackGuide {
public:
	bool noteOffReceived{false};
	uint32_t loopEndPlaybackAtByte{0};
	uint32_t endPlaybackAtByte{0};
	int32_t playDirection{1};
	void setupPlaybackBounds(bool) {}
	LoopType getLoopingType(const Source&) { return LoopType::NONE; }
	int32_t getSyncedNumSamplesIn() const { return 0; }
	int32_t getNumSamplesLaggingBehindSync(VoiceSample*) const { return 0; }
	uint32_t adjustPitchToCorrectDriftFromSync(VoiceSample*, uint32_t p) const { return p; }
};
