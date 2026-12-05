#pragma once
#include "host_shim/sample_metadata_shim.h"
#include "storage/multi_range/multi_range.h"

class MultiWaveTableRange final : public MultiRange {
public:
	MultiWaveTableRange() = default;
	AudioFileHolder* getAudioFileHolder() override { return &waveTableHolder; }
	WaveTableHolder waveTableHolder;
};
