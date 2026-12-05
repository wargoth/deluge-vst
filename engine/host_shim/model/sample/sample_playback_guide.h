#pragma once
#include "definitions_cxx.hpp"
class AudioFileHolder;
class SamplePlaybackGuide {
public:
	AudioFileHolder* audioFileHolder{nullptr};
	uint32_t sequenceSyncLengthTicks{0};
	uint32_t sequenceSyncStartedAtTick{0};
};
