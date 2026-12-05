#pragma once

#include <atomic>
#include <cstddef>
#include <gsl/gsl>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace deluge::vst {

template <typename T>
class FixedObjectPool {
public:
	static constexpr std::size_t kDefaultCapacity = 32;

	FixedObjectPool() = default;
	explicit FixedObjectPool(std::size_t capacity) { reserve(capacity); }

	~FixedObjectPool() {
		clear();
	}

	FixedObjectPool(const FixedObjectPool&) = delete;
	FixedObjectPool& operator=(const FixedObjectPool&) = delete;

	void reserve(std::size_t capacity);
	void clear() noexcept;

	[[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
	[[nodiscard]] std::size_t available() const noexcept { return freeStack_.size(); }
	[[nodiscard]] std::size_t inUse() const noexcept { return capacity_ - freeStack_.size(); }
	[[nodiscard]] bool empty() const noexcept { return freeStack_.empty(); }

	struct Deleter {
		FixedObjectPool* pool{nullptr};
		void operator()(T* ptr) const noexcept {
			if (ptr && pool) {
				pool->recycle(ptr);
			}
		}
	};

	using pointer_type = std::unique_ptr<T, Deleter>;

	template <typename... Args>
	[[nodiscard]] pointer_type acquire(Args&&... args) noexcept(false);

	template <typename... Args>
	[[nodiscard]] gsl::owner<T*> acquireRaw(Args&&... args) noexcept;

	void recycle(T* obj) noexcept;

private:
	struct AlignedDeleter {
		void operator()(std::byte* p) const noexcept;
	};

	std::size_t capacity_{0};
	std::unique_ptr<std::byte[], AlignedDeleter> slots_;
	std::vector<std::size_t> freeStack_;
};

} // namespace deluge::vst
