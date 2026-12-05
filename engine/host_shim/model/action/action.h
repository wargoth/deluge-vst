#pragma once
#include <cstdint>

enum class ActionType {
	RECORD,
	NOTE_EDIT,
	PARAM_UNAUTOMATED_VALUE_CHANGE,
	AUTOMATION_DELETE,
	PARAM_AUTOMATION_DELETE,
	MISC,
};

enum class ActionAddition {
	ALLOWED,
	NOT_ALLOWED,
};

struct Action {
	void recordParamChangeIfNotAlreadySnapshotted(const void*, bool = true) {}
	void recordParamChangeDefinitely(const void*, bool = true) {}
	bool containsConsequenceParamChange(const void*, int32_t) const { return false; }
	ActionType type{ActionType::MISC};
};
