#include "host_shim/vst_state_envelope.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace deluge::vst {

namespace {

constexpr bool isAsciiWhitespace(char ch) noexcept {
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' || ch == '\v';
}

constexpr char asciiToLower(char ch) noexcept {
	return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

uint16_t readU16LE(const uint8_t* p) noexcept {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readU32LE(const uint8_t* p) noexcept {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
	       | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t readU64LE(const uint8_t* p) noexcept {
	uint64_t v = 0;
	for (int i = 0; i < 8; ++i) {
		v |= static_cast<uint64_t>(p[i]) << (8 * i);
	}
	return v;
}

void writeU16LE(std::vector<uint8_t>& dst, uint16_t v) {
	dst.push_back(static_cast<uint8_t>(v & 0xFFu));
	dst.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void writeU32LE(std::vector<uint8_t>& dst, uint32_t v) {
	dst.push_back(static_cast<uint8_t>(v & 0xFFu));
	dst.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	dst.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
	dst.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

bool setErr(std::string* errOut, std::string_view msg) {
	if (errOut != nullptr) {
		errOut->assign(msg);
	}
	return false;
}

// JUCE VST3 wrapper (`juce_audio_plugin_client_VST3.cpp:2876-2922`) appends:
//   [8-byte int64(0)?] + privateData (privateDataSize bytes) + [uint64_t LE privateDataSize] + "JUCEPrivateData" (15 bytes)
// Minimum size is 23 bytes (`uint64_t(0)` + 15-byte magic; or 31 bytes when JUCE prefixes extra int64(0)).
// Note: `juce_audio_plugin_client_VST3.cpp:2876-2883` writes:
//   extraData.writeInt64(0); ... privateDataSize = extraData.getDataSize() - 8; extraData.writeInt64(privateDataSize); extraData << "JUCEPrivateData";
//   and `setStateInformation` checks trailing 15 bytes == "JUCEPrivateData", reads uint64_t privateDataSize at end - 15 - 8,
//   and subtracts `privateDataSize + 15 + 8 + 8` from `size`.
// Because JUCE's reader validates `size >= 15 + 8` and `privateDataSize <= available - 15 - 8` (and >= 8 when prefixed int64(0) is present,
// or 0 in minimal synthetic footers), we verify exact footer structure here.
bool isValidJucePrivateDataFooter(std::span<const uint8_t> tail) noexcept {
	constexpr std::string_view kJuceMagic = "JUCEPrivateData";
	constexpr std::size_t kMinFooterBytes = kJuceMagic.size() + sizeof(uint64_t); // 23 bytes
	if (tail.size() < kMinFooterBytes) {
		return false;
	}
	const std::size_t magicOffset = tail.size() - kJuceMagic.size();
	if (std::memcmp(tail.data() + magicOffset, kJuceMagic.data(), kJuceMagic.size()) != 0) {
		return false;
	}
	const uint64_t privateDataSize = readU64LE(tail.data() + magicOffset - sizeof(uint64_t));
	const uint64_t payloadAndHeaderBytes = static_cast<uint64_t>(tail.size()) - kMinFooterBytes;
	// Match either minimal footer (tail = privateData + uint64(privateDataSize) + magic)
	// or real JUCE 8 VST3 wrapper footer (tail = int64(0) + privateData + uint64(privateDataSize) + magic).
	return privateDataSize == payloadAndHeaderBytes
	       || (payloadAndHeaderBytes >= sizeof(uint64_t)
	           && privateDataSize == payloadAndHeaderBytes - sizeof(uint64_t)
	           && readU64LE(tail.data()) == 0u);
}

} // namespace

std::string canonicalizeAssetKey(std::string_view rawPath) {
	if (rawPath.find('\0') != std::string_view::npos) {
		return {};
	}
	std::size_t start = 0;
	std::size_t end = rawPath.size();
	while (start < end && isAsciiWhitespace(rawPath[start])) {
		++start;
	}
	while (end > start && isAsciiWhitespace(rawPath[end - 1])) {
		--end;
	}
	if (start == end) {
		return {};
	}

	std::string out;
	out.reserve(end - start);
	bool prevSlash = false;
	for (std::size_t i = start; i < end; ++i) {
		char ch = rawPath[i];
		if (ch == '\\') {
			ch = '/';
		}
		if (ch == '/') {
			if (out.empty() || prevSlash) {
				continue;
			}
			prevSlash = true;
		} else {
			prevSlash = false;
		}
		out.push_back(ch);
	}
	return out;
}

std::string canonicalizeAssetKeyLower(std::string_view rawPath) {
	std::string canon = canonicalizeAssetKey(rawPath);
	for (char& ch : canon) {
		ch = asciiToLower(ch);
	}
	return canon;
}

bool parseStateEnvelope(std::span<const uint8_t> bytes, ParsedStateEnvelope& out, std::string* errOut,
                        bool allowTrailingJuceFooter) {
	out = ParsedStateEnvelope{};
	if (errOut != nullptr) {
		errOut->clear();
	}

	if (bytes.size() < 4 || std::memcmp(bytes.data(), kDvstMagic, sizeof(kDvstMagic)) != 0) {
		out.isBinaryEnvelope = false;
		out.xml.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		return true;
	}

	out.isBinaryEnvelope = true;
	if (bytes.size() < kDvstHeaderSize) {
		return setErr(errOut, "Truncated DVST header");
	}

	const uint32_t version = readU32LE(bytes.data() + 4);
	const uint32_t flags = readU32LE(bytes.data() + 8);
	const uint32_t xmlLength = readU32LE(bytes.data() + 12);
	const uint32_t assetCount = readU32LE(bytes.data() + 16);
	const uint32_t reserved = readU32LE(bytes.data() + 20);

	if (version != kDvstVersion) {
		return setErr(errOut, "Unsupported DVST envelope version");
	}
	if (flags != 0) {
		return setErr(errOut, "Unsupported non-zero DVST flags");
	}
	if (reserved != 0) {
		return setErr(errOut, "Unsupported non-zero DVST reserved field");
	}
	if (static_cast<uint64_t>(xmlLength) > kMaxEmbeddedXmlBytes) {
		return setErr(errOut, "DVST XML payload exceeds maximum allowed size");
	}
	if (static_cast<uint64_t>(assetCount) > kMaxEmbeddedAssets) {
		return setErr(errOut, "DVST asset count exceeds maximum allowed count");
	}

	const uint64_t totalLen = static_cast<uint64_t>(bytes.size());
	uint64_t offset = kDvstHeaderSize;
	if (offset + static_cast<uint64_t>(xmlLength) > totalLen) {
		return setErr(errOut, "Truncated DVST XML payload");
	}

	out.xml.assign(reinterpret_cast<const char*>(bytes.data() + offset), xmlLength);
	offset += static_cast<uint64_t>(xmlLength);

	out.assets.reserve(assetCount);
	std::unordered_set<std::string> seenLower;
	seenLower.reserve(assetCount);
	uint64_t totalAssetBytes = 0;

	for (uint32_t i = 0; i < assetCount; ++i) {
		constexpr uint64_t kRecordHeaderBytes = 8;
		if (offset + kRecordHeaderBytes > totalLen) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Truncated DVST asset record header");
		}
		const uint8_t* recHdr = bytes.data() + offset;
		const uint16_t keyLength = readU16LE(recHdr);
		const uint8_t kind = recHdr[2];
		const uint8_t encoding = recHdr[3];
		const uint32_t dataLength = readU32LE(recHdr + 4);
		offset += kRecordHeaderBytes;

		if (keyLength == 0 || static_cast<std::size_t>(keyLength) > kMaxEmbeddedKeyBytes) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Invalid DVST asset key length");
		}
		if (kind > kAssetKindWavetable) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Unsupported DVST asset kind");
		}
		if (encoding != kAssetEncodingRaw) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Unsupported DVST asset encoding");
		}
		if (dataLength == 0 || static_cast<uint64_t>(dataLength) > kMaxEmbeddedAssetBytes) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Invalid DVST asset data length");
		}
		totalAssetBytes += static_cast<uint64_t>(dataLength);
		if (totalAssetBytes > kMaxEmbeddedTotalBytes) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "DVST total embedded asset bytes exceed cap");
		}
		const uint64_t bodyBytes = static_cast<uint64_t>(keyLength) + static_cast<uint64_t>(dataLength);
		if (offset + bodyBytes > totalLen) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Truncated DVST asset record body");
		}

		const std::string_view rawKey(reinterpret_cast<const char*>(bytes.data() + offset), keyLength);
		offset += static_cast<uint64_t>(keyLength);
		if (rawKey.find('\0') != std::string_view::npos) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "DVST asset key contains NUL byte");
		}

		std::string canonKey = canonicalizeAssetKey(rawKey);
		if (canonKey.empty() || canonKey.size() > kMaxEmbeddedKeyBytes) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "DVST asset key invalid after canonicalization");
		}
		std::string lowered = canonKey;
		for (char& ch : lowered) {
			ch = asciiToLower(ch);
		}
		if (!seenLower.insert(std::move(lowered)).second) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Duplicate DVST asset key");
		}

		EmbeddedAudioAssetRecord rec;
		rec.key = std::move(canonKey);
		rec.kind = kind;
		rec.encoding = encoding;
		rec.data.assign(bytes.data() + offset, bytes.data() + offset + dataLength);
		offset += static_cast<uint64_t>(dataLength);
		out.assets.push_back(std::move(rec));
	}

	if (offset < totalLen) {
		const auto trailing = bytes.subspan(static_cast<std::size_t>(offset));
		if (!allowTrailingJuceFooter || !isValidJucePrivateDataFooter(trailing)) {
			out = ParsedStateEnvelope{};
			return setErr(errOut, "Trailing unexpected bytes after DVST payload");
		}
	}

	return true;
}

std::vector<uint8_t> serializeStateEnvelope(std::string_view xml,
                                          std::span<const EmbeddedAudioAssetRecord> assets,
                                          std::string* errOut) {
	if (errOut != nullptr) {
		errOut->clear();
	}

	if (assets.empty()) {
		return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(xml.data()),
		                            reinterpret_cast<const uint8_t*>(xml.data()) + xml.size());
	}

	if (xml.size() > kMaxEmbeddedXmlBytes) {
		setErr(errOut, "DVST XML payload exceeds maximum allowed size");
		return {};
	}
	if (assets.size() > kMaxEmbeddedAssets) {
		setErr(errOut, "DVST asset count exceeds maximum allowed count");
		return {};
	}

	struct PreparedRecord {
		std::string key;
		std::string lowered;
		uint8_t kind;
		uint8_t encoding;
		std::span<const uint8_t> data;
	};

	std::vector<PreparedRecord> prepared;
	prepared.reserve(assets.size());
	std::unordered_set<std::string> seenLower;
	seenLower.reserve(assets.size());
	uint64_t totalAssetBytes = 0;
	uint64_t totalPayloadBytes = kDvstHeaderSize + static_cast<uint64_t>(xml.size());

	for (const auto& asset : assets) {
		std::string canonKey = canonicalizeAssetKey(asset.key);
		if (canonKey.empty() || canonKey.size() > kMaxEmbeddedKeyBytes) {
			setErr(errOut, "Invalid DVST asset key");
			return {};
		}
		std::string lowered = canonKey;
		for (char& ch : lowered) {
			ch = asciiToLower(ch);
		}
		if (!seenLower.insert(lowered).second) {
			setErr(errOut, "Duplicate DVST asset key");
			return {};
		}
		if (asset.kind > kAssetKindWavetable) {
			setErr(errOut, "Unsupported DVST asset kind");
			return {};
		}
		if (asset.encoding != kAssetEncodingRaw) {
			setErr(errOut, "Unsupported DVST asset encoding");
			return {};
		}
		if (asset.data.empty() || asset.data.size() > kMaxEmbeddedAssetBytes) {
			setErr(errOut, "Invalid DVST asset data length");
			return {};
		}
		totalAssetBytes += static_cast<uint64_t>(asset.data.size());
		if (totalAssetBytes > kMaxEmbeddedTotalBytes) {
			setErr(errOut, "DVST total embedded asset bytes exceed cap");
			return {};
		}
		totalPayloadBytes += 8ULL + static_cast<uint64_t>(canonKey.size()) + static_cast<uint64_t>(asset.data.size());
		prepared.push_back(PreparedRecord{
		    std::move(canonKey),
		    std::move(lowered),
		    asset.kind,
		    asset.encoding,
		    asset.data,
		});
	}

	std::sort(prepared.begin(), prepared.end(),
	          [](const PreparedRecord& a, const PreparedRecord& b) { return a.lowered < b.lowered; });

	std::vector<uint8_t> out;
	out.reserve(static_cast<std::size_t>(totalPayloadBytes));
	out.insert(out.end(), std::begin(kDvstMagic), std::end(kDvstMagic));
	writeU32LE(out, kDvstVersion);
	writeU32LE(out, 0u);
	writeU32LE(out, static_cast<uint32_t>(xml.size()));
	writeU32LE(out, static_cast<uint32_t>(prepared.size()));
	writeU32LE(out, 0u);
	out.insert(out.end(), reinterpret_cast<const uint8_t*>(xml.data()),
	           reinterpret_cast<const uint8_t*>(xml.data()) + xml.size());

	for (const auto& rec : prepared) {
		writeU16LE(out, static_cast<uint16_t>(rec.key.size()));
		out.push_back(rec.kind);
		out.push_back(rec.encoding);
		writeU32LE(out, static_cast<uint32_t>(rec.data.size()));
		out.insert(out.end(), reinterpret_cast<const uint8_t*>(rec.key.data()),
		           reinterpret_cast<const uint8_t*>(rec.key.data()) + rec.key.size());
		out.insert(out.end(), rec.data.begin(), rec.data.end());
	}

	return out;
}

} // namespace deluge::vst
