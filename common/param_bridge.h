#pragma once

#include "dsp/reverb/reverb.hpp"
#include "host_shim/engine_context.h"
#include "host_shim/vst_sound.h"
#include "model/global_effectable/global_effectable.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include <atomic>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::vst {

enum class ParamControlKind : uint8_t {
	RotaryFloat,
	ComboChoice,
	ToggleBool,
};

struct ParamDescriptorMeta {
	const char* id;
	const char* name;
	const char* group;
	ParamControlKind controlKind;
};

[[nodiscard]] inline int32_t normalizedToQ31(float norm) noexcept {
	const double clamped = std::clamp(static_cast<double>(norm), 0.0, 1.0);
	const double scaled = -2147483648.0 + clamped * 4294967295.0;
	const long long rounded = std::llround(scaled);
	if (rounded <= -2147483648LL) {
		return -2147483648;
	}
	if (rounded >= 2147483647LL) {
		return 2147483647;
	}
	return static_cast<int32_t>(rounded);
}

[[nodiscard]] constexpr float q31ToNormalized(int32_t val) noexcept {
	const double norm = (static_cast<double>(val) + 2147483648.0) / 4294967295.0;
	return static_cast<float>(std::clamp(norm, 0.0, 1.0));
}

[[nodiscard]] inline int32_t signedNormalizedToQ31(float val) noexcept {
	const double clamped = std::clamp(static_cast<double>(val), -1.0, 1.0);
	const double scaled = clamped * 2147483648.0;
	const long long rounded = std::llround(scaled);
	if (rounded <= -2147483648LL) {
		return -2147483648;
	}
	if (rounded >= 2147483647LL) {
		return 2147483647;
	}
	return static_cast<int32_t>(rounded);
}

[[nodiscard]] constexpr float q31ToSignedNormalized(int32_t val) noexcept {
	const double norm = static_cast<double>(val) / 2147483648.0;
	return static_cast<float>(std::clamp(norm, -1.0, 1.0));
}

// ----------------------------------------------------------------------------
// SynthParamBridge
// ----------------------------------------------------------------------------
class SynthParamBridge {
public:
	static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
	static const std::vector<ParamDescriptorMeta>& getParamDescriptors();

	void bind(juce::AudioProcessorValueTreeState& apvts);

	/// Reads dirty APVTS atomic params and applies changes to `sound`, `pm`, `ctx`, and `outputTrimLinear`.
	/// Only parameters whose float value changed from `lastApplied_` are written, preserving exact XML `q31_t` values.
	void applyDirtyParamsToEngine(VstSound& sound, ParamManagerForTimeline& pm, EngineContext& ctx, Song& song,
	                              bool& mpeEnabledOut, float& outputTrimDbOut, bool& arpBypassOut,
	                              bool& stutterTriggerOut);
	void applyDirtyParamsToEngine(VstSound& sound, ParamManagerForTimeline& pm, EngineContext& ctx, Song& song,
	                              bool& mpeEnabledOut, float& outputTrimDbOut, bool& arpBypassOut,
	                              bool& stutterTriggerOut, bool& patchingInvalidatedOut);

	/// Snapshots current `sound` / `pm` / `ctx` state for deferred message-thread host sync
	/// (called on audio thread or offline when applying a preset). Records `presetGen_` so
	/// `applyDirtyParamsToEngine` suppresses stale APVTS values until `syncSnapshotToApvtsOnMessageThread` completes.
	void snapshotFromEngine(const VstSound& sound, ParamManagerForTimeline& pm, const EngineContext& ctx,
	                        bool mpeEnabled, float outputTrimDb, bool arpBypass, bool stutterTrigger) noexcept;

	/// Returns the primary Deluge patched param ID (`params::Local` / `params::Global`) mapped to `apvtsId`,
	/// or `-1` if `apvtsId` is not a patched engine parameter.
	[[nodiscard]] static int32_t patchedEngineParamIdForApvtsId(std::string_view apvtsId) noexcept;

	/// Returns the APVTS parameter ID for a Deluge patched param ID (resolves volume-inspecific IDs
	/// `GLOBAL_VOLUME_POST_FX`, `LOCAL_VOLUME`, `GLOBAL_VOLUME_POST_REVERB_SEND` to `"volume"`), or empty view.
	[[nodiscard]] static std::string_view apvtsIdForPatchedEngineParamId(int32_t engineParamId) noexcept;

	/// Resolves volume-inspecific destination routing matching `Sound::ensureKnobReferencesCorrectVolume()`:
	/// for `"volume"` (`GLOBAL_VOLUME_POST_FX`), `PatchSource::SIDECHAIN` routes to `GLOBAL_VOLUME_POST_REVERB_SEND`,
	/// while other sources route to `LOCAL_VOLUME`.
	[[nodiscard]] static int32_t resolveModDestParamId(std::string_view apvtsId, PatchSource source) noexcept;
	[[nodiscard]] static int32_t resolveVolumeModDestination(PatchSource source) noexcept;
	[[nodiscard]] static bool isVolumeModDestination(int32_t engineParamId) noexcept;
	[[nodiscard]] static std::string_view patchSourceShortName(PatchSource source) noexcept;
	[[nodiscard]] static std::string_view patchDestinationDisplayName(int32_t engineParamId) noexcept;

	/// Message-thread sync: pushes `pendingPresetValue` to APVTS under an `isSyncingFromPreset_` guard.
	void syncSnapshotToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts);

	/// For single-threaded temporary export bridges: establishes baseline from `snapshotFromEngine` and
	/// compares live APVTS values directly against `pendingPresetValue` without mutating host parameters.
	void markSyncedForExport() noexcept {
		for (std::size_t i = 0; i < params_.size(); ++i) {
			params_[i].lastApplied = pendingPresetValues_[i].load(std::memory_order_relaxed);
		}
		const uint64_t g = presetGeneration_.load(std::memory_order_acquire);
		syncedGeneration_.store(g, std::memory_order_release);
		audioAcknowledgedGen_ = g;
	}

	[[nodiscard]] bool isSyncingFromPreset() const noexcept {
		return isSyncingFromPreset_.load(std::memory_order_acquire)
		       || (syncedGeneration_.load(std::memory_order_acquire)
		           != presetGeneration_.load(std::memory_order_acquire));
	}

	/// Polled from message thread (`SynthProcessor::timerCallback()` / `SynthEditor::timerCallback()`)
	/// to notify APVTS/host listeners when audio-thread `setSynthMode()` toggled `lpf_mode` / `hpf_mode`.
	[[nodiscard]] bool hasPendingModeSync() const noexcept {
		return (pendingModeState_.load(std::memory_order_acquire) & 0x80000000u) != 0u;
	}
	void syncModeFiltersToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts);

	[[nodiscard]] uint64_t presetGeneration() const noexcept {
		return presetGeneration_.load(std::memory_order_acquire);
	}

private:
	struct BoundParam {
		std::string id;
		std::atomic<float>* rawValue{nullptr};
		float lastApplied{0.0f};
		bool isPatched{false};
		bool isUnpatched{false};
		int32_t engineParamId{-1};
		bool isBipolarSigned{false};
		bool isDiscrete{false};
	};

	std::vector<BoundParam> params_;
	std::vector<std::atomic<float>> pendingPresetValues_;
	std::atomic<bool> isSyncingFromPreset_{false};
	// Packed mode-filter sync state: bit 31 = pending, bits [16..30] = seq, bits [8..15] = hpfIdx, bits [0..7] = lpfIdx.
	// Written by audio thread in applyDirtyParamsToEngine() and consumed atomically by message thread without
	// mutating APVTS rawValue (ParameterAdapter::unnormalisedValue) on the audio thread.
	std::atomic<uint32_t> pendingModeState_{0};
	uint16_t modeSyncSeq_{0};
	int expectedLpfChoicePreSync_{-1};
	int expectedHpfChoicePreSync_{-1};
	std::atomic<uint64_t> presetGeneration_{0};
	std::atomic<uint64_t> syncedGeneration_{0};
	uint64_t audioAcknowledgedGen_{0};
};

// ----------------------------------------------------------------------------
// FxParamBridge
// ----------------------------------------------------------------------------
class FxParamBridge {
public:
	static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
	static const std::vector<ParamDescriptorMeta>& getParamDescriptors();

	void bind(juce::AudioProcessorValueTreeState& apvts);

	struct FxRuntimeSettings {
		float inputTrimDb{0.0f};
		float outputTrimDb{0.0f};
		float dryWet{1.0f};
		bool masterBypass{false};
		float wavefold{0.0f}; // 0..1
		int clippingAmount{0}; // 0..15
		bool compBypass{false};
		bool stutterTrigger{false};
		bool sidechainMidiDuckEnabled{false};
		float sidechainDuckAmount{0.0f}; // 0..1
		int sidechainSyncLevel{0};       // 0..9
		int sidechainSyncType{0};        // 0..2 (even/triplet/dotted)
	};

	void applyDirtyParamsToEngine(GlobalEffectable& fx, ParamManagerForTimeline& pm, EngineContext& ctx,
	                              FxRuntimeSettings& runtime);

	void snapshotFromEngine(const GlobalEffectable& fx, ParamManagerForTimeline& pm, const EngineContext& ctx,
	                        const FxRuntimeSettings& runtime) noexcept;

	void syncSnapshotToApvtsOnMessageThread(juce::AudioProcessorValueTreeState& apvts);

	void markSyncedForExport() noexcept {
		for (std::size_t i = 0; i < params_.size(); ++i) {
			params_[i].lastApplied = pendingPresetValues_[i].load(std::memory_order_relaxed);
		}
		const uint64_t g = presetGeneration_.load(std::memory_order_acquire);
		syncedGeneration_.store(g, std::memory_order_release);
		audioAcknowledgedGen_ = g;
	}

	[[nodiscard]] bool isSyncingFromPreset() const noexcept {
		return isSyncingFromPreset_.load(std::memory_order_acquire)
		       || (syncedGeneration_.load(std::memory_order_acquire)
		           != presetGeneration_.load(std::memory_order_acquire));
	}

	[[nodiscard]] uint64_t presetGeneration() const noexcept {
		return presetGeneration_.load(std::memory_order_acquire);
	}

private:
	struct BoundParam {
		std::string id;
		std::atomic<float>* rawValue{nullptr};
		float lastApplied{0.0f};
		bool isUnpatched{false};
		int32_t engineParamId{-1};
		bool isBipolarSigned{false};
	};

	std::vector<BoundParam> params_;
	std::vector<std::atomic<float>> pendingPresetValues_;
	std::atomic<bool> isSyncingFromPreset_{false};
	std::atomic<uint64_t> presetGeneration_{0};
	std::atomic<uint64_t> syncedGeneration_{0};
	uint64_t audioAcknowledgedGen_{0};
};

} // namespace deluge::vst
