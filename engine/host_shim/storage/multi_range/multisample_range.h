#pragma once
#include "host_shim/sample_metadata_shim.h"
#include "storage/multi_range/multi_range.h"

class MultisampleRange final : public MultiRange {
public:
	MultisampleRange() = default;
	AudioFileHolder* getAudioFileHolder() override { return &sampleHolder; }
	SampleHolderForVoice sampleHolder;
};
