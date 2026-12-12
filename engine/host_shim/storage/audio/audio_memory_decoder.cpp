#include "host_shim/storage/audio/audio_memory_decoder.h"

#include "util/fixedpoint.h"
#include "util/functions.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace deluge::vst {

namespace {

constexpr uint32_t fourcc(char a, char b, char c, char d) noexcept {
	return static_cast<uint32_t>(static_cast<uint8_t>(a))
	       | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8)
	       | (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16)
	       | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

uint16_t readU16LE(const uint8_t* p) noexcept {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readU32LE(const uint8_t* p) noexcept {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
	       | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16BE(const uint8_t* p) noexcept {
	return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

int16_t readS16BE(const uint8_t* p) noexcept {
	return static_cast<int16_t>(readU16BE(p));
}

uint32_t readU32BE(const uint8_t* p) noexcept {
	return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
	       | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

Error failWith(Error err, std::string* errOut, const char* msg) {
	if (errOut != nullptr) {
		*errOut = msg;
	}
	return err;
}

bool validateFormatAndFrameCaps(int32_t numChannels, uint32_t sampleRate, uint64_t numFrames,
                                std::string* errOut, Error& outErr) {
	if (numChannels != 1 && numChannels != 2) {
		outErr = failWith(Error::FILE_UNSUPPORTED, errOut, "Audio must be mono or stereo");
		return false;
	}
	if (sampleRate < kMinDecodedSampleRate || sampleRate > kMaxDecodedSampleRate) {
		outErr = failWith(Error::FILE_UNSUPPORTED, errOut, "Audio sample rate out of range [5000, 192000]");
		return false;
	}
	if (numFrames == 0) {
		outErr = failWith(Error::FILE_CORRUPTED, errOut, "Audio contains 0 frames");
		return false;
	}
	const uint64_t totalSamples = numFrames * static_cast<uint64_t>(numChannels);
	if (totalSamples > (kMaxDecodedPcmBytes / sizeof(int32_t))
	    || numFrames > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
		outErr = failWith(Error::FILE_TOO_BIG, errOut, "Decoded audio exceeds 64 MiB PCM limit");
		return false;
	}
	return true;
}

int32_t decodeFloat32ToQ31(uint32_t bits) noexcept {
	const float f = std::bit_cast<float>(bits);
	if (!std::isfinite(f)) {
		return 0;
	}
	return q31_from_float(f);
}

int32_t decodeSampleLE(const uint8_t* p, uint8_t byteDepth, bool isFloat) noexcept {
	if (isFloat) {
		return decodeFloat32ToQ31(readU32LE(p));
	}
	switch (byteDepth) {
	case 1: {
		// WAV 8-bit PCM is unsigned [0..255], centered at 128.
		const int32_t s = static_cast<int32_t>(p[0]) - 128;
		return static_cast<int32_t>(static_cast<uint32_t>(s) << 24);
	}
	case 2: {
		const uint32_t v = static_cast<uint32_t>(readU16LE(p));
		return static_cast<int32_t>(v << 16);
	}
	case 3: {
		const uint32_t v = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
		                   | (static_cast<uint32_t>(p[2]) << 16);
		return static_cast<int32_t>(v << 8);
	}
	case 4: {
		return static_cast<int32_t>(readU32LE(p));
	}
	default:
		return 0;
	}
}

int32_t decodeSampleBE(const uint8_t* p, uint8_t byteDepth) noexcept {
	switch (byteDepth) {
	case 1: {
		// AIFF 8-bit PCM is signed [-128..127].
		return static_cast<int32_t>(static_cast<uint32_t>(static_cast<int8_t>(p[0])) << 24);
	}
	case 2: {
		const uint32_t v = static_cast<uint32_t>(readU16BE(p));
		return static_cast<int32_t>(v << 16);
	}
	case 3: {
		const uint32_t v = (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8)
		                   | static_cast<uint32_t>(p[2]);
		return static_cast<int32_t>(v << 8);
	}
	case 4: {
		return static_cast<int32_t>(readU32BE(p));
	}
	default:
		return 0;
	}
}

constexpr uint8_t kWavSubFormatPcm[16] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
};
constexpr uint8_t kWavSubFormatFloat[16] = {
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
};

Error decodeWav(std::span<const uint8_t> bytes, DecodedAudioBuffer& out, std::string* errOut) {
	if (bytes.size() < 12) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Truncated RIFF/WAVE header");
	}
	const uint32_t riffSize = readU32LE(bytes.data() + 4);
	if (readU32LE(bytes.data() + 8) != fourcc('W', 'A', 'V', 'E')) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Missing WAVE form type");
	}
	const uint64_t containerLimit = std::min<uint64_t>(bytes.size(), static_cast<uint64_t>(riffSize) + 8u);
	if (containerLimit < 12) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Invalid RIFF WAVE size");
	}

	bool foundFmt = false;
	bool foundData = false;
	int32_t numChannels = 0;
	uint32_t sampleRate = 0;
	uint16_t blockAlign = 0;
	uint8_t byteDepth = 0;
	bool isFloat = false;
	std::span<const uint8_t> dataSpan;

	bool hasLoop = false;
	uint32_t loopStart = 0;
	uint32_t loopEnd = 0;
	bool hasInstMidiNote = false;
	float instMidiNote = 0.0f;
	bool hasSmplMidiNote = false;
	float smplMidiNote = 0.0f;

	uint64_t pos = 12;
	while (pos + 8 <= containerLimit) {
		const uint32_t chunkId = readU32LE(bytes.data() + pos);
		const uint32_t chunkSize = readU32LE(bytes.data() + pos + 4);
		pos += 8;
		if (static_cast<uint64_t>(chunkSize) > containerLimit - pos) {
			return failWith(Error::FILE_CORRUPTED, errOut, "WAV chunk extends past end of file");
		}
		const auto chunk = bytes.subspan(static_cast<std::size_t>(pos), chunkSize);

		switch (chunkId) {
		case fourcc('f', 'm', 't', ' '): {
			if (chunk.size() < 16) {
				return failWith(Error::FILE_CORRUPTED, errOut, "Truncated WAV fmt chunk");
			}
			const uint16_t formatTag = readU16LE(chunk.data());
			numChannels = static_cast<int32_t>(readU16LE(chunk.data() + 2));
			sampleRate = readU32LE(chunk.data() + 4);
			blockAlign = readU16LE(chunk.data() + 12);
			const uint16_t bitsPerSample = readU16LE(chunk.data() + 14);

			if (formatTag == 1) {
				isFloat = false;
			} else if (formatTag == 3) {
				isFloat = true;
			} else if (formatTag == 0xFFFE) {
				if (chunk.size() < 40) {
					return failWith(Error::FILE_CORRUPTED, errOut, "Truncated WAVE_FORMAT_EXTENSIBLE fmt chunk");
				}
				const uint8_t* subFormat = chunk.data() + 24;
				if (std::memcmp(subFormat, kWavSubFormatPcm, sizeof(kWavSubFormatPcm)) == 0) {
					isFloat = false;
				} else if (std::memcmp(subFormat, kWavSubFormatFloat, sizeof(kWavSubFormatFloat)) == 0) {
					isFloat = true;
				} else {
					return failWith(Error::FILE_UNSUPPORTED, errOut, "Unsupported WAV extensible subformat");
				}
			} else {
				return failWith(Error::FILE_UNSUPPORTED, errOut, "Unsupported WAV format tag");
			}

			if (isFloat) {
				if (bitsPerSample != 32) {
					return failWith(Error::FILE_UNSUPPORTED, errOut, "Only 32-bit IEEE float WAV is supported");
				}
				byteDepth = 4;
			} else {
				if (bitsPerSample != 8 && bitsPerSample != 16 && bitsPerSample != 24 && bitsPerSample != 32) {
					return failWith(Error::FILE_UNSUPPORTED, errOut, "Unsupported WAV bit depth");
				}
				byteDepth = static_cast<uint8_t>(bitsPerSample >> 3);
			}
			foundFmt = true;
			break;
		}
		case fourcc('d', 'a', 't', 'a'): {
			foundData = true;
			dataSpan = chunk;
			break;
		}
		case fourcc('s', 'm', 'p', 'l'): {
			if (chunk.size() >= 36) {
				const uint32_t midiNote = readU32LE(chunk.data() + 12);
				const uint32_t midiPitchFraction = readU32LE(chunk.data() + 16);
				const uint32_t numLoops = readU32LE(chunk.data() + 28);
				if ((midiNote != 0 || midiPitchFraction != 0) && midiNote < 128u) {
					hasSmplMidiNote = true;
					smplMidiNote = static_cast<float>(midiPitchFraction) / 4294967296.0f
					               + static_cast<float>(midiNote);
				}
				if (numLoops >= 1 && chunk.size() >= 36 + 24) {
					const uint32_t dwStart = readU32LE(chunk.data() + 36 + 8);
					const uint32_t dwEnd = readU32LE(chunk.data() + 36 + 12);
					hasLoop = true;
					loopStart = dwStart;
					loopEnd = (dwEnd < std::numeric_limits<uint32_t>::max()) ? (dwEnd + 1u) : dwEnd;
				}
			}
			break;
		}
		case fourcc('i', 'n', 's', 't'): {
			if (chunk.size() >= 7) {
				const uint8_t midiNote = chunk[0];
				const int8_t fineTune = static_cast<int8_t>(chunk[1]);
				if (midiNote < 128u) {
					hasInstMidiNote = true;
					instMidiNote = static_cast<float>(midiNote) - static_cast<float>(fineTune) * 0.01f;
				}
			}
			break;
		}
		case fourcc('c', 'l', 'm', ' '): {
			if (chunk.size() >= 4 && chunk[0] == '<' && chunk[1] == '!' && chunk[2] == '>') {
				out.isExplicitWaveTable = true;
				uint64_t cycleSize = 0;
				std::size_t digitCount = 0;
				for (std::size_t i = 3; i < chunk.size() && digitCount < 5u; ++i) {
					if (chunk[i] < '0' || chunk[i] > '9') {
						break;
					}
					cycleSize = cycleSize * 10u + static_cast<uint64_t>(chunk[i] - '0');
					++digitCount;
				}
				if (digitCount >= 1u && cycleSize >= 1u && cycleSize <= static_cast<uint64_t>(kWavetableMaxCycleSize)) {
					out.explicitWaveTableCycleSize = static_cast<uint32_t>(cycleSize);
				}
			}
			break;
		}
		default:
			break;
		}

		// RIFF odd-length chunks are padded by 1 byte.
		const uint64_t paddedSize = static_cast<uint64_t>(chunkSize) + (chunkSize & 1u);
		if (paddedSize > containerLimit - pos) {
			pos = containerLimit;
			break;
		}
		pos += paddedSize;
	}

	if (!foundFmt || !foundData) {
		return failWith(Error::FILE_CORRUPTED, errOut, "WAV missing required fmt or data chunk");
	}
	if (numChannels != 1 && numChannels != 2) {
		return failWith(Error::FILE_UNSUPPORTED, errOut, "Audio must be mono or stereo");
	}
	if (byteDepth > 0 && blockAlign != 0
	    && static_cast<uint32_t>(blockAlign) != static_cast<uint32_t>(byteDepth) * static_cast<uint32_t>(numChannels)) {
		return failWith(Error::FILE_CORRUPTED, errOut, "WAV blockAlign does not match channel/bit-depth frame size");
	}
	const uint64_t frameBytes = static_cast<uint64_t>(byteDepth) * static_cast<uint64_t>(numChannels);
	if (frameBytes == 0 || (dataSpan.size() % frameBytes) != 0) {
		return failWith(Error::FILE_CORRUPTED, errOut, "WAV data size is not aligned to frame size");
	}
	const uint64_t numFrames = dataSpan.size() / frameBytes;

	Error validationErr = Error::NONE;
	if (!validateFormatAndFrameCaps(numChannels, sampleRate, numFrames, errOut, validationErr)) {
		return validationErr;
	}

	out.numChannels = numChannels;
	out.sampleRate = sampleRate;
	out.numFrames = static_cast<uint32_t>(numFrames);
	if (hasLoop) {
		out.fileLoopStartSamples = std::min(loopStart, out.numFrames);
		out.fileLoopEndSamples = std::min(loopEnd, out.numFrames);
	}
	if (hasInstMidiNote) {
		out.hasMidiNoteFromFile = true;
		out.midiNoteFromFile = instMidiNote;
	} else if (hasSmplMidiNote) {
		out.hasMidiNoteFromFile = true;
		out.midiNoteFromFile = smplMidiNote;
	}

	const std::size_t totalSamples = static_cast<std::size_t>(numFrames) * static_cast<std::size_t>(numChannels);
	out.pcmInterleaved.resize(totalSamples);
	const uint8_t* src = dataSpan.data();
	for (std::size_t i = 0; i < totalSamples; ++i) {
		out.pcmInterleaved[i] = decodeSampleLE(src, byteDepth, isFloat);
		src += byteDepth;
	}

	return Error::NONE;
}

Error decodeAiff(std::span<const uint8_t> bytes, DecodedAudioBuffer& out, std::string* errOut) {
	if (bytes.size() < 12) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Truncated FORM/AIFF header");
	}
	const uint32_t formSize = readU32BE(bytes.data() + 4);
	const uint32_t formType = readU32LE(bytes.data() + 8);
	const bool isAifc = (formType == fourcc('A', 'I', 'F', 'C'));
	if (formType != fourcc('A', 'I', 'F', 'F') && !isAifc) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Missing AIFF/AIFC form type");
	}
	const uint64_t containerLimit = std::min<uint64_t>(bytes.size(), static_cast<uint64_t>(formSize) + 8u);
	if (containerLimit < 12) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Invalid FORM AIFF size");
	}

	bool foundComm = false;
	bool foundSsnd = false;
	int32_t numChannels = 0;
	uint32_t commNumSampleFrames = 0;
	uint32_t sampleRate = 0;
	uint8_t byteDepth = 0;
	bool littleEndianPcm = false;
	std::span<const uint8_t> ssndPcmSpan;

	struct Marker {
		int16_t id{0};
		uint32_t pos{0};
	};
	std::vector<Marker> markers;
	int16_t sustainBeginId = -1;
	int16_t sustainEndId = -1;
	uint16_t sustainPlayMode = 0;

	uint64_t pos = 12;
	while (pos + 8 <= containerLimit) {
		const uint32_t chunkId = readU32LE(bytes.data() + pos);
		const uint32_t chunkSize = readU32BE(bytes.data() + pos + 4);
		pos += 8;
		if (static_cast<uint64_t>(chunkSize) > containerLimit - pos) {
			return failWith(Error::FILE_CORRUPTED, errOut, "AIFF chunk extends past end of file");
		}
		const auto chunk = bytes.subspan(static_cast<std::size_t>(pos), chunkSize);

		switch (chunkId) {
		case fourcc('C', 'O', 'M', 'M'): {
			if (chunk.size() < 18) {
				return failWith(Error::FILE_CORRUPTED, errOut, "Truncated AIFF COMM chunk");
			}
			numChannels = static_cast<int32_t>(readS16BE(chunk.data()));
			commNumSampleFrames = readU32BE(chunk.data() + 2);
			const uint16_t sampleSize = readU16BE(chunk.data() + 6);
			if (sampleSize != 8 && sampleSize != 16 && sampleSize != 24 && sampleSize != 32) {
				return failWith(Error::FILE_UNSUPPORTED, errOut, "Unsupported AIFF bit depth");
			}
			byteDepth = static_cast<uint8_t>(sampleSize >> 3);

			unsigned char extBytes[10];
			std::memcpy(extBytes, chunk.data() + 8, 10);
			const double srDouble = ConvertFromIeeeExtended(extBytes);
			if (!std::isfinite(srDouble) || srDouble < static_cast<double>(kMinDecodedSampleRate)
			    || srDouble > static_cast<double>(kMaxDecodedSampleRate)) {
				return failWith(Error::FILE_UNSUPPORTED, errOut, "AIFF sample rate out of range [5000, 192000]");
			}
			sampleRate = static_cast<uint32_t>(std::llround(srDouble));

			if (isAifc) {
				if (chunk.size() < 22) {
					return failWith(Error::FILE_CORRUPTED, errOut, "Truncated AIFC COMM chunk");
				}
				const uint32_t compression = readU32LE(chunk.data() + 18);
				if (compression == fourcc('N', 'O', 'N', 'E')) {
					littleEndianPcm = false;
				} else if (compression == fourcc('s', 'o', 'w', 't')) {
					littleEndianPcm = true;
				} else {
					return failWith(Error::FILE_UNSUPPORTED, errOut, "Unsupported AIFC compression");
				}
			}
			foundComm = true;
			break;
		}
		case fourcc('S', 'S', 'N', 'D'): {
			if (chunk.size() < 8) {
				return failWith(Error::FILE_CORRUPTED, errOut, "Truncated AIFF SSND chunk");
			}
			const uint32_t offset = readU32BE(chunk.data());
			if (static_cast<uint64_t>(offset) + 8u > chunk.size()) {
				return failWith(Error::FILE_CORRUPTED, errOut, "AIFF SSND offset exceeds chunk size");
			}
			ssndPcmSpan = chunk.subspan(8u + offset);
			foundSsnd = true;
			break;
		}
		case fourcc('M', 'A', 'R', 'K'): {
			if (chunk.size() >= 2) {
				const uint16_t numMarkers = readU16BE(chunk.data());
				std::size_t mp = 2;
				markers.clear();
				const uint16_t clampedCount = std::min<uint16_t>(numMarkers, 64u);
				markers.reserve(clampedCount);
				for (uint16_t m = 0; m < clampedCount && mp + 7 <= chunk.size(); ++m) {
					const int16_t id = readS16BE(chunk.data() + mp);
					const uint32_t markerPos = readU32BE(chunk.data() + mp + 2);
					const uint8_t nameLen = chunk[mp + 6];
					mp += 7;
					const std::size_t paddedNameLen = static_cast<std::size_t>(nameLen)
					                                  + ((static_cast<std::size_t>(nameLen) + 1u) & 1u);
					if (paddedNameLen > chunk.size() - mp) {
						break;
					}
					mp += paddedNameLen;
					markers.push_back(Marker{id, markerPos});
				}
			}
			break;
		}
		case fourcc('I', 'N', 'S', 'T'): {
			if (chunk.size() >= 14) {
				const uint8_t midiNote = chunk[0];
				const int8_t fineTune = static_cast<int8_t>(chunk[1]);
				if ((midiNote != 0 || fineTune != 0) && midiNote < 128u) {
					out.hasMidiNoteFromFile = true;
					out.midiNoteFromFile = static_cast<float>(midiNote) - static_cast<float>(fineTune) * 0.01f;
				}
				sustainPlayMode = readU16BE(chunk.data() + 8);
				sustainBeginId = readS16BE(chunk.data() + 10);
				sustainEndId = readS16BE(chunk.data() + 12);
			}
			break;
		}
		default:
			break;
		}

		const uint64_t paddedSize = static_cast<uint64_t>(chunkSize) + (chunkSize & 1u);
		if (paddedSize > containerLimit - pos) {
			pos = containerLimit;
			break;
		}
		pos += paddedSize;
	}

	if (!foundComm || !foundSsnd) {
		return failWith(Error::FILE_CORRUPTED, errOut, "AIFF missing required COMM or SSND chunk");
	}
	if (numChannels != 1 && numChannels != 2) {
		return failWith(Error::FILE_UNSUPPORTED, errOut, "Audio must be mono or stereo");
	}

	const uint64_t frameBytes = static_cast<uint64_t>(byteDepth) * static_cast<uint64_t>(numChannels);
	if (frameBytes == 0) {
		return failWith(Error::FILE_CORRUPTED, errOut, "AIFF invalid frame size");
	}
	const uint64_t maxAvailFrames = ssndPcmSpan.size() / frameBytes;
	uint64_t numFrames = 0;
	if (commNumSampleFrames > 0) {
		if (static_cast<uint64_t>(commNumSampleFrames) > maxAvailFrames) {
			return failWith(Error::FILE_CORRUPTED, errOut, "AIFF SSND data smaller than COMM sampleFrames");
		}
		numFrames = commNumSampleFrames;
	}
	else {
		if ((ssndPcmSpan.size() % frameBytes) != 0) {
			return failWith(Error::FILE_CORRUPTED, errOut, "AIFF SSND data size is not aligned to frame size");
		}
		numFrames = maxAvailFrames;
	}

	Error validationErr = Error::NONE;
	if (!validateFormatAndFrameCaps(numChannels, sampleRate, numFrames, errOut, validationErr)) {
		return validationErr;
	}

	out.numChannels = numChannels;
	out.sampleRate = sampleRate;
	out.numFrames = static_cast<uint32_t>(numFrames);

	if (sustainPlayMode != 0 && sustainBeginId != -1 && sustainEndId != -1) {
		bool foundStart = false;
		bool foundEnd = false;
		uint32_t loopStart = 0;
		uint32_t loopEnd = 0;
		for (const auto& m : markers) {
			if (!foundStart && m.id == sustainBeginId) {
				loopStart = m.pos;
				foundStart = true;
			}
			if (!foundEnd && m.id == sustainEndId) {
				loopEnd = m.pos;
				foundEnd = true;
			}
		}
		if (foundStart && foundEnd) {
			out.fileLoopStartSamples = std::min(loopStart, out.numFrames);
			out.fileLoopEndSamples = std::min(loopEnd, out.numFrames);
		}
	}

	const std::size_t totalSamples = static_cast<std::size_t>(numFrames) * static_cast<std::size_t>(numChannels);
	out.pcmInterleaved.resize(totalSamples);
	const uint8_t* src = ssndPcmSpan.data();
	if (littleEndianPcm && byteDepth > 1) {
		for (std::size_t i = 0; i < totalSamples; ++i) {
			out.pcmInterleaved[i] = decodeSampleLE(src, byteDepth, false);
			src += byteDepth;
		}
	} else {
		for (std::size_t i = 0; i < totalSamples; ++i) {
			out.pcmInterleaved[i] = decodeSampleBE(src, byteDepth);
			src += byteDepth;
		}
	}

	return Error::NONE;
}

} // namespace

Error decodeAudioFromMemory(std::span<const uint8_t> bytes, DecodedAudioBuffer& out, std::string* errOut) {
	out = DecodedAudioBuffer{};
	if (errOut != nullptr) {
		errOut->clear();
	}
	if (bytes.size() < 12) {
		return failWith(Error::FILE_CORRUPTED, errOut, "Audio buffer smaller than 12-byte container header");
	}
	const uint32_t magic = readU32LE(bytes.data());
	if (magic == fourcc('R', 'I', 'F', 'F')) {
		return decodeWav(bytes, out, errOut);
	}
	if (magic == fourcc('F', 'O', 'R', 'M')) {
		return decodeAiff(bytes, out, errOut);
	}
	return failWith(Error::FILE_UNSUPPORTED, errOut, "Unrecognized audio container header (expected RIFF or FORM)");
}

} // namespace deluge::vst
