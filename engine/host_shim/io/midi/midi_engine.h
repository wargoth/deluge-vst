#pragma once
#include <cstdint>
class MIDISource {};
struct MidiEngineStub {
	void sendNote(void*, bool, int32_t, int32_t, int32_t, int32_t) {}
	void sendAllNotesOff(void*, int32_t, int32_t) {}
	void sendChannelAftertouch(void*, int32_t, int32_t, int32_t) {}
	void sendPolyphonicAftertouch(void*, int32_t, int32_t, int32_t, int32_t) {}
	void sendCC(MIDISource, int32_t, int32_t, int32_t, int32_t) {}
};
inline MidiEngineStub midiEngine{};
inline constexpr bool expressionValueChangesMustBeDoneSmoothly = true;
