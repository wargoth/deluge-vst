#pragma once

#include "definitions_cxx.hpp"
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

extern "C" {
#include "util/cfunctions.h"
}

[[gnu::always_inline]] static inline void intToString(int32_t number, char* buffer) {
	intToString(number, buffer, 1);
}

bool memIsNumericChars(char const* mem, int32_t size);
bool stringIsNumericChars(std::string_view str);

void byteToHex(uint8_t number, char* buffer);
uint8_t hexToByte(char const* firstChar);

extern const char nothing;

class String {
public:
	String() = default;
	String(const String& other) = default;
	String(String&& other) noexcept = default;
	String& operator=(const String& other) = default;
	String& operator=(String&& other) noexcept = default;
	~String() = default;

	void clear(bool /*destructing*/ = false) { data_.clear(); }

	Error set(char const* newChars, int32_t newLength = -1);
	Error set(std::string_view newStr) {
		data_.assign(newStr);
		return Error::NONE;
	}
	void set(String const* otherString) {
		if (otherString && otherString != this) {
			data_ = otherString->data_;
		}
	}

	void beenCloned() const {}

	[[nodiscard]] size_t getLength() const { return data_.size(); }

	Error shorten(int32_t newLength);
	Error concatenateAtPos(char const* newChars, int32_t pos, int32_t newCharsLength = -1);
	Error concatenateInt(int32_t number, int32_t minNumDigits = 1);
	Error setInt(int32_t number, int32_t minNumDigits = 1);
	Error setChar(char newChar, int32_t pos);
	Error concatenate(String* otherString);
	Error concatenate(std::string_view newChars);
	Error get_new_memory(int32_t newCharsLength);

	bool equals(char const* otherChars) const {
		return otherChars != nullptr && std::strcmp(get(), otherChars) == 0;
	}
	bool equalsCaseIrrespective(char const* otherChars) const;

	bool contains(const char* otherChars) const {
		return otherChars != nullptr && data_.find(otherChars) != std::string::npos;
	}
	bool equals(String const* otherString) const {
		if (!otherString) {
			return false;
		}
		return data_ == otherString->data_;
	}
	bool equalsCaseIrrespective(String const* otherString) const {
		if (!otherString) {
			return false;
		}
		return equalsCaseIrrespective(otherString->get());
	}

	[[nodiscard]] char const* get() const { return data_.empty() ? &nothing : data_.c_str(); }
	[[nodiscard]] bool isEmpty() const { return data_.empty(); }
	[[nodiscard]] int32_t getNumReasons() const { return data_.empty() ? 0 : 1; }
	[[nodiscard]] std::string_view view() const { return data_; }

private:
	std::string data_;
};

#include "util/d_stringbuf.h"
