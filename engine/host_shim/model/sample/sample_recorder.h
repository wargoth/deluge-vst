#pragma once
#include "definitions_cxx.hpp"
#include <span>
struct StereoSample;
enum class RecorderStatus { RECORDING, FINISHED_CAPTURING_BUT_STILL_WRITING };
class SampleRecorder {
public:
	RecorderStatus status{RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING};
	bool recordingOwnClip{false};
	void feedAudio(std::span<StereoSample>, bool, int32_t) {}
};
