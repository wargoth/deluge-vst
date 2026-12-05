#pragma once

#include "common/denormal_guard.h"
#include "dsp/stereo_sample.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace r8b {
class CDSPResampler24;
}

namespace deluge::vst {

/// Fixed-chunk 44.1 kHz runner + preallocated r8brain-free-src resampler adapter.
///
/// Design (§2.5 & D-7):
/// - Internal DSP always runs at 44,100 Hz in exact 64-sample chunks (divisible by 4 for Argon/SIMDe).
/// - At 44,100 Hz host rate: uses a preallocated ring FIFO reporting 64 samples latency, giving
///   bit-identical block-size invariance across any host block size (1..2048).
/// - At non-44.1 kHz host rates (48 / 88.2 / 96 / 192 kHz, etc.): uses preallocated r8brain-free-src
///   CDSPResampler24 instances (zero RT allocations) for hostSR -> 44.1 kHz (FX) and 44.1 kHz -> hostSR.
///   All internal buffers are preallocated in prepare() with capacity for maxHostBlockSize.
class BlockResampler {
public:
	static constexpr double kInternalSampleRate = 44100.0;
	static constexpr int kInternalBlockSize = 64;
	static constexpr int kMaxMidiEvents = 512;

	enum class Mode : uint8_t {
		SynthOutputOnly,
		FxStereoInOut,
	};

	struct TimedMidiEvent {
		int32_t sampleOffset{0};
		uint8_t status{0};
		uint8_t data1{0};
		uint8_t data2{0};
		uint8_t channel{0};
	};

	/// Callback invoked once per 64-sample internal 44.1 kHz chunk.
	/// - `inAudio`: 64 stereo samples at 44.1 kHz (zeroed in SynthOutputOnly mode)
	/// - `outAudio`: 64 stereo samples to populate at 44.1 kHz
	/// - `chunkEvents`: MIDI events whose scaled 44.1 kHz timestamps fall inside this 64-sample chunk
	///                  (`sampleOffset` is already relative to [0, 63])
	using InternalChunkCallback = void (*)(void* userData, std::span<const StereoSample> inAudio,
	                                       std::span<StereoSample> outAudio,
	                                       std::span<const TimedMidiEvent> chunkEvents);

	BlockResampler();
	~BlockResampler();

	BlockResampler(const BlockResampler&) = delete;
	BlockResampler& operator=(const BlockResampler&) = delete;

	void prepare(Mode mode, double hostSampleRate, int maxHostBlockSize);
	void reset() noexcept;

	/// Processes `numHostSamples` of stereo audio & optional MIDI with zero heap allocations.
	void process(const float* inLeft, const float* inRight, float* outLeft, float* outRight, int numHostSamples,
	             std::span<const TimedMidiEvent> hostMidiEvents, InternalChunkCallback callback, void* userData);

	[[nodiscard]] int getLatencySamples() const noexcept { return reportedLatencySamples_; }
	[[nodiscard]] double getHostSampleRate() const noexcept { return hostSampleRate_; }
	[[nodiscard]] bool isResampling() const noexcept { return needsResampling_; }
	[[nodiscard]] Mode getMode() const noexcept { return mode_; }

	/// Maps a host sample offset [0, numHostSamples) into internal 44.1 kHz sample offset.
	[[nodiscard]] static int64_t scaleMidiOffsetToInternal(int hostOffset, double hostSampleRate) noexcept;

private:
	void processAt44100(const float* inLeft, const float* inRight, float* outLeft, float* outRight, int numHostSamples,
	                    std::span<const TimedMidiEvent> hostMidiEvents, InternalChunkCallback callback, void* userData);
	void processResampled(const float* inLeft, const float* inRight, float* outLeft, float* outRight,
	                      int numHostSamples, std::span<const TimedMidiEvent> hostMidiEvents,
	                      InternalChunkCallback callback, void* userData);

	void pushInputRing(float l, float r) noexcept;
	void pushOutputRing(float l, float r) noexcept;
	void popOutputRing(float& l, float& r) noexcept;
	void runInternalChunk(InternalChunkCallback callback, void* userData);

	Mode mode_{Mode::SynthOutputOnly};
	double hostSampleRate_{44100.0};
	int maxHostBlockSize_{512};
	bool needsResampling_{false};
	int reportedLatencySamples_{kInternalBlockSize};

	// Preallocated ring FIFOs (power-of-two capacity, must exceed worst-case FX latency + chunking at 192 kHz)
	static constexpr std::size_t kRingCapacity = 32768;
	static constexpr std::size_t kRingMask = kRingCapacity - 1;

	std::vector<float> inRingL_;
	std::vector<float> inRingR_;
	std::size_t inWritePos_{0};
	std::size_t inReadPos_{0};
	std::size_t inCount_{0};

	std::vector<float> outRingL_;
	std::vector<float> outRingR_;
	std::size_t outWritePos_{0};
	std::size_t outReadPos_{0};
	std::size_t outCount_{0};

	// Preallocated internal 64-sample 44.1 kHz staging buffers
	alignas(64) std::array<StereoSample, kInternalBlockSize> internalIn_{};
	alignas(64) std::array<StereoSample, kInternalBlockSize> internalOut_{};

	// Preallocated r8brain-free-src resamplers & double scratch buffers
	std::unique_ptr<r8b::CDSPResampler24> downsamplerL_;
	std::unique_ptr<r8b::CDSPResampler24> downsamplerR_;
	std::unique_ptr<r8b::CDSPResampler24> upsamplerL_;
	std::unique_ptr<r8b::CDSPResampler24> upsamplerR_;
	std::vector<double> r8bInScratchL_;
	std::vector<double> r8bInScratchR_;
	std::vector<double> r8bUpInScratchL_;
	std::vector<double> r8bUpInScratchR_;
	int maxUpChunkSamples_{0};
	int upWarmupInternal_{0};
	int downLatencyHost_{0};

	// Host-sample cursor for SynthOutputOnly mode
	int64_t internalSampleCursor_{0};
	int64_t hostSampleCursor_{0};

	// Preallocated MIDI event queue for sample-accurate dispatch into 64-sample chunks
	struct ScheduledMidiEvent {
		int64_t internalSamplePos{0};
		TimedMidiEvent event{};
	};
	std::vector<ScheduledMidiEvent> scheduledMidi_;
	std::vector<TimedMidiEvent> chunkMidiScratch_;
	std::vector<TimedMidiEvent> sliceMidiScratch_;
};

} // namespace deluge::vst
