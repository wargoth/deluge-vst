#pragma once
#include "gui/ui/root_ui.h"
#include "modulation/params/param.h"
struct PerformanceView : RootUI {
	void possiblyRefreshPerformanceViewDisplay(deluge::modulation::params::Kind, int32_t, int32_t) {}
};
inline PerformanceView performanceView{};
