#pragma once

#include "definitions_cxx.hpp"
#include "host_shim/model/sample/sample.h"
#include "host_shim/storage/wave_table/wave_table.h"
#include "host_shim/vst_state_envelope.h"
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace deluge::vst {

/// Off-thread immutable archive of raw embedded audio blobs (never touched on the RT audio thread).
struct EmbeddedAssetArchive {
	std::vector<EmbeddedAudioAssetRecord> assets;
};

/// Audio-thread-owned bank of decoded Sample and WaveTable objects attached to a patch's MultiRangeArray.
/// Swapped O(1) via std::unique_ptr on the RT thread and retired off-thread after VstSound teardown.
class EmbeddedAudioBank {
public:
	EmbeddedAudioBank() = default;
	~EmbeddedAudioBank() = default;

	EmbeddedAudioBank(const EmbeddedAudioBank&) = delete;
	EmbeddedAudioBank& operator=(const EmbeddedAudioBank&) = delete;
	EmbeddedAudioBank(EmbeddedAudioBank&&) = default;
	EmbeddedAudioBank& operator=(EmbeddedAudioBank&&) = default;

	/// Decodes (or returns cached) Sample* for `rawKey` from `archive`.
	/// Sets `Sample::filePath` to the canonical record key so XML serialization preserves `fileName`.
	/// Returns nullptr on missing asset or decode error (populating `warningOut` if non-null).
	[[nodiscard]] Sample* getOrDecodeSample(std::string_view rawKey, const EmbeddedAssetArchive& archive,
	                                        std::string* warningOut = nullptr);

	/// Decodes (or returns cached) WaveTable* for `rawKey` from `archive`.
	/// Sets `WaveTable::filePath` to the canonical record key so XML serialization preserves `fileName`.
	/// Returns nullptr on missing asset or decode/FFT error (populating `warningOut` if non-null).
	[[nodiscard]] WaveTable* getOrDecodeWaveTable(std::string_view rawKey, const EmbeddedAssetArchive& archive,
	                                              std::string* warningOut = nullptr);

	[[nodiscard]] std::size_t sampleCount() const noexcept { return samples_.size(); }
	[[nodiscard]] std::size_t waveTableCount() const noexcept { return waveTables_.size(); }

private:
	[[nodiscard]] const EmbeddedAudioAssetRecord* findRecord(std::string_view canonLowerKey,
	                                                         const EmbeddedAssetArchive& archive) const noexcept;

	std::vector<std::unique_ptr<Sample>> samples_;
	std::vector<std::unique_ptr<WaveTable>> waveTables_;
	std::unordered_map<std::string, Sample*> sampleCache_;
	std::unordered_map<std::string, WaveTable*> waveTableCache_;
};

} // namespace deluge::vst
