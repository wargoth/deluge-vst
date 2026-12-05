#pragma once
#include "model/sample/sample_low_level_reader.h"
class Sample;
class VoiceSamplePlaybackGuide;
class Voice;
enum class LateStartAttemptStatus { SUCCESS, FAILURE, WAIT };
class VoiceSample : public SampleLowLevelReader {
public:
	uint32_t pendingSamplesLate{0};
	bool doneFirstRenderYet{false};
	Cluster* clusters[kMaxNumClustersLoadedAhead]{};
	void noteOn(VoiceSamplePlaybackGuide*, uint32_t, uint32_t) {}
	bool setupClusersForInitialPlay(VoiceSamplePlaybackGuide*, Sample*, int32_t, bool, int32_t) { return false; }
	void beenUnassigned(bool) {}
	bool noteOffWhenLoopEndPointExists(Voice*, VoiceSamplePlaybackGuide*) { return true; }
	bool sampleZoneChanged(VoiceSamplePlaybackGuide*, Sample*, bool, MarkerType, LoopType, uint32_t) { return true; }
	LateStartAttemptStatus attemptLateSampleStart(VoiceSamplePlaybackGuide*, Sample*, int32_t, int32_t) {
		return LateStartAttemptStatus::FAILURE;
	}
	bool possiblySetUpCache(SampleControls*, VoiceSamplePlaybackGuide*, int32_t, uint32_t, uint32_t, LoopType) {
		return false;
	}
	void stopUsingCache(VoiceSamplePlaybackGuide*, Sample*, uint32_t, bool) {}
	int32_t getPlayByteLowLevel(Sample*, VoiceSamplePlaybackGuide*) const { return 0; }
	bool render(VoiceSamplePlaybackGuide*, int32_t*, int32_t, Sample*, int32_t, LoopType, uint32_t, uint32_t, int32_t,
	            int32_t, int32_t, InterpolationMode, uint32_t) {
		return false;
	}
};
