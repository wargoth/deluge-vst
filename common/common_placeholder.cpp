#include <r8bbase.h>

namespace deluge::vst::common {

int bootstrapCommonSanity() noexcept {
    return static_cast<int>(sizeof(void*)) == 8 ? 64 : 32;
}

} // namespace deluge::vst::common
