#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "host_shim/memory_shim.h"
#include "host_shim/vst_state_envelope.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <juce_events/juce_events.h>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {

std::filesystem::path fixtureDir() {
	return std::filesystem::path(DELUGE_VST_FIXTURES_DIR);
}

std::string readFixture(const char* name) {
	std::ifstream in(fixtureDir() / name, std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

double computeRms(const std::vector<float>& buf) {
	if (buf.empty()) {
		return 0.0;
	}
	double sum = 0.0;
	for (float s : buf) {
		REQUIRE(std::isfinite(s));
		sum += static_cast<double>(s) * static_cast<double>(s);
	}
	return std::sqrt(sum / static_cast<double>(buf.size()));
}

std::vector<float> renderBlocks(deluge::vst::SynthProcessor& proc, const juce::MidiBuffer& firstBlockMidi,
                                int numBlocks, int blockSize, int noteOffBlock = -1, int noteToRelease = 60,
                                const juce::MidiBuffer* perBlockMidi = nullptr) {
	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(numBlocks * blockSize * 2));
	juce::AudioBuffer<float> audio(2, blockSize);

	for (int b = 0; b < numBlocks; ++b) {
		audio.clear();
		juce::MidiBuffer midi;
		if (b == 0) {
			midi.addEvents(firstBlockMidi, 0, blockSize, 0);
		}
		if (perBlockMidi != nullptr && b > 0) {
			midi.addEvents(*perBlockMidi, 0, blockSize, 0);
		}
		if (noteOffBlock >= 0 && b == noteOffBlock) {
			midi.addEvent(juce::MidiMessage::noteOff(1, noteToRelease), 0);
		}
		proc.processBlock(audio, midi);
		const float* l = audio.getReadPointer(0);
		const float* r = audio.getReadPointer(1);
		for (int i = 0; i < blockSize; ++i) {
			out.push_back(l[i]);
			out.push_back(r[i]);
		}
	}
	return out;
}

} // namespace

TEST_CASE("SynthGoldenAndStateTest: 5 fixtures, sustain CC64, MPE, voice stealing, bit-identical state, 0 RT alloc",
          "[ws4][synth]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	constexpr std::array<const char*, 5> kFixtures = {
	    "va_subtractive_lead.xml",
	    "fm_bass.xml",
	    "ringmod_bell.xml",
	    "dx7_epiano.xml",
	    "fx_grain_mutable.xml",
	};

	// 1. All 5 playable synth XML fixtures render finite non-zero distinct audio with healthy headroom + bit-identical state round-trip
	std::vector<std::vector<float>> fixtureOutputs;
	fixtureOutputs.reserve(kFixtures.size());
	for (const char* name : kFixtures) {
		INFO("Fixture: " << name);
		const std::string xml = readFixture(name);

		deluge::vst::SynthProcessor p1;
		REQUIRE(p1.loadDelugeXmlPreset(xml, name) == Error::NONE);
		p1.prepareToPlay(44100.0, 64);

		juce::MidiBuffer noteOnMidi;
		noteOnMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);

		const auto audio1 = renderBlocks(p1, noteOnMidi, 24, 64, 16, 60);
		REQUIRE(computeRms(audio1) > 0.001);
		float peak = 0.0f;
		for (float s : audio1) {
			peak = std::max(peak, std::abs(s));
		}
		REQUIRE(peak > 0.005f);
		REQUIRE(peak <= 1.0f);
		REQUIRE(p1.getTailLengthSeconds() > 0.1);

		juce::MemoryBlock state;
		p1.getStateInformation(state);
		REQUIRE(state.getSize() > 100);
		p1.releaseResources();

		// New instance -> setStateInformation -> bit-identical output
		deluge::vst::SynthProcessor p2;
		p2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		p2.prepareToPlay(44100.0, 64);
		const auto audio2 = renderBlocks(p2, noteOnMidi, 24, 64, 16, 60);
		p2.releaseResources();

		REQUIRE(audio1 == audio2);
		fixtureOutputs.push_back(audio1);
	}
	for (std::size_t i = 0; i < fixtureOutputs.size(); ++i) {
		for (std::size_t j = i + 1; j < fixtureOutputs.size(); ++j) {
			INFO("Distinctness check: " << kFixtures[i] << " vs " << kFixtures[j]);
			REQUIRE(fixtureOutputs[i] != fixtureOutputs[j]);
		}
	}

	// 2. Also verify raw <sound> XML accepted by setStateInformation directly + dirty-tracked APVTS does not clobber
	{
		const std::string rawXml = readFixture("va_subtractive_lead.xml");
		deluge::vst::SynthProcessor p;
		p.setStateInformation(rawXml.data(), static_cast<int>(rawXml.size()));
		p.prepareToPlay(44100.0, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 62, static_cast<uint8_t>(110)), 0);
		const auto out = renderBlocks(p, midi, 12, 64);
		REQUIRE(computeRms(out) > 0.001);
		p.releaseResources();
	}

	// 3. Missing sample warning preservation
	{
		const std::string missXml = readFixture("missing_sample_patch.xml");
		deluge::vst::SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(missXml, "missing_sample_patch") == Error::NONE);
		REQUIRE(p.getWarnings().size() == 3);
		juce::MemoryBlock state;
		p.getStateInformation(state);
		const std::string saved(static_cast<const char*>(state.getData()), state.getSize());
		REQUIRE(saved.find("SAMPLES/Synth/MissingPiano_C3.WAV") != std::string::npos);
		REQUIRE(saved.find("SAMPLES/Wavetables/MissingBasic.WAV") != std::string::npos);
	}

	// 4. Sustain Pedal CC64 hold & release + Voice Stealing + 0 RT allocations
	{
		deluge::vst::SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(readFixture("va_subtractive_lead.xml")) == Error::NONE);
		p.prepareToPlay(44100.0, 64);

		deluge::vst::resetRtAllocViolationCounts();
		{
			deluge::vst::RtAllocGuard rtGuard;
			juce::AudioBuffer<float> audio(2, 64);

			// CC64 down + Note On + Note Off (should stay held!)
			juce::MidiBuffer m0;
			m0.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
			m0.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
			p.processBlock(audio, m0);

			juce::MidiBuffer mOff;
			mOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
			p.processBlock(audio, mOff);

			for (int b = 0; b < 8; ++b) {
				juce::MidiBuffer empty;
				audio.clear();
				p.processBlock(audio, empty);
			}
			REQUIRE(p.getActiveVoiceCount() >= 1);

			// Release pedal -> voice releases
			juce::MidiBuffer mPedalUp;
			mPedalUp.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
			p.processBlock(audio, mPedalUp);

			// Fire 40 overlapping notes to exercise voice stealing + 0 RT allocations
			for (int n = 0; n < 40; ++n) {
				juce::MidiBuffer mn;
				mn.addEvent(juce::MidiMessage::noteOn(1, 36 + n, static_cast<uint8_t>(95)), 0);
				audio.clear();
				p.processBlock(audio, mn);
			}
			REQUIRE(p.getActiveVoiceCount() > 0);
			REQUIRE(p.getActiveVoiceCount() <= 32);

			// CC120 All Sound Off
			juce::MidiBuffer mPanic;
			mPanic.addEvent(juce::MidiMessage::allSoundOff(1), 0);
			audio.clear();
			p.processBlock(audio, mPanic);
			REQUIRE(p.getActiveVoiceCount() == 0);
		}
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		p.releaseResources();
	}

	// 5. MPE expression alters rendered audio
	{
		const std::string xml = readFixture("va_subtractive_lead.xml");
		auto runWithMpe = [&](bool sendBendAndPressure) {
			deluge::vst::SynthProcessor p;
			REQUIRE(p.loadDelugeXmlPreset(xml) == Error::NONE);
			if (auto* param = p.getApvts().getParameter("mpe_enabled")) {
				param->setValueNotifyingHost(1.0f);
			}
			p.prepareToPlay(44100.0, 64);

			juce::MidiBuffer mStart;
			mStart.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<uint8_t>(100)), 0);
			if (sendBendAndPressure) {
				mStart.addEvent(juce::MidiMessage::pitchWheel(2, 16383), 0);
				mStart.addEvent(juce::MidiMessage::channelPressureChange(2, 127), 0);
				mStart.addEvent(juce::MidiMessage::controllerEvent(2, 74, 127), 0);
			}
			auto res = renderBlocks(p, mStart, 16, 64);
			p.releaseResources();
			return res;
		};

		const auto baseMpe = runWithMpe(false);
		const auto exprMpe = runWithMpe(true);
		REQUIRE(baseMpe != exprMpe);
	}
}

TEST_CASE("SynthGoldenAndStateTest: concurrent setStateInformation and processBlock", "[ws4][tsan]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	const std::string xmlVa = readFixture("va_subtractive_lead.xml");
	const std::string xmlFm = readFixture("fm_bass.xml");

	deluge::vst::SynthProcessor proc;
	proc.prepareToPlay(44100.0, 64);

	std::atomic<bool> done{false};
	std::thread stateWriter([&]() {
		for (int i = 0; i < 20; ++i) {
			const auto& xml = (i % 2 == 0) ? xmlVa : xmlFm;
			proc.setStateInformation(xml.data(), static_cast<int>(xml.size()));
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		done.store(true, std::memory_order_release);
	});

	juce::AudioBuffer<float> audio(2, 64);
	int blockIdx = 0;
	while (!done.load(std::memory_order_acquire) || blockIdx < 40) {
		audio.clear();
		juce::MidiBuffer midi;
		if (blockIdx % 8 == 0) {
			midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		}
		proc.processBlock(audio, midi);
		for (int i = 0; i < 64; ++i) {
			REQUIRE(std::isfinite(audio.getSample(0, i)));
			REQUIRE(std::isfinite(audio.getSample(1, i)));
		}
		++blockIdx;
	}

	stateWriter.join();
	proc.releaseResources();
}

TEST_CASE("SynthGoldenAndStateTest: preset loaded after prepareToPlay preserves XML params before async APVTS sync",
          "[ws4][regression]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	const std::string xmlFm = readFixture("fm_bass.xml");
	const std::string xmlVa = readFixture("va_subtractive_lead.xml");

	deluge::vst::SynthProcessor pRef;
	REQUIRE(pRef.loadDelugeXmlPreset(xmlFm, "fm_bass") == Error::NONE);
	pRef.prepareToPlay(44100.0, 64);

	juce::MidiBuffer noteOn;
	noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
	const auto expectedAudio = renderBlocks(pRef, noteOn, 12, 64);
	pRef.releaseResources();

	// Load VA first, prepareToPlay, then load FM *after* prepareToPlay without pumping message loop.
	deluge::vst::SynthProcessor pLive;
	REQUIRE(pLive.loadDelugeXmlPreset(xmlVa, "va_subtractive_lead") == Error::NONE);
	pLive.prepareToPlay(44100.0, 64);

	deluge::vst::resetRtAllocViolationCounts();
	REQUIRE(pLive.loadDelugeXmlPreset(xmlFm, "fm_bass") == Error::NONE);
	std::vector<float> actualAudio;
	actualAudio.reserve(12 * 64 * 2);
	juce::AudioBuffer<float> audio(2, 64);
	{
		deluge::vst::RtAllocGuard rtGuard;
		for (int b = 0; b < 12; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvents(noteOn, 0, 64, 0);
			}
			pLive.processBlock(audio, midi);
			for (int i = 0; i < 64; ++i) {
				actualAudio.push_back(audio.getSample(0, i));
				actualAudio.push_back(audio.getSample(1, i));
			}
		}
	}
	REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
	REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
	REQUIRE(actualAudio == expectedAudio);
	pLive.releaseResources();
}

TEST_CASE("SynthGoldenAndStateTest: XML patchName escaping, root-tag detection, comp_thresh scale, and RT osc1_type switch",
          "[ws4][regression]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	// 1. Patch name containing &, <, >, ', " round-trips cleanly through getStateInformation / setStateInformation
	{
		const std::string xml = readFixture("va_subtractive_lead.xml");
		const std::string specialName = "Lead & Pad <1> 'Test' \"A\"";
		deluge::vst::SynthProcessor p1;
		REQUIRE(p1.loadDelugeXmlPreset(xml, specialName) == Error::NONE);
		juce::MemoryBlock state;
		p1.getStateInformation(state);

		const std::string saved(static_cast<const char*>(state.getData()), state.getSize());
		auto parsed = juce::XmlDocument::parse(juce::String(saved.data(), static_cast<int>(saved.size())));
		REQUIRE(parsed != nullptr);
		REQUIRE(parsed->hasTagName("delugeVstState"));

		deluge::vst::SynthProcessor p2;
		p2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		REQUIRE(p2.getPatchName() == specialName);
	}

	// 2. Raw <sound> XML containing "<delugeVstState" inside a comment or sample path is not misclassified
	{
		std::string rawXml = readFixture("va_subtractive_lead.xml");
		rawXml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- <delugeVstState decoy -->\n" + rawXml;
		deluge::vst::SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(rawXml, "RawWithComment") == Error::NONE);
		REQUIRE(p.getPatchName() == "RawWithComment");
	}

	// 3. comp_thresh maps [0, 1] -> [0, ONE_Q31] (default 0.0f = off)
	{
		deluge::vst::SynthProcessor p;
		auto* compParam = p.getApvts().getParameter("comp_thresh");
		REQUIRE(compParam != nullptr);
		REQUIRE(compParam->getValue() == Catch::Approx(0.0f).margin(1e-5f));
	}

	// 4. Repeated preset swap + osc1_type & synth_mode switching on RT audio thread incurs zero allocations/deallocations
	{
		const std::string xmlMissing = readFixture("missing_sample_patch.xml");
		const std::string xmlVa = readFixture("va_subtractive_lead.xml");
		const std::string xmlDx = readFixture("dx7_epiano.xml");

		deluge::vst::SynthProcessor p;
		p.prepareToPlay(44100.0, 64);

		deluge::vst::resetRtAllocViolationCounts();
		juce::AudioBuffer<float> audio(2, 64);
		for (int round = 0; round < 6; ++round) {
			const std::string& patch = (round % 3 == 0) ? xmlMissing : ((round % 3 == 1) ? xmlVa : xmlDx);
			REQUIRE(p.loadDelugeXmlPreset(patch, "Swap") == Error::NONE);
			p.flushPendingPresetForTesting();

			{
				deluge::vst::RtAllocGuard rtGuard;
				// Toggle osc1_type across Sine, Saw, Wavetable, Sample, DX7 and synth_mode across Sub/FM/RingMod
				auto* osc1Param = p.getApvts().getParameter("osc1_type");
				auto* modeParam = p.getApvts().getParameter("synth_mode");
				REQUIRE(osc1Param != nullptr);
				REQUIRE(modeParam != nullptr);

				for (int oscIdx : {0, 4, 6, 7, 8, 2}) {
					osc1Param->setValueNotifyingHost(osc1Param->convertTo0to1(static_cast<float>(oscIdx)));
					juce::MidiBuffer midi;
					midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
					audio.clear();
					p.processBlock(audio, midi);
				}
				for (int mIdx : {1, 2, 0}) {
					modeParam->setValueNotifyingHost(modeParam->convertTo0to1(static_cast<float>(mIdx)));
					juce::MidiBuffer empty;
					audio.clear();
					p.processBlock(audio, empty);
				}
			}
		}
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);

		// 5. Verify synth_mode -> FM queues deferred APVTS filter mode sync & notifies listeners on message thread
		{
			auto* modeParam = p.getApvts().getParameter("synth_mode");
			auto* lpfModeParam = p.getApvts().getParameter("lpf_mode");
			auto* hpfModeParam = p.getApvts().getParameter("hpf_mode");
			REQUIRE(modeParam != nullptr);
			REQUIRE(lpfModeParam != nullptr);
			REQUIRE(hpfModeParam != nullptr);

			struct Listener final : juce::AudioProcessorParameter::Listener,
			                        juce::AudioProcessorValueTreeState::Listener {
				int lpfCalls{0};
				int hpfCalls{0};
				int lpfApvtsCalls{0};
				int hpfApvtsCalls{0};
				void parameterValueChanged(int parameterIndex, float) override {
					if (parameterIndex == lpfIdx) {
						++lpfCalls;
					}
					else if (parameterIndex == hpfIdx) {
						++hpfCalls;
					}
				}
				void parameterGestureChanged(int, bool) override {}
				void parameterChanged(const juce::String& parameterID, float) override {
					if (parameterID == "lpf_mode") {
						++lpfApvtsCalls;
					}
					else if (parameterID == "hpf_mode") {
						++hpfApvtsCalls;
					}
				}
				int lpfIdx{-1};
				int hpfIdx{-1};
			} listener;
			listener.lpfIdx = lpfModeParam->getParameterIndex();
			listener.hpfIdx = hpfModeParam->getParameterIndex();
			lpfModeParam->addListener(&listener);
			hpfModeParam->addListener(&listener);
			p.getApvts().addParameterListener("lpf_mode", &listener);
			p.getApvts().addParameterListener("hpf_mode", &listener);

			// Prime APVTS ParameterAdapter so listenersNeedCalling is cleared (simulates real runtime after 1st edit)
			lpfModeParam->setValueNotifyingHost(lpfModeParam->convertTo0to1(0.0f));
			hpfModeParam->setValueNotifyingHost(hpfModeParam->convertTo0to1(2.0f));
			modeParam->setValueNotifyingHost(modeParam->convertTo0to1(0.0f));
			juce::AudioBuffer<float> blk(2, 64);
			juce::MidiBuffer empty;
			p.processBlock(blk, empty);
			p.getParamBridge().syncModeFiltersToApvtsOnMessageThread(p.getApvts());

			modeParam->setValueNotifyingHost(modeParam->convertTo0to1(1.0f));
			blk.clear();
			p.processBlock(blk, empty);
			REQUIRE(p.getParamBridge().hasPendingModeSync());
			// Second audio block before message-thread sync must NOT revert filter mode back to pre-sync value!
			blk.clear();
			p.processBlock(blk, empty);
			const int prevLpfCalls = listener.lpfCalls;
			const int prevHpfCalls = listener.hpfCalls;
			const int prevLpfApvtsCalls = listener.lpfApvtsCalls;
			const int prevHpfApvtsCalls = listener.hpfApvtsCalls;
			p.getParamBridge().syncModeFiltersToApvtsOnMessageThread(p.getApvts());
			REQUIRE_FALSE(p.getParamBridge().hasPendingModeSync());
			REQUIRE(lpfModeParam->getCurrentValueAsText() == "Off");
			REQUIRE(hpfModeParam->getCurrentValueAsText() == "Off");
			REQUIRE(listener.lpfCalls == prevLpfCalls + 1);
			REQUIRE(listener.hpfCalls == prevHpfCalls + 1);
			REQUIRE(listener.lpfApvtsCalls == prevLpfApvtsCalls + 1);
			REQUIRE(listener.hpfApvtsCalls == prevHpfApvtsCalls + 1);

			p.getApvts().removeParameterListener("lpf_mode", &listener);
			p.getApvts().removeParameterListener("hpf_mode", &listener);
			lpfModeParam->removeListener(&listener);
			hpfModeParam->removeListener(&listener);
		}
		p.releaseResources();
	}
}

TEST_CASE("SynthGoldenAndStateTest: default patch and golden fixture output headroom levels",
          "[ws4][synth][headroom]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	auto measurePeakAndRmsDb = [](const std::vector<float>& buf) {
		float peak = 0.0f;
		for (float s : buf) {
			REQUIRE(std::isfinite(s));
			peak = std::max(peak, std::abs(s));
		}
		const double rms = computeRms(buf);
		const double peakDb = 20.0 * std::log10(std::max(1e-12, static_cast<double>(peak)));
		const double rmsDb = 20.0 * std::log10(std::max(1e-12, rms));
		return std::tuple<float, double, double>{peak, peakDb, rmsDb};
	};

	auto renderDefaultPatch = [](const std::vector<int>& notes, int velocity, int numBlocks) {
		deluge::vst::SynthProcessor p;
		p.prepareToPlay(44100.0, 64);
		juce::MidiBuffer midi;
		for (int n : notes) {
			midi.addEvent(juce::MidiMessage::noteOn(1, n, static_cast<uint8_t>(velocity)), 0);
		}
		auto out = renderBlocks(p, midi, numBlocks, 64);
		p.releaseResources();
		return out;
	};

	constexpr int kHalfSecondBlocks = 44100 / 64 / 2; // ~0.5 s at 44.1 kHz

	// 1. Default patch single notes (MIDI 60 and MIDI 48 at vel 127) and 3-note triad (vel 100)
	const auto outMidi60 = renderDefaultPatch({60}, 127, kHalfSecondBlocks);
	const auto [peak60, peakDb60, rmsDb60] = measurePeakAndRmsDb(outMidi60);

	const auto outMidi48 = renderDefaultPatch({48}, 127, kHalfSecondBlocks);
	const auto [peak48, peakDb48, rmsDb48] = measurePeakAndRmsDb(outMidi48);

	const auto outTriad = renderDefaultPatch({60, 64, 67}, 100, kHalfSecondBlocks);
	const auto [peakTriad, peakDbTriad, rmsDbTriad] = measurePeakAndRmsDb(outTriad);

	std::cout << "[HEADROOM_BASELINE][Synth] default_midi60_vel127 peak=" << peak60 << " (" << peakDb60
	          << " dBFS) rms=" << rmsDb60 << " dBFS\n";
	std::cout << "[HEADROOM_BASELINE][Synth] default_midi48_vel127 peak=" << peak48 << " (" << peakDb48
	          << " dBFS) rms=" << rmsDb48 << " dBFS\n";
	std::cout << "[HEADROOM_BASELINE][Synth] default_triad_60_64_67_vel100 peak=" << peakTriad << " ("
	          << peakDbTriad << " dBFS) rms=" << rmsDbTriad << " dBFS\n";

	// 2. All 5 golden XML fixtures (MIDI 60, vel 100, 24 blocks)
	constexpr std::array<const char*, 5> kFixtures = {
	    "va_subtractive_lead.xml",
	    "fm_bass.xml",
	    "ringmod_bell.xml",
	    "dx7_epiano.xml",
	    "fx_grain_mutable.xml",
	};
	for (const char* name : kFixtures) {
		deluge::vst::SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(readFixture(name), name) == Error::NONE);
		p.prepareToPlay(44100.0, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto out = renderBlocks(p, midi, 24, 64, 16, 60);
		p.releaseResources();

		const auto [fPeak, fPeakDb, fRmsDb] = measurePeakAndRmsDb(out);
		std::cout << "[HEADROOM_BASELINE][Synth] fixture=" << name << " peak=" << fPeak << " (" << fPeakDb
		          << " dBFS) rms=" << fRmsDb << " dBFS\n";
		CHECK(fPeak < 0.99f);
	}

	// Headroom assertions for default patch MIDI 60 vel 127 & MIDI 48 vel 127
	// Expect audible DAW level (peak in [-14.5, -0.5] dBFS, peak < 0.99, RMS > -22.5 dBFS) matching hardware Song->DAC (+24.08 dB)
	INFO("MIDI 60 peakDb=" << peakDb60 << " rmsDb=" << rmsDb60);
	CHECK(peakDb60 >= -14.5);
	CHECK(peakDb60 <= -0.5);
	CHECK(peak60 < 0.99f);
	CHECK(rmsDb60 > -22.5);

	INFO("MIDI 48 peakDb=" << peakDb48 << " rmsDb=" << rmsDb48);
	CHECK(peakDb48 >= -14.5);
	CHECK(peakDb48 <= -0.5);
	CHECK(peak48 < 0.99f);
	CHECK(rmsDb48 > -22.5);
}

namespace {

std::vector<uint8_t> buildTestWav16(double freqHz, uint32_t sampleRate, uint32_t numFrames,
                                    uint32_t clmCycleSize = 0) {
	auto pushU16LE = [](std::vector<uint8_t>& out, uint16_t v) {
		out.push_back(static_cast<uint8_t>(v & 0xFFu));
		out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	};
	auto pushU32LE = [](std::vector<uint8_t>& out, uint32_t v) {
		out.push_back(static_cast<uint8_t>(v & 0xFFu));
		out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
		out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
		out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
	};
	std::vector<uint8_t> body;
	body.insert(body.end(), {'W', 'A', 'V', 'E'});
	// fmt
	body.insert(body.end(), {'f', 'm', 't', ' '});
	pushU32LE(body, 16u);
	pushU16LE(body, 1u);
	pushU16LE(body, 1u);
	pushU32LE(body, sampleRate);
	pushU32LE(body, sampleRate * 2u);
	pushU16LE(body, 2u);
	pushU16LE(body, 16u);

	if (clmCycleSize > 0) {
		char clmBuf[32];
		const int clmLen = std::snprintf(clmBuf, sizeof(clmBuf), "<!>%04u 10000000 wavetable", clmCycleSize);
		body.insert(body.end(), {'c', 'l', 'm', ' '});
		pushU32LE(body, static_cast<uint32_t>(clmLen));
		body.insert(body.end(), clmBuf, clmBuf + clmLen);
		if ((clmLen & 1) != 0) {
			body.push_back(0);
		}
	}

	// data
	body.insert(body.end(), {'d', 'a', 't', 'a'});
	pushU32LE(body, numFrames * 2u);
	for (uint32_t i = 0; i < numFrames; ++i) {
		double val = 0.0;
		if (clmCycleSize > 0) {
			const uint32_t cycleIdx = i / clmCycleSize;
			const uint32_t posInCycle = i % clmCycleSize;
			const double phase =
			    2.0 * std::numbers::pi * static_cast<double>(posInCycle) / static_cast<double>(clmCycleSize);
			val = (cycleIdx == 0) ? (0.8 * std::sin(phase)) : (0.8 * (2.0 * static_cast<double>(posInCycle) / static_cast<double>(clmCycleSize) - 1.0));
		}
		else {
			const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
			val = 0.8 * std::sin(2.0 * std::numbers::pi * freqHz * t);
		}
		const auto s = static_cast<int16_t>(std::llround(std::clamp(val, -1.0, 1.0) * 32767.0));
		pushU16LE(body, static_cast<uint16_t>(s));
	}

	std::vector<uint8_t> wav;
	wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
	pushU32LE(wav, static_cast<uint32_t>(body.size()));
	wav.insert(wav.end(), body.begin(), body.end());
	return wav;
}

std::string makeEmbeddedWtXml(const std::string& fileName) {
	return std::string(R"xml(<?xml version="1.0" encoding="UTF-8"?>
<delugeVstState version="1" patchName="EmbeddedWT">
<vstSettings mpe="0" outputTrimDb="0" arpBypass="0" reverbModel="1" reverbRoom="0.6" reverbDamp="0.72" reverbWidth="1" reverbHpf="0" reverbLpf="1" />
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L" maxVoices="8">
	<osc1 type="wavetable" transpose="0" cents="0" retrigPhase="-1" fileName=")xml")
	       + fileName + R"xml(" />
	<osc2 type="none" />
	<lfo1 type="triangle" syncLevel="0" syncType="0" />
	<unison num="1" detune="8" spread="0" />
	<defaultParams oscAVolume="0x7FFFFFFF" oscBVolume="0x80000000" volume="0x50000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" reverbAmount="0x80000000">
		<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0xA0000000" />
	</defaultParams>
</sound>
</delugeVstState>)xml";
}

std::string makeEmbeddedSampleXml(const std::string& fileName) {
	return std::string(R"xml(<?xml version="1.0" encoding="UTF-8"?>
<delugeVstState version="1" patchName="EmbeddedSample">
<vstSettings mpe="0" outputTrimDb="0" arpBypass="0" reverbModel="1" reverbRoom="0.6" reverbDamp="0.72" reverbWidth="1" reverbHpf="0" reverbLpf="1" />
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L" maxVoices="8">
	<osc1 type="sample" loopMode="2" reversed="0" timeStretchEnable="0" timeStretchAmount="0" fileName=")xml")
	       + fileName + R"xml(">
		<zone startSamplePos="0" endSamplePos="16384" />
	</osc1>
	<osc2 type="none" />
	<lfo1 type="triangle" syncLevel="0" syncType="0" />
	<unison num="1" detune="8" spread="0" />
	<defaultParams oscAVolume="0x7FFFFFFF" oscBVolume="0x80000000" volume="0x50000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" reverbAmount="0x80000000">
		<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0xA0000000" />
	</defaultParams>
</sound>
</delugeVstState>)xml";
}

std::string makeEmbeddedMultisampleXml(const std::string& lowFile, const std::string& highFile) {
	return std::string(R"xml(<?xml version="1.0" encoding="UTF-8"?>
<delugeVstState version="1" patchName="EmbeddedMultisample">
<vstSettings mpe="0" outputTrimDb="0" arpBypass="0" reverbModel="1" reverbRoom="0.6" reverbDamp="0.72" reverbWidth="1" reverbHpf="0" reverbLpf="1" />
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L" maxVoices="8">
	<osc1 type="sample" loopMode="2" reversed="0" timeStretchEnable="0" timeStretchAmount="0">
		<sampleRanges>
			<sampleRange rangeTopNote="60" fileName=")xml")
	       + lowFile + R"xml(" transpose="0" cents="0">
				<zone startSamplePos="0" endSamplePos="16384" />
			</sampleRange>
			<sampleRange fileName=")xml"
	       + highFile + R"xml(" transpose="0" cents="0">
				<zone startSamplePos="0" endSamplePos="16384" />
			</sampleRange>
		</sampleRanges>
	</osc1>
	<osc2 type="none" />
	<lfo1 type="triangle" syncLevel="0" syncType="0" />
	<unison num="1" detune="8" spread="0" />
	<defaultParams oscAVolume="0x7FFFFFFF" oscBVolume="0x80000000" volume="0x50000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" reverbAmount="0x80000000">
		<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0xA0000000" />
	</defaultParams>
</sound>
</delugeVstState>)xml";
}

} // namespace

TEST_CASE("SynthGoldenAndStateTest: embedded wavetable & sample DVST v2 lifecycle, round-trip, negative, RT-safe hot-swap",
          "[ws3][synth][embedded]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	using namespace deluge::vst;

	const std::vector<uint8_t> wtWav = buildTestWav16(0.0, 44100, 4096, 2048);
	const std::vector<uint8_t> smpLowWav = buildTestWav16(220.0, 44100, 16384, 0);
	const std::vector<uint8_t> smpHighWav = buildTestWav16(660.0, 44100, 16384, 0);

	const std::vector<EmbeddedAudioAssetRecord> wtAssets = {
	    {"SAMPLES/WT/Morph2.wav", kAssetKindWavetable, kAssetEncodingRaw, wtWav},
	};
	const std::vector<uint8_t> dvstWt = serializeStateEnvelope(makeEmbeddedWtXml("SAMPLES/WT/Morph2.wav"), wtAssets);
	REQUIRE_FALSE(dvstWt.empty());

	const std::vector<EmbeddedAudioAssetRecord> smpAssets = {
	    {"SAMPLES/Smp/Sine220.wav", kAssetKindSample, kAssetEncodingRaw, smpLowWav},
	};
	const std::vector<uint8_t> dvstSmp =
	    serializeStateEnvelope(makeEmbeddedSampleXml("SAMPLES/Smp/Sine220.wav"), smpAssets);
	REQUIRE_FALSE(dvstSmp.empty());

	const std::vector<EmbeddedAudioAssetRecord> msAssets = {
	    {"SAMPLES/Smp/Low220.wav", kAssetKindSample, kAssetEncodingRaw, smpLowWav},
	    {"SAMPLES/Smp/High660.wav", kAssetKindSample, kAssetEncodingRaw, smpHighWav},
	};
	const std::vector<uint8_t> dvstMs = serializeStateEnvelope(
	    makeEmbeddedMultisampleXml("SAMPLES/Smp/Low220.wav", "SAMPLES/Smp/High660.wav"), msAssets);
	REQUIRE_FALSE(dvstMs.empty());

	// 1. Embedded wavetable preset renders cleanly with healthy level and zero warnings
	{
		SynthProcessor p;
		p.setStateInformation(dvstWt.data(), static_cast<int>(dvstWt.size()));
		REQUIRE(p.getLastErrorText().empty());
		REQUIRE(p.getWarnings().empty());
		p.prepareToPlay(44100.0, 64);

		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto out = renderBlocks(p, midi, 24, 64, 16, 60);
		REQUIRE(computeRms(out) > 0.005);
		float peak = 0.0f;
		for (float s : out) {
			peak = std::max(peak, std::abs(s));
		}
		REQUIRE(peak <= 1.0f);
		p.releaseResources();
	}

	// 2. Embedded sample & multisample presets render cleanly with zero warnings
	for (const auto& dvstBuf : {dvstSmp, dvstMs}) {
		SynthProcessor p;
		p.setStateInformation(dvstBuf.data(), static_cast<int>(dvstBuf.size()));
		REQUIRE(p.getLastErrorText().empty());
		REQUIRE(p.getWarnings().empty());
		p.prepareToPlay(44100.0, 64);

		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto out = renderBlocks(p, midi, 24, 64, 16, 60);
		REQUIRE(computeRms(out) > 0.005);
		float peak = 0.0f;
		for (float s : out) {
			peak = std::max(peak, std::abs(s));
		}
		REQUIRE(peak <= 1.0f);
		p.releaseResources();
	}

	// 3. DAW save/reload round-trip: DVST magic, fileName preserved, bit-identical audio
	{
		SynthProcessor p1;
		p1.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
		p1.prepareToPlay(44100.0, 64);

		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto audio1 = renderBlocks(p1, midi, 24, 64, 16, 60);

		juce::MemoryBlock saved;
		p1.getStateInformation(saved);
		REQUIRE(saved.getSize() > kDvstHeaderSize);
		const std::span<const uint8_t> savedSpan(static_cast<const uint8_t*>(saved.getData()), saved.getSize());
		REQUIRE(std::memcmp(savedSpan.data(), kDvstMagic, 4) == 0);

		ParsedStateEnvelope savedEnv;
		std::string err;
		REQUIRE(parseStateEnvelope(savedSpan, savedEnv, &err));
		REQUIRE(savedEnv.isBinaryEnvelope);
		REQUIRE(savedEnv.assets.size() == 1);
		REQUIRE(savedEnv.assets[0].key == "SAMPLES/Smp/Sine220.wav");
		REQUIRE(savedEnv.assets[0].data == smpLowWav);
		REQUIRE(savedEnv.xml.find("fileName=\"SAMPLES/Smp/Sine220.wav\"") != std::string::npos);
		p1.releaseResources();

		SynthProcessor p2;
		p2.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
		REQUIRE(p2.getLastErrorText().empty());
		REQUIRE(p2.getWarnings().empty());
		p2.prepareToPlay(44100.0, 64);
		const auto audio2 = renderBlocks(p2, midi, 24, 64, 16, 60);
		REQUIRE(audio1 == audio2);
		p2.releaseResources();
	}

	// 4. Parameter edit + save/reload round-trip preserves both APVTS edits and embedded audio
	{
		SynthProcessor p1;
		p1.setStateInformation(dvstWt.data(), static_cast<int>(dvstWt.size()));
		p1.prepareToPlay(44100.0, 64);

		auto* lpfParam = p1.getApvts().getParameter("lpf_freq");
		auto* waveParam = p1.getApvts().getParameter("osc1_wave");
		REQUIRE(lpfParam != nullptr);
		REQUIRE(waveParam != nullptr);
		lpfParam->setValueNotifyingHost(0.65f);
		waveParam->setValueNotifyingHost(0.95f);

		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto audio1 = renderBlocks(p1, midi, 24, 64, 16, 60);
		REQUIRE(computeRms(audio1) > 0.005);

		juce::MemoryBlock saved;
		p1.getStateInformation(saved);
		p1.releaseResources();

		SynthProcessor p2;
		p2.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
		p2.prepareToPlay(44100.0, 64);
		REQUIRE(p2.getApvts().getParameter("lpf_freq")->getValue() == Catch::Approx(0.65f).margin(0.02f));
		REQUIRE(p2.getApvts().getParameter("osc1_wave")->getValue() == Catch::Approx(0.95f).margin(0.02f));
		const auto audio2 = renderBlocks(p2, midi, 24, 64, 16, 60);
		REQUIRE(audio1 == audio2);
		p2.releaseResources();
	}

	// 5. v1 reload & resetToInitPatch() clear cachedAssetArchive_ so subsequent getStateInformation emits plain v1 XML
	{
		SynthProcessor p;
		p.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
		juce::MemoryBlock s1;
		p.getStateInformation(s1);
		REQUIRE(s1.getSize() >= 4);
		REQUIRE(std::memcmp(s1.getData(), "DVST", 4) == 0);

		const std::string vaXml = readFixture("va_subtractive_lead.xml");
		p.setStateInformation(vaXml.data(), static_cast<int>(vaXml.size()));
		juce::MemoryBlock s2;
		p.getStateInformation(s2);
		REQUIRE(s2.getSize() >= 5);
		REQUIRE(std::memcmp(s2.getData(), "DVST", 4) != 0);
		REQUIRE(std::string_view(static_cast<const char*>(s2.getData()), s2.getSize()).find("<delugeVstState")
		        != std::string_view::npos);

		p.setStateInformation(dvstWt.data(), static_cast<int>(dvstWt.size()));
		juce::MemoryBlock s3;
		p.getStateInformation(s3);
		REQUIRE(std::memcmp(s3.getData(), "DVST", 4) == 0);

		p.resetToInitPatch();
		juce::MemoryBlock s4;
		p.getStateInformation(s4);
		REQUIRE(s4.getSize() >= 5);
		REQUIRE(std::memcmp(s4.getData(), "DVST", 4) != 0);
	}

	// 6. Malformed DVST v2 resilience: sets lastErrorText_ without mutating live patch or cachedAssetArchive_
	{
		SynthProcessor p;
		p.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
		p.prepareToPlay(44100.0, 64);

		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto expectedAudio = renderBlocks(p, midi, 16, 64, 12, 60);
		REQUIRE(computeRms(expectedAudio) > 0.005);

		std::vector<uint8_t> corruptDvst = {'D', 'V', 'S', 'T', 99, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
		p.setStateInformation(corruptDvst.data(), static_cast<int>(corruptDvst.size()));
		REQUIRE_FALSE(p.getLastErrorText().empty());

		// Saved state and rendered audio remain intact
		juce::MemoryBlock stillValidState;
		p.getStateInformation(stillValidState);
		REQUIRE(std::memcmp(stillValidState.getData(), "DVST", 4) == 0);

		const auto liveAfterCorrupt = renderBlocks(p, midi, 16, 64, 12, 60);
		REQUIRE(computeRms(liveAfterCorrupt) > 0.005);

		// Also verify fresh reload of preserved state produces bit-identical output to pre-corrupt baseline
		SynthProcessor pFresh;
		pFresh.setStateInformation(stillValidState.getData(), static_cast<int>(stillValidState.getSize()));
		pFresh.prepareToPlay(44100.0, 64);
		const auto afterCorruptAudio = renderBlocks(pFresh, midi, 16, 64, 12, 60);
		REQUIRE(afterCorruptAudio == expectedAudio);
		pFresh.releaseResources();
		p.releaseResources();
	}

	// 7. RT-safety hot-swap while voices are actively sounding (0 RT allocs, 0 RT deallocs)
	{
		const std::string vaXml = readFixture("va_subtractive_lead.xml");
		SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(vaXml, "VA") == Error::NONE);
		p.prepareToPlay(44100.0, 64);

		juce::AudioBuffer<float> audio(2, 64);
		auto renderHoldNote = [&](int note) {
			juce::MidiBuffer m;
			m.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<uint8_t>(100)), 0);
			deluge::vst::RtAllocGuard guard;
			audio.clear();
			p.processBlock(audio, m);
			for (int b = 0; b < 4; ++b) {
				juce::MidiBuffer empty;
				audio.clear();
				p.processBlock(audio, empty);
			}
		};

#ifndef DELUGE_VST_WT_TEST_SANITIZER
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define DELUGE_VST_WT_TEST_SANITIZER 1
#endif
#endif
#else
#define DELUGE_VST_WT_TEST_SANITIZER 1
#endif
#endif

#ifndef DELUGE_VST_WT_TEST_SANITIZER
		REQUIRE(deluge::vst::hasGlobalNewRtTrap());
#endif
		deluge::vst::resetRtAllocViolationCounts();

		// Start VA note, then hot-swap VA -> WT -> Sample -> Init while notes are actively sounding on audio thread
		renderHoldNote(60);
		p.setStateInformation(dvstWt.data(), static_cast<int>(dvstWt.size()));
		renderHoldNote(62);
		p.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
		renderHoldNote(64);
		p.resetToInitPatch();
		renderHoldNote(65);

		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		p.releaseResources();
	}

	// 8. Concurrent setStateInformation / getStateInformation + processBlock across DVST v2 and v1 (TSan target)
	{
		const std::string vaXml = readFixture("va_subtractive_lead.xml");
		SynthProcessor p;
		p.prepareToPlay(44100.0, 64);

		std::atomic<bool> done{false};
		std::thread writer([&]() {
			for (int i = 0; i < 16; ++i) {
				if (i % 3 == 0) {
					p.setStateInformation(dvstWt.data(), static_cast<int>(dvstWt.size()));
				}
				else if (i % 3 == 1) {
					p.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
				}
				else {
					p.setStateInformation(vaXml.data(), static_cast<int>(vaXml.size()));
				}
				juce::MemoryBlock state;
				p.getStateInformation(state);
				REQUIRE(state.getSize() > 0);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			done.store(true, std::memory_order_release);
		});

		juce::AudioBuffer<float> audio(2, 64);
		int blk = 0;
		while (!done.load(std::memory_order_acquire) || blk < 32) {
			audio.clear();
			juce::MidiBuffer midi;
			if (blk % 6 == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
			}
			p.processBlock(audio, midi);
			for (int i = 0; i < 64; ++i) {
				REQUIRE(std::isfinite(audio.getSample(0, i)));
				REQUIRE(std::isfinite(audio.getSample(1, i)));
			}
			++blk;
		}

		writer.join();
		p.releaseResources();
	}

	// 9. Toggling osc1_type (SAMPLE -> SAW -> SAMPLE) + getStateInformation() -> reload preserves sample,
	//    and malformed duplicate `type` attributes (`wavetable` then `sample`) do not crash or mis-cast holders.
	{
		SynthProcessor p;
		p.setStateInformation(dvstSmp.data(), static_cast<int>(dvstSmp.size()));
		p.prepareToPlay(44100.0, 64);

		auto* osc1Param = p.getApvts().getParameter("osc1_type");
		REQUIRE(osc1Param != nullptr);
		// Switch SAMPLE (7) -> SAW (4) -> SAMPLE (7)
		osc1Param->setValueNotifyingHost(osc1Param->convertTo0to1(4.0f));
		juce::AudioBuffer<float> blk(2, 64);
		juce::MidiBuffer midi;
		p.processBlock(blk, midi);

		osc1Param->setValueNotifyingHost(osc1Param->convertTo0to1(7.0f));
		blk.clear();
		p.processBlock(blk, midi);

		juce::MemoryBlock saved;
		p.getStateInformation(saved);
		REQUIRE(saved.getSize() > kDvstHeaderSize);
		p.releaseResources();

		SynthProcessor pReload;
		pReload.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
		REQUIRE(pReload.getLastErrorText().empty());
		REQUIRE(pReload.getWarnings().empty());
		pReload.prepareToPlay(44100.0, 64);
		juce::MidiBuffer noteOn;
		noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		const auto out = renderBlocks(pReload, noteOn, 16, 64, 12, 60);
		REQUIRE(computeRms(out) > 0.005);
		pReload.releaseResources();
	}
}

TEST_CASE("SynthGoldenAndStateTest: synced arpeggiator playback, BPM scaling, bypass, stopped transport, and 0 RT alloc",
          "[ws4][synth][arp]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	struct TestPlayHead final : juce::AudioPlayHead {
		double bpm{120.0};
		double ppq{0.0};
		bool playing{false};
		juce::Optional<PositionInfo> getPosition() const override {
			PositionInfo info;
			info.setBpm(bpm);
			info.setPpqPosition(ppq);
			info.setIsPlaying(playing);
			return info;
		}
		void advance(int numSamples, double sampleRate) noexcept {
			if (playing && sampleRate > 0.0 && bpm > 0.0) {
				ppq += (static_cast<double>(numSamples) / sampleRate) * (bpm / 60.0);
			}
		}
	};

	auto setChoice = [](deluge::vst::SynthProcessor& p, const char* id, int choiceIdx) {
		auto* param = p.getApvts().getParameter(id);
		REQUIRE(param != nullptr);
		param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(choiceIdx)));
	};
	auto setNorm = [](deluge::vst::SynthProcessor& p, const char* id, float normVal) {
		auto* param = p.getApvts().getParameter(id);
		REQUIRE(param != nullptr);
		param->setValueNotifyingHost(normVal);
	};

	// Count step transitions by tracking when active voice count or arp step index advances,
	// and measure first active audio block + RMS across a rendered window.
	struct ArpRunResult {
		double rms{0.0};
		float peak{0.0f};
		int maxStepIdx{-1};
		int stepAdvances{0};
		int firstVoiceBlock{-1};
	};

	auto runSyncedArp = [&](double bpm, int syncLevelChoice, bool isPlaying, bool arpBypass, float noteProb,
	                        double startPpq, int numBlocks, int blockSize, bool checkRtNoAlloc,
	                        bool singleNoteOnly = false) -> ArpRunResult {
		deluge::vst::SynthProcessor p;
		TestPlayHead ph;
		ph.bpm = bpm;
		ph.ppq = startPpq;
		ph.playing = isPlaying;
		p.setPlayHead(&ph);
		p.prepareToPlay(44100.0, blockSize);

		setChoice(p, "arp_mode", 1);          // Arp
		setChoice(p, "arp_sync", syncLevelChoice);
		setChoice(p, "arp_bypass", arpBypass ? 1 : 0);
		setNorm(p, "arp_note_prob", noteProb);
		setNorm(p, "arp_gate", 0.3f);
		setNorm(p, "arp_sequence_length", 0.5f); // >0 so getArpStepIndex() tracks sequence step advances

		std::vector<float> audioOut;
		audioOut.reserve(static_cast<std::size_t>(numBlocks * blockSize * 2));
		juce::AudioBuffer<float> audio(2, blockSize);

		if (checkRtNoAlloc) {
			deluge::vst::resetRtAllocViolationCounts();
		}
		ArpRunResult res;
		{
			std::optional<deluge::vst::RtAllocGuard> rtGuard;
			if (checkRtNoAlloc) {
				rtGuard.emplace();
			}
			int prevStep = -1;
			for (int b = 0; b < numBlocks; ++b) {
				audio.clear();
				juce::MidiBuffer midi;
				if (b == 0) {
					midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
					if (!singleNoteOnly) {
						midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
						midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<uint8_t>(110)), 0);
					}
				}
				p.processBlock(audio, midi);
				ph.advance(blockSize, 44100.0);

				if (res.firstVoiceBlock < 0 && p.getActiveVoiceCount() > 0) {
					res.firstVoiceBlock = b;
				}
				const int step = p.getArpStepIndex();
				res.maxStepIdx = std::max(res.maxStepIdx, step);
				if (prevStep >= 0 && step != prevStep) {
					++res.stepAdvances;
				}
				prevStep = step;

				const float* l = audio.getReadPointer(0);
				const float* r = audio.getReadPointer(1);
				for (int i = 0; i < blockSize; ++i) {
					res.peak = std::max(res.peak, std::max(std::abs(l[i]), std::abs(r[i])));
					audioOut.push_back(l[i]);
					audioOut.push_back(r[i]);
				}
			}
			// Also test noteOff cleanly inside guard
			juce::MidiBuffer offMidi;
			offMidi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
			if (!singleNoteOnly) {
				offMidi.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
				offMidi.addEvent(juce::MidiMessage::noteOff(1, 67), 0);
			}
			audio.clear();
			p.processBlock(audio, offMidi);
		}
		if (checkRtNoAlloc) {
			REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
			REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		}

		res.rms = computeRms(audioOut);
		p.releaseResources();
		return res;
	};

	// 1. Synced ARP (1/8, syncLevel = 5) with DAW transport playing produces non-zero audio,
	//    advances multiple steps, and incurs zero RT allocations/deallocations.
	const auto playing120 = runSyncedArp(120.0, 5, true, false, 1.0f, 0.0, 350, 64, true);
	REQUIRE(playing120.rms > 0.005);
	REQUIRE(playing120.peak > 0.01f);
	REQUIRE(playing120.firstVoiceBlock >= 0);
	REQUIRE(playing120.firstVoiceBlock <= 4); // BlockResampler has 1 chunk latency; note triggers immediately on beat 0
	REQUIRE(playing120.stepAdvances >= 2);

	// 2. Synced ARP starting slightly off-grid (mid-step PPQ) triggers cleanly on next tick grid boundary
	//    and advances steps over ~0.5 seconds.
	const auto midGrid = runSyncedArp(120.0, 5, true, false, 1.0f, 0.05, 350, 64, false);
	REQUIRE(midGrid.rms > 0.005);
	REQUIRE(midGrid.stepAdvances >= 2);

	// 3. BPM scaling: at 180 BPM vs 120 BPM (same duration ~0.5s), 180 BPM advances ~1.5x more steps.
	const auto playing180 = runSyncedArp(180.0, 5, true, false, 1.0f, 0.0, 350, 64, false);
	REQUIRE(playing180.rms > 0.005);
	REQUIRE(playing180.stepAdvances > playing120.stepAdvances);

	// 4. Live noteOn while transport is playing mid-step (1 note held): starts sounding by next step boundary
	//    and repeats steps cleanly.
	{
		const auto singleNote = runSyncedArp(120.0, 5, true, false, 1.0f, 0.01, 200, 64, false, true);
		REQUIRE(singleNote.rms > 0.005);
	}

	// 5. arp_note_prob = 0 still produces silence even when synced + playing
	const auto probZero = runSyncedArp(120.0, 5, true, false, 0.0f, 0.0, 128, 64, false);
	REQUIRE(probZero.rms < 1e-6);

	// 6. arp_bypass = true with synced ARP plays held notes directly (non-zero audio, no arp step advances)
	const auto bypassed = runSyncedArp(120.0, 5, true, true, 1.0f, 0.0, 64, 64, false);
	REQUIRE(bypassed.rms > 0.005);
	REQUIRE(bypassed.stepAdvances == 0);

	// 7. Free time (syncLevel = 0) while transport is playing also produces audio
	const auto freeTime = runSyncedArp(120.0, 0, true, false, 1.0f, 0.0, 200, 64, false);
	REQUIRE(freeTime.rms > 0.005);

	// 8. Transport stopped (isPlaying = false) with syncLevel != 0 falls back to free-running rate and produces audio
	const auto stoppedFallback = runSyncedArp(120.0, 5, false, false, 1.0f, 0.0, 200, 64, false);
	REQUIRE(stoppedFallback.rms > 0.005);

	// 9. High-BPM multi-tick step coverage: at 600 BPM with syncLevel = 9 (SYNC_LEVEL_256TH, ticksPerPeriod = 3),
	//    1 internal 64-sample chunk advances ~1.3932 ticks so tickNow skips ~30% of integer ticks (and grid multiples of 3).
	//    Over 32 blocks * 64 = 2048 samples (~0.4644 beats = 44.58 ticks -> ticks 0..43), triggers occur at
	//    0, 3, 6, ..., 42 (15 triggers -> 14 step advances), which would miss steps if only tickNow were evaluated.
	const auto highBpm = runSyncedArp(600.0, 9, true, false, 1.0f, 0.0, 32, 64, false);
	REQUIRE(highBpm.rms > 0.005);
	REQUIRE(highBpm.stepAdvances == 14);

	// 10. Regression: transport stop at PPQ ~0.20 -> restart at PPQ 0.00 (<= 0.25 beat jump) must snap
	//     chunkPpqAccumulator_ back to 0.00 and trigger beat-0 immediately (firstVoiceBlock <= 4).
	{
		deluge::vst::SynthProcessor p;
		TestPlayHead ph;
		ph.bpm = 120.0;
		ph.ppq = 0.0;
		ph.playing = true;
		p.setPlayHead(&ph);
		p.prepareToPlay(44100.0, 64);

		setChoice(p, "arp_mode", 1); // Arp
		setChoice(p, "arp_sync", 5); // 1/8 (0.5 beats = 48 ticks)
		setNorm(p, "arp_note_prob", 1.0f);
		setNorm(p, "arp_gate", 0.3f);
		setNorm(p, "arp_sequence_length", 0.5f);

		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer emptyMidi;
		// Advance 70 blocks (~0.203 beats, tick 19) while playing, then stop transport.
		for (int b = 0; b < 70; ++b) {
			p.processBlock(audio, emptyMidi);
			ph.advance(64, 44100.0);
		}
		ph.playing = false;
		p.processBlock(audio, emptyMidi);

		// Restart transport at PPQ 0.00 with noteOn on beat 0.
		ph.ppq = 0.0;
		ph.playing = true;
		int firstVoiceBlock = -1;
		for (int b = 0; b < 8; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
			}
			p.processBlock(audio, midi);
			ph.advance(64, 44100.0);
			if (firstVoiceBlock < 0 && p.getActiveVoiceCount() > 0) {
				firstVoiceBlock = b;
			}
		}
		REQUIRE(firstVoiceBlock >= 0);
		REQUIRE(firstVoiceBlock <= 4);
		p.releaseResources();
	}

	// 11. Regression: short loop / backward PPQ jump (<= 0.25 beats, e.g. 0.24 -> 0.00) while playing
	//     resyncs chunkPpqAccumulator_ and keeps advancing arp steps cleanly.
	{
		deluge::vst::SynthProcessor p;
		TestPlayHead ph;
		ph.bpm = 120.0;
		ph.ppq = 0.0;
		ph.playing = true;
		p.setPlayHead(&ph);
		p.prepareToPlay(44100.0, 64);

		setChoice(p, "arp_mode", 1);
		setChoice(p, "arp_sync", 5); // 1/8 (0.5 beats)
		setNorm(p, "arp_note_prob", 1.0f);
		setNorm(p, "arp_gate", 0.3f);
		setNorm(p, "arp_sequence_length", 0.5f);

		juce::AudioBuffer<float> audio(2, 64);
		int prevStep = -1;
		// Advance ~83 blocks * 64 samples @ 120 BPM ~= 0.2409 beats (just under 0.25)
		for (int b = 0; b < 83; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<uint8_t>(110)), 0);
			}
			p.processBlock(audio, midi);
			ph.advance(64, 44100.0);
			prevStep = p.getArpStepIndex();
		}
		REQUIRE(ph.ppq >= 0.23);
		REQUIRE(ph.ppq <= 0.25);

		// Loop back to PPQ 0.00 while staying playing=true (backward jump <= 0.25 beats).
		ph.ppq = 0.0;
		int stepAdvancesAfterLoop = 0;
		int firstVoiceAfterLoop = -1;
		for (int b = 0; b < 350; ++b) {
			audio.clear();
			juce::MidiBuffer emptyMidi;
			p.processBlock(audio, emptyMidi);
			ph.advance(64, 44100.0);
			if (firstVoiceAfterLoop < 0 && p.getActiveVoiceCount() > 0) {
				firstVoiceAfterLoop = b;
			}
			const int step = p.getArpStepIndex();
			if (prevStep >= 0 && step != prevStep) {
				++stepAdvancesAfterLoop;
			}
			prevStep = step;
		}
		REQUIRE(firstVoiceAfterLoop >= 0);
		REQUIRE(firstVoiceAfterLoop <= 4);
		REQUIRE(stepAdvancesAfterLoop >= 2);
		p.releaseResources();
	}

	// 12. Regression: steady-state 48000 Hz with non-power-of-two block size (137 samples)
	//     produces smooth advancing synced arp steps with no double-firing or stalled ticks.
	{
		deluge::vst::SynthProcessor p;
		TestPlayHead ph;
		ph.bpm = 120.0;
		ph.ppq = 0.0;
		ph.playing = true;
		p.setPlayHead(&ph);
		constexpr double kSampleRate48k = 48000.0;
		constexpr int kOddBlockSize = 137;
		p.prepareToPlay(kSampleRate48k, kOddBlockSize);

		setChoice(p, "arp_mode", 1);
		setChoice(p, "arp_sync", 5); // 1/8 = 0.5 beats (4 steps/sec @ 120 BPM)
		setNorm(p, "arp_note_prob", 1.0f);
		setNorm(p, "arp_gate", 0.3f);
		setNorm(p, "arp_sequence_length", 0.5f);

		// 360 blocks * 137 samples = 49,320 samples (1.0275 s @ 48 kHz ~= 2.055 beats -> 5 triggers: 0, 0.5, ..., 2.0)
		// Sequence length 0.5 cycles over 8 steps, so 48 kHz steady-state must advance smoothly with >= 4 step advances.
		constexpr int kNumBlocks = 360;
		std::vector<float> audioOut;
		audioOut.reserve(static_cast<std::size_t>(kNumBlocks * kOddBlockSize * 2));
		juce::AudioBuffer<float> audio(2, kOddBlockSize);

		int prevStep = -1;
		int stepAdvances = 0;
		int firstVoiceBlock = -1;
		for (int b = 0; b < kNumBlocks; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<uint8_t>(110)), 0);
			}
			p.processBlock(audio, midi);
			ph.advance(kOddBlockSize, kSampleRate48k);
			if (firstVoiceBlock < 0 && p.getActiveVoiceCount() > 0) {
				firstVoiceBlock = b;
			}
			const int step = p.getArpStepIndex();
			if (prevStep >= 0 && step != prevStep) {
				++stepAdvances;
			}
			prevStep = step;
			const float* l = audio.getReadPointer(0);
			const float* r = audio.getReadPointer(1);
			for (int i = 0; i < kOddBlockSize; ++i) {
				audioOut.push_back(l[i]);
				audioOut.push_back(r[i]);
			}
		}
		REQUIRE(computeRms(audioOut) > 0.005);
		REQUIRE(firstVoiceBlock >= 0);
		REQUIRE(firstVoiceBlock <= 4);
		REQUIRE(stepAdvances >= 4);
		REQUIRE(stepAdvances <= 8);
		p.releaseResources();
	}

	// 13. Official-firmware (<firmwareVersion>3.1.0</firmwareVersion>, <arpeggiator mode="up" syncLevel="6">)
	//     and arp_bypass true -> false while holding a note after the bypassed voice finishes (skippingRendering == true)
	//     both render audio and advance arp steps cleanly.
	{
		const char* officialArpXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="3.1.0" earliestCompatibleFirmware="3.0.0" polyphonic="poly" mode="subtractive">
  <osc1 type="saw" volume="0x7FFFFFFF"/>
  <osc2 type="square" volume="0x00000000"/>
  <defaultParams
    arpeggiatorRate="0x00000000"
    arpeggiatorGate="0x20000000"
    volume="0x7FFFFFFF"
    oscAVolume="0x7FFFFFFF"
    oscBVolume="0x80000000">
    <envelope1 attack="0x80000000" decay="0x80000000" sustain="0x80000000" release="0x80000000"/>
    <patchCables>
      <patchCable source="velocity" destination="volume" polarity="bipolar" amount="0x3FFFFFE8"/>
    </patchCables>
  </defaultParams>
  <arpeggiator mode="up" syncLevel="6" numOctaves="1"/>
</sound>)xml";

		deluge::vst::SynthProcessor p;
		TestPlayHead ph;
		ph.bpm = 120.0;
		ph.ppq = 0.0;
		ph.playing = true;
		p.setPlayHead(&ph);
		REQUIRE(p.loadDelugeXmlPreset(officialArpXml, "Desert Fever Fixture") == Error::NONE);
		p.prepareToPlay(44100.0, 64);

		// Verify official firmware parsing set arp_mode=Arp (1) and syncLevel=6 -> internal 5 (1/8)
		REQUIRE(p.getApvts().getRawParameterValue("arp_mode")->load() > 0.5f);
		REQUIRE(static_cast<int>(std::llround(p.getApvts().getRawParameterValue("arp_sync")->load())) == 5);
		setNorm(p, "arp_sequence_length", 0.5f);

		// Start with arp_bypass = true while holding notes, and render until the fast-decay bypassed voices finish
		// (activeVoiceCount == 0) plus extra blocks so Sound enters skippingRendering == true.
		setChoice(p, "arp_bypass", 1);
		juce::AudioBuffer<float> audio(2, 64);
		int sawActiveWhileBypassed = 0;
		int idleBlocksAfterVoiceFinish = 0;
		for (int b = 0; b < 400; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
			}
			p.processBlock(audio, midi);
			ph.advance(64, 44100.0);
			if (p.getActiveVoiceCount() > 0) {
				++sawActiveWhileBypassed;
			}
			else if (sawActiveWhileBypassed > 0) {
				++idleBlocksAfterVoiceFinish;
				if (idleBlocksAfterVoiceFinish >= 16) {
					break;
				}
			}
		}
		REQUIRE(sawActiveWhileBypassed > 0);
		REQUIRE(idleBlocksAfterVoiceFinish >= 16);
		REQUIRE(p.getActiveVoiceCount() == 0);

		// Now toggle arp_bypass -> false while notes remain held; synced arp resumes immediately (even on beat/tick
		// boundaries and even with free-running arp_sync == 0), renders audio, and advances multiple steps.
		setChoice(p, "arp_bypass", 0);
		std::vector<float> postBypassAudio;
		postBypassAudio.reserve(350 * 64 * 2);
		int prevStep = p.getArpStepIndex();
		int stepAdvances = 0;
		int firstWakeVoiceBlock = -1;
		for (int b = 0; b < 350; ++b) {
			audio.clear();
			juce::MidiBuffer emptyMidi;
			p.processBlock(audio, emptyMidi);
			ph.advance(64, 44100.0);
			if (firstWakeVoiceBlock < 0 && p.getActiveVoiceCount() > 0) {
				firstWakeVoiceBlock = b;
			}
			const int step = p.getArpStepIndex();
			if (prevStep >= 0 && step != prevStep) {
				++stepAdvances;
			}
			prevStep = step;
			const float* l = audio.getReadPointer(0);
			const float* r = audio.getReadPointer(1);
			for (int i = 0; i < 64; ++i) {
				postBypassAudio.push_back(l[i]);
				postBypassAudio.push_back(r[i]);
			}
		}
		REQUIRE(firstWakeVoiceBlock >= 0);
		REQUIRE(computeRms(postBypassAudio) > 0.005);
		REQUIRE(stepAdvances >= 2);
		p.releaseResources();
	}

	// 14. Regression (free-running arp): arp_bypass true -> false while holding a note after the bypassed voice
	//     finishes (skippingRendering == true) must wake Sound immediately via reassessRenderSkippingStatus.
	{
		const char* freeArpXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="3.1.0" earliestCompatibleFirmware="3.0.0" polyphonic="poly" mode="subtractive">
  <osc1 type="saw" volume="0x7FFFFFFF"/>
  <osc2 type="square" volume="0x00000000"/>
  <defaultParams
    arpeggiatorRate="0x20000000"
    arpeggiatorGate="0x20000000"
    volume="0x7FFFFFFF"
    oscAVolume="0x7FFFFFFF"
    oscBVolume="0x80000000">
    <envelope1 attack="0x80000000" decay="0x80000000" sustain="0x80000000" release="0x80000000"/>
    <patchCables>
      <patchCable source="velocity" destination="volume" polarity="bipolar" amount="0x3FFFFFE8"/>
    </patchCables>
  </defaultParams>
  <arpeggiator mode="up" syncLevel="0" numOctaves="1"/>
</sound>)xml";

		deluge::vst::SynthProcessor p;
		p.loadDelugeXmlPreset(freeArpXml, "Free Arp Bypass Fixture");
		p.prepareToPlay(44100.0, 64);
		setNorm(p, "arp_sequence_length", 0.5f);
		setChoice(p, "arp_bypass", 1);

		juce::AudioBuffer<float> audio(2, 64);
		int sawActiveWhileBypassed = 0;
		int idleBlocksAfterVoiceFinish = 0;
		for (int b = 0; b < 400; ++b) {
			audio.clear();
			juce::MidiBuffer midi;
			if (b == 0) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
			}
			p.processBlock(audio, midi);
			if (p.getActiveVoiceCount() > 0) {
				++sawActiveWhileBypassed;
			}
			else if (sawActiveWhileBypassed > 0) {
				++idleBlocksAfterVoiceFinish;
				if (idleBlocksAfterVoiceFinish >= 16) {
					break;
				}
			}
		}
		REQUIRE(sawActiveWhileBypassed > 0);
		REQUIRE(idleBlocksAfterVoiceFinish >= 16);
		REQUIRE(p.getActiveVoiceCount() == 0);

		setChoice(p, "arp_bypass", 0);
		std::vector<float> postBypassAudio;
		postBypassAudio.reserve(350 * 64 * 2);
		int prevStep = p.getArpStepIndex();
		int stepAdvances = 0;
		for (int b = 0; b < 350; ++b) {
			audio.clear();
			juce::MidiBuffer emptyMidi;
			p.processBlock(audio, emptyMidi);
			const int step = p.getArpStepIndex();
			if (prevStep >= 0 && step != prevStep) {
				++stepAdvances;
			}
			prevStep = step;
			const float* l = audio.getReadPointer(0);
			const float* r = audio.getReadPointer(1);
			for (int i = 0; i < 64; ++i) {
				postBypassAudio.push_back(l[i]);
				postBypassAudio.push_back(r[i]);
			}
		}
		REQUIRE(computeRms(postBypassAudio) > 0.005);
		REQUIRE(stepAdvances >= 2);
		p.releaseResources();
	}
}

TEST_CASE("SynthGoldenAndStateTest: sync level labels, file value 7 timing, and index 9 round-trip",
          "[ws4][synth][sync]") {
	juce::ScopedJuceInitialiser_GUI juceInit;

	const juce::StringArray kExpectedLabels{
	    "Off", "2 Bars", "Whole", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64", "1/128",
	};

	auto getChoiceParam = [](deluge::vst::SynthProcessor& p, const char* id) -> juce::AudioParameterChoice* {
		auto* param = dynamic_cast<juce::AudioParameterChoice*>(p.getApvts().getParameter(id));
		REQUIRE(param != nullptr);
		return param;
	};
	auto setChoice = [](deluge::vst::SynthProcessor& p, const char* id, int choiceIdx) {
		auto* param = p.getApvts().getParameter(id);
		REQUIRE(param != nullptr);
		param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(choiceIdx)));
	};
	auto setNorm = [](deluge::vst::SynthProcessor& p, const char* id, float normVal) {
		auto* param = p.getApvts().getParameter(id);
		REQUIRE(param != nullptr);
		param->setValueNotifyingHost(normVal);
	};

	// 1. All 4 DelugeSynth sync parameters expose the exact 10 choice strings matching Deluge tick lengths.
	{
		deluge::vst::SynthProcessor p;
		for (const char* id : {"arp_sync", "lfo1_sync", "delay_sync", "sidechain_sync"}) {
			INFO("param: " << id);
			auto* choice = getChoiceParam(p, id);
			REQUIRE(choice->choices.size() == kExpectedLabels.size());
			for (int i = 0; i < kExpectedLabels.size(); ++i) {
				INFO("index: " << i);
				CHECK(choice->choices[i] == kExpectedLabels[i]);
			}
		}
	}

	// 2. File syncLevel='7' loads as arp_sync index 6, label '1/16', and steps every 0.25 beats
	//    (32 steps in 8 beats @ 120 BPM).
	{
		struct FixedPlayHead final : juce::AudioPlayHead {
			double bpm{120.0};
			double ppq{0.0};
			bool playing{true};
			juce::Optional<PositionInfo> getPosition() const override {
				PositionInfo info;
				info.setBpm(bpm);
				info.setPpqPosition(ppq);
				info.setIsPlaying(playing);
				return info;
			}
			void advance(int numSamples, double sampleRate) noexcept {
				if (playing && sampleRate > 0.0 && bpm > 0.0) {
					ppq += (static_cast<double>(numSamples) / sampleRate) * (bpm / 60.0);
				}
			}
		};

		const char* arpSync7Xml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="4.1.4-alpha" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive">
  <osc1 type="saw" volume="0x7FFFFFFF"/>
  <osc2 type="square" volume="0x00000000"/>
  <defaultParams
    arpeggiatorRate="0x00000000"
    arpeggiatorGate="0x20000000"
    volume="0x7FFFFFFF"
    oscAVolume="0x7FFFFFFF"
    oscBVolume="0x80000000">
    <envelope1 attack="0x80000000" decay="0x80000000" sustain="0x80000000" release="0x80000000"/>
    <patchCables>
      <patchCable source="velocity" destination="volume" polarity="bipolar" amount="0x3FFFFFE8"/>
    </patchCables>
  </defaultParams>
  <arpeggiator mode="up" syncLevel="7" numOctaves="1"/>
</sound>)xml";

		deluge::vst::SynthProcessor p;
		FixedPlayHead ph;
		p.setPlayHead(&ph);
		REQUIRE(p.loadDelugeXmlPreset(arpSync7Xml, "Arp Sync 7 Fixture") == Error::NONE);
		p.prepareToPlay(44100.0, 64);

		auto* arpSync = getChoiceParam(p, "arp_sync");
		REQUIRE(static_cast<int>(std::llround(p.getApvts().getRawParameterValue("arp_sync")->load())) == 6);
		CHECK(arpSync->getCurrentChoiceName() == "1/16");
		setNorm(p, "arp_sequence_length", 0.5f);

		juce::AudioBuffer<float> audio(2, 64);
		int prevStep = -1;
		int stepAdvances = 0;
		bool firstBlock = true;
		while (ph.ppq < 8.0) {
			audio.clear();
			juce::MidiBuffer midi;
			if (firstBlock) {
				midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(110)), 0);
				midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<uint8_t>(110)), 0);
				firstBlock = false;
			}
			p.processBlock(audio, midi);
			const int step = p.getArpStepIndex();
			if (prevStep >= 0 && step != prevStep) {
				++stepAdvances;
			}
			prevStep = step;
			ph.advance(64, 44100.0);
		}
		// Over 8 beats at 0.25 beats/step, triggers occur at 0.00, 0.25, ..., 7.75 (32 steps; 31 advances from step 0).
		const int stepCount = stepAdvances + 1;
		CHECK(stepCount == 32);
		p.releaseResources();
	}

	// 3. Save and reload arp_sync index 9 preserves index 9 (not clamped to 8), and file value 10 loads as index 9.
	{
		deluge::vst::SynthProcessor p;
		p.prepareToPlay(44100.0, 64);
		setChoice(p, "arp_sync", 9);

		juce::MemoryBlock state;
		p.getStateInformation(state);
		p.releaseResources();

		deluge::vst::SynthProcessor p2;
		p2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		CHECK(static_cast<int>(std::llround(p2.getApvts().getRawParameterValue("arp_sync")->load())) == 9);
	}
	{
		const char* arpSync10Xml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="4.1.4-alpha" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive">
  <osc1 type="saw" volume="0x7FFFFFFF"/>
  <arpeggiator mode="up" syncLevel="10" numOctaves="1"/>
</sound>)xml";
		deluge::vst::SynthProcessor p;
		REQUIRE(p.loadDelugeXmlPreset(arpSync10Xml, "Arp Sync 10 Fixture") == Error::NONE);
		CHECK(static_cast<int>(std::llround(p.getApvts().getRawParameterValue("arp_sync")->load())) == 9);
	}
}

TEST_CASE("SynthGoldenAndStateTest: envelopes 3 and 4 release on note-off", "[ws4][envelope]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	// Envelope 1 rings on after the note, so only the release of the envelope that opens the filter can quieten it.
	for (int env : {2, 3, 4}) {
		INFO("envelope " << env);
		const std::string n = std::to_string(env);
		const std::string xml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="4.1.4-alpha" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive">
  <osc1 type="square" volume="0x7FFFFFFF" retrigPhase="0"/>
  <osc2 type="square" volume="0x00000000"/>
  <defaultParams volume="0x7FFFFFFF" oscAVolume="0x7FFFFFFF" oscBVolume="0x80000000"
    lpfFrequency="0x80000000" lpfResonance="0x80000000">
    <envelope1 attack="0x80000000" decay="0x7FFFFFFF" sustain="0x7FFFFFFF" release="0x7FFFFFFF"/>
    <envelope)xml" + n + R"xml( attack="0x80000000" decay="0x80000000" sustain="0x7FFFFFFF" release="0x80000000"/>
    <patchCables>
      <patchCable source="envelope)xml" + n + R"xml(" destination="lpfFrequency" amount="0x3FFFFFE8"/>
    </patchCables>
  </defaultParams>
</sound>)xml";
		deluge::vst::SynthProcessor proc;
		REQUIRE(proc.loadDelugeXmlPreset(xml, "env") == Error::NONE);
		proc.prepareToPlay(44100.0, 64);
		juce::AudioBuffer<float> audio(2, 64);
		const auto rms = [&](int blocks, const juce::MidiMessage& message) {
			double sum = 0.0;
			for (int b = 0; b < blocks; ++b) {
				juce::MidiBuffer midi;
				if (b == 0) {
					midi.addEvent(message, 0);
				}
				audio.clear();
				proc.processBlock(audio, midi);
				if (b >= blocks / 2) {
					sum += static_cast<double>(audio.getRMSLevel(0, 0, 64));
				}
			}
			return sum / (blocks - blocks / 2);
		};
		const double held = rms(200, juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(127)));
		const double released = rms(200, juce::MidiMessage::noteOff(1, 60));
		INFO("held " << held << " released " << released);
		CHECK(held > 0.01);
		CHECK(released < held * 0.5);
		proc.releaseResources();
	}
}
