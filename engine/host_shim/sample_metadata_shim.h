#pragma once

#include "definitions_cxx.hpp"
#include "util/d_string.h"
#include "util/firmware_version.h"
#include "util/phase_increment_fine_tuner.h"
#include <cstdint>

class Cluster;
class Source;
class Sample;
class WaveTable;
struct FilePointer;

class AudioFile {
public:
	virtual ~AudioFile() = default;
	String filePath;
	int32_t numChannels{1};
	uint32_t sampleRate{kSampleRate};
};

class AudioFileHolder {
public:
	AudioFileHolder() = default;
	virtual ~AudioFileHolder() = default;

	virtual void setAudioFile(AudioFile* newSample, bool /*reversed*/ = false, bool /*manuallySelected*/ = false,
	                          int32_t /*clusterLoadInstruction*/ = CLUSTER_ENQUEUE) {
		audioFile = newSample;
	}

	Error loadFile(bool /*reversed*/, bool /*manuallySelected*/, bool /*mayActuallyReadFile*/,
	               int32_t /*clusterLoadInstruction*/ = CLUSTER_ENQUEUE, FilePointer* /*filePointer*/ = nullptr,
	               bool /*makeWaveTableWorkAtAllCosts*/ = false) {
		return filePath.isEmpty() ? Error::NONE : Error::FILE_NOT_FOUND;
	}

	virtual void unassignAllClusterReasons(bool /*beingDestructed*/ = false) {}

	String filePath;
	AudioFile* audioFile{nullptr};
	AudioFileType audioFileType{AudioFileType::SAMPLE};
};

class SampleHolder : public AudioFileHolder {
public:
	SampleHolder() = default;
	~SampleHolder() override = default;

	virtual void claimClusterReasons(bool /*reversed*/, int32_t /*clusterLoadInstruction*/ = CLUSTER_ENQUEUE) {}
	[[nodiscard]] uint32_t getEndPos(bool forTimeStretching = false) const noexcept;
	[[nodiscard]] int64_t getDurationInSamples(bool forTimeStretching = false) const noexcept;
	[[nodiscard]] int32_t getLengthInSamplesAtSystemSampleRate(bool forTimeStretching = false) const noexcept;

	uint32_t startPos{0};
	uint32_t endPos{0};
	int32_t neutralPhaseIncrement{kMaxSampleValue};
};

class SampleHolderForVoice final : public SampleHolder {
public:
	SampleHolderForVoice() { audioFileType = AudioFileType::SAMPLE; }
	~SampleHolderForVoice() override = default;

	void onSampleAttached(bool reversed, FirmwareVersion songFw) noexcept;

	void unassignAllClusterReasons(bool /*beingDestructed*/ = false) override {}
	void setCents(int32_t newCents) {
		cents = static_cast<int8_t>(newCents);
		recalculateFineTuner();
	}
	void recalculateFineTuner() { fineTuner.setup(static_cast<int32_t>(cents) * 42949672); }
	void claimClusterReasons(bool /*reversed*/, int32_t /*clusterLoadInstruction*/ = CLUSTER_ENQUEUE) override {}

	uint32_t loopStartPos{0};
	uint32_t loopEndPos{0};

	int16_t transpose{0};
	int8_t cents{0};
	bool loopLocked{false};
	PhaseIncrementFineTuner fineTuner;

	Cluster* clustersForLoopStart[kMaxNumClustersLoadedAhead]{};

	uint32_t startMSec{0};
	uint32_t endMSec{0};

	[[nodiscard]] uint32_t loopLength() const { return loopEndPos - loopStartPos; }
};

class WaveTableHolder final : public AudioFileHolder {
public:
	WaveTableHolder() { audioFileType = AudioFileType::WAVETABLE; }
	~WaveTableHolder() override = default;
};
