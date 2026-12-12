#pragma once
#include "host_shim/sample_metadata_shim.h"
#include "model/sample/sample_controls.h"
#include <cstdint>
#include <vector>

namespace deluge::vst {
struct DecodedAudioBuffer;
}

class Sample : public AudioFile {
public:
	Error initFromDecodedAudio(const deluge::vst::DecodedAudioBuffer& audio);

	bool unplayable{false};
	uint32_t lengthInSamples{0};
	uint32_t fileLoopStartSamples{0};
	uint32_t fileLoopEndSamples{0};
	uint32_t audioDataStartPosBytes{0};
	uint8_t byteDepth{4};
	std::vector<int32_t> interleavedPcm; // q31 signed samples, length = lengthInSamples * numChannels
};

