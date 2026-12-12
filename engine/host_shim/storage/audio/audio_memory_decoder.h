#pragma once

#include "definitions_cxx.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deluge::vst {

inline constexpr std::size_t kMaxDecodedPcmBytes = 64u * 1024u * 1024u; // 64 MiB of int32_t samples (16,777,216 mono / 8,388,608 stereo frames)
inline constexpr uint32_t kMinDecodedSampleRate = 5000u;
inline constexpr uint32_t kMaxDecodedSampleRate = 192000u;

struct DecodedAudioBuffer {
	int32_t numChannels{1};
	uint32_t sampleRate{kSampleRate};
	uint32_t numFrames{0};
	std::vector<int32_t> pcmInterleaved; // q31 signed samples, length = numFrames * numChannels
	uint32_t fileLoopStartSamples{0};
	uint32_t fileLoopEndSamples{0};
	uint32_t explicitWaveTableCycleSize{0};
	bool isExplicitWaveTable{false};
	float midiNoteFromFile{0.0f};
	bool hasMidiNoteFromFile{false};
};

[[nodiscard]] Error decodeAudioFromMemory(std::span<const uint8_t> bytes, DecodedAudioBuffer& out,
                                          std::string* errOut = nullptr);

} // namespace deluge::vst
