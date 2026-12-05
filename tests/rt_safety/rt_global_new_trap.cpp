#include "host_shim/memory_shim.h"

#include <cstddef>
#include <new>

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define DELUGE_VST_SANITIZER_ACTIVE 1
#endif
#endif
#else
#define DELUGE_VST_SANITIZER_ACTIVE 1
#endif

#ifndef DELUGE_VST_SANITIZER_ACTIVE

#include <bit>
#include <cstdlib>
#if defined(_WIN32)
#include <malloc.h>
#endif

namespace {

constexpr std::size_t kDefaultNewAlign = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
constexpr std::size_t kMaxPowerOfTwoAlignment = std::size_t{1} << (sizeof(std::size_t) * 8 - 1);

void* trapRawAllocDefault(std::size_t size) noexcept {
	return std::malloc(size ? size : 1);
}

void trapRawFreeDefault(void* ptr) noexcept {
	std::free(ptr);
}

void* trapRawAllocAligned(std::size_t size, std::size_t alignment) noexcept {
	if (alignment <= kDefaultNewAlign) {
		return trapRawAllocDefault(size);
	}
	if (alignment > kMaxPowerOfTwoAlignment) {
		return nullptr;
	}
	alignment = std::bit_ceil(alignment);
	if (size == 0) {
		size = 1;
	}
#if defined(_WIN32)
	return _aligned_malloc(size, alignment);
#else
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

void trapRawFreeAligned(void* ptr, std::size_t alignment) noexcept {
	if (alignment <= kDefaultNewAlign) {
		trapRawFreeDefault(ptr);
		return;
	}
#if defined(_WIN32)
	_aligned_free(ptr);
#else
	std::free(ptr);
#endif
}

} // namespace

void* operator new(std::size_t size) {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	void* p = trapRawAllocDefault(size);
	if (!p) {
		throw std::bad_alloc();
	}
	return p;
}

void* operator new[](std::size_t size) {
	return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	return trapRawAllocDefault(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
	return ::operator new(size, std::nothrow);
}

void* operator new(std::size_t size, std::align_val_t al) {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	void* p = trapRawAllocAligned(size, static_cast<std::size_t>(al));
	if (!p) {
		throw std::bad_alloc();
	}
	return p;
}

void* operator new[](std::size_t size, std::align_val_t al) {
	return ::operator new(size, al);
}

void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	return trapRawAllocAligned(size, static_cast<std::size_t>(al));
}

void* operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
	return ::operator new(size, al, std::nothrow);
}

void operator delete(void* ptr) noexcept {
	if (!ptr) {
		return;
	}
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(true, 0);
	trapRawFreeDefault(ptr);
}

void operator delete[](void* ptr) noexcept {
	::operator delete(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
	::operator delete(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
	::operator delete(ptr);
}

void operator delete(void* ptr, const std::nothrow_t&) noexcept {
	::operator delete(ptr);
}

void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
	::operator delete(ptr);
}

void operator delete(void* ptr, std::align_val_t al) noexcept {
	if (!ptr) {
		return;
	}
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(true, 0);
	trapRawFreeAligned(ptr, static_cast<std::size_t>(al));
}

void operator delete[](void* ptr, std::align_val_t al) noexcept {
	::operator delete(ptr, al);
}

void operator delete(void* ptr, std::size_t, std::align_val_t al) noexcept {
	::operator delete(ptr, al);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t al) noexcept {
	::operator delete(ptr, al);
}

void operator delete(void* ptr, std::align_val_t al, const std::nothrow_t&) noexcept {
	::operator delete(ptr, al);
}

void operator delete[](void* ptr, std::align_val_t al, const std::nothrow_t&) noexcept {
	::operator delete(ptr, al);
}

#endif // !DELUGE_VST_SANITIZER_ACTIVE

namespace deluge::vst {
bool hasGlobalNewRtTrap() noexcept {
#ifdef DELUGE_VST_SANITIZER_ACTIVE
	return false;
#else
	return true;
#endif
}
} // namespace deluge::vst
