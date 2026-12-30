#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "host_shim/memory_shim.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

struct TimingPlayHead final : juce::AudioPlayHead {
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
};

/// An instant-attack pluck that falls silent between notes, so the first non-silent sample is the note's start.
std::string pluckXml(const std::string& arpeggiator) {
	return R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="4.1.4-alpha" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive">
  <osc1 type="square" volume="0x7FFFFFFF" retrigPhase="0"/>
  <osc2 type="square" volume="0x00000000"/>
  <defaultParams arpeggiatorRate="0x00000000" arpeggiatorGate="0x80000000" volume="0x7FFFFFFF"
    oscAVolume="0x7FFFFFFF" oscBVolume="0x80000000">
    <envelope1 attack="0x80000000" decay="0x80000000" sustain="0x80000000" release="0x80000000"/>
  </defaultParams>
)xml" + arpeggiator + "\n</sound>";
}

struct Render {
	std::vector<float> left;
	int latency{0};
};

/// Renders `total` samples with a note-on at each position, all timed in samples from the start.
Render renderNotes(const std::string& xml, const std::vector<int>& noteOns, int total, int block, double sampleRate,
                   double bpm = 0.0) {
	deluge::vst::SynthProcessor proc;
	TimingPlayHead playHead;
	playHead.playing = bpm > 0.0;
	playHead.bpm = playHead.playing ? bpm : 120.0;
	proc.setPlayHead(&playHead);
	REQUIRE(proc.loadDelugeXmlPreset(xml, "pluck") == Error::NONE);
	proc.prepareToPlay(sampleRate, block);
	Render out;
	out.latency = proc.getLatencySamples();
	juce::AudioBuffer<float> audio(2, block);
	int note = 48;
	for (int pos = 0; pos < total; pos += block) {
		juce::MidiBuffer midi;
		for (int on : noteOns) {
			if (on >= pos && on < pos + block) {
				midi.addEvent(juce::MidiMessage::noteOn(1, note++, static_cast<uint8_t>(127)), on - pos);
			}
		}
		audio.clear();
		proc.processBlock(audio, midi);
		out.left.insert(out.left.end(), audio.getReadPointer(0), audio.getReadPointer(0) + block);
		playHead.ppq = (static_cast<double>(pos + block) / sampleRate) * (playHead.bpm / 60.0);
	}
	proc.releaseResources();
	return out;
}

/// Positions where sound starts after at least 200 silent samples, with the reported latency taken off.
std::vector<int> onsets(const Render& r) {
	std::vector<int> found;
	int quiet = 200;
	for (int i = 0; i < static_cast<int>(r.left.size()); ++i) {
		if (std::abs(r.left[static_cast<std::size_t>(i)]) > 1.0e-3f) {
			if (quiet >= 200) {
				found.push_back(i - r.latency);
			}
			quiet = 0;
		}
		else {
			++quiet;
		}
	}
	return found;
}

} // namespace

TEST_CASE("SynthTimingTest: notes start on their own sample at every rate and block size", "[ws4][timing]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	const std::vector<int> noteOns{640, 8001, 16017, 24040, 32063, 40500};
	const std::string xml = pluckXml("");

	for (double sampleRate : {44100.0, 48000.0, 88200.0, 96000.0}) {
		for (int block : {64, 100, 512}) {
			INFO("sampleRate " << sampleRate << " block " << block);
			const auto found = onsets(renderNotes(xml, noteOns, 48000, block, sampleRate));
			REQUIRE(found.size() == noteOns.size());
			// The attack takes a few samples to pass the detection threshold, the same few for every note.
			const int rise = static_cast<int>(std::lround(12.0 * sampleRate / 44100.0));
			for (std::size_t i = 0; i < found.size(); ++i) {
				const int late = found[i] - noteOns[i];
				INFO("note " << i << " late by " << late);
				CHECK(late >= 0);
				CHECK(late <= rise);
			}
		}
	}
}

TEST_CASE("SynthTimingTest: a synced arpeggiator steps on the beat", "[ws4][timing]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	const std::string xml = pluckXml("<arpeggiator mode=\"up\" syncLevel=\"6\" numOctaves=\"1\"/>"); // 1/8 notes

	for (double bpm : {97.0, 120.0, 173.0}) {
		for (int block : {64, 100, 512}) {
			INFO("bpm " << bpm << " block " << block);
			const auto found = onsets(renderNotes(xml, {0}, 96000, block, 44100.0, bpm));
			const double samplesPerStep = 0.5 * 60.0 / bpm * 44100.0;
			REQUIRE(found.size() >= 7);
			for (std::size_t i = 0; i < found.size(); ++i) {
				const double late = found[i] - static_cast<double>(i) * samplesPerStep;
				INFO("step " << i << " late by " << late);
				CHECK(late >= 0.0);
				CHECK(late <= 14.0);
			}
		}
	}
}

TEST_CASE("SynthTimingTest: cutting chunks at events and ticks never allocates", "[ws4][timing][rt_safety]") {
	juce::ScopedJuceInitialiser_GUI juceInit;
	deluge::vst::SynthProcessor proc;
	TimingPlayHead playHead;
	playHead.playing = true;
	proc.setPlayHead(&playHead);
	REQUIRE(proc.loadDelugeXmlPreset(pluckXml("<arpeggiator mode=\"up\" syncLevel=\"9\" numOctaves=\"1\"/>"), "arp")
	        == Error::NONE);
	proc.prepareToPlay(44100.0, 512);
	juce::AudioBuffer<float> audio(2, 512);
	std::vector<juce::MidiBuffer> midi(20);
	for (int b = 0; b < 20; ++b) {
		for (int i = 0; i < 24; ++i) {
			const int note = 40 + i;
			midi[static_cast<std::size_t>(b)].addEvent((b % 2) == 0
			                                               ? juce::MidiMessage::noteOn(1, note, static_cast<uint8_t>(100))
			                                               : juce::MidiMessage::noteOff(1, note),
			                                           i * 21);
		}
	}
	deluge::vst::resetRtAllocViolationCounts();
	{
		deluge::vst::RtAllocGuard guard;
		for (auto& events : midi) {
			proc.processBlock(audio, events);
			playHead.ppq += (512.0 / 44100.0) * 2.0;
		}
	}
	REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
	REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
	proc.releaseResources();
}
