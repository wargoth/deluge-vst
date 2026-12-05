#include "host_shim/memory_shim.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdlib>
#include <limits>
#if defined(_WIN32)
#include <malloc.h>
#endif

namespace deluge::vst {

namespace {
thread_local int g_rtAllocTrapDepth = 0;
thread_local int g_rtTrapSuppressDepth = 0;
std::atomic<std::uint64_t> g_rtAllocViolations{0};
std::atomic<std::uint64_t> g_rtDeallocViolations{0};
std::atomic<void (*)(bool, std::size_t)> g_violationCb{nullptr};

void recordRtAllocViolation(bool isDealloc, std::size_t bytes) noexcept {
	if (g_rtAllocTrapDepth > 0 && g_rtTrapSuppressDepth == 0) {
		if (isDealloc) {
			g_rtDeallocViolations.fetch_add(1, std::memory_order_relaxed);
		}
		else {
			g_rtAllocViolations.fetch_add(1, std::memory_order_relaxed);
		}
		if (auto* cb = g_violationCb.load(std::memory_order_relaxed)) {
			// Guard against re-entrant allocations inside user callbacks
			++g_rtTrapSuppressDepth;
			cb(isDealloc, bytes);
			--g_rtTrapSuppressDepth;
		}
	}
}

constexpr std::size_t kMinAllocAlignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
constexpr std::size_t kMaxPowerOfTwoAlignment = std::size_t{1} << (sizeof(std::size_t) * 8 - 1);

struct AllocHeader {
	std::size_t alignment;
	std::size_t size;
};

void* rawAlloc(std::size_t size, std::size_t alignment) noexcept {
	if (size == 0) {
		size = 1;
	}
#if defined(_WIN32)
	assert(std::has_single_bit(alignment) && alignment >= kMinAllocAlignment);
	return _aligned_malloc(size, alignment);
#else
	if (alignment <= alignof(std::max_align_t)) {
		return std::malloc(size);
	}
	if (alignment < sizeof(void*)) {
		alignment = sizeof(void*);
	}
	void* p = nullptr;
	if (posix_memalign(&p, alignment, size) != 0) {
		return nullptr;
	}
	return p;
#endif
}

void rawFree(void* ptr) noexcept {
#if defined(_WIN32)
	_aligned_free(ptr);
#else
	std::free(ptr);
#endif
}
} // namespace

namespace detail {
void recordRtAllocViolationFromGlobalNew(bool isDealloc, std::size_t bytes) noexcept {
	recordRtAllocViolation(isDealloc, bytes);
}
} // namespace detail

RtAllocGuard::RtAllocGuard() noexcept {
	++g_rtAllocTrapDepth;
}

RtAllocGuard::~RtAllocGuard() noexcept {
	if (g_rtAllocTrapDepth > 0) {
		--g_rtAllocTrapDepth;
	}
}

bool isRtAllocTrapped() noexcept {
	return g_rtAllocTrapDepth > 0;
}

std::uint64_t getRtAllocViolationCount() noexcept {
	return g_rtAllocViolations.load(std::memory_order_relaxed);
}

std::uint64_t getRtDeallocViolationCount() noexcept {
	return g_rtDeallocViolations.load(std::memory_order_relaxed);
}

void resetRtAllocViolationCounts() noexcept {
	g_rtAllocViolations.store(0, std::memory_order_relaxed);
	g_rtDeallocViolations.store(0, std::memory_order_relaxed);
}

void setRtAllocViolationCallback(void (*cb)(bool isDealloc, std::size_t bytes)) noexcept {
	g_violationCb.store(cb, std::memory_order_relaxed);
}

void* alignedAlloc(std::size_t size, std::size_t alignment) noexcept {
	recordRtAllocViolation(false, size);
	if (size == 0) {
		size = 1;
	}
	if (alignment > kMaxPowerOfTwoAlignment) {
		return nullptr;
	}
	alignment = std::bit_ceil(std::max(alignment, kMinAllocAlignment));
	if (alignment > (std::numeric_limits<std::size_t>::max)() - sizeof(AllocHeader) + 1) {
		return nullptr;
	}
	// Round up header offset to preserve requested alignment for the returned user pointer.
	const std::size_t headerOffset = (sizeof(AllocHeader) + alignment - 1) & ~(alignment - 1);
	if (size > (std::numeric_limits<std::size_t>::max)() - headerOffset) {
		return nullptr;
	}
	const std::size_t totalSize = headerOffset + size;
	void* raw = rawAlloc(totalSize, alignment);
	if (!raw) {
		return nullptr;
	}
	auto* userPtr = static_cast<std::byte*>(raw) + headerOffset;
	auto* header = reinterpret_cast<AllocHeader*>(userPtr - sizeof(AllocHeader));
	header->alignment = alignment;
	header->size = size;
	return userPtr;
}

void alignedFree(void* ptr) noexcept {
	if (!ptr) {
		return;
	}
	recordRtAllocViolation(true, 0);
	auto* userPtr = static_cast<std::byte*>(ptr);
	auto* header = reinterpret_cast<AllocHeader*>(userPtr - sizeof(AllocHeader));
	const std::size_t alignment = header->alignment;
	const std::size_t headerOffset = (sizeof(AllocHeader) + alignment - 1) & ~(alignment - 1);
	void* raw = userPtr - headerOffset;
	rawFree(raw);
}

std::size_t alignedAllocSize(void const* ptr) noexcept {
	if (!ptr) {
		return 0;
	}
	auto const* userPtr = static_cast<std::byte const*>(ptr);
	auto const* header = reinterpret_cast<AllocHeader const*>(userPtr - sizeof(AllocHeader));
	return header->size;
}

} // namespace deluge::vst
