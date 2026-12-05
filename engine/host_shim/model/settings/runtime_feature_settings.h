#pragma once
#include "definitions_cxx.hpp"
#include <cstdint>
enum class RuntimeFeatureSettingType { AltGoldenKnobDelayParams };
enum class RuntimeFeatureStateToggle { Off, On };
struct RuntimeFeatureSettingsStub {
	RuntimeFeatureStateToggle get(RuntimeFeatureSettingType) const { return RuntimeFeatureStateToggle::Off; }
};
inline constexpr RuntimeFeatureSettingsStub runtimeFeatureSettings{};
