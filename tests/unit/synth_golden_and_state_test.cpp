#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "host_shim/memory_shim.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <juce_events/juce_events.h>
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
