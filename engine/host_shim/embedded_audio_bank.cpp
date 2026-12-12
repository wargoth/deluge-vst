#include "host_shim/embedded_audio_bank.h"

#include "host_shim/storage/audio/audio_memory_decoder.h"

namespace deluge::vst {

const EmbeddedAudioAssetRecord* EmbeddedAudioBank::findRecord(std::string_view canonLowerKey,
                                                              const EmbeddedAssetArchive& archive) const noexcept {
	if (canonLowerKey.empty()) {
		return nullptr;
	}
	for (const auto& rec : archive.assets) {
		if (canonicalizeAssetKeyLower(rec.key) == canonLowerKey) {
			return &rec;
		}
	}
	return nullptr;
}

Sample* EmbeddedAudioBank::getOrDecodeSample(std::string_view rawKey, const EmbeddedAssetArchive& archive,
                                             std::string* warningOut) {
	if (warningOut != nullptr) {
		warningOut->clear();
	}
	const std::string canonLower = canonicalizeAssetKeyLower(rawKey);
	if (canonLower.empty()) {
		return nullptr;
	}
	if (auto it = sampleCache_.find(canonLower); it != sampleCache_.end()) {
		return it->second;
	}

	const EmbeddedAudioAssetRecord* rec = findRecord(canonLower, archive);
	if (rec == nullptr) {
		return nullptr;
	}

	DecodedAudioBuffer decoded;
	std::string decodeErr;
	if (decodeAudioFromMemory(rec->data, decoded, &decodeErr) != Error::NONE) {
		if (warningOut != nullptr) {
			*warningOut = "Failed to decode embedded sample '" + rec->key + "': " + decodeErr;
		}
		sampleCache_.emplace(canonLower, nullptr);
		return nullptr;
	}

	auto sample = std::make_unique<Sample>();
	if (sample->initFromDecodedAudio(decoded) != Error::NONE) {
		if (warningOut != nullptr) {
			*warningOut = "Failed to initialize embedded sample '" + rec->key + "'";
		}
		sampleCache_.emplace(canonLower, nullptr);
		return nullptr;
	}

	// Preserve canonical fileName for Sound::writeSourceToFile -> DAW save/reload round-trips.
	sample->filePath.set(rec->key.c_str());

	Sample* rawPtr = sample.get();
	samples_.push_back(std::move(sample));
	sampleCache_.emplace(canonLower, rawPtr);
	return rawPtr;
}

WaveTable* EmbeddedAudioBank::getOrDecodeWaveTable(std::string_view rawKey, const EmbeddedAssetArchive& archive,
                                                   std::string* warningOut) {
	if (warningOut != nullptr) {
		warningOut->clear();
	}
	const std::string canonLower = canonicalizeAssetKeyLower(rawKey);
	if (canonLower.empty()) {
		return nullptr;
	}
	if (auto it = waveTableCache_.find(canonLower); it != waveTableCache_.end()) {
		return it->second;
	}

	const EmbeddedAudioAssetRecord* rec = findRecord(canonLower, archive);
	if (rec == nullptr) {
		return nullptr;
	}

	DecodedAudioBuffer decoded;
	std::string decodeErr;
	if (decodeAudioFromMemory(rec->data, decoded, &decodeErr) != Error::NONE) {
		if (warningOut != nullptr) {
			*warningOut = "Failed to decode embedded wavetable '" + rec->key + "': " + decodeErr;
		}
		waveTableCache_.emplace(canonLower, nullptr);
		return nullptr;
	}

	auto wt = std::make_unique<WaveTable>();
	std::string wtWarn;
	if (wt->buildFromDecodedAudio(decoded, &wtWarn) != Error::NONE) {
		if (warningOut != nullptr) {
			*warningOut = "Failed to build embedded wavetable '" + rec->key + "'";
			if (!wtWarn.empty()) {
				*warningOut += ": " + wtWarn;
			}
		}
		waveTableCache_.emplace(canonLower, nullptr);
		return nullptr;
	}
	if (!wtWarn.empty() && warningOut != nullptr) {
		*warningOut = "Wavetable '" + rec->key + "': " + wtWarn;
	}

	// Preserve canonical fileName for Sound::writeSourceToFile -> DAW save/reload round-trips.
	wt->filePath.set(rec->key.c_str());

	WaveTable* rawPtr = wt.get();
	waveTables_.push_back(std::move(wt));
	waveTableCache_.emplace(canonLower, rawPtr);
	return rawPtr;
}

} // namespace deluge::vst
