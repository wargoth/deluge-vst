#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "host_shim/memory_shim.h"
#include "plugins/deluge_fx/FxProcessor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <utility>
#include <vector>

namespace {

void processSineThroughFxAmp(deluge::vst::FxProcessor& fx, double freqHz, double sampleRate, int totalSamples,
                               int blockSize, float amplitude, std::vector<float>& outL, std::vector<float>& outR,
                               const juce::MidiBuffer* midiOnBlock0 = nullptr) {
	outL.assign(static_cast<std::size_t>(totalSamples), 0.0f);
	outR.assign(static_cast<std::size_t>(totalSamples), 0.0f);
	juce::AudioBuffer<float> buf(2, blockSize);
	const double w = (2.0 * std::numbers::pi * freqHz) / sampleRate;

	int pos = 0;
	int blockIdx = 0;
	while (pos < totalSamples) {
		const int n = std::min(blockSize, totalSamples - pos);
		buf.setSize(2, n, false, false, true);
		for (int i = 0; i < n; ++i) {
			const float v = amplitude * static_cast<float>(std::sin(w * static_cast<double>(pos + i)));
			buf.setSample(0, i, v);
			buf.setSample(1, i, v);
		}
		juce::MidiBuffer midi;
		if (blockIdx == 0 && midiOnBlock0 != nullptr) {
			midi.addEvents(*midiOnBlock0, 0, n, 0);
		}
		fx.processBlock(buf, midi);
		for (int i = 0; i < n; ++i) {
			REQUIRE(std::isfinite(buf.getSample(0, i)));
			REQUIRE(std::isfinite(buf.getSample(1, i)));
			outL[static_cast<std::size_t>(pos + i)] = buf.getSample(0, i);
			outR[static_cast<std::size_t>(pos + i)] = buf.getSample(1, i);
		}
		pos += n;
		++blockIdx;
	}
}

void processSineThroughFx(deluge::vst::FxProcessor& fx, double freqHz, double sampleRate, int totalSamples,
                          int blockSize, std::vector<float>& outL, std::vector<float>& outR,
                          const juce::MidiBuffer* midiOnBlock0 = nullptr) {
	processSineThroughFxAmp(fx, freqHz, sampleRate, totalSamples, blockSize, 0.4f, outL, outR, midiOnBlock0);
}

double measureGainDbAndThd(const std::vector<float>& out, double amplitude, double freqHz, double sampleRate,
                           int skipStart, double& thdDb) {
	const int n = static_cast<int>(out.size()) - skipStart;
	double sumSin = 0.0;
	double sumCos = 0.0;
	double sumSq = 0.0;
	double sumWin = 0.0;
	const double w = (2.0 * std::numbers::pi * freqHz) / sampleRate;

	for (int i = 0; i < n; ++i) {
		const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
		const double x = static_cast<double>(out[static_cast<std::size_t>(skipStart + i)]) * win;
		sumSq += x * x;
		sumWin += win;
		sumSin += x * std::sin(w * i);
		sumCos += x * std::cos(w * i);
	}
	const double meanWinSq = 0.375;
	const double inRmsWin = amplitude * std::sqrt(0.5 * meanWinSq * n);
	const double outRmsWin = std::sqrt(sumSq);
	const double gainDb = 20.0 * std::log10(std::max(1e-12, outRmsWin / std::max(1e-12, inRmsWin)));

	const double aSin = (2.0 * sumSin) / sumWin;
	const double aCos = (2.0 * sumCos) / sumWin;
	double fundSq = 0.0;
	double errSq = 0.0;
	for (int i = 0; i < n; ++i) {
		const double win = 0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * i) / (n - 1)));
		const double x = static_cast<double>(out[static_cast<std::size_t>(skipStart + i)]) * win;
		const double fund = (aSin * std::sin(w * i) + aCos * std::cos(w * i)) * win;
		fundSq += fund * fund;
		const double d = x - fund;
		errSq += d * d;
	}
	thdDb = 10.0 * std::log10(std::max(1e-24, errSq) / std::max(1e-24, fundSq));
	return gainDb;
}

double computeRmsRange(const std::vector<float>& buf, int start, int end) {
	double s = 0.0;
	const int count = std::max(1, end - start);
	for (int i = start; i < end; ++i) {
		const double v = buf[static_cast<std::size_t>(i)];
		s += v * v;
	}
	return std::sqrt(s / static_cast<double>(count));
}

void setParamNorm(deluge::vst::FxProcessor& fx, const char* id, float normVal) {
	auto* p = fx.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(normVal);
}

void setParamDenorm(deluge::vst::FxProcessor& fx, const char* id, float denormVal) {
	auto* p = fx.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(p->convertTo0to1(denormVal));
}

} // namespace

TEST_CASE("FxProcessingTest: dry unity gain, THD, all FX stages, state round-trip, and 0 RT allocations",
          "[ws5][fx]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	// 1. Neutral / Dry unity gain (+/- 0.1 dB) and THD < -90 dB
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);

		std::vector<float> outL, outR;
		processSineThroughFx(fx, 1000.0, 44100.0, 16384, 64, outL, outR);
		double thdDb = 0.0;
		const double gainDb = measureGainDbAndThd(outL, 0.4, 1000.0, 44100.0, fx.getLatencySamples() + 1024, thdDb);
		REQUIRE(std::abs(gainDb) < 0.1);
		REQUIRE(thdDb < -90.0);
		fx.releaseResources();
	}

	// 2. LPF & HPF spectral attenuation
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "lpf_freq", 0.25f);
		std::vector<float> outLowL, outLowR, outHighL, outHighR;
		processSineThroughFx(fx, 120.0, 44100.0, 8192, 64, outLowL, outLowR);
		processSineThroughFx(fx, 9000.0, 44100.0, 8192, 64, outHighL, outHighR);
		const double rmsLow = computeRmsRange(outLowL, 2048, 8192);
		const double rmsHigh = computeRmsRange(outHighL, 2048, 8192);
		REQUIRE(rmsLow > rmsHigh * 4.0);

		// Now test HPF cutting 100 Hz relative to 6000 Hz
		fx.resetToNeutral();
		fx.flushPendingPresetForTesting();
		setParamNorm(fx, "hpf_freq", 0.72f);
		processSineThroughFx(fx, 80.0, 44100.0, 8192, 64, outLowL, outLowR);
		processSineThroughFx(fx, 6000.0, 44100.0, 8192, 64, outHighL, outHighR);
		REQUIRE(computeRmsRange(outHighL, 2048, 8192) > computeRmsRange(outLowL, 2048, 8192) * 3.0);
		fx.releaseResources();
	}

	// 3. Wavefold, Clipping Saturation, SRR & Bitcrusher generate harmonic distortion
	{
		for (const char* stage : {"wavefold", "clipping", "srr", "bitcrush"}) {
			INFO("Dirt stage: " << stage);
			deluge::vst::FxProcessor fx;
			fx.prepareToPlay(44100.0, 64);
			if (std::string(stage) == "clipping") {
				setParamDenorm(fx, "clipping", 10.0f);
			}
			else {
				setParamNorm(fx, stage, 0.75f);
			}
			std::vector<float> outL, outR;
			processSineThroughFx(fx, 440.0, 44100.0, 8192, 64, outL, outR);
			double thdDb = -200.0;
			(void)measureGainDbAndThd(outL, 0.4, 440.0, 44100.0, 1024, thdDb);
			REQUIRE(thdDb > -60.0);
			fx.releaseResources();
		}
	}

	// 4. All 7 non-NONE ModFX modes (including Grain) alter signal cleanly with 0 RT allocations
	{
		std::vector<float> dryRefL, dryRefR;
		{
			deluge::vst::FxProcessor dryFx;
			dryFx.prepareToPlay(44100.0, 64);
			processSineThroughFx(dryFx, 440.0, 44100.0, 40960, 64, dryRefL, dryRefR);
			dryFx.releaseResources();
		}

		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);

		std::vector<float> outL, outR;
		outL.reserve(40960);
		outR.reserve(40960);
		juce::AudioBuffer<float> buf(2, 64);

		deluge::vst::resetRtAllocViolationCounts();
		{
			deluge::vst::RtAllocGuard rtGuard;
			for (int m = 1; m <= 7; ++m) {
				setParamDenorm(fx, "modfx_type", static_cast<float>(m));
				setParamNorm(fx, "modfx_depth", 0.75f);
				setParamNorm(fx, "modfx_rate", 0.6f);
				setParamNorm(fx, "modfx_feedback", 0.55f);
				setParamNorm(fx, "modfx_offset", 0.5f);

				// Grain needs >= 32768 samples before bufferFull triggers grains
				const int len = (m == 7) ? 40960 : 4096;
				outL.assign(static_cast<std::size_t>(len), 0.0f);
				outR.assign(static_cast<std::size_t>(len), 0.0f);
				const double w = (2.0 * std::numbers::pi * 440.0) / 44100.0;
				const int blocks = len / 64;
				for (int b = 0; b < blocks; ++b) {
					for (int i = 0; i < 64; ++i) {
						const float v = 0.4f * static_cast<float>(std::sin(w * static_cast<double>(b * 64 + i)));
						buf.setSample(0, i, v);
						buf.setSample(1, i, v);
					}
					juce::MidiBuffer midi;
					fx.processBlock(buf, midi);
					for (int i = 0; i < 64; ++i) {
						outL[static_cast<std::size_t>(b * 64 + i)] = buf.getSample(0, i);
						outR[static_cast<std::size_t>(b * 64 + i)] = buf.getSample(1, i);
					}
				}
				REQUIRE(computeRmsRange(outL, len - 2048, len) > 0.01);

				double diffSq = 0.0;
				const int start = len - 2048;
				for (int i = 0; i < 2048; ++i) {
					const double d = static_cast<double>(outL[static_cast<std::size_t>(start + i)])
					                 - static_cast<double>(dryRefL[static_cast<std::size_t>(start + i)]);
					diffSq += d * d;
				}
				const double rmsDiff = std::sqrt(diffSq / 2048.0);
				REQUIRE(rmsDiff > 0.005);
			}
		}
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		fx.releaseResources();
	}

	// 4b. Grain + Reverb sends feed reverb tail (both direct send and backdoor send preserved)
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "modfx_type", 7.0f); // GRAIN
		setParamNorm(fx, "modfx_depth", 0.8f);
		setParamNorm(fx, "modfx_rate", 0.6f);
		setParamNorm(fx, "modfx_feedback", 0.5f);
		setParamNorm(fx, "reverb_amount", 0.6f);
		setParamNorm(fx, "reverb_room", 0.85f);

		std::vector<float> outL, outR;
		processSineThroughFx(fx, 440.0, 44100.0, 40960, 64, outL, outR);
		// Feed silence after grain buildup and verify decaying reverb tail stays audible
		juce::AudioBuffer<float> tailBuf(2, 64);
		double tailSq = 0.0;
		for (int b = 0; b < 64; ++b) {
			tailBuf.clear();
			juce::MidiBuffer midi;
			fx.processBlock(tailBuf, midi);
			for (int i = 0; i < 64; ++i) {
				tailSq += tailBuf.getSample(0, i) * tailBuf.getSample(0, i);
			}
		}
		REQUIRE(std::sqrt(tailSq / (64.0 * 64.0)) > 0.002);
		fx.releaseResources();
	}

	// 5. Delay echo & Ping-Pong L/R alternation
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "delay_amount", 0.75f);
		setParamNorm(fx, "delay_rate", 0.65f);
		setParamDenorm(fx, "delay_pingpong", 1.0f);

		juce::AudioBuffer<float> buf(2, 64);
		std::vector<float> echoL, echoR;
		for (int b = 0; b < 450; ++b) {
			buf.clear();
			if (b == 4) {
				for (int i = 0; i < 64; ++i) {
					buf.setSample(0, i, 0.6f);
					buf.setSample(1, i, 0.6f);
				}
			}
			juce::MidiBuffer midi;
			fx.processBlock(buf, midi);
			for (int i = 0; i < 64; ++i) {
				echoL.push_back(buf.getSample(0, i));
				echoR.push_back(buf.getSample(1, i));
			}
		}
		// After input pulse ends (~sample 400), echo tail must be audible and L != R in ping-pong mode
		const double tailRmsL = computeRmsRange(echoL, 600, static_cast<int>(echoL.size()));
		const double tailRmsR = computeRmsRange(echoR, 600, static_cast<int>(echoR.size()));
		REQUIRE(tailRmsL > 0.005);
		REQUIRE(tailRmsR > 0.005);
		REQUIRE(echoL != echoR);
		fx.releaseResources();
	}

	// 6. Stutter capture/loop
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "stutter_rate", 0.6f);

		juce::AudioBuffer<float> buf(2, 64);
		// Feed tone while triggering stutter, then feed silence and confirm stutter keeps playing loop
		setParamDenorm(fx, "stutter_trig", 1.0f);
		for (int b = 0; b < 120; ++b) {
			for (int i = 0; i < 64; ++i) {
				const float v = (b < 80) ? 0.5f * std::sin(0.1f * static_cast<float>(b * 64 + i)) : 0.0f;
				buf.setSample(0, i, v);
				buf.setSample(1, i, v);
			}
			juce::MidiBuffer midi;
			fx.processBlock(buf, midi);
		}
		double silentInputStutterRms = 0.0;
		for (int b = 0; b < 16; ++b) {
			buf.clear();
			juce::MidiBuffer midi;
			fx.processBlock(buf, midi);
			for (int i = 0; i < 64; ++i) {
				silentInputStutterRms += buf.getSample(0, i) * buf.getSample(0, i);
			}
		}
		silentInputStutterRms = std::sqrt(silentInputStutterRms / (16.0 * 64.0));
		REQUIRE(silentInputStutterRms > 0.01);
		fx.releaseResources();
	}

	// 7. All 3 Reverb models produce distinct decaying tails with 0 RT allocations
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "reverb_amount", 0.8f);
		setParamNorm(fx, "reverb_room", 0.85f);

		deluge::vst::resetRtAllocViolationCounts();
		{
			deluge::vst::RtAllocGuard rtGuard;
			for (int rModel = 0; rModel < 3; ++rModel) {
				setParamDenorm(fx, "reverb_model", static_cast<float>(rModel));
				juce::AudioBuffer<float> buf(2, 64);
				double tailSq = 0.0;
				for (int b = 0; b < 80; ++b) {
					buf.clear();
					if (b == 1) {
						for (int i = 0; i < 64; ++i) {
							buf.setSample(0, i, 0.7f);
							buf.setSample(1, i, 0.7f);
						}
					}
					juce::MidiBuffer midi;
					fx.processBlock(buf, midi);
					if (b >= 20) {
						for (int i = 0; i < 64; ++i) {
							tailSq += buf.getSample(0, i) * buf.getSample(0, i);
						}
					}
				}
				REQUIRE(std::sqrt(tailSq / (60.0 * 64.0)) > 0.002);
			}
		}
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		fx.releaseResources();
	}

	// 8. Compressor Gain Reduction + internal sidechain HPF + MIDI SideChain ducking + State round-trip
	{
		std::vector<float> outLowHpfL, outLowHpfR, outHighHpfL, outHighHpfR;
		// High internal sidechain HPF (~104 Hz) attenuates 40 Hz sub-bass in the detector.
		// Measure peak GR over the transient/settling window and compare output RMS: with HPF engaged,
		// detector attenuation yields less gain reduction and higher 40 Hz output level.
		deluge::vst::FxProcessor fxLow;
		fxLow.prepareToPlay(44100.0, 64);
		setParamNorm(fxLow, "comp_thresh", 0.35f);
		setParamNorm(fxLow, "comp_ratio", 0.8f);
		setParamNorm(fxLow, "comp_attack", 0.5f);
		setParamNorm(fxLow, "comp_hpf", 0.0f);
		processSineThroughFx(fxLow, 40.0, 44100.0, 5120, 64, outLowHpfL, outLowHpfR);
		const float grLowHpf = fxLow.getCompressorGrDb();
		fxLow.releaseResources();

		deluge::vst::FxProcessor fxHigh;
		fxHigh.prepareToPlay(44100.0, 64);
		setParamNorm(fxHigh, "comp_thresh", 0.35f);
		setParamNorm(fxHigh, "comp_ratio", 0.8f);
		setParamNorm(fxHigh, "comp_attack", 0.5f);
		setParamNorm(fxHigh, "comp_hpf", 1.0f);
		processSineThroughFx(fxHigh, 40.0, 44100.0, 5120, 64, outHighHpfL, outHighHpfR);
		const float grHighHpf = fxHigh.getCompressorGrDb();
		fxHigh.releaseResources();
		REQUIRE(grLowHpf > 1.0f);
		REQUIRE(grLowHpf >= grHighHpf);
		REQUIRE(computeRmsRange(outHighHpfL, 1024, 5120) > computeRmsRange(outLowHpfL, 1024, 5120) * 1.05);

		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);

		// SideChain MIDI trigger ducking
		fx.resetToNeutral();
		fx.flushPendingPresetForTesting();
		setParamNorm(fx, "sidechain_duck", 0.9f);
		setParamDenorm(fx, "sidechain_midi_trig", 1.0f);

		juce::MidiBuffer duckMidi;
		duckMidi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<uint8_t>(127)), 0);
		std::vector<float> duckL, duckR;
		processSineThroughFx(fx, 440.0, 44100.0, 4096, 64, duckL, duckR, &duckMidi);
		// Early samples right after MIDI hit should be ducked compared to input amplitude 0.4
		const double earlyRms = computeRmsRange(duckL, 128, 768);
		REQUIRE(earlyRms < 0.25);

		// State round-trip
		setParamNorm(fx, "lpf_freq", 0.4f);
		juce::MemoryBlock state;
		fx.getStateInformation(state);
		fx.releaseResources();

		deluge::vst::FxProcessor fx2;
		fx2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		fx2.prepareToPlay(44100.0, 64);
		REQUIRE(fx2.getApvts().getRawParameterValue("lpf_freq")->load() == Catch::Approx(0.4f).margin(0.01f));
		REQUIRE(fx2.getApvts().getRawParameterValue("sidechain_duck")->load() == Catch::Approx(0.9f).margin(0.01f));
		fx2.releaseResources();
	}

	// 9. Large host block > maxHostBlockSize + Wavefold + Sidechain sync type (Triplet/Dotted)
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(48000.0, 256); // maxHostBlockSize_ = 256
		setParamNorm(fx, "wavefold", 0.5f);
		setParamNorm(fx, "sidechain_duck", 0.8f);
		setParamDenorm(fx, "sidechain_sync", 3.0f);
		setParamDenorm(fx, "sidechain_sync_type", 1.0f); // Triplet

		// Feed a 1024-sample host block (> 256 maxHostBlockSize) with MIDI note-on at sample 900
		juce::AudioBuffer<float> bigBuf(2, 1024);
		for (int i = 0; i < 1024; ++i) {
			const float v = 0.35f * std::sin(0.05f * static_cast<float>(i));
			bigBuf.setSample(0, i, v);
			bigBuf.setSample(1, i, v);
		}
		juce::MidiBuffer bigMidi;
		bigMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 900);
		fx.processBlock(bigBuf, bigMidi);
		for (int i = 0; i < 1024; ++i) {
			REQUIRE(std::isfinite(bigBuf.getSample(0, i)));
			REQUIRE(std::isfinite(bigBuf.getSample(1, i)));
		}
		fx.releaseResources();
	}

	// 10. Sidechain chunkPpqAccumulator_ advances even when sidechain_duck is 0
	{
		struct FixedPlayHead final : juce::AudioPlayHead {
			double ppq{0.0};
			juce::Optional<PositionInfo> getPosition() const override {
				PositionInfo info;
				info.setBpm(120.0);
				info.setPpqPosition(ppq);
				info.setIsPlaying(true);
				return info;
			}
		};

		deluge::vst::FxProcessor fx;
		FixedPlayHead playHead;
		fx.setPlayHead(&playHead);
		fx.prepareToPlay(44100.0, 256);
		setParamDenorm(fx, "sidechain_sync", 4.0f); // 1/4 note -> 1 beat period
		setParamNorm(fx, "sidechain_duck", 0.0f);

		juce::AudioBuffer<float> buf(2, 1024);
		for (int i = 0; i < 1024; ++i) {
			buf.setSample(0, i, 0.5f);
			buf.setSample(1, i, 0.5f);
		}
		juce::MidiBuffer emptyMidi;
		playHead.ppq = 0.0;
		fx.processBlock(buf, emptyMidi);
		// Verify chunkPpqAccumulator_ advanced across all internal chunks of the 1024-sample block even with duck == 0
		// 16 chunks * 64 samples / 44100 * 2.0 beats/sec = ~0.04644 beats (> 0.04)
		REQUIRE(fx.getChunkPpqAccumulatorForTesting() > 0.04);

		setParamNorm(fx, "sidechain_duck", 0.9f);
		playHead.ppq = 0.495;
		for (int i = 0; i < 1024; ++i) {
			buf.setSample(0, i, 0.5f);
			buf.setSample(1, i, 0.5f);
		}
		fx.processBlock(buf, emptyMidi);
		REQUIRE(buf.getSample(0, 1023) < 0.45f);
		fx.releaseResources();
	}
}

TEST_CASE("FxProcessingTest: normal DAW-level headroom without overdrive, collapse, or wraparound",
          "[ws5][fx][headroom]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	auto measurePeakDb = [](const std::vector<float>& buf, int start) {
		float peak = 0.0f;
		for (std::size_t i = static_cast<std::size_t>(start); i < buf.size(); ++i) {
			peak = std::max(peak, std::abs(buf[i]));
		}
		const double peakDb = 20.0 * std::log10(std::max(1e-12, static_cast<double>(peak)));
		return std::pair<float, double>{peak, peakDb};
	};

	// 1. 24dB Drive LPF open (lpf_freq=1.0, lpf_res=0.0) on -12 dBFS (0.25 peak) 440 Hz sine
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "lpf_mode", 2.0f); // "24dB Drive"
		setParamNorm(fx, "lpf_freq", 1.0f);
		setParamNorm(fx, "lpf_res", 0.0f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 440.0, 44100.0, 16384, 64, 0.25f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		double thdDb = 0.0;
		const double gainDb = measureGainDbAndThd(outL, 0.25, 440.0, 44100.0, 4096, thdDb);
		std::cout << "[HEADROOM_BASELINE][FX] 24dB_Drive(-12dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS) gainDb=" << gainDb << " thdDb=" << thdDb << "\n";
		CHECK(peakDb >= -18.0);
		CHECK(peakDb <= -8.0);
		CHECK(thdDb < -20.0);
		fx.releaseResources();
	}

	// 2. Clipping = 1 (minimum saturation) on -12 dBFS (0.25 peak) 440 Hz sine
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "clipping", 1.0f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 440.0, 44100.0, 16384, 64, 0.25f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		double thdDb = 0.0;
		const double gainDb = measureGainDbAndThd(outL, 0.25, 440.0, 44100.0, 4096, thdDb);
		std::cout << "[HEADROOM_BASELINE][FX] Clipping_1(-12dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS) gainDb=" << gainDb << " thdDb=" << thdDb << "\n";
		CHECK(std::abs(gainDb) <= 3.0);
		CHECK(thdDb < -20.0);
		fx.releaseResources();
	}

	// 3. RMSFeedbackCompressor (comp_thresh=0.02, comp_ratio=0.5) on -12 dBFS (0.25 peak) 440 Hz sine
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "comp_thresh", 0.02f);
		setParamNorm(fx, "comp_ratio", 0.5f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 440.0, 44100.0, 16384, 64, 0.25f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		double thdDb = 0.0;
		const double gainDb = measureGainDbAndThd(outL, 0.25, 440.0, 44100.0, 4096, thdDb);
		const float grDb = fx.getCompressorGrDb();
		std::cout << "[HEADROOM_BASELINE][FX] Comp_thresh0.02(-12dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS) gainDb=" << gainDb << " grDb=" << grDb << " thdDb=" << thdDb << "\n";
		CHECK(std::abs(gainDb) <= 3.0);
		CHECK(grDb < 1.0f);
		fx.releaseResources();
	}

	// 4. 2-Band EQ Bass boost (bass=+0.5, output_trim=-6.0 dB) on -6 dBFS (0.5 peak) 100 Hz sine
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "bass", 0.5f); // bipolar [-1, 1] -> +0.5
		setParamDenorm(fx, "output_trim", -6.0f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 100.0, 44100.0, 16384, 64, 0.5f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		double thdDb = 0.0;
		const double gainDb = measureGainDbAndThd(outL, 0.5, 100.0, 44100.0, 4096, thdDb);
		std::cout << "[HEADROOM_BASELINE][FX] EQ_Bass+0.5_Out-6dB(-6dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS) gainDb=" << gainDb << " thdDb=" << thdDb << "\n";
		CHECK(peak >= 0.4f);
		CHECK(peak <= 0.8f);
		CHECK(thdDb < -50.0);
		fx.releaseResources();
	}

	// 5. Wavefold = 0.3 on -6 dBFS (0.5 peak) 440 Hz sine
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamNorm(fx, "wavefold", 0.3f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 440.0, 44100.0, 16384, 64, 0.5f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		const double rms = computeRmsRange(outL, 4096, 16384);
		std::cout << "[HEADROOM_BASELINE][FX] Wavefold_0.3(-6dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS) rms=" << rms << "\n";
		CHECK(rms > 0.05);
		fx.releaseResources();
	}

	// 6. Analog Delay (delay_analog=1, delay_amount=0.5, delay_rate=0.65) on -12 dBFS (0.25 peak) 440 Hz burst
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "delay_analog", 1.0f);
		setParamNorm(fx, "delay_amount", 0.5f);
		setParamNorm(fx, "delay_rate", 0.65f);

		juce::AudioBuffer<float> buf(2, 64);
		std::vector<float> echoL;
		echoL.reserve(450 * 64);
		const double w = (2.0 * std::numbers::pi * 440.0) / 44100.0;
		for (int b = 0; b < 450; ++b) {
			buf.clear();
			if (b >= 4 && b < 20) {
				for (int i = 0; i < 64; ++i) {
					const float v = 0.25f * static_cast<float>(std::sin(w * static_cast<double>(b * 64 + i)));
					buf.setSample(0, i, v);
					buf.setSample(1, i, v);
				}
			}
			juce::MidiBuffer midi;
			fx.processBlock(buf, midi);
			for (int i = 0; i < 64; ++i) {
				REQUIRE(std::isfinite(buf.getSample(0, i)));
				echoL.push_back(buf.getSample(0, i));
			}
		}
		const auto [echoPeak, echoPeakDb] = measurePeakDb(echoL, 2000);
		const double echoRms = computeRmsRange(echoL, 2000, static_cast<int>(echoL.size()));
		std::cout << "[HEADROOM_BASELINE][FX] AnalogDelay(-12dBFS) echoPeak=" << echoPeak << " (" << echoPeakDb
		          << " dBFS) echoRms=" << echoRms << "\n";
		CHECK(echoRms > 0.02);
		fx.releaseResources();
	}

	// 7. Mutable Reverb (reverb_amount=0.5, reverb_room=0.7) on -6 dBFS (0.5 peak) 440 Hz tone
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "reverb_model", 1.0f); // Mutable
		setParamNorm(fx, "reverb_amount", 0.5f);
		setParamNorm(fx, "reverb_room", 0.7f);

		std::vector<float> outL, outR;
		processSineThroughFxAmp(fx, 440.0, 44100.0, 16384, 64, 0.5f, outL, outR);
		const auto [peak, peakDb] = measurePeakDb(outL, 4096);
		std::cout << "[HEADROOM_BASELINE][FX] MutableReverb(-6dBFS) peak=" << peak << " (" << peakDb
		          << " dBFS)\n";
		CHECK(peak < 0.99f);
		fx.releaseResources();
	}
}

TEST_CASE("FxProcessingTest: 10-stage active mask telemetry, sidechainDuckGain, and masterBypass reset",
          "[ws3][ws5][fx][telemetry]") {
	deluge::vst::FxProcessor fx;
	fx.prepareToPlay(44100.0, 64);

	juce::AudioBuffer<float> audio(2, 64);
	juce::MidiBuffer empty;
	for (int i = 0; i < 64; ++i) {
		audio.setSample(0, i, 0.3f * std::sin(0.1f * static_cast<float>(i)));
		audio.setSample(1, i, 0.3f * std::sin(0.1f * static_cast<float>(i)));
	}
	fx.processBlock(audio, empty);
	REQUIRE(fx.getStageActiveMask() == 0u);
	REQUIRE(fx.getSidechainDuckGain() == Catch::Approx(1.0f));

	// Activate all 10 hardware stages
	setParamNorm(fx, "lpf_freq", 0.35f);
	setParamNorm(fx, "wavefold", 0.25f);
	setParamNorm(fx, "srr", 0.35f);
	setParamDenorm(fx, "modfx_type", 2.0f);
	setParamDenorm(fx, "bass", 0.4f);
	setParamNorm(fx, "delay_amount", 0.4f);
	setParamDenorm(fx, "stutter_trig", 1.0f);
	setParamNorm(fx, "reverb_amount", 0.3f);
	setParamNorm(fx, "comp_thresh", 0.6f);
	setParamNorm(fx, "sidechain_duck", 0.7f);
	setParamDenorm(fx, "sidechain_midi_trig", 1.0f);

	juce::MidiBuffer scMidi;
	scMidi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<uint8_t>(127)), 0);
	for (int b = 0; b < 6; ++b) {
		for (int i = 0; i < 64; ++i) {
			audio.setSample(0, i, 0.5f * std::sin(0.15f * static_cast<float>(i)));
			audio.setSample(1, i, 0.5f * std::sin(0.15f * static_cast<float>(i)));
		}
		fx.processBlock(audio, b == 0 ? scMidi : empty);
	}
	REQUIRE(fx.getStageActiveMask() == 0x03FFu);
	REQUIRE(fx.getSidechainDuckGain() < 1.0f);

	// Master bypass early-return resets stage mask, duckGain, and compGrDb
	setParamDenorm(fx, "master_bypass", 1.0f);
	fx.processBlock(audio, empty);
	REQUIRE(fx.getStageActiveMask() == 0u);
	REQUIRE(fx.getSidechainDuckGain() == Catch::Approx(1.0f));
	REQUIRE(fx.getCompressorGrDb() == Catch::Approx(0.0f));
	fx.releaseResources();
}

TEST_CASE("FxProcessingTest: sync level labels and delay_sync index 9 round-trip",
          "[ws5][fx][sync]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	const juce::StringArray kExpectedLabels{
	    "Off", "2 Bars", "Whole", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64", "1/128",
	};

	// 1. Both DelugeFX sync parameters expose the exact 10 choice strings matching Deluge tick lengths.
	{
		deluge::vst::FxProcessor fx;
		for (const char* id : {"delay_sync", "sidechain_sync"}) {
			INFO("param: " << id);
			auto* choice = dynamic_cast<juce::AudioParameterChoice*>(fx.getApvts().getParameter(id));
			REQUIRE(choice != nullptr);
			REQUIRE(choice->choices.size() == kExpectedLabels.size());
			for (int i = 0; i < kExpectedLabels.size(); ++i) {
				INFO("index: " << i);
				CHECK(choice->choices[i] == kExpectedLabels[i]);
			}
		}
	}

	// 2. Save and reload delay_sync index 9 preserves index 9 (not clamped to 8).
	{
		deluge::vst::FxProcessor fx;
		fx.prepareToPlay(44100.0, 64);
		setParamDenorm(fx, "delay_sync", 9.0f);

		juce::MemoryBlock state;
		fx.getStateInformation(state);
		fx.releaseResources();

		deluge::vst::FxProcessor fx2;
		fx2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		CHECK(static_cast<int>(std::llround(fx2.getApvts().getRawParameterValue("delay_sync")->load())) == 9);
	}

	// 3. File value 10 loads as delay_sync index 9.
	{
		const char* fxSync10Xml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<globalEffectable firmwareVersion="4.1.4-alpha" earliestCompatibleFirmware="4.1.0">
  <delay pingPong="1" analog="0" syncType="0" syncLevel="10"/>
</globalEffectable>)xml";
		deluge::vst::FxProcessor fx;
		REQUIRE(fx.loadDelugeFxXmlPreset(fxSync10Xml) == Error::NONE);
		CHECK(static_cast<int>(std::llround(fx.getApvts().getRawParameterValue("delay_sync")->load())) == 9);
	}
}

namespace {

/// Drives an FxProcessor with a constant input and a host position that advances only while playing.
struct SidechainRig {
	struct PlayHead final : juce::AudioPlayHead {
		double ppq{0.0};
		bool playing{true};
		juce::Optional<PositionInfo> getPosition() const override {
			PositionInfo info;
			info.setBpm(120.0);
			info.setPpqPosition(ppq);
			info.setIsPlaying(playing);
			return info;
		}
	};
	struct GainRange {
		float min{1.0f};
		float max{0.0f};
	};

	static constexpr int kBlock = 64;
	PlayHead playHead;
	deluge::vst::FxProcessor fx;

	SidechainRig() {
		fx.setPlayHead(&playHead);
		fx.prepareToPlay(44100.0, kBlock);
		setParamNorm(fx, "sidechain_duck", 1.0f);
	}
	~SidechainRig() {
		fx.releaseResources();
		fx.setPlayHead(nullptr);
	}

	GainRange run(double seconds) {
		GainRange range;
		juce::AudioBuffer<float> buf(2, kBlock);
		juce::MidiBuffer midi;
		const int blocks = static_cast<int>(seconds * 44100.0 / kBlock);
		for (int b = 0; b < blocks; ++b) {
			for (int i = 0; i < kBlock; ++i) {
				buf.setSample(0, i, 0.5f);
				buf.setSample(1, i, 0.5f);
			}
			fx.processBlock(buf, midi);
			range.min = std::min(range.min, fx.getSidechainDuckGain());
			range.max = std::max(range.max, fx.getSidechainDuckGain());
			if (playHead.playing) {
				playHead.ppq += (kBlock / 44100.0) * 2.0;
			}
		}
		return range;
	}
};

} // namespace

TEST_CASE("FxProcessingTest: synced sidechain ducks again after a restart or loop within one period",
          "[ws5][fx][sync][sidechain_sync]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	SidechainRig rig;
	setParamDenorm(rig.fx, "sidechain_sync", 1.0f); // 2 bars, so everything below stays inside the first period

	REQUIRE(rig.run(0.1).min < 0.1f);
	rig.run(2.9);
	REQUIRE(rig.run(0.1).min > 0.5f); // mostly recovered, and no further hit inside the 4 s period

	SECTION("transport stops and restarts from the top") {
		rig.playHead.playing = false;
		REQUIRE(rig.run(0.1).min > 0.5f);
		rig.playHead.playing = true;
		rig.playHead.ppq = 0.0;
		REQUIRE(rig.run(0.1).min < 0.1f);
	}
	SECTION("host loops back while playing") {
		rig.playHead.ppq = 0.0;
		REQUIRE(rig.run(0.1).min < 0.1f);
	}
}

TEST_CASE("FxProcessingTest: out-of-range sidechain sync values in a preset are clamped",
          "[ws5][fx][sync][sidechain_sync]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	SidechainRig rig;
	std::string xml = rig.fx.exportDelugeFxXmlPreset();
	const auto setAttr = [&xml](const std::string& name, const std::string& value) {
		const auto pos = xml.find(name + "=\"");
		REQUIRE(pos != std::string::npos);
		const auto start = pos + name.size() + 2;
		xml.replace(start, xml.find('"', start) - start, value);
	};
	setAttr("sidechainDuck", "1.0");
	setAttr("sidechainSyncLevel", "12");
	setAttr("sidechainSyncType", "7");
	REQUIRE(rig.fx.loadDelugeFxXmlPreset(xml) == Error::NONE);
	rig.fx.flushPendingPresetForTesting();

	CHECK(std::lround(rig.fx.getApvts().getRawParameterValue("sidechain_sync")->load()) == 9);
	CHECK(std::lround(rig.fx.getApvts().getRawParameterValue("sidechain_sync_type")->load()) == 2);
	// The fastest sync retriggers every few milliseconds, so the gain never gets back up.
	rig.run(1.5);
	CHECK(rig.run(0.5).max < 0.95f);
}
