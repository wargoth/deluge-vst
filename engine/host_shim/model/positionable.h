#pragma once
#include <cstdint>

class Positionable {
public:
	Positionable() = default;
	~Positionable() = default;
	Positionable(Positionable const&) = default;
	Positionable(Positionable&&) = default;
	Positionable& operator=(Positionable const&) = default;
	Positionable& operator=(Positionable&&) = default;

	int32_t pos{0};
};
