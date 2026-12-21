#include "host_shim/vst_sound.h"
#include "model/model_stack.h"
#include "modulation/params/param_set.h"
#include "util/misc.h"
#include <cstring>

namespace deluge::vst {

VstSound::VstSound() {
	// Preallocate all RT DSP buffers, DX7 patches, and arpeggiator arrays (128 notes) upfront.
	prepareDSP();
	for (auto& src : sources) {
		src.ensureDxPatch();
		src.ranges.emptyingShouldFreeMemory = false;
	}
	if (arpeggiator.notes.ensureEnoughSpaceAllocated(128)) {
		arpeggiator.notes.staticMemoryAllocationSize = 128 * sizeof(ArpNote);
	}
	if (arpeggiator.notesAsPlayed.ensureEnoughSpaceAllocated(128)) {
		arpeggiator.notesAsPlayed.staticMemoryAllocationSize = 128 * sizeof(ArpJustNoteCode);
	}
	if (arpeggiator.notesByPattern.ensureEnoughSpaceAllocated(128)) {
		arpeggiator.notesByPattern.staticMemoryAllocationSize = 128 * sizeof(ArpJustNoteCode);
	}
}

void VstSound::prepare() {
	prepareDSP();
	for (auto& src : sources) {
		src.ensureDxPatch();
		src.ranges.emptyingShouldFreeMemory = false;
	}
}

bool VstSound::readTagFromFile(Deserializer& /*reader*/, char const* /*tagName*/) {
	return false;
}

void VstSound::monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) {
	expressionSourcesChangedAtSynthLevel[expressionDimension] = true;
	monophonicExpressionValues[expressionDimension] = newValue;
}

void VstSound::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                        int32_t channelOrNoteNumber,
                                                        MIDICharacteristic whichCharacteristic) {
	const int32_t s = expressionDimension + util::to_underlying(PatchSource::X);
	for (const auto& voice : this->voices()) {
		if (voice->inputCharacteristics[util::to_underlying(whichCharacteristic)] == channelOrNoteNumber) {
			voice->expressionEventSmooth(newValue, s);
		}
	}

	int32_t n = 0;
	int32_t nEnd = 0;
	if (whichCharacteristic == MIDICharacteristic::NOTE) {
		n = arpeggiator.notes.search(channelOrNoteNumber, GREATER_OR_EQUAL);
		if (n < arpeggiator.notes.getNumElements()) {
			auto* arpNote = static_cast<ArpNote*>(arpeggiator.notes.getElementAddress(n));
			if (arpNote->inputCharacteristics[util::to_underlying(whichCharacteristic)] == channelOrNoteNumber) {
				arpNote->mpeValues[expressionDimension] = static_cast<int16_t>(newValue >> 16);
			}
		}
		return;
	}

	nEnd = arpeggiator.notes.getNumElements();
	for (n = 0; n < nEnd; ++n) {
		auto* arpNote = static_cast<ArpNote*>(arpeggiator.notes.getElementAddress(n));
		if (arpNote->inputCharacteristics[util::to_underlying(whichCharacteristic)] == channelOrNoteNumber) {
			arpNote->mpeValues[expressionDimension] = static_cast<int16_t>(newValue >> 16);
		}
	}
}

void VstSound::noteOn(ModelStackWithThreeMainThings* modelStack, int32_t noteCode, int16_t const* mpeValues,
                      uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate, int32_t velocity,
                      int32_t fromMIDIChannel) {
	Sound::noteOn(modelStack, &arpeggiator, noteCode, mpeValues, sampleSyncLength, ticksLate, samplesLate, velocity,
	              fromMIDIChannel);
}

void VstSound::noteOff(ModelStackWithThreeMainThings* modelStack, int32_t noteCode) {
	Sound::noteOff(modelStack, &arpeggiator, noteCode);
}

void VstSound::allNotesOff(ModelStackWithThreeMainThings* modelStack) {
	Sound::allNotesOff(modelStack, &arpeggiator);
}

int32_t VstSound::doTickForwardForArp(ModelStackWithThreeMainThings* modelStack, uint32_t currentPos) {
	if (modelStack == nullptr) {
		return 2147483647;
	}

	auto* paramManager = static_cast<ParamManagerForTimeline*>(modelStack->paramManager);
	if (paramManager != nullptr) {
		arpSettings.updateParamsFromUnpatchedParamSet(paramManager->getUnpatchedParamSet());
	}
	if (arpSettings.syncLevel > MAX_SYNC_LEVEL) {
		arpSettings.syncLevel = static_cast<SyncLevel>(MAX_SYNC_LEVEL);
	}

	ArpReturnInstruction instruction;
	const int32_t ticksTilNextArpEvent = arpeggiator.doTickForward(&arpSettings, &instruction, currentPos, false);

	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();

	bool atLeastOneOff = false;
	for (uint32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; ++n) {
		if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		atLeastOneOff = true;
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.glideNoteCodeOffPostArp[n]);
	}
	for (uint32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; ++n) {
		if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		atLeastOneOff = true;
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.noteCodeOffPostArp[n]);
	}
	if (atLeastOneOff) {
		invertReversed = false;
	}
	process_postarp_notes(modelStackWithSoundFlags, &arpSettings, instruction);

	return ticksTilNextArpEvent;
}

} // namespace deluge::vst
