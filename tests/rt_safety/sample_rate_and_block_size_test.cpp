#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common/block_resampler.h"
#include "common/transport_sync.h"
#include "host_shim/engine_context.h"
#include "host_shim/memory_shim.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

namespace {

struct SineTestRunner {
	double phase{0.0};
	double freqHz{440.0};

	static void synthCallback(void* userData, std::span<const StereoSample> /*inAudio*/,
	                          std::span<StereoSample> outAudio,
	                          std::span<const deluge::vst::BlockResampler::TimedMidiEvent> /*events*/) {
		auto* self = static_cast<SineTestRunner*>(userData);
		const double inc = (2.0 * std::numbers::pi * self->freqHz) / 44100.0;
		for (auto& s : outAudio) {
			const double val = 0.5 * std::sin(self->phase);
			const int32_t q = static_cast<int32_t>(std::llround(val * 2147483647.0));
			s.l = q;
			s.r = q;
			self->phase += inc;
		}
	}

	static void fxPassthroughCallback(void* /*userData*/, std::span<const StereoSample> inAudio,
	                                  std::span<StereoSample> outAudio,
	                                  std::span<const deluge::vst::BlockResampler::TimedMidiEvent> /*events*/) {
		std::copy(inAudio.begin(), inAudio.end(), outAudio.begin());
	}
};

struct SoundRenderRunner {
	deluge::vst::EngineContext* ctx{nullptr};
	Song* song{nullptr};
	deluge::vst::VstSound* sound{nullptr};
	ParamManagerForTimeline* pm{nullptr};

	static void callback(void* userData, std::span<const StereoSample> /*inAudio*/, std::span<StereoSample> outAudio,
	                     std::span<const deluge::vst::BlockResampler::TimedMidiEvent> events) {
		auto* self = static_cast<SoundRenderRunner*>(userData);
		deluge::vst::ScopedEngineContext scope(*self->ctx);
		currentSong = self->song;
		deluge::vst::ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), self->song, self->sound, nullptr,
		                                                          self->pm);

		constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
		for (const auto& ev : events) {
			const uint8_t type = ev.status & 0xF0u;
			if (type == 0x90u && ev.data2 > 0) {
				self->sound->noteOn(ms, ev.data1, zeroMpe.data(), 0, 0, 0, ev.data2, 16);
			}
			else if (type == 0x80u || (type == 0x90u && ev.data2 == 0)) {
				self->sound->noteOff(ms, ev.data1);
			}
		}

		std::fill(self->ctx->renderingMemory.begin(), self->ctx->renderingMemory.end(), StereoSample{0, 0});
		std::fill(self->ctx->reverbMemory.begin(), self->ctx->reverbMemory.end(), 0);
		auto span = std::span<StereoSample>(self->ctx->renderingMemory.data(), outAudio.size());
		self->sound->render(ms, span, self->ctx->reverbMemory.data(), 0);
		self->ctx->reverb.process(std::span<int32_t>(self->ctx->reverbMemory.data(), outAudio.size()), span);
		self->ctx->audioSampleTimer += static_cast<uint32_t>(outAudio.size());
		std::copy_n(span.begin(), outAudio.size(), outAudio.begin());
	}
};

double estimateFrequencyHz(const std::vector<float>& samples, double sampleRate, int skipStart) {
	// Zero-crossing linear-interpolated frequency estimator on steady-state portion.
	int start = std::max(1, skipStart);
	while (start < static_cast<int>(samples.size()) && std::abs(samples[static_cast<std::size_t>(start)]) < 0.05f) {
		++start;
	}
	int firstCross = -1;
	double firstFrac = 0.0;
	double lastFrac = 0.0;
	int lastCrossIdx = -1000;
	int crossings = 0;
	const int minSamplesBetweenCrossings = static_cast<int>(sampleRate / 1000.0); // >= 44 samples for 440 Hz

	for (int i = std::max(1, start); i < static_cast<int>(samples.size()); ++i) {
		const float prev = samples[static_cast<std::size_t>(i - 1)];
		const float curr = samples[static_cast<std::size_t>(i)];
		if (prev <= 0.0f && curr > 0.0f && (i - lastCrossIdx) >= minSamplesBetweenCrossings) {
			const double frac = static_cast<double>(i - 1) + static_cast<double>(-prev) / static_cast<double>(curr - prev);
			lastCrossIdx = i;
			if (firstCross < 0) {
				firstCross = i;
				firstFrac = frac;
			}
			else {
				lastFrac = frac;
				++crossings;
			}
		}
	}
	if (crossings <= 0 || lastFrac <= firstFrac) {
		return 0.0;
	}
	return (static_cast<double>(crossings) * sampleRate) / (lastFrac - firstFrac);
}

double computeGainDbAndThd(const std::vector<float>& out, double freqHz, double sampleRate, int skipStart, double& thdDb) {
	const int n = static_cast<int>(out.size()) - skipStart;
	double sumSin = 0.0;
	double sumCos = 0.0;
	double sumSq = 0.0;
	const double w = (2.0 * std::numbers::pi * freqHz) / sampleRate;

	for (int i = 0; i < n; ++i) {
		// Hann window
		const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
		const double x = static_cast<double>(out[static_cast<std::size_t>(skipStart + i)]) * win;
		sumSq += x * x;
		sumSin += x * std::sin(w * i);
		sumCos += x * std::cos(w * i);
	}

	// Coherent gain of Hann window = 0.5; input sine amplitude = 0.5
	const double meanWinSq = 0.375;
	const double inputRmsWindowed = 0.5 * std::sqrt(0.5 * meanWinSq * n);
	const double outputRmsWindowed = std::sqrt(sumSq);
	const double gainDb = 20.0 * std::log10(std::max(1e-12, outputRmsWindowed / std::max(1e-12, inputRmsWindowed)));

	// Fundamental power vs residual (THD + noise) using coherent tone projection on Hann-windowed signal
	double sumWin = 0.0;
	double sumWinSq = 0.0;
	double sumFundSq = 0.0;
	const double sumW = (2.0 * std::numbers::pi * freqHz) / sampleRate;
	for (int i = 0; i < n; ++i) {
		const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
		sumWin += win;
		sumWinSq += win * win;
	}
	const double aSin = (2.0 * sumSin) / sumWin;
	const double aCos = (2.0 * sumCos) / sumWin;
	for (int i = 0; i < n; ++i) {
		const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
		const double fund = (aSin * std::sin(sumW * i) + aCos * std::cos(sumW * i)) * win;
		sumFundSq += fund * fund;
	}
	const double errSq = [&]() {
		double s = 0.0;
		for (int i = 0; i < n; ++i) {
			const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
			const double x = static_cast<double>(out[static_cast<std::size_t>(skipStart + i)]) * win;
			const double fund = (aSin * std::sin(sumW * i) + aCos * std::cos(sumW * i)) * win;
			const double d = x - fund;
			s += d * d;
		}
		return s;
	}();
	(void)sumWinSq;
	thdDb = 10.0 * std::log10(std::max(1e-24, errSq) / std::max(1e-24, sumFundSq));
	return gainDb;
}

} // namespace

TEST_CASE("SampleRateAndBlockSizeTest: 44.1kHz bit-identical chunk invariance across random & listed block sizes",
          "[ws3][resampler]") {
	constexpr std::array<int, 12> kBlockSizes = {1, 3, 7, 16, 31, 63, 64, 65, 128, 129, 513, 2048};
	constexpr int kTotalSamples = 4096;

	auto runSynthAt44100 = [&](const std::vector<int>& chunkPlan) {
		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;

		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;
		REQUIRE(pm.setupWithPatching() == Error::NONE);
		deluge::vst::VstSound::initParams(&pm);
		sound->setupAsDefaultSynth(&pm);
		sound->sources[0].oscType = OscType::SAW;

		REQUIRE(pm.ensureExpressionParamSetExists());
		deluge::vst::ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
		pm.getPatchCableSet()->setupPatching(
		    ms->addParamCollectionAndId(pm.getPatchCableSet(), pm.getPatchCableSetSummary(), 0));
		sound->patcher.performInitialPatching(*sound, pm);
		sound->reassessRenderSkippingStatus(ms->addSoundFlags());

		deluge::vst::BlockResampler resampler;
		resampler.prepare(deluge::vst::BlockResampler::Mode::SynthOutputOnly, 44100.0, 2048);
		REQUIRE(resampler.getLatencySamples() == 64);

		SoundRenderRunner runner{ctx.get(), &song, sound.get(), &pm};
		std::vector<float> outL(kTotalSamples, 0.0f);
		std::vector<float> outR(kTotalSamples, 0.0f);

		int pos = 0;
		bool noteSent = false;
		for (int chunk : chunkPlan) {
			const int n = std::min(chunk, kTotalSamples - pos);
			if (n <= 0) {
				break;
			}
			std::array<deluge::vst::BlockResampler::TimedMidiEvent, 1> midiBuf{};
			std::span<const deluge::vst::BlockResampler::TimedMidiEvent> midiSpan;
			if (!noteSent) {
				midiBuf[0] = {0, 0x90, 60, 100, 0};
				midiSpan = midiBuf;
				noteSent = true;
			}
			resampler.process(nullptr, nullptr, outL.data() + pos, outR.data() + pos, n, midiSpan,
			                  &SoundRenderRunner::callback, &runner);
			pos += n;
		}
		sound->killAllVoices();
		sound.reset();
		currentSong = nullptr;
		return outL;
	};

	std::vector<int> fixed64Plan(kTotalSamples / 64, 64);
	const auto baseline = runSynthAt44100(fixed64Plan);

	// Check fixed odd/prime block sizes
	for (int bs : kBlockSizes) {
		std::vector<int> plan;
		for (int rem = kTotalSamples; rem > 0;) {
			const int n = std::min(bs, rem);
			plan.push_back(n);
			rem -= n;
		}
		const auto out = runSynthAt44100(plan);
		REQUIRE(out == baseline);
	}

	// Check random chunk splits [1..257]
	std::mt19937 rng(1337u);
	std::uniform_int_distribution<int> dist(1, 257);
	std::vector<int> randomPlan;
	for (int rem = kTotalSamples; rem > 0;) {
		const int n = std::min(dist(rng), rem);
		randomPlan.push_back(n);
		rem -= n;
	}
	const auto randomOut = runSynthAt44100(randomPlan);
	REQUIRE(randomOut == baseline);
}

TEST_CASE("SampleRateAndBlockSizeTest: pitch accuracy, aliasing, dry FX unity/THD, and zero RT alloc across sample rates",
          "[ws3][resampler]") {
	constexpr std::array<double, 5> kSampleRates = {44100.0, 48000.0, 88200.0, 96000.0, 192000.0};
	constexpr std::array<int, 5> kBlockSizes = {1, 7, 63, 129, 513};

	for (double sr : kSampleRates) {
		INFO("Sample rate: " << sr);

		// 1. Pitch accuracy within +/- 0.5 cents on 440 Hz tone
		{
			deluge::vst::BlockResampler resampler;
			resampler.prepare(deluge::vst::BlockResampler::Mode::SynthOutputOnly, sr, 513);

			const int totalSamples = static_cast<int>(sr * 0.5);
			std::vector<float> outL(static_cast<std::size_t>(totalSamples), 0.0f);
			std::vector<float> outR(static_cast<std::size_t>(totalSamples), 0.0f);
			SineTestRunner runner{};
			runner.freqHz = 440.0;

			deluge::vst::resetRtAllocViolationCounts();
			{
				deluge::vst::RtAllocGuard rtGuard;
				int pos = 0;
				int idx = 0;
				while (pos < totalSamples) {
					const int n = std::min(kBlockSizes[static_cast<std::size_t>(idx) % kBlockSizes.size()],
					                       totalSamples - pos);
					resampler.process(nullptr, nullptr, outL.data() + pos, outR.data() + pos, n, {},
					                  &SineTestRunner::synthCallback, &runner);
					pos += n;
					++idx;
				}
			}
			REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
			REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);

			const int skip = resampler.getLatencySamples() + 512;
			double thdDb = 0.0;
			const double gainDb = computeGainDbAndThd(outL, 440.0, sr, skip, thdDb);
			const double measuredHz = estimateFrequencyHz(outL, sr, skip);
			const double centsErr = 1200.0 * std::log2(measuredHz / 440.0);
			INFO("sr=" << sr << " gainDb=" << gainDb << " thdDb=" << thdDb << " measuredHz=" << measuredHz
			           << " centsErr=" << centsErr << " skip=" << skip << " outL[skip]=" << outL[skip]
			           << " outL[skip+1]=" << outL[skip + 1] << " outL[skip+2]=" << outL[skip + 2]);
			REQUIRE(std::abs(centsErr) < 0.5);
		}

		// 2. Dry FX unity gain (+/- 0.1 dB) and low THD (< -90 dB)
		{
			deluge::vst::BlockResampler resampler;
			resampler.prepare(deluge::vst::BlockResampler::Mode::FxStereoInOut, sr, 513);

			const int totalSamples = static_cast<int>(sr * 0.4);
			std::vector<float> inL(static_cast<std::size_t>(totalSamples), 0.0f);
			std::vector<float> inR(static_cast<std::size_t>(totalSamples), 0.0f);
			std::vector<float> outL(static_cast<std::size_t>(totalSamples), 0.0f);
			std::vector<float> outR(static_cast<std::size_t>(totalSamples), 0.0f);

			const double w = (2.0 * std::numbers::pi * 1000.0) / sr;
			for (int i = 0; i < totalSamples; ++i) {
				const float v = 0.5f * static_cast<float>(std::sin(w * i));
				inL[static_cast<std::size_t>(i)] = v;
				inR[static_cast<std::size_t>(i)] = v;
			}

			deluge::vst::resetRtAllocViolationCounts();
			{
				deluge::vst::RtAllocGuard rtGuard;
				int pos = 0;
				int idx = 0;
				while (pos < totalSamples) {
					const int n = std::min(kBlockSizes[static_cast<std::size_t>(idx) % kBlockSizes.size()],
					                       totalSamples - pos);
					resampler.process(inL.data() + pos, inR.data() + pos, outL.data() + pos, outR.data() + pos, n, {},
					                  &SineTestRunner::fxPassthroughCallback, nullptr);
					pos += n;
					++idx;
				}
			}
			REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
			REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);

			const int skip = resampler.getLatencySamples() + static_cast<int>(sr * 0.05);
			double thdDb = 0.0;
			const double gainDb = computeGainDbAndThd(outL, 1000.0, sr, skip, thdDb);
			REQUIRE(std::abs(gainDb) < 0.1);
			REQUIRE(thdDb < -90.0);
		}
	}

	// 3. Stopband aliasing < -80 dB on 10 kHz sweep at 48 / 96 / 192 kHz (upsampling from 44.1 kHz)
	for (double sr : {48000.0, 96000.0, 192000.0}) {
		INFO("Aliasing check at sample rate: " << sr);
		deluge::vst::BlockResampler resampler;
		resampler.prepare(deluge::vst::BlockResampler::Mode::SynthOutputOnly, sr, 512);

		const int totalSamples = static_cast<int>(sr * 0.4);
		std::vector<float> outL(static_cast<std::size_t>(totalSamples), 0.0f);
		std::vector<float> outR(static_cast<std::size_t>(totalSamples), 0.0f);
		SineTestRunner runner{};
		runner.freqHz = 10000.0;

		for (int pos = 0; pos < totalSamples;) {
			const int n = std::min(512, totalSamples - pos);
			resampler.process(nullptr, nullptr, outL.data() + pos, outR.data() + pos, n, {},
			                  &SineTestRunner::synthCallback, &runner);
			pos += n;
		}

		// Skip reported latency plus 60 ms of resampler FIR step-response settling before measuring steady-state THD.
		const int skip = resampler.getLatencySamples() + static_cast<int>(sr * 0.06);
		double thdAndAliasDb = 0.0;
		const double gainDb = computeGainDbAndThd(outL, 10000.0, sr, skip, thdAndAliasDb);
		REQUIRE(std::abs(gainDb) < 0.2);
		REQUIRE(thdAndAliasDb < -80.0);
	}

	// 4. MIDI event timestamp scaling into 44.1 kHz chunks
	{
		REQUIRE(deluge::vst::BlockResampler::scaleMidiOffsetToInternal(0, 48000.0) == 0);
		REQUIRE(deluge::vst::BlockResampler::scaleMidiOffsetToInternal(480, 48000.0) == 441);
		REQUIRE(deluge::vst::BlockResampler::scaleMidiOffsetToInternal(960, 96000.0) == 441);
		REQUIRE(deluge::vst::BlockResampler::scaleMidiOffsetToInternal(1920, 192000.0) == 441);

		deluge::vst::BlockResampler resampler;
		resampler.prepare(deluge::vst::BlockResampler::Mode::SynthOutputOnly, 96000.0, 512);
		std::vector<int32_t> capturedOffsets;
		struct MidiCapture {
			std::vector<int32_t>* offsets;
			int64_t chunkIndex{0};
		} cap{&capturedOffsets, 0};

		auto midiCb = [](void* ud, std::span<const StereoSample>, std::span<StereoSample> out,
		                 std::span<const deluge::vst::BlockResampler::TimedMidiEvent> events) {
			auto* c = static_cast<MidiCapture*>(ud);
			for (const auto& ev : events) {
				c->offsets->push_back(static_cast<int32_t>(c->chunkIndex * 64 + ev.sampleOffset));
			}
			std::fill(out.begin(), out.end(), StereoSample{0, 0});
			++c->chunkIndex;
		};

		std::array<float, 512> outL{};
		std::array<float, 512> outR{};
		std::array<deluge::vst::BlockResampler::TimedMidiEvent, 1> midi{{{480, 0x90, 60, 100, 0}}};
		resampler.process(nullptr, nullptr, outL.data(), outR.data(), 512, midi, midiCb, &cap);
		// Flush one more block if needed to guarantee scheduled event has dispatched
		resampler.process(nullptr, nullptr, outL.data(), outR.data(), 512, {}, midiCb, &cap);
		REQUIRE(capturedOffsets.size() == 1);
		REQUIRE(capturedOffsets[0] == 221); // round(480 * 44100 / 96000) == 221

		// Verify block 2+ MIDI event scheduling tracks host sample cursor accurately without outRing drift
		std::array<deluge::vst::BlockResampler::TimedMidiEvent, 1> midiBlock2{{{0, 0x90, 62, 100, 0}}};
		resampler.process(nullptr, nullptr, outL.data(), outR.data(), 512, midiBlock2, midiCb, &cap);
		resampler.process(nullptr, nullptr, outL.data(), outR.data(), 512, {}, midiCb, &cap);
		REQUIRE(capturedOffsets.size() == 2);
		// hostSampleCursor_ at start of block 2 == 1024 -> round(1024 * 44100 / 96000) == 470
		REQUIRE(capturedOffsets[1] == 470);
	}
}
