#include <catch2/catch_test_macros.hpp>
#include <cstdint>

namespace deluge::vst {
std::uint32_t bootstrapVersionMarker() noexcept;
}

namespace deluge::vst::common {
int bootstrapCommonSanity() noexcept;
}

TEST_CASE("WS0 bootstrap verifies 64-bit native targets and placeholder linkage", "[bootstrap]") {
    REQUIRE(sizeof(void*) == 8);
    REQUIRE(deluge::vst::bootstrapVersionMarker() == 0x00010300U);
    REQUIRE(deluge::vst::common::bootstrapCommonSanity() == 64);
}
