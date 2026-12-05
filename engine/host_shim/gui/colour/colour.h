#pragma once
#include <cstdint>
struct RGB {
	uint8_t r{0}, g{0}, b{0};
	static RGB blend2(const RGB& a, const RGB&, int32_t, int32_t) { return a; }
};
