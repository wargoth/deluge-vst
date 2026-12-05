#pragma once
#include "model/action/action.h"
struct ActionLogger {
	Action* getNewAction(ActionType, ActionAddition = ActionAddition::NOT_ALLOWED) { return nullptr; }
	Action* getNewAction(int, int = 0) { return nullptr; }
	void recordUnautomatedParamChange(const void*, const void* = nullptr, ActionType = ActionType::MISC) {}
	void deleteLastActionIfEmpty() {}
};
inline ActionLogger actionLogger{};
inline constexpr int ACTION_RECORDING = 0;
inline constexpr int ACTION_PARAM_AUTOMATION_RECORD = 1;
inline constexpr int ACTION_AUTOMATION_DELETE = 2;
inline constexpr int ACTION_PARAM_AUTOMATION_EDIT = 3;
inline constexpr int ACTION_NOTEROW_ROTATE = 4;
inline constexpr int ACTION_SWING_CHANGE = 5;
inline constexpr int ADD_TO_EXISTING_IF_POSSIBLE = 1;
inline constexpr int DO_NOT_ADD_TO_EXISTING = 0;
