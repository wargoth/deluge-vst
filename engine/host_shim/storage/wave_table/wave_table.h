#pragma once

#include "definitions_cxx.hpp"
#include "host_shim/sample_metadata_shim.h"
#include <cstdint>
#include <string>
#include <vector>

namespace deluge::vst {
struct DecodedAudioBuffer;
}

inline constexpr int32_t kWavetableNumDuplicateSamplesAtEndOfCycle = 7;
inline constexpr int32_t kWavetableMaxBandMagnitude = 13; // 8192 samples/cycle
inline constexpr int32_t kWavetableMinBandMagnitude = 3;  // 8 samples/cycle
inline constexpr int32_t kWavetableMaxNumCycles = 4096;

struct WaveTableBand {
	uint32_t maxPhaseIncrement{0};
	uint16_t cycleSizeNoDuplicates{0};
	uint8_t cycleSizeMagnitude{0};
	std::vector<int16_t> samples; // numCycles * (cycleSizeNoDuplicates + 7)
};

class WaveTable final : public AudioFile {
public:
	WaveTable() = default;
	~WaveTable() override = default;

	Error buildFromDecodedAudio(const deluge::vst::DecodedAudioBuffer& audio, std::string* warningOut = nullptr);

	[[nodiscard]] bool isPlayable() const noexcept { return numCycles > 0 && !bands_.empty(); }
	[[nodiscard]] int32_t getNumCycles() const noexcept { return numCycles; }
	[[nodiscard]] const std::vector<WaveTableBand>& getBands() const noexcept { return bands_; }

	// waveIndex comes in as a 31-bit non-negative number [0, 0x7FFFFFFF].
	uint32_t render(int32_t* __restrict__ outputBuffer, int32_t numSamples, uint32_t phaseIncrement, uint32_t phase,
	                bool doOscSync, uint32_t resetterPhaseThisCycle, uint32_t resetterPhaseIncrement,
	                int32_t resetterDivideByPhaseIncrement, uint32_t retriggerPhase, int32_t waveIndex,
	                int32_t waveIndexIncrement) const;

	// Legacy stub signature kept out; Oscillator::renderOsc calls render().
	int32_t numCycles{0};
	int32_t numCyclesMagnitude{0};
	int32_t numCycleTransitionsNextPowerOf2{0};
	int32_t numCycleTransitionsNextPowerOf2Magnitude{0};
	int32_t waveIndexMultiplier{0};

private:
	void clear() noexcept;

	std::vector<WaveTableBand> bands_;
};
