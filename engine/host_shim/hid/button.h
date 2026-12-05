#pragma once
#include <cstdint>
struct Button {};
namespace deluge::hid {
using Button = int32_t;
namespace button {
inline Button fromXY(int32_t, int32_t) { return 0; }
} // namespace button
} // namespace deluge::hid
