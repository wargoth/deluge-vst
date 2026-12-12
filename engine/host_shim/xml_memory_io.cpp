#include "host_shim/xml_memory_io.h"
#include "host_shim/embedded_audio_bank.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "model/model_stack.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/multi_range/multi_range.h"
#include "util/d_stringbuf.h"
#include "util/functions.h"
#include <algorithm>
#include <cstring>

namespace deluge::vst {

namespace {

constexpr bool getHexNibble(char ch, int& nibble) noexcept {
	if (ch >= '0' && ch <= '9') {
		nibble = ch - '0';
		return true;
	}
	if (ch >= 'a' && ch <= 'f') {
		nibble = ch - 'a' + 10;
		return true;
	}
	if (ch >= 'A' && ch <= 'F') {
		nibble = ch - 'A' + 10;
		return true;
	}
	return false;
}

constexpr bool isXmlWhitespace(char ch) noexcept {
	return ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t';
}

void appendXmlEscaped(std::string& dst, std::string_view src) {
	for (char ch : src) {
		switch (ch) {
		case '&':
			dst.append("&amp;");
			break;
		case '<':
			dst.append("&lt;");
			break;
		case '>':
			dst.append("&gt;");
			break;
		case '"':
			dst.append("&quot;");
			break;
		case '\'':
			dst.append("&apos;");
			break;
		default:
			dst.push_back(ch);
			break;
		}
	}
}

void unescapeXmlInto(std::string& dst, std::string_view src) {
	dst.clear();
	dst.reserve(src.size());
	for (std::size_t i = 0; i < src.size(); ++i) {
		if (src[i] == '&') {
			const std::string_view rem = src.substr(i);
			if (rem.starts_with("&amp;")) {
				dst.push_back('&');
				i += 4;
				continue;
			}
			if (rem.starts_with("&lt;")) {
				dst.push_back('<');
				i += 3;
				continue;
			}
			if (rem.starts_with("&gt;")) {
				dst.push_back('>');
				i += 3;
				continue;
			}
			if (rem.starts_with("&quot;")) {
				dst.push_back('"');
				i += 5;
				continue;
			}
			if (rem.starts_with("&apos;")) {
				dst.push_back('\'');
				i += 5;
				continue;
			}
		}
		dst.push_back(src[i]);
	}
}

struct ScopedActiveDeserializerFirmware {
	explicit ScopedActiveDeserializerFirmware(EngineContext& ctx, FirmwareVersion fw) noexcept
	    : ctx_(ctx), prev_(ctx.songFirmwareVersion) {
		ctx_.songFirmwareVersion = fw;
	}
	~ScopedActiveDeserializerFirmware() noexcept { ctx_.songFirmwareVersion = prev_; }

	ScopedActiveDeserializerFirmware(const ScopedActiveDeserializerFirmware&) = delete;
	ScopedActiveDeserializerFirmware& operator=(const ScopedActiveDeserializerFirmware&) = delete;

private:
	EngineContext& ctx_;
	FirmwareVersion prev_;
};

} // namespace

// ============================================================================
// MemoryXMLSerializer
// ============================================================================

MemoryXMLSerializer::MemoryXMLSerializer(std::size_t reserveBytes) {
	buffer_.reserve(reserveBytes);
}

void MemoryXMLSerializer::reset() {
	buffer_.clear();
	indentAmount_ = 0;
}

void MemoryXMLSerializer::write(char const* output) {
	if (output != nullptr) {
		buffer_.append(output);
	}
}

void MemoryXMLSerializer::printIndents() {
	buffer_.append(static_cast<std::size_t>(indentAmount_), '\t');
}

void MemoryXMLSerializer::writeTag(char const* tag, int32_t number, bool box) {
	char buf[16];
	intToString(number, buf);
	writeTag(tag, buf, box);
}

void MemoryXMLSerializer::writeTag(char const* tag, char const* contents, bool /*box*/, bool /*quote*/) {
	printIndents();
	buffer_.push_back('<');
	buffer_.append(tag);
	buffer_.push_back('>');
	if (contents != nullptr) {
		appendXmlEscaped(buffer_, contents);
	}
	buffer_.append("</");
	buffer_.append(tag);
	buffer_.append(">\n");
}

void MemoryXMLSerializer::writeAttribute(char const* name, int32_t number, bool onNewLine) {
	char buf[16];
	intToString(number, buf);
	writeAttribute(name, buf, onNewLine);
}

void MemoryXMLSerializer::writeAttribute(char const* name, char const* value, bool onNewLine) {
	if (onNewLine) {
		buffer_.push_back('\n');
		printIndents();
	}
	else {
		buffer_.push_back(' ');
	}
	buffer_.append(name);
	buffer_.append("=\"");
	if (value != nullptr) {
		appendXmlEscaped(buffer_, value);
	}
	buffer_.push_back('"');
}

void MemoryXMLSerializer::writeAttributeHex(char const* name, int32_t number, int32_t numChars, bool onNewLine) {
	char buf[12];
	buf[0] = '0';
	buf[1] = 'x';
	const int32_t clamped = std::clamp<int32_t>(numChars, 1, 8);
	intToHex(static_cast<uint32_t>(number), &buf[2], clamped);
	writeAttribute(name, buf, onNewLine);
}

void MemoryXMLSerializer::writeAttributeHexBytes(char const* name, uint8_t* data, int32_t numBytes, bool onNewLine) {
	if (onNewLine) {
		buffer_.push_back('\n');
		printIndents();
	}
	else {
		buffer_.push_back(' ');
	}
	buffer_.append(name);
	buffer_.append("=\"");
	if (data != nullptr && numBytes > 0) {
		char hexPair[3];
		for (int32_t i = 0; i < numBytes; ++i) {
			intToHex(data[i], hexPair, 2);
			buffer_.append(hexPair, 2);
		}
	}
	buffer_.push_back('"');
}

void MemoryXMLSerializer::writeTagNameAndSeperator(char const* tag) {
	buffer_.append(tag);
	buffer_.push_back('=');
}

void MemoryXMLSerializer::writeOpeningTag(char const* tag, bool startNewLineAfter, bool /*box*/) {
	writeOpeningTagBeginning(tag);
	writeOpeningTagEnd(startNewLineAfter);
}

void MemoryXMLSerializer::writeOpeningTagBeginning(char const* tag, bool /*box*/, bool /*newLineBefore*/) {
	printIndents();
	buffer_.push_back('<');
	buffer_.append(tag);
	if (indentAmount_ < 255) {
		++indentAmount_;
	}
}

void MemoryXMLSerializer::writeOpeningTagEnd(bool startNewLineAfter) {
	if (startNewLineAfter) {
		buffer_.append(">\n");
	}
	else {
		buffer_.push_back('>');
	}
}

void MemoryXMLSerializer::closeTag(bool /*box*/) {
	buffer_.append(" /");
	writeOpeningTagEnd();
	if (indentAmount_ > 0) {
		--indentAmount_;
	}
}

void MemoryXMLSerializer::writeClosingTag(char const* tag, bool shouldPrintIndents, bool /*box*/) {
	if (indentAmount_ > 0) {
		--indentAmount_;
	}
	if (shouldPrintIndents) {
		printIndents();
	}
	buffer_.append("</");
	buffer_.append(tag);
	buffer_.append(">\n");
}

void MemoryXMLSerializer::writeArrayStart(char const* tag, bool startNewLineAfter, bool /*box*/) {
	writeOpeningTag(tag, startNewLineAfter);
}

void MemoryXMLSerializer::writeArrayEnding(char const* tag, bool shouldPrintIndents, bool /*box*/) {
	writeClosingTag(tag, shouldPrintIndents);
}

Error MemoryXMLSerializer::closeFileAfterWriting(char const* /*path*/, char const* /*beginningString*/,
                                                 char const* /*endString*/) {
	return Error::NONE;
}

std::string MemoryXMLSerializer::serializeSoundPatch(VstSound& sound, ParamManagerForTimeline& paramManager,
                                                     Song* song) {
	struct CurrentSongGuard {
		Song* prev;
		~CurrentSongGuard() noexcept { currentSong = prev; }
	} songGuard{currentSong};
	if (song != nullptr) {
		currentSong = song;
	}

	MemoryXMLSerializer writer(16384);
	writer.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
	writer.writeOpeningTagBeginning("sound");
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.1.0");
	sound.writeToFile(writer, false, &paramManager, &sound.arpSettings, nullptr);
	writer.writeClosingTag("sound");

	return writer.takeString();
}

// ============================================================================
// MemoryXMLDeserializer
// ============================================================================

MemoryXMLDeserializer::MemoryXMLDeserializer(std::string_view xml) {
	setInput(xml);
}

void MemoryXMLDeserializer::setInput(std::string_view xml) {
	input_ = xml;
	reset();
}

void MemoryXMLDeserializer::reset() {
	pos_ = 0;
	xmlArea_ = XmlArea::BetweenTags;
	charAtEndOfValue_ = '"';
	tagDepthCaller_ = 0;
	tagDepthFile_ = 0;
	syntaxError_ = false;
	ignoreIncorrectFirmware_ = false;
	firmwareVersion_ = FirmwareVersion{FirmwareVersion::Type::OFFICIAL, {}};
	scratch_.clear();
}

bool MemoryXMLDeserializer::peekChar(char& out) const noexcept {
	if (pos_ >= input_.size()) {
		return false;
	}
	out = input_[pos_];
	return true;
}

bool MemoryXMLDeserializer::readChar(char& out) noexcept {
	if (pos_ >= input_.size()) {
		return false;
	}
	out = input_[pos_++];
	return true;
}

void MemoryXMLDeserializer::skipUntilChar(char endChar) noexcept {
	const std::size_t found = input_.find(endChar, pos_);
	if (found == std::string_view::npos) {
		pos_ = input_.size();
		syntaxError_ = true;
		return;
	}
	pos_ = found + 1;
}

bool MemoryXMLDeserializer::skipWhitespaceAndComments() noexcept {
	while (pos_ < input_.size()) {
		if (isXmlWhitespace(input_[pos_])) {
			++pos_;
			continue;
		}
		if (input_.substr(pos_).starts_with("<!--")) {
			const std::size_t closePos = input_.find("-->", pos_ + 4);
			if (closePos == std::string_view::npos) {
				pos_ = input_.size();
				syntaxError_ = true;
				return false;
			}
			pos_ = closePos + 3;
			continue;
		}
		break;
	}
	return pos_ < input_.size();
}

char const* MemoryXMLDeserializer::readTagName() noexcept {
	while (true) {
		// Handle XML comments inside BetweenTags/InTagName flow cleanly
		if (pos_ < input_.size() && input_[pos_] == '!' && input_.substr(pos_).starts_with("!--")) {
			const std::size_t closePos = input_.find("-->", pos_ + 3);
			if (closePos == std::string_view::npos) {
				pos_ = input_.size();
				syntaxError_ = true;
				return "";
			}
			pos_ = closePos + 3;
			skipUntilChar('<');
			if (pos_ >= input_.size()) {
				return "";
			}
			continue;
		}

		// Processing instructions like <?xml ... ?>
		if (pos_ < input_.size() && input_[pos_] == '?') {
			skipUntilChar('>');
			if (pos_ >= input_.size()) {
				return "";
			}
			skipUntilChar('<');
			if (pos_ >= input_.size()) {
				return "";
			}
			continue;
		}

		const std::size_t startPos = pos_;
		char ch = 0;
		bool closedImmediately = false;
		bool selfClosingOrEndTag = false;

		while (readChar(ch)) {
			if (ch == '/') {
				selfClosingOrEndTag = true;
				break;
			}
			if (isXmlWhitespace(ch)) {
				xmlArea_ = XmlArea::InTagPastName;
				break;
			}
			if (ch == '>') {
				xmlArea_ = XmlArea::BetweenTags;
				closedImmediately = true;
				break;
			}
			if (ch == '<') {
				syntaxError_ = true;
				pos_ = input_.size();
				return "";
			}
		}

		if (selfClosingOrEndTag) {
			const std::size_t nameLen = (pos_ - 1) - startPos;
			if (nameLen == 0) {
				// Closing tag `</foo>`
				--tagDepthFile_;
				if (tagDepthFile_ < 0) {
					syntaxError_ = true;
					pos_ = input_.size();
					return "";
				}
				skipUntilChar('>');
				xmlArea_ = XmlArea::BetweenTags;
				return "";
			}
			// Self-closing `<foo/>` with no space: validate `>` immediately follows `/`
			char nextCh = 0;
			if (!readChar(nextCh) || nextCh != '>') {
				syntaxError_ = true;
				pos_ = input_.size();
				return "";
			}
			scratch_.assign(input_.substr(startPos, nameLen));
			xmlArea_ = XmlArea::BetweenTags;
			return scratch_.c_str();
		}

		const std::size_t endPos = (closedImmediately || xmlArea_ == XmlArea::InTagPastName) ? (pos_ - 1) : pos_;
		if (endPos == startPos) {
			// Reached EOF mid-tag or empty `<`
			if (pos_ >= input_.size()) {
				syntaxError_ = true;
			}
			return "";
		}

		// If EOF happened before seeing '>' or whitespace inside an opening tag name, input is truncated
		if (!closedImmediately && xmlArea_ != XmlArea::InTagPastName && pos_ >= input_.size()) {
			syntaxError_ = true;
			return "";
		}

		++tagDepthFile_;
		scratch_.assign(input_.substr(startPos, endPos - startPos));
		return scratch_.c_str();
	}
}

char const* MemoryXMLDeserializer::readNextAttributeName() noexcept {
	char ch = 0;
	while (readChar(ch)) {
		if (isXmlWhitespace(ch)) {
			continue;
		}
		if (ch == '/') {
			char nextCh = 0;
			if (!readChar(nextCh) || nextCh != '>') {
				syntaxError_ = true;
				pos_ = input_.size();
				return "";
			}
			--tagDepthFile_;
			if (tagDepthFile_ < 0) {
				syntaxError_ = true;
				pos_ = input_.size();
				return "";
			}
			xmlArea_ = XmlArea::BetweenTags;
			return "";
		}
		if (ch == '>') {
			xmlArea_ = XmlArea::BetweenTags;
			return "";
		}
		if (ch == '<') {
			syntaxError_ = true;
			pos_ = input_.size();
			return "";
		}
		// Start of attribute name
		const std::size_t startPos = pos_ - 1;
		xmlArea_ = XmlArea::InAttributeName;
		++tagDepthFile_;

		while (pos_ < input_.size()) {
			const char c = input_[pos_];
			if (isXmlWhitespace(c)) {
				xmlArea_ = XmlArea::PastAttributeName;
				scratch_.assign(input_.substr(startPos, pos_ - startPos));
				++pos_;
				return scratch_.c_str();
			}
			if (c == '=') {
				xmlArea_ = XmlArea::PastEqualsSign;
				scratch_.assign(input_.substr(startPos, pos_ - startPos));
				++pos_;
				return scratch_.c_str();
			}
			if (c == '>' || c == '<' || c == '/') {
				syntaxError_ = true;
				xmlArea_ = XmlArea::BetweenTags;
				pos_ = input_.size();
				return "";
			}
			++pos_;
		}

		// EOF in attribute name
		syntaxError_ = true;
		return "";
	}

	// EOF while looking for next attribute or '>'
	syntaxError_ = true;
	return "";
}

char const* MemoryXMLDeserializer::readNextTagOrAttributeName() {
	char const* toReturn = "";
	const int32_t tagDepthStart = tagDepthFile_;

	switch (xmlArea_) {
	case XmlArea::InAttributeValue:
		skipUntilChar(charAtEndOfValue_);
		xmlArea_ = XmlArea::InTagPastName;
		[[fallthrough]];

	case XmlArea::InTagPastName:
		toReturn = readNextAttributeName();
		if (*toReturn || tagDepthFile_ != tagDepthStart) {
			break;
		}
		if (pos_ >= input_.size()) {
			return "";
		}
		[[fallthrough]];

	case XmlArea::BetweenTags:
		skipUntilChar('<');
		if (pos_ >= input_.size()) {
			return "";
		}
		xmlArea_ = XmlArea::InTagName;
		[[fallthrough]];

	case XmlArea::InTagName:
		toReturn = readTagName();
		break;

	case XmlArea::InAttributeName:
	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		if (xmlArea_ == XmlArea::PastAttributeName || xmlArea_ == XmlArea::PastEqualsSign) {
			readAttributeValue();
		}
		return "";
	}

	if (*toReturn) {
		++tagDepthCaller_;
	}
	return toReturn;
}

bool MemoryXMLDeserializer::getIntoAttributeValue() noexcept {
	char ch = 0;
	if (xmlArea_ == XmlArea::PastAttributeName) {
		bool foundEquals = false;
		while (readChar(ch)) {
			if (isXmlWhitespace(ch)) {
				continue;
			}
			if (ch == '=') {
				xmlArea_ = XmlArea::PastEqualsSign;
				foundEquals = true;
				break;
			}
			syntaxError_ = true;
			return false;
		}
		if (!foundEquals) {
			syntaxError_ = true;
			return false;
		}
	}

	if (xmlArea_ == XmlArea::PastEqualsSign) {
		while (readChar(ch)) {
			if (isXmlWhitespace(ch)) {
				continue;
			}
			if (ch == '"' || ch == '\'') {
				xmlArea_ = XmlArea::InAttributeValue;
				--tagDepthFile_;
				charAtEndOfValue_ = ch;
				return true;
			}
			syntaxError_ = true;
			return false;
		}
	}

	if (xmlArea_ == XmlArea::InAttributeValue) {
		return true;
	}

	syntaxError_ = true;
	return false;
}

char const* MemoryXMLDeserializer::readUntilChar(char endChar) noexcept {
	const std::size_t found = input_.find(endChar, pos_);
	if (found == std::string_view::npos) {
		unescapeXmlInto(scratch_, input_.substr(pos_));
		pos_ = input_.size();
		syntaxError_ = true;
		return scratch_.c_str();
	}
	unescapeXmlInto(scratch_, input_.substr(pos_, found - pos_));
	pos_ = found + 1;
	return scratch_.c_str();
}

char const* MemoryXMLDeserializer::readAttributeValue() noexcept {
	if (!getIntoAttributeValue()) {
		return "";
	}
	xmlArea_ = XmlArea::InTagPastName;
	return readUntilChar(charAtEndOfValue_);
}

int32_t MemoryXMLDeserializer::readIntUntilChar(char endChar) noexcept {
	uint64_t number = 0;
	char ch = 0;
	if (!readChar(ch)) {
		syntaxError_ = true;
		return 0;
	}

	const bool isNegative = (ch == '-');
	if (!isNegative) {
		if (ch < '0' || ch > '9') {
			if (ch != endChar) {
				skipUntilChar(endChar);
			}
			return 0;
		}
		number = static_cast<uint64_t>(ch - '0');
	}

	bool overflow = false;
	const uint64_t maxAbs = isNegative ? 2147483648ULL : 2147483647ULL;
	while (readChar(ch)) {
		if (ch < '0' || ch > '9') {
			if (ch != endChar) {
				skipUntilChar(endChar);
			}
			break;
		}
		const uint64_t digit = static_cast<uint64_t>(ch - '0');
		if (number > (maxAbs - digit) / 10ULL) {
			overflow = true;
			number = maxAbs;
		}
		else {
			number = number * 10ULL + digit;
		}
	}

	if (overflow || pos_ > input_.size() || (ch != endChar && pos_ >= input_.size())) {
		syntaxError_ = true;
	}

	if (isNegative) {
		if (number >= 2147483648ULL) {
			return -2147483648;
		}
		return -static_cast<int32_t>(number);
	}
	if (number >= 2147483647ULL) {
		return 2147483647;
	}
	return static_cast<int32_t>(number);
}

int32_t MemoryXMLDeserializer::readAttributeValueInt() noexcept {
	if (!getIntoAttributeValue()) {
		return 0;
	}
	xmlArea_ = XmlArea::InTagPastName;
	return readIntUntilChar(charAtEndOfValue_);
}

Error MemoryXMLDeserializer::readStringUntilChar(String* string, char endChar) {
	const std::size_t found = input_.find(endChar, pos_);
	if (found == std::string_view::npos) {
		syntaxError_ = true;
		pos_ = input_.size();
		string->clear();
		return Error::FILE_CORRUPTED;
	}
	unescapeXmlInto(scratch_, input_.substr(pos_, found - pos_));
	const Error err = string->set(scratch_);
	pos_ = found + 1;
	return err;
}

Error MemoryXMLDeserializer::readAttributeValueString(String* string) {
	if (!getIntoAttributeValue()) {
		string->clear();
		return Error::FILE_CORRUPTED;
	}
	const Error err = readStringUntilChar(string, charAtEndOfValue_);
	if (err == Error::NONE) {
		xmlArea_ = XmlArea::InTagPastName;
	}
	return err;
}

bool MemoryXMLDeserializer::prepareToReadTagOrAttributeValueOneCharAtATime() {
	switch (xmlArea_) {
	case XmlArea::BetweenTags:
		charAtEndOfValue_ = '<';
		return true;

	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		return getIntoAttributeValue();

	default:
		return false;
	}
}

char MemoryXMLDeserializer::readNextCharOfTagOrAttributeValue() {
	char ch = 0;
	if (!readChar(ch)) {
		syntaxError_ = true;
		return 0;
	}
	if (ch == charAtEndOfValue_) {
		xmlArea_ = (charAtEndOfValue_ == '<') ? XmlArea::InTagName : XmlArea::InTagPastName;
		return 0;
	}
	return ch;
}

int32_t MemoryXMLDeserializer::getNumCharsRemainingInValueBeforeEndOfCluster() {
	const std::size_t found = input_.find(charAtEndOfValue_, pos_);
	if (found == std::string_view::npos) {
		return static_cast<int32_t>(input_.size() - pos_);
	}
	return static_cast<int32_t>(found - pos_);
}

char const* MemoryXMLDeserializer::readNextCharsOfTagOrAttributeValue(int32_t numChars) {
	if (numChars <= 0) {
		return nullptr;
	}
	const std::size_t count = static_cast<std::size_t>(numChars);
	const std::size_t avail = input_.size() - pos_;
	const std::size_t sliceLen = std::min(count, avail);
	const std::string_view slice = input_.substr(pos_, sliceLen);
	const std::size_t earlyEnd = slice.find(charAtEndOfValue_);
	if (earlyEnd != std::string_view::npos) {
		pos_ += earlyEnd + 1;
		xmlArea_ = (charAtEndOfValue_ == '<') ? XmlArea::InTagName : XmlArea::InTagPastName;
		return nullptr;
	}

	if (avail < count) {
		pos_ = input_.size();
		syntaxError_ = true;
		return nullptr;
	}

	pos_ += count;
	scratch_.assign(slice);
	return scratch_.data();
}

char const* MemoryXMLDeserializer::readTagOrAttributeValue() {
	switch (xmlArea_) {
	case XmlArea::BetweenTags:
		xmlArea_ = XmlArea::InTagName;
		return readUntilChar('<');

	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		return readAttributeValue();

	case XmlArea::InTagPastName:
		return "";

	default:
		syntaxError_ = true;
		return "";
	}
}

int32_t MemoryXMLDeserializer::readTagOrAttributeValueInt() {
	switch (xmlArea_) {
	case XmlArea::BetweenTags:
		xmlArea_ = XmlArea::InTagName;
		return readIntUntilChar('<');

	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		return readAttributeValueInt();

	case XmlArea::InTagPastName:
		return 0;

	default:
		syntaxError_ = true;
		return 0;
	}
}

int32_t MemoryXMLDeserializer::readTagOrAttributeValueHex(int32_t errorValue) {
	char const* s = readTagOrAttributeValue();
	if (s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
		return errorValue;
	}
	return static_cast<int32_t>(hexToInt(&s[2]));
}

int MemoryXMLDeserializer::readHexBytesUntil(uint8_t* bytes, int32_t maxLen, char endChar) noexcept {
	int readCount = 0;
	char ch = 0;
	for (; readCount < maxLen; ++readCount) {
		int highNibble = 0;
		int lowNibble = 0;
		if (!readChar(ch)) {
			syntaxError_ = true;
			return 0;
		}
		if (!getHexNibble(ch, highNibble)) {
			if (ch != endChar) {
				skipUntilChar(endChar);
			}
			return readCount;
		}
		if (!readChar(ch)) {
			syntaxError_ = true;
			return 0;
		}
		if (!getHexNibble(ch, lowNibble)) {
			if (ch != endChar) {
				skipUntilChar(endChar);
			}
			return readCount;
		}
		bytes[readCount] = static_cast<uint8_t>((highNibble << 4) | lowNibble);
	}

	if (readChar(ch)) {
		if (ch != endChar) {
			skipUntilChar(endChar);
		}
	}
	else {
		syntaxError_ = true;
	}
	if (endChar == '<') {
		xmlArea_ = XmlArea::InTagName;
	}
	return readCount;
}

int MemoryXMLDeserializer::readTagOrAttributeValueHexBytes(uint8_t* bytes, int32_t maxLen) {
	switch (xmlArea_) {
	case XmlArea::BetweenTags:
		return readHexBytesUntil(bytes, maxLen, '<');

	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		if (!getIntoAttributeValue()) {
			return 0;
		}
		xmlArea_ = XmlArea::InTagPastName;
		return readHexBytesUntil(bytes, maxLen, charAtEndOfValue_);

	case XmlArea::InTagPastName:
		return 0;

	default:
		syntaxError_ = true;
		return 0;
	}
}

Error MemoryXMLDeserializer::readTagOrAttributeValueString(String* string) {
	if (string == nullptr) {
		return Error::UNSPECIFIED;
	}
	switch (xmlArea_) {
	case XmlArea::BetweenTags: {
		const Error err = readStringUntilChar(string, '<');
		if (err == Error::NONE) {
			xmlArea_ = XmlArea::InTagName;
		}
		return err;
	}

	case XmlArea::PastAttributeName:
	case XmlArea::PastEqualsSign:
		return readAttributeValueString(string);

	case XmlArea::InTagPastName:
	default:
		syntaxError_ = true;
		return Error::FILE_CORRUPTED;
	}
}

bool MemoryXMLDeserializer::match(char const /*ch*/) {
	return true;
}

void MemoryXMLDeserializer::exitTag(char const* /*exitTagName*/, bool /*closeObject*/) {
	while (tagDepthFile_ >= tagDepthCaller_) {
		if (pos_ >= input_.size()) {
			return;
		}

		switch (xmlArea_) {
		case XmlArea::InAttributeValue:
			skipUntilChar(charAtEndOfValue_);
			xmlArea_ = XmlArea::InTagPastName;
			[[fallthrough]];

		case XmlArea::InTagPastName:
			readNextAttributeName();
			break;

		case XmlArea::PastAttributeName:
		case XmlArea::PastEqualsSign:
			readAttributeValue();
			break;

		case XmlArea::BetweenTags:
			skipUntilChar('<');
			if (pos_ >= input_.size()) {
				return;
			}
			xmlArea_ = XmlArea::InTagName;
			[[fallthrough]];

		case XmlArea::InTagName:
			readTagName();
			break;

		case XmlArea::InAttributeName:
			syntaxError_ = true;
			pos_ = input_.size();
			return;
		}
	}
	tagDepthCaller_ = tagDepthFile_;
}

Error MemoryXMLDeserializer::tryReadingFirmwareTagFromFile(char const* tagName, bool ignoreIncorrectFirmware) {
	if (!std::strcmp(tagName, "firmwareVersion")) {
		char const* fwStr = readTagOrAttributeValue();
		firmwareVersion_ = FirmwareVersion::parse(fwStr);
		if (auto* ctx = tryGetActiveContext()) {
			ctx->songFirmwareVersion = firmwareVersion_;
		}
		return Error::NONE;
	}
	if (!std::strcmp(tagName, "earliestCompatibleFirmware")) {
		char const* fwStr = readTagOrAttributeValue();
		const auto earliestFirmware = FirmwareVersion::parse(fwStr);
		if (!ignoreIncorrectFirmware && !ignoreIncorrectFirmware_) {
			const bool tooNew = (earliestFirmware.type() == FirmwareVersion::current().type())
			                        ? (earliestFirmware > FirmwareVersion::current())
			                        : (earliestFirmware.version() > SemVer{4, 1, 0});
			if (tooNew) {
				return Error::FILE_FIRMWARE_VERSION_TOO_NEW;
			}
		}
		return Error::NONE;
	}
	return Error::RESULT_TAG_UNUSED;
}

Error MemoryXMLDeserializer::openRootTag(char const* firstTagName, char const* altTagName,
                                         bool ignoreIncorrectFirmware) {
	reset();
	ignoreIncorrectFirmware_ = ignoreIncorrectFirmware;
	if (!skipWhitespaceAndComments()) {
		return Error::FILE_CORRUPTED;
	}

	char const* tagName = nullptr;
	while (*(tagName = readNextTagOrAttributeName())) {
		if (!std::strcmp(tagName, firstTagName) || (*altTagName && !std::strcmp(tagName, altTagName))) {
			return syntaxError_ ? Error::FILE_CORRUPTED : Error::NONE;
		}
		const Error fwErr = tryReadingFirmwareTagFromFile(tagName, ignoreIncorrectFirmware);
		if (fwErr != Error::NONE && fwErr != Error::RESULT_TAG_UNUSED) {
			return fwErr;
		}
		exitTag(tagName);
		if (syntaxError_) {
			return Error::FILE_CORRUPTED;
		}
	}

	return Error::FILE_CORRUPTED;
}

// ============================================================================
// Post-Load Sound Patch Loader
// ============================================================================

XmlLoadResult loadSoundPatchFromXml(std::string_view xml, EngineContext& ctx, Song& song, VstSound& sound,
                                    ParamManagerForTimeline& paramManager, bool ignoreIncorrectFirmware,
                                    const EmbeddedAssetArchive* embeddedAssets,
                                    EmbeddedAudioBank* outAudioBank) {
	XmlLoadResult result;
	if (xml.empty()) {
		result.error = Error::FILE_CORRUPTED;
		return result;
	}

	ScopedEngineContext engineScope(ctx);
	Song* prevSong = currentSong;
	currentSong = &song;

	struct SongGuard {
		Song* prev;
		~SongGuard() noexcept { currentSong = prev; }
	} songGuard{prevSong};

	MemoryXMLDeserializer reader(xml);
	result.error = reader.openRootTag("sound", "synth", ignoreIncorrectFirmware);
	if (result.error != Error::NONE) {
		return result;
	}

	// Capture backupTarget on SongContext for Sound::readFromFile -> song->backUpParamManager(...)
	ParamManager* prevBackup = ctx.song.getBackupTarget();
	ctx.song.setBackupTarget(&paramManager);
	struct BackupGuard {
		SongContext& sc;
		ParamManager* prev;
		~BackupGuard() noexcept { sc.setBackupTarget(prev); }
	} backupGuard{ctx.song, prevBackup};

	// Default firmware version for the read pass (updated dynamically if firmwareVersion attribute appears inside <sound>)
	ScopedActiveDeserializerFirmware fwScope(ctx, reader.firmwareVersion());

	ModelStackStorage msStorage;
	auto* modelStack = setupModelStackWithModControllable(msStorage.raw(), &song, nullptr, &sound);

	result.error = sound.readFromFile(reader, modelStack, 0, &sound.arpSettings);
	result.firmwareVersion = ctx.songFirmwareVersion;

	if (result.error != Error::NONE) {
		return result;
	}
	if (reader.hasSyntaxError() || reader.tagDepthFile() != 0) {
		result.error = Error::FILE_CORRUPTED;
		return result;
	}
	// Reject trailing stray tags/garbage after the root element closed.
	{
		std::string_view tail = xml.substr(reader.pos());
		std::size_t idx = 0;
		while (idx < tail.size()) {
			const char c = tail[idx];
			if (isXmlWhitespace(c)) {
				++idx;
				continue;
			}
			if (tail.substr(idx).starts_with("<!--")) {
				const std::size_t closePos = tail.find("-->", idx + 4);
				if (closePos == std::string_view::npos) {
					result.error = Error::FILE_CORRUPTED;
					return result;
				}
				idx = closePos + 3;
				continue;
			}
			result.error = Error::FILE_CORRUPTED;
			return result;
		}
	}
	if (!paramManager.containsAnyMainParamCollections()) {
		result.error = Error::FILE_CORRUPTED;
		return result;
	}

	// Ensure unpatchedParams->kind is UNPATCHED_SOUND even for older patches.
	paramManager.getUnpatchedParamSet()->kind = deluge::modulation::params::Kind::UNPATCHED_SOUND;

	// Execute full post-load initialization sequence (§2.3)
	if (!paramManager.ensureExpressionParamSetExists()) {
		result.error = Error::INSUFFICIENT_RAM;
		return result;
	}

	// Attach embedded wavetables & samples strictly BEFORE PatchCableSet::setupPatching() so patch cables
	// targeting sample/wavetable-dependent parameters (pitch, waveIndex, etc.) evaluate against live audio files.
	if (sound.synthMode != SynthMode::FM && embeddedAssets != nullptr && outAudioBank != nullptr) {
		for (int32_t s = 0; s < kNumSources; ++s) {
			Source& source = sound.sources[s];
			const OscType oscType = source.oscType;
			if (oscType != OscType::SAMPLE && oscType != OscType::WAVETABLE) {
				continue;
			}
			const int32_t numRanges = source.ranges.getNumElements();
			bool hasAttachedSample = false;
			for (int32_t r = 0; r < numRanges; ++r) {
				auto* range = source.ranges.getElement(r);
				if (range == nullptr) {
					continue;
				}
				auto* holder = range->getAudioFileHolder();
				if (holder == nullptr || holder->filePath.isEmpty()) {
					continue;
				}
				std::string warn;
				if (oscType == OscType::WAVETABLE) {
					if (WaveTable* wt = outAudioBank->getOrDecodeWaveTable(holder->filePath.get(), *embeddedAssets, &warn)) {
						holder->setAudioFile(wt, false, false, CLUSTER_DONT_LOAD);
					}
				}
				else {
					if (Sample* sample = outAudioBank->getOrDecodeSample(holder->filePath.get(), *embeddedAssets, &warn)) {
						holder->setAudioFile(sample, source.sampleControls.reversed, false, CLUSTER_DONT_LOAD);
						if (holder->audioFileType == AudioFileType::SAMPLE) {
							static_cast<SampleHolderForVoice*>(holder)->onSampleAttached(
							    source.sampleControls.reversed, result.firmwareVersion);
						}
						hasAttachedSample = true;
					}
				}
				if (!warn.empty()) {
					result.warnings.push_back(std::move(warn));
				}
			}
			if (oscType == OscType::SAMPLE && hasAttachedSample
			    && (source.repeatMode == SampleRepeatMode::STRETCH
			        || source.sampleControls.pitchAndSpeedAreIndependent
			        || source.timeStretchAmount != 0)) {
				result.warnings.emplace_back(
				    "Time-stretch / STRETCH mode on osc" + std::to_string(s + 1)
				    + " falls back to pitched sample playback in DelugeSynth.");
			}
		}
	}

	ModelStackStorage msThreeStorage;
	auto* msThree =
	    setupModelStackWithThreeMainThingsButNoNoteRow(msThreeStorage.raw(), &song, &sound, nullptr, &paramManager);
	auto* patchCableSet = paramManager.getPatchCableSet();
	auto* msPatch = msThree->addParamCollectionAndId(patchCableSet, paramManager.getPatchCableSetSummary(), 0);
	patchCableSet->setupPatching(msPatch);
	sound.patcher.performInitialPatching(sound, paramManager);
	sound.reassessRenderSkippingStatus(msThree->addSoundFlags());

	// Collect missing sample / wavetable warnings (metadata preserved; audio renders silence for missing files)
	if (sound.synthMode != SynthMode::FM) {
		for (int32_t s = 0; s < kNumSources; ++s) {
			const OscType oscType = sound.sources[s].oscType;
			if (oscType != OscType::SAMPLE && oscType != OscType::WAVETABLE) {
				continue;
			}
			const int32_t numRanges = sound.sources[s].ranges.getNumElements();
			for (int32_t r = 0; r < numRanges; ++r) {
				auto* range = sound.sources[s].ranges.getElement(r);
				if (range == nullptr) {
					continue;
				}
				auto* holder = range->getAudioFileHolder();
				if (holder != nullptr && !holder->filePath.isEmpty() && holder->audioFile == nullptr) {
					result.warnings.emplace_back(std::string("Missing ")
					                             + (oscType == OscType::WAVETABLE ? "wavetable: " : "sample: ")
					                             + holder->filePath.get());
				}
			}
		}
	}

	return result;
}

} // namespace deluge::vst
