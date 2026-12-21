#pragma once

#include "model/voice/voice.h"
#include "modulation/arpeggiator.h"
#include "processing/sound/sound.h"

namespace deluge::vst {

class VstSound final : public Sound {
public:
	VstSound();
	~VstSound() override = default;

	ArpeggiatorSettings* getArpSettings(InstrumentClip* /*clip*/ = nullptr) override { return &arpSettings; }
	ArpeggiatorBase* getArp() override { return &arpeggiator; }
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;
	void prepare();

	void monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) override;
	void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                              int32_t channelOrNoteNumber,
	                                              MIDICharacteristic whichCharacteristic) override;

	void noteOn(ModelStackWithThreeMainThings* modelStack, int32_t noteCode, int16_t const* mpeValues,
	            uint32_t sampleSyncLength = 0, int32_t ticksLate = 0, uint32_t samplesLate = 0,
	            int32_t velocity = 64, int32_t fromMIDIChannel = 16);
	void noteOff(ModelStackWithThreeMainThings* modelStack, int32_t noteCode);
	void allNotesOff(ModelStackWithThreeMainThings* modelStack);
	int32_t doTickForwardForArp(ModelStackWithThreeMainThings* modelStack, uint32_t currentPos);
	void clearModFXState() { clearModFXMemory(); }
	void rearrangeArpPattern() {
		if (arpeggiator.notes.getNumElements() > 0) {
			arpeggiator.rearrangePatterntArpNotes(&arpSettings);
		}
	}

	struct VstArpeggiator final : public Arpeggiator {
		friend class VstSound;
	};
	VstArpeggiator arpeggiator;
	ArpeggiatorSettings arpSettings;
};

} // namespace deluge::vst
