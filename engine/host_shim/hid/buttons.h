#pragma once
#include "hid/button.h"
namespace Buttons {
inline bool isShiftButtonPressed() { return false; }
inline bool isButtonPressed(deluge::hid::Button) { return false; }
} // namespace Buttons
