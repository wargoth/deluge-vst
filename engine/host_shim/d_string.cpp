#include "util/d_string.h"
#include "definitions_cxx.hpp"
#include "util/cfunctions.h"
#include <algorithm>
#include <cctype>
#include <cstring>

const char nothing = 0;

Error String::set(char const* newChars, int32_t newLength) {
	if (!newChars) {
		data_.clear();
		return Error::NONE;
	}
	if (newLength < 0) {
		data_.assign(newChars);
	}
	else {
		data_.assign(newChars, static_cast<size_t>(newLength));
	}
	return Error::NONE;
}

Error String::shorten(int32_t newLength) {
	if (newLength <= 0) {
		data_.clear();
	}
	else if (static_cast<size_t>(newLength) < data_.size()) {
		data_.resize(static_cast<size_t>(newLength));
	}
	return Error::NONE;
}

Error String::concatenateAtPos(char const* newChars, int32_t pos, int32_t newCharsLength) {
	if (pos <= 0) {
		return set(newChars, newCharsLength);
	}
	if (static_cast<size_t>(pos) > data_.size()) {
		FREEZE_WITH_ERROR("S004");
		return Error::POS_PAST_STRING;
	}
	if (!newChars) {
		return shorten(pos);
	}
	size_t appendLen = (newCharsLength < 0) ? std::strlen(newChars) : static_cast<size_t>(newCharsLength);
	if (appendLen == 0) {
		return shorten(pos);
	}
	data_.resize(static_cast<size_t>(pos));
	data_.append(newChars, appendLen);
	return Error::NONE;
}

Error String::concatenate(String* otherString) {
	if (!otherString) {
		return Error::NONE;
	}
	data_.append(otherString->data_);
	return Error::NONE;
}

Error String::concatenate(std::string_view newChars) {
	data_.append(newChars);
	return Error::NONE;
}

Error String::concatenateInt(int32_t number, int32_t minNumDigits) {
	char buffer[16];
	intToString(number, buffer, minNumDigits);
	return concatenate(std::string_view{buffer});
}

Error String::setInt(int32_t number, int32_t minNumDigits) {
	char buffer[16];
	intToString(number, buffer, minNumDigits);
	return set(buffer);
}

Error String::setChar(char newChar, int32_t pos) {
	if (pos < 0 || static_cast<size_t>(pos) >= data_.size()) {
		return Error::POS_PAST_STRING;
	}
	data_[static_cast<size_t>(pos)] = newChar;
	return Error::NONE;
}

Error String::get_new_memory(int32_t newCharsLength) {
	if (newCharsLength <= 0) {
		data_.clear();
	}
	else {
		data_.resize(static_cast<size_t>(newCharsLength));
	}
	return Error::NONE;
}

bool String::equalsCaseIrrespective(char const* otherChars) const {
	if (!otherChars) {
		return false;
	}
	size_t i = 0;
	for (; i < data_.size() && otherChars[i] != '\0'; ++i) {
		if (std::tolower(static_cast<unsigned char>(data_[i]))
		    != std::tolower(static_cast<unsigned char>(otherChars[i]))) {
			return false;
		}
	}
	return i == data_.size() && otherChars[i] == '\0';
}
