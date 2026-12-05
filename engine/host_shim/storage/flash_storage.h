#pragma once
#include "definitions_cxx.hpp"
#include "modulation/patch/patch_cable.h"
#include <cstdint>
namespace FlashStorage {
inline constexpr Polarity defaultPatchCablePolarity = Polarity::BIPOLAR;
inline constexpr int32_t defaultMagnitude = 2;
inline constexpr uint8_t defaultBendRange[2] = {2, 48};
inline constexpr bool defaultUseSharps = true;
} // namespace FlashStorage
