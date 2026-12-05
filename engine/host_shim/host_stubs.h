#pragma once

#include <cstdint>

namespace deluge::vst {
void recordNonFatalEngineError(char const* code) noexcept;
}
