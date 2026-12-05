#include <cstdint>

namespace deluge::vst {

std::uint32_t bootstrapVersionMarker() noexcept {
    return 0x00010300U;
}

} // namespace deluge::vst
