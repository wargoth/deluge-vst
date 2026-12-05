#pragma once

#if defined(__ARM_NEON) || defined(__aarch64__)
#include_next <arm_neon.h>
#else
#include "arm_simd/helpers/simde_neon.hpp"
#endif
