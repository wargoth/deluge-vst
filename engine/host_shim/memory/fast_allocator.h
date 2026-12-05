#pragma once

#include "memory/general_memory_allocator.h"
#include "util/exceptions.h"
#include <cstddef>

namespace deluge::memory {

template <typename T>
class fast_allocator {
public:
	using value_type = T;

	constexpr fast_allocator() noexcept = default;

	template <typename U>
	constexpr fast_allocator(const fast_allocator<U>&) noexcept {}

	[[nodiscard]] T* allocate(std::size_t n) noexcept(false) {
		if (n == 0) {
			return nullptr;
		}
		void* addr = deluge::vst::alignedAlloc(n * sizeof(T), alignof(T));
		if (addr == nullptr) [[unlikely]] {
			throw deluge::exception::BAD_ALLOC;
		}
		return static_cast<T*>(addr);
	}

	void deallocate(T* p, std::size_t /*n*/) noexcept { deluge::vst::alignedFree(p); }

	template <typename U>
	bool operator==(const fast_allocator<U>&) const noexcept {
		return true;
	}

	template <typename U>
	bool operator!=(const fast_allocator<U>&) const noexcept {
		return false;
	}
};

} // namespace deluge::memory
