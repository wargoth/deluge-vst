#pragma once

#include "definitions.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/EngineMkI.h"
#include "dsp/dx/dx7note.h"
#include "dsp/dx/fm_core.h"
#include "dsp/reverb/reverb.hpp"
#include "dsp/stereo_sample.h"
#include "host_shim/rt_pool.h"
#include "host_shim/song_context.h"
#include "model/fx/stutterer.h"
#include "util/firmware_version.h"
#include "util/fixedpoint.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

class Sound;
class Voice;
class VoiceSample;

namespace deluge::vst {

inline constexpr std::size_t kMaxVoicesPerInstance = 32;
inline constexpr std::size_t kMaxDxVoicesPerInstance = 64;
inline constexpr std::size_t kMaxVoiceSamplesPerInstance = kMaxVoicesPerInstance * kNumSources * kMaxNumVoicesUnison;

struct TransportState {
	double sampleRate{44100.0};
	double bpm{120.0};
	double ppqPosition{0.0};
	bool hasHostPpq{false}; // false when the host gave no beat position, so ppqPosition is stale
	bool isPlaying{false};
	uint32_t timePerInternalTick{918};
	uint32_t timePerInternalTickInverse{0x80000000u / 918u};
	int64_t lastSwungTickActioned{0};

	void setBpm(double newBpm) noexcept;
};

class EngineContext {
public:
	EngineContext();
	~EngineContext();

	EngineContext(const EngineContext&) = delete;
	EngineContext& operator=(const EngineContext&) = delete;

	// --- AudioEngine state ---
	bool renderInStereo{true};
	bool bypassCulling{true};
	int32_t cpuDireness{0};
	uint32_t audioSampleTimer{0};
	uint32_t timeThereWasLastSomeReverb{0x8FFFFFFF};
	uint32_t nextVoiceState{1};
	bool mustUpdateReverbParamsBeforeNextRender{false};
	uint32_t lastSoundOrder{0};
	int32_t reverbPan{0};
	int32_t reverbSidechainVolume{0};
	int32_t reverbSidechainShape{0};
	uint32_t timeLastSideChainHit{2147483648u};
	int32_t sizeLastSideChainHit{0};
	std::vector<Sound*> sounds;

	// --- Per-instance DSP buffers (+4 trailing guard lanes for Argon/oscSync) ---
	alignas(64) std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> renderingMemory{};
	alignas(64) std::array<int32_t, 2 * SSI_TX_BUFFER_NUM_SAMPLES> reverbMemory{};
	alignas(64) int32_t spareRenderingBuffer[4][SSI_TX_BUFFER_NUM_SAMPLES + 4]{};
	alignas(64) int32_t stereoSampleTempBuffer[2 * (SSI_TX_BUFFER_NUM_SAMPLES + 4)]{};
	alignas(64) int32_t oscSyncRenderingBuffer[SSI_TX_BUFFER_NUM_SAMPLES + 4]{};
	alignas(64) q31_t soundMemory[(SSI_TX_BUFFER_NUM_SAMPLES + 4) * 2]{};
	alignas(64) int32_t dxUniBuf[DX_MAX_N]{};

	// --- Per-instance PRNG state (replaces global jcong, z, w) ---
	uint32_t jcong{380116160u};
	uint32_t z{362436069u};
	uint32_t w{521288629u};

	[[gnu::always_inline]] int32_t nextCong() noexcept {
		jcong = 69069u * jcong + 1234567u;
		return static_cast<int32_t>(jcong);
	}
	[[gnu::always_inline]] uint8_t nextRandom255() noexcept {
		return static_cast<uint8_t>(static_cast<uint32_t>(nextCong()) >> 24);
	}
	[[gnu::always_inline]] int32_t nextRandom(int32_t upperLimit) noexcept {
		return static_cast<int32_t>(static_cast<uint16_t>(static_cast<uint32_t>(nextCong()) >> 16)
		                            % (static_cast<uint32_t>(upperLimit) + 1u));
	}

	// --- Per-instance Reverb, Stutterer & DX7 Engines ---
	deluge::dsp::Reverb reverb{};
	Stutterer stutterer{};
	EngineMkI engineMkI{};
	FmCore engineModern{};

	// --- Per-instance Voice Pools ---
	FixedObjectPool<Voice> voicePool;
	FixedObjectPool<DxVoice> dxVoicePool;
	FixedObjectPool<VoiceSample> voiceSamplePool;

	// --- Transport & Song context ---
	TransportState transport{};
	SongContext song{*this};
	FirmwareVersion songFirmwareVersion{FirmwareVersion::current()};

	// --- Non-fatal error telemetry ---
	std::atomic<uint64_t> nonFatalErrorCount{0};
	void recordError() noexcept { nonFatalErrorCount.fetch_add(1, std::memory_order_relaxed); }

	void zeroGuardLanes() noexcept;
};

void initImmutableTablesOnce() noexcept;

void pushActiveContext(EngineContext* ctx) noexcept;
void popActiveContext(EngineContext* prev) noexcept;
EngineContext* tryGetActiveContext() noexcept;
EngineContext& getActiveContext();

struct ScopedEngineContext {
	explicit ScopedEngineContext(EngineContext& ctx) noexcept;
	~ScopedEngineContext() noexcept;
	ScopedEngineContext(const ScopedEngineContext&) = delete;
	ScopedEngineContext& operator=(const ScopedEngineContext&) = delete;

private:
	EngineContext* prev_{nullptr};
};

} // namespace deluge::vst
