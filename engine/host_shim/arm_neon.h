#pragma once

#if (defined(__ARM_NEON) || defined(__aarch64__)) && !defined(_MSC_VER)
#include_next <arm_neon.h>
#elif defined(_M_ARM64)
#include <arm64_neon.h>
#else
#include <cmath>
#include "arm_simd/helpers/simde_neon.hpp"
#endif
