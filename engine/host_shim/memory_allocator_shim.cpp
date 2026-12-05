#include "memory/memory_allocator_interface.h"
#include "memory/general_memory_allocator.h"

void* allocMaxSpeed(uint32_t requiredSize, void* thingNotToStealFrom) {
	return GeneralMemoryAllocator::get().allocMaxSpeed(requiredSize, thingNotToStealFrom);
}

void* allocLowSpeed(uint32_t requiredSize, void* thingNotToStealFrom) {
	return GeneralMemoryAllocator::get().allocLowSpeed(requiredSize, thingNotToStealFrom);
}

extern "C" {
void* delugeAlloc(unsigned int requiredSize, bool /*mayUseOnChipRam*/) {
	return deluge::vst::alignedAlloc(requiredSize, alignof(std::max_align_t));
}

void delugeDealloc(void* address) {
	deluge::vst::alignedFree(address);
}
}
