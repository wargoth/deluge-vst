#pragma once
#include "host_shim/sample_metadata_shim.h"
class WaveTable : public AudioFile {
public:
	uint32_t renderWave(int32_t*, int32_t*, int32_t, uint32_t, uint32_t, uint32_t, int32_t, int32_t, uint32_t,
	                    int32_t, bool, bool) {
		return 0;
	}
};
