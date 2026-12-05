#pragma once

#include <array>
#include <cstdint>

class ModelStackWithNoteRow;
class ParamManager;

namespace deluge::vst {

class EngineContext;

class SongContext {
public:
	explicit SongContext(EngineContext& ctx) noexcept : ctx_(ctx) {}

	int32_t insideWorldTickMagnitude{2};
	int32_t insideWorldTickMagnitudeOffsetFromBPM{0};

	[[nodiscard]] int32_t getInputTickMagnitude() const noexcept {
		return insideWorldTickMagnitude + insideWorldTickMagnitudeOffsetFromBPM;
	}

	uint32_t convertSyncLevelFromFileValueToInternalValue(uint32_t fileValue) const noexcept {
		if (fileValue == 0) {
			return 0;
		}
		const int32_t internal = static_cast<int32_t>(fileValue) + 1 - getInputTickMagnitude();
		return static_cast<uint32_t>(internal < 1 ? 1 : (internal > 9 ? 9 : internal));
	}
	uint32_t convertSyncLevelFromInternalValueToFileValue(uint32_t internalValue) const noexcept {
		if (internalValue == 0) {
			return 0;
		}
		const int32_t fileVal = static_cast<int32_t>(internalValue) - 1 + getInputTickMagnitude();
		return static_cast<uint32_t>(fileVal < 1 ? 1 : (fileVal > 9 ? 9 : fileVal));
	}

	void backUpParamManager(void* modControllable, void* clip, void* paramManager,
	                        bool shouldStealExpressionParams = false) noexcept;

	void setBackupTarget(ParamManager* target) noexcept { backupTarget_ = target; }
	[[nodiscard]] ParamManager* getBackupTarget() const noexcept { return backupTarget_; }

	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(void*) noexcept {}
	void setupPatchingForAllParamManagersForInstrument(void*) noexcept {}
	void deleteBackedUpParamManagersForModControllable(void*) noexcept {}
	void* getBackedUpParamManagerPreferablyWithClip(void*, void*) noexcept { return backupTarget_; }

private:
	EngineContext& ctx_;
	ParamManager* backupTarget_{nullptr};
};

} // namespace deluge::vst
