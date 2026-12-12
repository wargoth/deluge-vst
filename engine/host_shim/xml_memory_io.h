#pragma once

#include "definitions_cxx.hpp"
#include "host_shim/engine_context.h"
#include "storage/storage_manager.h"
#include "util/firmware_version.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class ParamManagerForTimeline;
class Song;

namespace deluge::vst {

class EmbeddedAudioBank;
struct EmbeddedAssetArchive;
class VstSound;

class MemoryXMLSerializer final : public Serializer {
public:
	explicit MemoryXMLSerializer(std::size_t reserveBytes = 8192);
	~MemoryXMLSerializer() = default;

	void writeAttribute(char const* name, int32_t number, bool onNewLine = true) override;
	void writeAttribute(char const* name, char const* value, bool onNewLine = true) override;
	void writeAttributeHex(char const* name, int32_t number, int32_t numChars, bool onNewLine = true) override;
	void writeAttributeHexBytes(char const* name, uint8_t* data, int32_t numBytes, bool onNewLine = true) override;
	void writeTagNameAndSeperator(char const* tag) override;
	void writeTag(char const* tag, int32_t number, bool box = false) override;
	void writeTag(char const* tag, char const* contents, bool box = false, bool quote = true) override;
	void writeOpeningTag(char const* tag, bool startNewLineAfter = true, bool box = false) override;
	void writeOpeningTagBeginning(char const* tag, bool box = false, bool newLineBefore = true) override;
	void writeOpeningTagEnd(bool startNewLineAfter = true) override;
	void closeTag(bool box = false) override;
	void writeClosingTag(char const* tag, bool shouldPrintIndents = true, bool box = false) override;
	void writeArrayStart(char const* tag, bool shouldPrintIndents = true, bool box = true) override;
	void writeArrayEnding(char const* tag, bool shouldPrintIndents = true, bool box = true) override;
	void printIndents() override;
	void insertCommaIfNeeded() override {}
	void write(char const* output) override;
	Error closeFileAfterWriting(char const* path = nullptr, char const* beginningString = nullptr,
	                            char const* endString = nullptr) override;
	void reset() override;

	[[nodiscard]] std::string const& str() const noexcept { return buffer_; }
	[[nodiscard]] std::string takeString() noexcept { return std::move(buffer_); }

	/// Serializes a VstSound + ParamManagerForTimeline into a complete Deluge 1.3 `<sound ...>...</sound>` XML document.
	static std::string serializeSoundPatch(VstSound& sound, ParamManagerForTimeline& paramManager, Song* song = nullptr);

private:
	std::string buffer_;
	uint8_t indentAmount_{0};
};

class MemoryXMLDeserializer final : public Deserializer {
public:
	explicit MemoryXMLDeserializer(std::string_view xml = {});
	~MemoryXMLDeserializer() = default;

	void setInput(std::string_view xml);

	bool prepareToReadTagOrAttributeValueOneCharAtATime() override;
	char readNextCharOfTagOrAttributeValue() override;
	int32_t getNumCharsRemainingInValueBeforeEndOfCluster() override;

	char const* readNextTagOrAttributeName() override;
	char const* readTagOrAttributeValue() override;
	int32_t readTagOrAttributeValueInt() override;
	int32_t readTagOrAttributeValueHex(int32_t errorValue) override;
	int readTagOrAttributeValueHexBytes(uint8_t* bytes, int32_t maxLen) override;
	Error tryReadingFirmwareTagFromFile(char const* tagName, bool ignoreIncorrectFirmware = false) override;

	char const* readNextCharsOfTagOrAttributeValue(int32_t numChars) override;
	Error readTagOrAttributeValueString(String* string) override;
	bool match(char const ch) override;
	void exitTag(char const* exitTagName = nullptr, bool closeObject = false) override;
	void reset() override;

	/// Parses XML declaration/whitespace and locates `<sound>` (or `<synth>`) root tag,
	/// reading `firmwareVersion` / `earliestCompatibleFirmware` if present.
	Error openRootTag(char const* firstTagName = "sound", char const* altTagName = "synth",
	                  bool ignoreIncorrectFirmware = false);

	[[nodiscard]] FirmwareVersion firmwareVersion() const noexcept { return firmwareVersion_; }
	[[nodiscard]] bool hasSyntaxError() const noexcept { return syntaxError_; }
	[[nodiscard]] bool reachedEnd() const noexcept { return pos_ >= input_.size(); }
	[[nodiscard]] int32_t tagDepthFile() const noexcept { return tagDepthFile_; }
	[[nodiscard]] std::size_t pos() const noexcept { return pos_; }

private:
	enum class XmlArea : uint8_t {
		BetweenTags = 0,
		InTagName = 1,
		InTagPastName = 2,
		InAttributeName = 3,
		PastAttributeName = 4,
		PastEqualsSign = 5,
		InAttributeValue = 6,
	};

	bool peekChar(char& out) const noexcept;
	bool readChar(char& out) noexcept;
	void skipUntilChar(char endChar) noexcept;
	bool skipWhitespaceAndComments() noexcept;

	char const* readTagName() noexcept;
	char const* readNextAttributeName() noexcept;
	char const* readUntilChar(char endChar) noexcept;
	char const* readAttributeValue() noexcept;
	int32_t readIntUntilChar(char endChar) noexcept;
	bool getIntoAttributeValue() noexcept;
	int32_t readAttributeValueInt() noexcept;
	Error readStringUntilChar(String* string, char endChar);
	Error readAttributeValueString(String* string);
	int readHexBytesUntil(uint8_t* bytes, int32_t maxLen, char endChar) noexcept;

	std::string_view input_;
	std::size_t pos_{0};
	XmlArea xmlArea_{XmlArea::BetweenTags};
	char charAtEndOfValue_{'"'};
	int32_t tagDepthCaller_{0};
	int32_t tagDepthFile_{0};
	bool syntaxError_{false};
	bool ignoreIncorrectFirmware_{false};
	FirmwareVersion firmwareVersion_{FirmwareVersion::Type::OFFICIAL, {}};
	std::string scratch_;
};

struct XmlLoadResult {
	Error error{Error::NONE};
	std::vector<std::string> warnings;
	FirmwareVersion firmwareVersion{FirmwareVersion::current()};
};

/// Loads a Deluge `<sound>` (or `<synth>`) XML document into `sound`, `paramManager`, and `ctx`,
/// capturing the loaded `ParamManagerForTimeline` via `SongContext::backUpParamManager`, running the full
/// post-load init sequence (`ensureExpressionParamSetExists`, `setupPatching`, `performInitialPatching`,
/// `reassessRenderSkippingStatus`), and collecting non-fatal missing-sample / wavetable warnings.
XmlLoadResult loadSoundPatchFromXml(std::string_view xml, EngineContext& ctx, Song& song, VstSound& sound,
                                    ParamManagerForTimeline& paramManager,
                                    bool ignoreIncorrectFirmware = false,
                                    const EmbeddedAssetArchive* embeddedAssets = nullptr,
                                    EmbeddedAudioBank* outAudioBank = nullptr);

} // namespace deluge::vst
