#pragma once
#include <cstdint>
#include <string_view>

namespace deluge::gui::menu_item::value_scaling {
inline int32_t computeCurrentValueForHalfPrecisionPercentage(int32_t v) { return v; }
inline int32_t computeFinalValueForHalfPrecisionPercentage(int32_t v) { return v; }
inline uint32_t computeCurrentValueForUnsignedMenuItem(uint32_t v) {
	// Firmware scales [0, UINT32_MAX] -> [0, 50] (kMaxMenuValue) with rounding at 1/255th step
	return static_cast<uint32_t>((static_cast<uint64_t>(v) * 50u + 0x7FFFFFFFu) >> 32);
}
} // namespace deluge::gui::menu_item::value_scaling
using deluge::gui::menu_item::value_scaling::computeCurrentValueForUnsignedMenuItem;
