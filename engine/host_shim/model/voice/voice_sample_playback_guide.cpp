#include "host_shim/model/voice/voice_sample_playback_guide.h"

#include "host_shim/sample_metadata_shim.h"
#include "model/sample/sample.h"
#include "processing/source.h"
#include <algorithm>
#include <cstdint>

void VoiceSamplePlaybackGuide::setupPlaybackBounds(bool reversed) {
	playDirection = reversed ? -1 : 1;

	hasLoopEndPoint = false;
	startFrame = 0;
	endFrame = 0;
	loopStartFrame = 0;
	loopEndFrame = 0;
	startPlaybackAtByte = 0;
	endPlaybackAtByte = 0;
	loopStartPlaybackAtByte = 0;
	loopEndPlaybackAtByte = 0;

	if (audioFileHolder == nullptr || audioFileHolder->audioFile == nullptr) {
		return;
	}

	const auto* holder = static_cast<const SampleHolderForVoice*>(audioFileHolder);
	const auto* sample = static_cast<const Sample*>(audioFileHolder->audioFile);
	const int64_t bytesPerSample =
	    static_cast<int64_t>(sample->numChannels) * static_cast<int64_t>(sample->byteDepth);
	const int64_t startPos = static_cast<int64_t>(holder->startPos);
	const int64_t endPos = static_cast<int64_t>(holder->getEndPos());

	if (!reversed) {
		startFrame = startPos;
		endFrame = endPos;
	}
	else {
		startFrame = endPos - 1;
		endFrame = startPos - 1;
	}

	const auto toByteClamped = [bytesPerSample, sample](int64_t frame) noexcept -> uint32_t {
		const int64_t byteOffset = static_cast<int64_t>(sample->audioDataStartPosBytes) + frame * bytesPerSample;
		return static_cast<uint32_t>(std::max<int64_t>(0, byteOffset));
	};

	startPlaybackAtByte = toByteClamped(startFrame);
	endPlaybackAtByte = toByteClamped(endFrame);

	// Loop points are only obeyed if not in STRETCH/sync mode (mirrors DelugeFirmware voice_sample_playback_guide.cpp:36).
	if (sequenceSyncLengthTicks == 0) {
		if (!reversed) {
			if (holder->loopStartPos != 0) {
				loopStartFrame = static_cast<int64_t>(holder->loopStartPos);
				loopStartPlaybackAtByte = toByteClamped(loopStartFrame);
			}
			else {
				loopStartFrame = startFrame;
				loopStartPlaybackAtByte = startPlaybackAtByte;
			}

			if (holder->loopEndPos != 0) {
				hasLoopEndPoint = true;
				loopEndFrame = static_cast<int64_t>(holder->loopEndPos);
				loopEndPlaybackAtByte = toByteClamped(loopEndFrame);
			}
		}
		else {
			if (holder->loopEndPos != 0) {
				loopStartFrame = static_cast<int64_t>(holder->loopEndPos) - 1;
				loopStartPlaybackAtByte = toByteClamped(loopStartFrame);
			}
			else {
				loopStartFrame = startFrame;
				loopStartPlaybackAtByte = startPlaybackAtByte;
			}

			if (holder->loopStartPos != 0 || holder->loopEndPos != 0) {
				hasLoopEndPoint = true;
				loopEndFrame = static_cast<int64_t>(holder->loopStartPos) - 1;
				loopEndPlaybackAtByte = toByteClamped(loopEndFrame);
			}
		}
	}
	else {
		loopStartFrame = startFrame;
		loopStartPlaybackAtByte = startPlaybackAtByte;
	}
}

LoopType VoiceSamplePlaybackGuide::getLoopingType(const Source& source) const {
	if (hasLoopEndPoint) {
		return noteOffReceived ? LoopType::NONE : LoopType::LOW_LEVEL;
	}
	return (source.repeatMode == SampleRepeatMode::LOOP) ? LoopType::LOW_LEVEL : LoopType::NONE;
}
