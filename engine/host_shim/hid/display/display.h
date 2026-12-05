#pragma once
#include "definitions_cxx.hpp"
struct Display {
	bool haveOLED() const { return false; }
	bool have7SEG() const { return false; }
	void popupText(const char*) {}
	void cancelPopup() {}
	void displayPopup(const char*) {}
	void displayNotification(const char*, const char* = nullptr) {}
	void displayError(Error) {}
};
inline Display displayInstance{};
inline Display* const display = &displayInstance;
