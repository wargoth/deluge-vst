#pragma once

#include "common/block_resampler.h"
#include "common/param_bridge.h"
#include "common/transport_sync.h"
#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "model/global_effectable/global_effectable.h"
#include "modulation/params/param_manager.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::vst {

/// Concrete GlobalEffectable host for DelugeFX (§2.6):
/// - Preserves modFXType_ directly via getActiveModFXType() override (bypasses hardware-knob -2147483648 trap).
/// - Exposes direct saturation helper matching GlobalEffectableForClip saturation curve.
class VstFxHost final : public GlobalEffectable {
public:
	VstFxHost() = default;
	~VstFxHost() override = default;

	ModFXType getActiveModFXType(ParamManager* /*paramManager*/) { return modFXType_; }

	void prepare() {
		prepareDSP();
		stutterConfig.useSongStutter = false;
	}

	void ensureModFxBuffer(bool anySoundIn) {
		const ModFXType t = getActiveModFXType(nullptr);
		if (t == ModFXType::CHORUS_STEREO || t == ModFXType::CHORUS || t == ModFXType::FLANGER
		    || t == ModFXType::WARBLE || t == ModFXType::DIMENSION) {
			modfx.setupBuffer();
			disableGrain();
		}
		else if (t == ModFXType::GRAIN) {
			if (anySoundIn && grainFX == nullptr) {
				enableGrain();
			}
			else if (grainFX != nullptr) {
				grainFX->prepare();
			}
		}
		else {
			modfx.disableBuffer();
			disableGrain();
		}
	}

	void processGrainStage(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth,
	                       int32_t* postFXVolume, UnpatchedParamSet* unpatchedParams, bool anySoundComingIn,
	                       float bpm, q31_t verbAmount) {
		if (grainFX != nullptr) {
			const int32_t reverbSendAndVol = multiply_32x32_rshift32(*postFXVolume, verbAmount) << 5;
			grainFX->processGrainFX(buffer, modFXRate, modFXDepth,
			                        unpatchedParams->getValue(deluge::modulation::params::UNPATCHED_MOD_FX_OFFSET),
			                        unpatchedParams->getValue(deluge::modulation::params::UNPATCHED_MOD_FX_FEEDBACK),
			                        postFXVolume, anySoundComingIn, bpm, reverbSendAndVol);
		}
	}

	int32_t getShiftAmountForSaturation() const { return (clippingAmount >= 3) ? (clippingAmount - 3) : 0; }

	inline q31_t saturate(q31_t data, uint32_t* workingValue, int32_t shiftAmount) {
		return getTanHAntialiased(data, workingValue, 3 + clippingAmount) << shiftAmount;
	}

	std::array<uint32_t, 2> lastSaturationTanHWorkingValue = {2147483648u, 2147483648u};
};

struct ParsedFxPresetState {
	std::unique_ptr<EngineContext> scratchCtx;
	std::unique_ptr<Song> scratchSong;
	std::unique_ptr<VstFxHost> fxHost;
	ParamManagerForTimeline paramManager;
	FxParamBridge::FxRuntimeSettings runtime{};
	std::string serializedXml;
	int reverbModel{static_cast<int>(deluge::dsp::Reverb::Model::MUTABLE)};
	float reverbRoom{0.6f};
	float reverbDamp{0.72f};
	float reverbWidth{1.0f};
	float reverbHpf{0.0f};
	float reverbLpf{1.0f};

	ParsedFxPresetState* nextRetired{nullptr};
};

class FxProcessor final : public juce::AudioProcessor, private juce::AsyncUpdater, private juce::Timer {
public:
	FxProcessor();
	~FxProcessor() override;

	void prepareToPlay(double sampleRate, int samplesPerBlock) override;
	void releaseResources() override;
	bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
	void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
	using juce::AudioProcessor::processBlock;

	juce::AudioProcessorEditor* createEditor() override;
	bool hasEditor() const override { return true; }

	const juce::String getName() const override { return "DelugeFX"; }
	bool acceptsMidi() const override { return true; }
	bool producesMidi() const override { return false; }
	bool isMidiEffect() const override { return false; }
	double getTailLengthSeconds() const override;

	int getNumPrograms() override { return 1; }
	int getCurrentProgram() override { return 0; }
	void setCurrentProgram(int) override {}
	const juce::String getProgramName(int) override { return "Default"; }
	void changeProgramName(int, const juce::String&) override {}

	void getStateInformation(juce::MemoryBlock& destData) override;
	void setStateInformation(const void* data, int sizeInBytes) override;

	Error loadDelugeFxXmlPreset(std::string_view xml);
	std::string exportDelugeFxXmlPreset();
	void resetToNeutral();
	void flushPendingPresetForTesting();
	void drainRetiredSnapshotsForUi() { drainRetiredSnapshots(); }

	juce::AudioProcessorValueTreeState& getApvts() noexcept { return apvts_; }
	FxParamBridge& getParamBridge() noexcept { return paramBridge_; }

	[[nodiscard]] float getInputLevelL() const noexcept { return inLevelL_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getInputLevelR() const noexcept { return inLevelR_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getOutputLevelL() const noexcept { return outLevelL_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getOutputLevelR() const noexcept { return outLevelR_.load(std::memory_order_relaxed); }
	[[nodiscard]] double getHostBpm() const noexcept { return hostBpm_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getCompressorGrDb() const noexcept { return compGrDb_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getSidechainDuckGain() const noexcept { return sidechainDuckGain_.load(std::memory_order_relaxed); }
	[[nodiscard]] uint16_t getStageActiveMask() const noexcept { return stageActiveMask_.load(std::memory_order_relaxed); }
	[[nodiscard]] double getChunkPpqAccumulatorForTesting() const noexcept { return chunkPpqAccumulator_; }

private:
	void handleAsyncUpdate() override;
	void timerCallback() override;
	void scheduleSyncPollOnMessageThread();
	static void destroyFxSnapshot(std::unique_ptr<ParsedFxPresetState> ptr);

	static void internalChunkCallback(void* userData, std::span<const StereoSample> inAudio,
	                                  std::span<StereoSample> outAudio,
	                                  std::span<const BlockResampler::TimedMidiEvent> chunkEvents);

	void processInternalChunk(std::span<const StereoSample> inAudio, std::span<StereoSample> outAudio,
	                          std::span<const BlockResampler::TimedMidiEvent> chunkEvents);
	void applyPendingPresetOnAudioThread();
	void applySnapshotToLiveEngine(ParsedFxPresetState& snap);
	void drainRetiredSnapshots();
	void initializeNeutralFxState();
	void updateTailLengthEstimate() noexcept;

	static std::unique_ptr<ParsedFxPresetState> parseFxXmlToSnapshot(std::string_view xml);

	juce::AudioProcessorValueTreeState apvts_;
	FxParamBridge paramBridge_;
	BlockResampler resampler_;

	std::unique_ptr<EngineContext> ctx_;
	std::unique_ptr<Song> song_;
	std::unique_ptr<VstFxHost> fx_;
	ParamManagerForTimeline paramManager_;
	FxParamBridge::FxRuntimeSettings runtime_{};

	// Auto-synced sidechain phase tracking on audio thread
	bool wasTransportPlaying_{false};
	int64_t lastSidechainSyncStep_{-1};
	double chunkPpqAccumulator_{0.0};

	// Lock-free preset swap & non-RT reclamation
	std::atomic<ParsedFxPresetState*> pendingPreset_{nullptr};
	std::atomic<ParsedFxPresetState*> retiredHead_{nullptr};
	std::mutex nonRtStateMutex_;
	std::mutex stateCacheMutex_;
	std::string cachedFxXml_;

	// Telemetry atomics (audio -> UI)
	std::atomic<float> inLevelL_{0.0f};
	std::atomic<float> inLevelR_{0.0f};
	std::atomic<float> outLevelL_{0.0f};
	std::atomic<float> outLevelR_{0.0f};
	std::atomic<double> hostBpm_{120.0};
	std::atomic<float> compGrDb_{0.0f};
	std::atomic<float> sidechainDuckGain_{1.0f};
	std::atomic<uint16_t> stageActiveMask_{0};
	std::atomic<double> tailLengthSeconds_{0.5};
	std::atomic<bool> isPrepared_{false};

	std::vector<BlockResampler::TimedMidiEvent> midiScratch_;
};

} // namespace deluge::vst
