#include "host_shim/memory_shim.h"

#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

void* trapRawAlloc(std::size_t size, std::size_t alignment) noexcept {
	if (size == 0) {
		size = 1;
	}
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
}

void trapRawFree(void* ptr) noexcept {
	std::free(ptr);
}

} // namespace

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

void* operator new(std::size_t size) {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	void* p = trapRawAlloc(size, alignof(std::max_align_t));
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
	return trapRawAlloc(size, alignof(std::max_align_t));
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
	return ::operator new(size, std::nothrow);
}

void* operator new(std::size_t size, std::align_val_t al) {
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(false, size);
	void* p = trapRawAlloc(size, static_cast<std::size_t>(al));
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
	return trapRawAlloc(size, static_cast<std::size_t>(al));
}

void* operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
	return ::operator new(size, al, std::nothrow);
}

void operator delete(void* ptr) noexcept {
	if (!ptr) {
		return;
	}
	deluge::vst::detail::recordRtAllocViolationFromGlobalNew(true, 0);
	trapRawFree(ptr);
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

void operator delete(void* ptr, std::align_val_t) noexcept {
	::operator delete(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
	::operator delete(ptr);
}

void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept {
	::operator delete(ptr);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept {
	::operator delete(ptr);
}

void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
	::operator delete(ptr);
}

void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
	::operator delete(ptr);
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
