#pragma once
#include "gui/ui/root_ui.h"
#include "modulation/params/param.h"
class Clip;
struct AutomationView : RootUI {
	bool onArrangerView{false};
	bool interpolationBefore{false};
	bool interpolationAfter{false};
	void possiblyRefreshAutomationEditorGrid(Clip*, deluge::modulation::params::Kind, int32_t) {}
};
inline AutomationView automationView{};
