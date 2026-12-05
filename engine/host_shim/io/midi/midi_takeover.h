#pragma once
#include <cstdint>
class MIDICable;
class MIDIKnob;
namespace MidiTakeover {
inline int32_t calculateKnobPos(MIDICable&, int32_t knobPos, uint8_t, MIDIKnob*, bool, int32_t, bool) {
	return knobPos;
}
} // namespace MidiTakeover
