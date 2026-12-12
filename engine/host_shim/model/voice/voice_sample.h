#pragma once

#include "definitions_cxx.hpp"
#include "model/sample/sample_low_level_reader.h"
#include <cstdint>

class Cluster;
class Sample;
class SampleControls;
class VoiceSamplePlaybackGuide;
class Voice;

enum class LateStartAttemptStatus { SUCCESS, FAILURE, WAIT };

class VoiceSample : public SampleLowLevelReader {
public:
	uint32_t pendingSamplesLate{0};
	bool doneFirstRenderYet{false};
	Cluster* clusters[kMaxNumClustersLoadedAhead]{};

	void noteOn(VoiceSamplePlaybackGuide* guide, uint32_t samplesLate, uint32_t priorityRating);
	bool setupClusersForInitialPlay(VoiceSamplePlaybackGuide* guide, Sample* sample, int32_t byteOvershoot,
	                                bool justLooped, int32_t priorityRating);
	void beenUnassigned(bool wontBeUsedAgain);
	bool noteOffWhenLoopEndPointExists(Voice* voice, VoiceSamplePlaybackGuide* guide);
	bool sampleZoneChanged(VoiceSamplePlaybackGuide* guide, Sample* sample, bool reversed, MarkerType markerType,
	                       LoopType loopingType, uint32_t priorityRating);
	LateStartAttemptStatus attemptLateSampleStart(VoiceSamplePlaybackGuide* guide, Sample* sample,
	                                              int32_t rawSamplesSinceStart, int32_t numSamples,
	                                              LoopType loopingType = LoopType::NONE);
	bool possiblySetUpCache(SampleControls* sampleControls, VoiceSamplePlaybackGuide* guide, int32_t phaseIncrement,
	                        uint32_t timeStretchRatio, uint32_t priorityRating, LoopType loopingType);
	void stopUsingCache(VoiceSamplePlaybackGuide* guide, Sample* sample, uint32_t priorityRating,
	                    bool loopingAtLowLevel);
	[[nodiscard]] int32_t getPlayByteLowLevel(Sample* sample, VoiceSamplePlaybackGuide* guide) const;
	bool render(VoiceSamplePlaybackGuide* guide, int32_t* __restrict__ outputBuffer, int32_t numSamples, Sample* sample,
	            int32_t sampleSourceNumChannels, LoopType loopingType, uint32_t phaseIncrement,
	            uint32_t timeStretchRatio, int32_t amplitude, int32_t amplitudeIncrement,
	            int32_t interpolationBufferSize, InterpolationMode desiredInterpolationMode, uint32_t priorityRating);
};

