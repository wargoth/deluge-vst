#pragma once
#include "definitions_cxx.hpp"
#include "modulation/params/param_manager.h"
class Drum;
class NoteRow {
public:
	int32_t y{0};
	Drum* drum{nullptr};
	ParamManagerForTimeline paramManager;
	SequenceDirection sequenceDirectionMode{SequenceDirection::OBEY_PARENT};
	int32_t loopLengthIfIndependent{0};
	bool currentlyPlayingReversedIfIndependent{false};
	int32_t lastProcessedPosIfIndependent{0};
	int32_t repeatCountIfIndependent{0};
	bool hasIndependentPlayPos() const { return false; }
	int32_t getLivePos(const void*) const { return 0; }
	SequenceDirection getEffectiveSequenceDirectionMode(const void*) const { return SequenceDirection::FORWARD; }
};
