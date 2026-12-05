#pragma once
#include "model/clip/clip.h"
class Output;
class NoteRow;
struct NoteRowArray {
	int32_t getNumElements() const { return 0; }
	NoteRow* getElement(int32_t) const { return nullptr; }
};
class InstrumentClip : public Clip {
public:
	Output* output{nullptr};
	NoteRowArray noteRows;
	NoteRow* getNoteRowFromId(int32_t) { return nullptr; }
	NoteRow* getNoteRowForDrum(void*, int32_t*) { return nullptr; }
	int32_t getNoteRowId(NoteRow*, int32_t i) { return i; }
	void* arpSettings{nullptr};
	bool arpeggiatorRateWasChanged{false};
	void* getArpSettings() { return arpSettings; }
};
