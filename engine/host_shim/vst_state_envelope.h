#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::vst {

inline constexpr uint8_t kDvstMagic[4] = {'D', 'V', 'S', 'T'};
inline constexpr uint32_t kDvstVersion = 2;
inline constexpr std::size_t kDvstHeaderSize = 24;

inline constexpr uint8_t kAssetKindAuto = 0;
inline constexpr uint8_t kAssetKindSample = 1;
inline constexpr uint8_t kAssetKindWavetable = 2;
inline constexpr uint8_t kAssetEncodingRaw = 0;

inline constexpr std::size_t kMaxEmbeddedXmlBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMaxEmbeddedAssets = 64u;
inline constexpr std::size_t kMaxEmbeddedAssetBytes = 32u * 1024u * 1024u;
inline constexpr std::size_t kMaxEmbeddedTotalBytes = 64u * 1024u * 1024u;
inline constexpr std::size_t kMaxEmbeddedKeyBytes = 1024u;

struct EmbeddedAudioAssetRecord {
	std::string key;
	uint8_t kind{kAssetKindAuto};
	uint8_t encoding{kAssetEncodingRaw};
	std::vector<uint8_t> data;
};

struct ParsedStateEnvelope {
	bool isBinaryEnvelope{false};
	std::string xml;
	std::vector<EmbeddedAudioAssetRecord> assets;
};

/// Normalizes a Deluge asset key identically to Python `canonicalize_embedded_asset_key`:
/// trims ASCII whitespace, rejects embedded NUL, replaces `\` with `/`, collapses `//`,
/// and strips leading `/`. Returns empty string if input contains NUL or is empty after normalization.
[[nodiscard]] std::string canonicalizeAssetKey(std::string_view rawPath);

/// Returns ASCII-lowercased canonical asset key (empty if invalid/NUL/empty).
[[nodiscard]] std::string canonicalizeAssetKeyLower(std::string_view rawPath);

/// Parses either a plain UTF-8 v1 XML state payload or a `DVST` v2 binary envelope.
/// When `allowTrailingJuceFooter` is true, trailing bytes after a `DVST` v2 payload are accepted
/// ONLY if they form a valid JUCE `JUCEPrivateData` footer (>= 23 bytes ending with `"JUCEPrivateData"`
/// and whose encoded payload length matches the trailing span).
[[nodiscard]] bool parseStateEnvelope(std::span<const uint8_t> bytes, ParsedStateEnvelope& out,
                                      std::string* errOut = nullptr,
                                      bool allowTrailingJuceFooter = false);

/// Serializes `<delugeVstState>` XML + embedded assets into v1 XML (if `assets` is empty)
/// or a deterministic `DVST` v2 binary envelope (assets sorted by ASCII lowercase key).
/// Returns an empty vector if validation fails (with optional error text in `errOut`).
[[nodiscard]] std::vector<uint8_t> serializeStateEnvelope(std::string_view xml,
                                                          std::span<const EmbeddedAudioAssetRecord> assets,
                                                          std::string* errOut = nullptr);

} // namespace deluge::vst
