#pragma once
#include "model/model_stack.h"
class ParamManager;
struct ViewStub {
	int32_t modLength{0};
	int32_t modPos{0};
	ModelStackWithModControllable activeModControllableModelStack{};
	void notifyParamAutomationOccurred(ParamManager*) {}
	void getParameterNameFromModEncoder(int32_t, char* out) {
		if (out) {
			out[0] = '\0';
		}
	}
	bool isClipContext() { return true; }
	int32_t getCurrentReverbPreset() { return 0; }
	const char* getReverbPresetDisplayName(int32_t) { return "Default"; }
	void cycleThroughReverbPresets() {}
	void setModLedStates(int32_t) {}
};
inline ViewStub view{};
