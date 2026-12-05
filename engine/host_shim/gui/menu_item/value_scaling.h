#pragma once
#include <cstdint>
#include <string_view>

namespace deluge::gui::menu_item::value_scaling {
inline int32_t computeCurrentValueForHalfPrecisionPercentage(int32_t v) { return v; }
inline int32_t computeFinalValueForHalfPrecisionPercentage(int32_t v) { return v; }
inline uint32_t computeCurrentValueForUnsignedMenuItem(uint32_t v) { return v >> 24; }
} // namespace deluge::gui::menu_item::value_scaling
using deluge::gui::menu_item::value_scaling::computeCurrentValueForUnsignedMenuItem;
