#pragma once
#include "host_shim/song_context.h"
#include "model/mod_controllable/mod_controllable.h"
#include "util/container/array/ordered_resizeable_array_with_multi_word_key.h"
#include "util/d_string.h"
#include <bitset>

class InstrumentClip;
class ModControllableAudio;
class Clip;
class ParamManager;
class ParamManagerForTimeline;
class Sound;
class SoundInstrument;
class SoundDrum;
class Kit;
class MIDICable;
class MIDIInstrument;

struct MusicalKey {
	std::bitset<12> modeNotes;
	int8_t degreeOf(int32_t) const { return -1; }
};

struct BackedUpParamManager {
	ModControllableAudio* modControllable;
	Clip* clip;
	ParamManager* paramManager;
};

class Song {
public:
	explicit Song(deluge::vst::SongContext& ctx) : ctx_(ctx) {}

	int32_t insideWorldTickMagnitude{2};
	int32_t insideWorldTickMagnitudeOffsetFromBPM{0};
	MusicalKey key{};
	OrderedResizeableArrayWithMultiWordKey backedUpParamManagers{sizeof(BackedUpParamManager), 2};
	struct GlobalEffectableStub {
		struct {
			bool quantized{true};
		} stutterConfig;
	} globalEffectable;

	bool isOutputActiveInArrangement(MIDIInstrument*) const { return false; }

	[[nodiscard]] int32_t getInputTickMagnitude() const noexcept { return ctx_.getInputTickMagnitude(); }

	uint32_t convertSyncLevelFromFileValueToInternalValue(uint32_t v) const noexcept {
		return ctx_.convertSyncLevelFromFileValueToInternalValue(v);
	}
	uint32_t convertSyncLevelFromInternalValueToFileValue(uint32_t v) const noexcept {
		return ctx_.convertSyncLevelFromInternalValueToFileValue(v);
	}

	void backUpParamManager(ModControllableAudio* mc, Clip* clip, ParamManager* pm, bool stealExpr = false) {
		ctx_.backUpParamManager(mc, clip, pm, stealExpr);
	}

	ParamManagerForTimeline* getBackedUpParamManagerPreferablyWithClip(ModControllableAudio* mc, Clip* clip) {
		return reinterpret_cast<ParamManagerForTimeline*>(ctx_.getBackedUpParamManagerPreferablyWithClip(mc, clip));
	}

	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Sound* s) {
		ctx_.ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(s);
	}
	void setupPatchingForAllParamManagersForInstrument(SoundInstrument* s) {
		ctx_.setupPatchingForAllParamManagersForInstrument(s);
	}
	void deleteBackedUpParamManagersForModControllable(ModControllableAudio* mc) {
		ctx_.deleteBackedUpParamManagersForModControllable(mc);
	}
	void getNoteLengthName(StringBuf& buf, uint32_t, char const* = nullptr, bool = false) { buf.clear(); }

private:
	deluge::vst::SongContext& ctx_;
};

inline thread_local Song* currentSong = nullptr;
inline thread_local Song* preLoadedSong = nullptr;
