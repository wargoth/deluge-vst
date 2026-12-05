#pragma once
#include "host_shim/sample_metadata_shim.h"
#include "model/sample/sample_controls.h"

class Sample : public AudioFile {
public:
	bool unplayable{false};
	uint32_t lengthInSamples{0};
	uint8_t byteDepth{2};
};
