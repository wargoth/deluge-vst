#pragma once
#include "io/midi/midi_engine.h"
#include "model/instrument/instrument.h"
#include <cstdint>
struct MIDIInstrument : Instrument {
	int32_t getChannel() const { return 0; }
	int32_t getOutputMasterChannel() const { return 0; }
	operator MIDISource() const { return MIDISource{}; }
};
inline MIDISource toMIDISource(MIDIInstrument const*) noexcept { return MIDISource{}; }
