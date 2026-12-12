#pragma once

#include "common/block_resampler.h"
#include "common/param_bridge.h"
#include "common/transport_sync.h"
#include "host_shim/embedded_audio_bank.h"
#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "host_shim/vst_sound.h"
#include "modulation/params/param_manager.h"
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::vst {

/// Lightweight parsed Deluge synth patch snapshot created off-thread and swapped lock-free
/// onto the audio thread without reallocating VoicePool or FX delay/grain slabs (§2.4).
struct ParsedPatchState {
	std::unique_ptr<EngineContext> scratchCtx;
	std::unique_ptr<Song> scratchSong;
	std::unique_ptr<EmbeddedAudioBank> audioBank; // MUST be declared BEFORE sound so sound destructs first
	std::unique_ptr<VstSound> sound;
	ParamManagerForTimeline paramManager;
	std::shared_ptr<const EmbeddedAssetArchive> assetArchive; // Off-thread only (never touched by RT thread)
	std::string sourceXml;
	std::string patchName{"Init Patch"};
	std::string firmwareVersionText{"c1.3.0"};
	std::vector<std::string> warnings;

	// Optional VST3 wrapper settings
	bool hasWrapperMeta{false};
	bool mpeEnabled{false};
	float outputTrimDb{0.0f};
	bool arpBypass{false};
	int reverbModel{static_cast<int>(deluge::dsp::Reverb::Model::MUTABLE)};
	float reverbRoom{0.6f};
	float reverbDamp{0.72f};
	float reverbWidth{1.0f};
	float reverbHpf{0.0f};
	float reverbLpf{1.0f};

	ParsedPatchState* nextRetired{nullptr};
};

class SynthProcessor final : public juce::AudioProcessor, private juce::AsyncUpdater, private juce::Timer {
public:
	SynthProcessor();
	~SynthProcessor() override;

	void prepareToPlay(double sampleRate, int samplesPerBlock) override;
	void releaseResources() override;
	bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
	void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
	using juce::AudioProcessor::processBlock;

	juce::AudioProcessorEditor* createEditor() override;
	bool hasEditor() const override { return true; }

	const juce::String getName() const override { return "DelugeSynth"; }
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

	/// Loads a raw Deluge `<sound>`/`<synth>` XML (or `<delugeVstState>` wrapper) off-thread and schedules
	/// lock-free swap onto the audio thread. Returns Error::NONE on valid XML.
	Error loadDelugeXmlPreset(std::string_view xml, std::string_view patchName = {});
	Error loadDelugeState(std::string_view xml, std::shared_ptr<const EmbeddedAssetArchive> assetArchive,
	                      std::string_view patchName = {});
	void resetToInitPatch();
	std::string exportDelugeXmlPreset();

	juce::AudioProcessorValueTreeState& getApvts() noexcept { return apvts_; }
	SynthParamBridge& getParamBridge() noexcept { return paramBridge_; }

	[[nodiscard]] int getActiveVoiceCount() const noexcept {
		return activeVoiceCount_.load(std::memory_order_relaxed);
	}
	[[nodiscard]] float getOutputLevelL() const noexcept { return outLevelL_.load(std::memory_order_relaxed); }
	[[nodiscard]] float getOutputLevelR() const noexcept { return outLevelR_.load(std::memory_order_relaxed); }
	[[nodiscard]] SynthMode getCurrentSynthMode() const noexcept {
		return static_cast<SynthMode>(currentSynthMode_.load(std::memory_order_relaxed));
	}
	[[nodiscard]] std::string getPatchName() const;
	[[nodiscard]] std::string getFirmwareBadge() const;
	[[nodiscard]] std::vector<std::string> getWarnings() const;
	[[nodiscard]] std::string getLastErrorText() const;

	/// For testing/headless callers without a running message loop: applies pending preset swap immediately if called
	/// when audio is not active.
	void flushPendingPresetForTesting();
	void drainRetiredSnapshotsForUi() { drainRetiredSnapshots(); }

private:
	void handleAsyncUpdate() override;
	void timerCallback() override;
	void scheduleSyncPollOnMessageThread();

	static void internalChunkCallback(void* userData, std::span<const StereoSample> inAudio,
	                                  std::span<StereoSample> outAudio,
	                                  std::span<const BlockResampler::TimedMidiEvent> chunkEvents);

	void processInternalChunk(std::span<StereoSample> outAudio,
	                          std::span<const BlockResampler::TimedMidiEvent> chunkEvents);
	void handleMidiEvent(const BlockResampler::TimedMidiEvent& ev, ModelStackWithThreeMainThings* ms);
	void applyPendingPresetOnAudioThread();
	void applySnapshotToLiveEngine(ParsedPatchState& snap);
	void drainRetiredSnapshots();
	void initializeDefaultPatchOnAudioState();
	void updateTailLengthEstimate() noexcept;

	static std::unique_ptr<ParsedPatchState> parseXmlToSnapshot(
	    std::string_view xml, std::string_view patchName,
	    std::shared_ptr<const EmbeddedAssetArchive> assetArchive = nullptr);

	juce::AudioProcessorValueTreeState apvts_;
	SynthParamBridge paramBridge_;
	BlockResampler resampler_;

	// Live engine state (solely mutated on audio thread once prepared)
	std::unique_ptr<EngineContext> ctx_;
	std::unique_ptr<Song> song_;
	std::unique_ptr<EmbeddedAudioBank> liveAudioBank_; // MUST be declared BEFORE sound_ so sound_ destructs first
	std::unique_ptr<VstSound> sound_;
	ParamManagerForTimeline paramManager_;

	// Runtime synth state
	bool mpeEnabled_{false};
	float outputTrimDb_{0.0f};
	bool arpBypass_{false};
	bool stutterTrigger_{false};

	// Per-channel Sustain Pedal CC64 hold tracker (audio-thread only)
	std::array<bool, 16> sustainPedalDown_{};
	std::array<std::bitset<128>, 16> heldPhysicalNotes_{};
	std::array<std::bitset<128>, 16> sustainedNotes_{};

	// MPE / channel expression state (audio-thread only)
	std::array<std::array<int16_t, 3>, 16> channelMpeValues_{};

	// Lock-free preset swap & non-RT reclamation
	std::atomic<ParsedPatchState*> pendingPreset_{nullptr};
	std::atomic<ParsedPatchState*> retiredHead_{nullptr};
	std::mutex nonRtStateMutex_;
	std::mutex stateSnapshotMutex_;
	std::shared_ptr<const EmbeddedAssetArchive> cachedAssetArchive_;
	std::string cachedPatchXml_;
	std::string cachedPatchName_{"Init Patch"};
	std::string cachedFirmwareBadge_{"c1.3.0"};
	std::vector<std::string> cachedWarnings_;
	std::string lastErrorText_;
	bool pendingWrapperMeta_{false};
	bool pendingMpeEnabled_{false};
	float pendingOutputTrimDb_{0.0f};
	bool pendingArpBypass_{false};
	int pendingReverbModel_{static_cast<int>(deluge::dsp::Reverb::Model::MUTABLE)};
	float pendingReverbRoom_{0.6f};
	float pendingReverbDamp_{0.72f};
	float pendingReverbWidth_{1.0f};
	float pendingReverbHpf_{0.0f};
	float pendingReverbLpf_{1.0f};

	// Telemetry atomics (audio -> UI)
	std::atomic<int> activeVoiceCount_{0};
	std::atomic<int> currentSynthMode_{static_cast<int>(SynthMode::SUBTRACTIVE)};
	std::atomic<float> outLevelL_{0.0f};
	std::atomic<float> outLevelR_{0.0f};
	std::atomic<double> tailLengthSeconds_{0.5};
	std::atomic<bool> isPrepared_{false};

	std::vector<BlockResampler::TimedMidiEvent> midiScratch_;
};

} // namespace deluge::vst
