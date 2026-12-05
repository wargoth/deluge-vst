#pragma once

#include <cstddef>
#include <cstdint>

namespace deluge::vst {
void recordNonFatalEngineError(char const* code) noexcept;
}

#ifndef DELUGE_HOST_SHIM_L10N_DEFINED
#include "gui/l10n/strings.h"
namespace deluge::l10n {
inline std::string_view getView(String) { return ""; }
inline const char* get(String) { return ""; }
} // namespace deluge::l10n
#endif
