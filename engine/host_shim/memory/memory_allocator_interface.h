#pragma once

#include <cstdint>

void* allocMaxSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr);
void* allocLowSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr);

extern "C" {
void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam);
void delugeDealloc(void* address);
}
