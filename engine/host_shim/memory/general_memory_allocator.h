#pragma once

#include "host_shim/memory_shim.h"
#include "util/exceptions.h"
#include <cstddef>
#include <cstdint>
#include <new>

class GeneralMemoryAllocator {
public:
	static GeneralMemoryAllocator& get() noexcept {
		static GeneralMemoryAllocator instance;
		return instance;
	}

	void* allocMaxSpeed(std::uint32_t requiredSize, void* /*thingNotToStealFrom*/ = nullptr) noexcept {
		return deluge::vst::alignedAlloc(requiredSize, alignof(std::max_align_t));
	}

	void* allocLowSpeed(std::uint32_t requiredSize, void* /*thingNotToStealFrom*/ = nullptr) noexcept {
		return deluge::vst::alignedAlloc(requiredSize, alignof(std::max_align_t));
	}

	void* allocExternal(std::uint32_t requiredSize) noexcept {
		return deluge::vst::alignedAlloc(requiredSize, alignof(std::max_align_t));
	}

	template <typename T>
	void* allocStealable() noexcept {
		return deluge::vst::alignedAlloc(sizeof(T), alignof(T));
	}

	void dealloc(void* address) noexcept { deluge::vst::alignedFree(address); }

	// Stub out 32-bit in-place region extend/shorten so ResizeableArray uses allocate-copy-free fallback.
	void extend(void* /*address*/, std::uint32_t /*minToExtend*/, std::uint32_t /*idealToExtend*/,
	            std::uint32_t* amountExtendedLeft, std::uint32_t* amountExtendedRight,
	            void* /*thingNotToStealFrom*/ = nullptr) noexcept {
		if (amountExtendedLeft) {
			*amountExtendedLeft = 0;
		}
		if (amountExtendedRight) {
			*amountExtendedRight = 0;
		}
	}

	std::uint32_t shortenLeft(void* /*address*/, std::uint32_t /*amountToShorten*/,
	                          std::uint32_t /*numBytesToMoveRightIfShortening*/ = 0) noexcept {
		return 0;
	}

	void shortenRight(void* /*address*/, std::uint32_t /*newSize*/) noexcept {}

	std::uint32_t getAllocatedSize(void* address) noexcept {
		return static_cast<std::uint32_t>(deluge::vst::alignedAllocSize(address));
	}

	void checkStack(char const* /*caller*/) noexcept {}
};
