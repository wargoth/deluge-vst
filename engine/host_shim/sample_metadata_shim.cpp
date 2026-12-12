#include "host_shim/sample_metadata_shim.h"

#include "host_shim/storage/audio/audio_memory_decoder.h"
#include "model/sample/sample.h"
#include <algorithm>
#include <cstdint>

Error Sample::initFromDecodedAudio(const deluge::vst::DecodedAudioBuffer& audio) {
	if ((audio.numChannels != 1 && audio.numChannels != 2) || audio.sampleRate < deluge::vst::kMinDecodedSampleRate
	    || audio.sampleRate > deluge::vst::kMaxDecodedSampleRate) {
		unplayable = true;
		return Error::FILE_UNSUPPORTED;
	}
	const std::size_t expectedSamples = static_cast<std::size_t>(audio.numFrames) * static_cast<std::size_t>(audio.numChannels);
	if (audio.numFrames == 0 || audio.pcmInterleaved.size() != expectedSamples) {
		unplayable = true;
		lengthInSamples = 0;
		interleavedPcm.clear();
		return Error::FILE_CORRUPTED;
	}

	numChannels = audio.numChannels;
	sampleRate = audio.sampleRate;
	lengthInSamples = audio.numFrames;
	fileLoopStartSamples = audio.fileLoopStartSamples;
	fileLoopEndSamples = audio.fileLoopEndSamples;
	audioDataStartPosBytes = 0;
	byteDepth = 4;
	interleavedPcm = audio.pcmInterleaved;
	unplayable = false;
	return Error::NONE;
}

uint32_t SampleHolder::getEndPos(bool forTimeStretching) const noexcept {
	if (forTimeStretching) {
		return endPos;
	}
	const auto* sample = static_cast<const Sample*>(audioFile);
	if (sample == nullptr) {
		return endPos;
	}
	if (endPos == 0 || endPos > sample->lengthInSamples) {
		return sample->lengthInSamples;
	}
	return endPos;
}

int64_t SampleHolder::getDurationInSamples(bool forTimeStretching) const noexcept {
	const int64_t end = static_cast<int64_t>(getEndPos(forTimeStretching));
	const int64_t start = static_cast<int64_t>(startPos);
	return std::max<int64_t>(0, end - start);
}

int32_t SampleHolder::getLengthInSamplesAtSystemSampleRate(bool forTimeStretching) const noexcept {
	if (audioFile == nullptr) {
		return 1;
	}
	const uint64_t lengthInSamples = static_cast<uint64_t>(getDurationInSamples(forTimeStretching));
	if (neutralPhaseIncrement == kMaxSampleValue || neutralPhaseIncrement <= 0) {
		return static_cast<int32_t>(lengthInSamples);
	}
	return static_cast<int32_t>((lengthInSamples << 24) / static_cast<uint64_t>(neutralPhaseIncrement));
}

void SampleHolderForVoice::onSampleAttached(bool reversed, FirmwareVersion songFw) noexcept {
	const auto* sample = static_cast<const Sample*>(audioFile);
	if (sample == nullptr) {
		neutralPhaseIncrement = kMaxSampleValue;
		recalculateFineTuner();
		return;
	}

	const uint32_t safeSampleRate = (sample->sampleRate > 0) ? sample->sampleRate : kSampleRate;
	neutralPhaseIncrement =
	    static_cast<int32_t>((static_cast<uint64_t>(safeSampleRate) << 24) / static_cast<uint64_t>(kSampleRate));

	const uint32_t lengthInSamples = sample->lengthInSamples;

	// Prior to V2.1.x, sample markers were stored as milliseconds (mirrors DelugeFirmware sample_holder_for_voice.cpp:218).
	if (songFw < FirmwareVersion::official({2, 1, 0, "beta"})) {
		bool convertedMSecValues = false;
		if (startMSec != 0) {
			if (startPos == 0) {
				startPos = static_cast<uint32_t>(
				    (static_cast<uint64_t>(startMSec) * static_cast<uint64_t>(safeSampleRate)) / 1000u);
				convertedMSecValues = true;
			}
			startMSec = 0;
		}
		if (endMSec != 0) {
			if (endPos == 0 || endPos == lengthInSamples) {
				endPos = static_cast<uint32_t>(
				    (static_cast<uint64_t>(endMSec) * static_cast<uint64_t>(safeSampleRate)) / 1000u);
				if (endPos > lengthInSamples && endPos <= lengthInSamples + 45u) {
					endPos = lengthInSamples;
				}
				convertedMSecValues = true;
			}
			endMSec = 0;
		}
		if (endPos == 0 || endPos == 9999999u || endPos > lengthInSamples) {
			endPos = lengthInSamples;
		}
		if (convertedMSecValues && reversed) {
			const int64_t oldStartPos = static_cast<int64_t>(startPos);
			const int64_t newStart = static_cast<int64_t>(lengthInSamples) - static_cast<int64_t>(endPos);
			const int64_t newEnd = static_cast<int64_t>(lengthInSamples) - oldStartPos;
			startPos = static_cast<uint32_t>(std::max<int64_t>(0, newStart));
			endPos = static_cast<uint32_t>(std::max<int64_t>(0, newEnd));
		}
	}

	// Clamp start/end markers against actual sample length.
	if (endPos == 0 || endPos == 9999999u || endPos > lengthInSamples) {
		endPos = lengthInSamples;
	}
	if (startPos >= endPos) {
		startPos = 0;
	}

	// Clamp illegal loop markers against endPos (do NOT auto-populate from fileLoop* on song load).
	if (loopEndPos > endPos) {
		loopEndPos = 0;
	}
	if (loopStartPos > endPos) {
		loopStartPos = 0;
	}
	if (loopEndPos != 0 && loopStartPos >= loopEndPos) {
		loopStartPos = 0;
	}

	recalculateFineTuner();
}
