#pragma once

#include "model/model_stack.h"
#include <cstddef>

namespace deluge::vst {

struct alignas(ModelStackWithAutoParam) ModelStackStorage {
	alignas(ModelStackWithAutoParam) std::byte data[MODEL_STACK_MAX_SIZE]{};

	[[nodiscard]] void* raw() noexcept { return data; }
	[[nodiscard]] const void* raw() const noexcept { return data; }
};

} // namespace deluge::vst
