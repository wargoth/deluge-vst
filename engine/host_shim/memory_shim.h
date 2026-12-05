#pragma once

#include <cstddef>
#include <cstdint>

namespace deluge::vst {

class RtAllocGuard {
public:
	RtAllocGuard() noexcept;
	~RtAllocGuard() noexcept;
	RtAllocGuard(const RtAllocGuard&) = delete;
	RtAllocGuard& operator=(const RtAllocGuard&) = delete;
};

bool isRtAllocTrapped() noexcept;
bool hasGlobalNewRtTrap() noexcept;
std::uint64_t getRtAllocViolationCount() noexcept;
std::uint64_t getRtDeallocViolationCount() noexcept;
void resetRtAllocViolationCounts() noexcept;
void setRtAllocViolationCallback(void (*cb)(bool isDealloc, std::size_t bytes)) noexcept;

namespace detail {
void recordRtAllocViolationFromGlobalNew(bool isDealloc, std::size_t bytes) noexcept;
} // namespace detail

void* alignedAlloc(std::size_t size, std::size_t alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__) noexcept;
void alignedFree(void* ptr) noexcept;
std::size_t alignedAllocSize(void const* ptr) noexcept;

} // namespace deluge::vst
