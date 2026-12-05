#pragma once

#include "memory/fast_allocator.h"

namespace deluge::memory {
template <typename T>
using external_allocator = fast_allocator<T>;
}

