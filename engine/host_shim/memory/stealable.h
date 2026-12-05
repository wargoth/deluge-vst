#pragma once

#include "definitions_cxx.hpp"

class Stealable {
public:
	virtual ~Stealable() = default;
	virtual bool mayBeStolen(void* /*thingNotToStealFrom*/) { return false; }
	virtual void steal(char const* /*errorCode*/) {}
	virtual StealableQueue getAppropriateQueue() { return StealableQueue::NO_SONG_SAMPLE_DATA; }
};
