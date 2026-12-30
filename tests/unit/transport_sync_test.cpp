#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common/transport_sync.h"
#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "host_shim/vst_sound.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <optional>

namespace {

int findNextPeakSample(const std::vector<float>& samples, int startIdx, int endIdx, float threshold) {
	int bestIdx = -1;
	float bestVal = threshold;
	for (int i = std::max(0, startIdx); i < std::min<int>(endIdx, static_cast<int>(samples.size())); ++i) {
		const float mag = std::abs(samples[static_cast<std::size_t>(i)]);
		if (mag > bestVal) {
			bestVal = mag;
			bestIdx = i;
		}
	}
	return bestIdx;
}

double measureSyncedDelaySpacingMs(double bpm, SyncLevel fileSyncLevel) {
	auto ctx = std::make_unique<deluge::vst::EngineContext>();
	Song song(ctx->song);
	deluge::vst::ScopedEngineContext scope(*ctx);
	currentSong = &song;

	juce::AudioPlayHead::PositionInfo pos;
	pos.setBpm(bpm);
	pos.setPpqPosition(0.0);
	pos.setIsPlaying(true);
	deluge::vst::TransportSync::applyPositionInfo(&pos, ctx->transport);

	Delay delay;
	delay.prepare();
	delay.pingPong = false;
	delay.analog = false;
	delay.syncType = SYNC_TYPE_EVEN;
	// With insideWorldTickMagnitude=2 (default): internal 5 (1/8) = 11,025 samples at 120 BPM (250 ms),
	// internal 4 (1/4) = 29,400 samples at 90 BPM (666.7 ms).
	delay.syncLevel = static_cast<SyncLevel>(fileSyncLevel);

	Delay::State state{};
	state.delayFeedbackAmount = 0x40000000;
	state.analog_saturation = 8;

	constexpr int kBlockSize = 64;
	// Run 2.5 seconds so both primary warmup + 1st echo + 2nd echo are captured cleanly.
	constexpr int kTotalSamples = 110272; // multiple of 64
	std::vector<float> captured(kTotalSamples, 0.0f);

	// First prime Delay on block 0 with silence and soundIn=true, then inject impulse at block 20 (sample 1280)
	// after primaryBuffer has swapped or wait until primaryBuffer is active before injecting impulse!
	bool impulseSent = false;
	int impulseSampleIdx = -1;
	for (int posSample = 0; posSample < kTotalSamples; posSample += kBlockSize) {
		std::array<StereoSample, kBlockSize> buf{};
		if (!impulseSent && delay.primaryBuffer.isActive()) {
			buf[0].l = 0x3FFFFFFF;
			buf[0].r = 0x3FFFFFFF;
			impulseSent = true;
			impulseSampleIdx = posSample;
		}
		state.userDelayRate = paramNeutralValues[deluge::modulation::params::GLOBAL_DELAY_RATE];
		delay.setupWorkingState(state, ctx->transport.timePerInternalTickInverse, true);
		delay.process(buf, state);
		for (int i = 0; i < kBlockSize; ++i) {
			captured[static_cast<std::size_t>(posSample + i)] = static_cast<float>(buf[i].l) / 2147483648.0f;
		}
	}

	REQUIRE(impulseSampleIdx >= 0);
	const int echoIdx = findNextPeakSample(captured, impulseSampleIdx + 1000, kTotalSamples - 100, 0.01f);
	REQUIRE(echoIdx > impulseSampleIdx);

	currentSong = nullptr;
	return (static_cast<double>(echoIdx - impulseSampleIdx) / 44100.0) * 1000.0;
}

} // namespace

TEST_CASE("TransportSyncTest: BPM fallback, synced Delay echo spacing, and synced LFO rate tracking",
          "[ws3][transport]") {
	// Fallback BPM = 120.0 when PositionInfo is null or invalid
	{
		deluge::vst::TransportState state;
		deluge::vst::TransportSync::applyPositionInfo(nullptr, state);
		REQUIRE(state.bpm == Catch::Approx(120.0));
		REQUIRE_FALSE(state.isPlaying);

		juce::AudioPlayHead::PositionInfo badPos;
		badPos.setBpm(-10.0);
		deluge::vst::TransportSync::applyPositionInfo(&badPos, state);
		REQUIRE(state.bpm == Catch::Approx(120.0));
	}

	// Synced Delay echo spacing at 120 BPM (1/8 = 250 ms +/- 2 ms)
	{
		const double ms120 = measureSyncedDelaySpacingMs(120.0, SYNC_LEVEL_16TH);
		REQUIRE(std::abs(ms120 - 250.0) <= 2.0);
	}

	// Synced Delay echo spacing at 90 BPM (1/4 = 666.7 ms +/- 2 ms)
	{
		const double ms90 = measureSyncedDelaySpacingMs(90.0, SYNC_LEVEL_8TH);
		REQUIRE(std::abs(ms90 - 666.6667) <= 2.0);
	}

	// Synced LFO rate tracking at 120 BPM vs 180 BPM
	{
		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;

		auto sound = std::make_unique<deluge::vst::VstSound>();
		sound->lfoConfig[LFO1_ID].waveType = LFOType::SAW;
		sound->lfoConfig[LFO1_ID].syncLevel = SYNC_LEVEL_8TH;
		sound->lfoConfig[LFO1_ID].syncType = SYNC_TYPE_EVEN;

		juce::AudioPlayHead::PositionInfo pos;
		pos.setIsPlaying(true);

		pos.setBpm(120.0);
		deluge::vst::TransportSync::applyPositionInfo(&pos, ctx->transport);
		const uint32_t inc120 = sound->getSyncedLFOPhaseIncrement(sound->lfoConfig[LFO1_ID]);

		pos.setBpm(180.0);
		deluge::vst::TransportSync::applyPositionInfo(&pos, ctx->transport);
		const uint32_t inc180 = sound->getSyncedLFOPhaseIncrement(sound->lfoConfig[LFO1_ID]);

		// 180 BPM is 1.5x faster than 120 BPM
		const double ratio = static_cast<double>(inc180) / static_cast<double>(inc120);
		REQUIRE(ratio == Catch::Approx(1.5).margin(0.01));

		sound.reset();
		currentSong = nullptr;
	}
}

TEST_CASE("TransportSyncTest: resyncChunkPosition reports starts, stops and jumps but not steady playback",
          "[ws3][transport][sidechain_sync]") {
	using namespace deluge::vst;
	constexpr double kBlockBeats = 0.01;
	TransportState state;
	double chunkPpq = 0.0;
	bool wasPlaying = false;
	const auto step = [&](bool playing, std::optional<double> ppq) {
		juce::AudioPlayHead::PositionInfo info;
		info.setBpm(120.0);
		info.setIsPlaying(playing);
		if (ppq.has_value()) {
			info.setPpqPosition(*ppq);
		}
		TransportSync::applyPositionInfo(&info, state);
		const bool resync = TransportSync::resyncChunkPosition(state, chunkPpq, wasPlaying);
		if (playing) {
			chunkPpq += kBlockBeats;
		}
		return resync;
	};

	REQUIRE(step(false, 0.0));
	REQUIRE(step(true, 4.0));
	REQUIRE(chunkPpq == 4.0 + kBlockBeats);
	for (int i = 1; i <= 100; ++i) {
		REQUIRE_FALSE(step(true, 4.0 + i * kBlockBeats));
	}
	REQUIRE(step(true, 4.0)); // loop
	REQUIRE(step(true, 8.0)); // seek
	REQUIRE(step(false, 8.0));

	// A host that plays without reporting a beat position: one start, then free-running.
	REQUIRE(step(true, std::nullopt));
	const double start = chunkPpq;
	for (int i = 1; i <= 100; ++i) {
		REQUIRE_FALSE(step(true, std::nullopt));
	}
	REQUIRE(chunkPpq > start + 0.9);
}
