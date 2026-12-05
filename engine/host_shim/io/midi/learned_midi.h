#pragma once
#include "definitions_cxx.hpp"
#include <cstdint>
class MIDICable;
class Serializer;
inline constexpr int32_t MIDI_MESSAGE_CC = 0;
class LearnedMIDI {
public:
	bool containsSomething() const { return false; }
	MIDICable* cable{nullptr};
	uint8_t channelOrZone{MIDI_CHANNEL_NONE};
	uint8_t noteOrCC{MIDI_CC_NONE};
	bool equalsNoteOrCC(MIDICable*, uint8_t, uint8_t) const { return false; }
	void writeAttributesToFile(Serializer&, int32_t) {}
};
