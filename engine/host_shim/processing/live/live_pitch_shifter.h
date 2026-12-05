#pragma once
#include "definitions_cxx.hpp"
#include <cstdint>

struct LivePitchShifter {
	int32_t numChannels{1};
	LivePitchShifter() = default;
	LivePitchShifter(OscType, int32_t) {}
	bool mayBeRemovedWithoutClick() const { return true; }
	void render(int32_t*, int32_t, int32_t, int32_t, int32_t, int32_t) {}
};
