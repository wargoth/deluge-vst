#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "host_shim/vst_state_envelope.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <numbers>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[noreturn]] void fail(const std::string& msg) {
	throw std::runtime_error(msg);
}

void check(bool cond, const std::string& msg) {
	if (!cond) {
		fail(msg);
	}
}

std::string readFileUtf8(const std::filesystem::path& p) {
	std::ifstream in(p, std::ios::binary);
	check(in.good(), "Failed to open file: " + p.string());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

juce::MemoryBlock readFileBytes(const std::filesystem::path& p) {
	std::ifstream in(p, std::ios::binary | std::ios::ate);
	check(in.good(), "Failed to open binary file: " + p.string());
	const std::streamoff size = in.tellg();
	check(size >= 0, "Failed to determine file size: " + p.string());
	in.seekg(0, std::ios::beg);
	juce::MemoryBlock block(static_cast<std::size_t>(size));
	if (size > 0) {
		in.read(static_cast<char*>(block.getData()), size);
		check(in.good(), "Failed to read binary file: " + p.string());
	}
	return block;
}

std::vector<uint8_t> extractVstPresetCompBytes(const juce::MemoryBlock& presetBytes) {
	constexpr std::size_t kHeaderSize = 48;
	check(presetBytes.getSize() >= kHeaderSize + 12, "vstpreset too small");
	const auto* data = static_cast<const std::uint8_t*>(presetBytes.getData());
	check(std::string_view(reinterpret_cast<const char*>(data), 4) == "VST3", "Invalid vstpreset magic");

	auto readI64LE = [&](std::size_t off) -> std::int64_t {
		std::int64_t v = 0;
		for (int b = 0; b < 8; ++b) {
			v |= static_cast<std::int64_t>(data[off + static_cast<std::size_t>(b)]) << (b * 8);
		}
		return v;
	};
	auto readI32LE = [&](std::size_t off) -> std::int32_t {
		std::int32_t v = 0;
		for (int b = 0; b < 4; ++b) {
			v |= static_cast<std::int32_t>(data[off + static_cast<std::size_t>(b)]) << (b * 8);
		}
		return v;
	};

	const std::int64_t listOffset = readI64LE(40);
	check(listOffset >= static_cast<std::int64_t>(kHeaderSize) &&
	          static_cast<std::size_t>(listOffset) <= presetBytes.getSize() - 8,
	      "vstpreset list offset out of bounds");
	const std::size_t listOff = static_cast<std::size_t>(listOffset);
	check(std::string_view(reinterpret_cast<const char*>(data + listOff), 4) == "List",
	      "Missing vstpreset List chunk");
	const std::int32_t entryCount = readI32LE(listOff + 4);
	check(entryCount > 0, "Empty vstpreset chunk list");
	check(static_cast<std::size_t>(entryCount) <= (presetBytes.getSize() - listOff - 8) / 20,
	      "Truncated vstpreset chunk list");

	for (std::int32_t i = 0; i < entryCount; ++i) {
		const std::size_t eOff = listOff + 8 + static_cast<std::size_t>(i) * 20;
		const std::string_view id(reinterpret_cast<const char*>(data + eOff), 4);
		const std::int64_t chunkOff = readI64LE(eOff + 4);
		const std::int64_t chunkSize = readI64LE(eOff + 12);
		if (id == "Comp") {
			check(chunkOff >= static_cast<std::int64_t>(kHeaderSize) && chunkSize >= 0 &&
			          chunkOff <= listOffset && chunkSize <= listOffset - chunkOff,
			      "vstpreset Comp chunk bounds invalid");
			return std::vector<uint8_t>(data + chunkOff, data + chunkOff + chunkSize);
		}
	}
	fail("vstpreset missing Comp chunk");
}

std::string extractVstPresetCompXml(const juce::MemoryBlock& presetBytes) {
	const auto compBytes = extractVstPresetCompBytes(presetBytes);
	return std::string(reinterpret_cast<const char*>(compBytes.data()), compBytes.size());
}

std::vector<uint8_t> decodeRoundTripStateBytes(const juce::MemoryBlock& hostState) {
	if (auto head = juce::AudioProcessor::getXmlFromBinary(hostState.getData(), static_cast<int>(hostState.getSize()))) {
		if (auto* compEl = head->getChildByName("IComponent")) {
			juce::MemoryBlock compBytes;
			if (compBytes.fromBase64Encoding(compEl->getAllSubText())) {
				const auto* ptr = static_cast<const uint8_t*>(compBytes.getData());
				return std::vector<uint8_t>(ptr, ptr + compBytes.getSize());
			}
		}
	}
	const auto* ptr = static_cast<const uint8_t*>(hostState.getData());
	return std::vector<uint8_t>(ptr, ptr + hostState.getSize());
}

std::string decodeRoundTripStateXml(const juce::MemoryBlock& hostState) {
	const auto bytes = decodeRoundTripStateBytes(hostState);
	return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

deluge::vst::ParsedStateEnvelope parseHostStateEnvelopeOrFail(std::span<const uint8_t> bytes,
                                                              const std::string& context) {
	deluge::vst::ParsedStateEnvelope env;
	std::string err;
	check(deluge::vst::parseStateEnvelope(bytes, env, &err, /*allowTrailingJuceFooter=*/true),
	      context + ": invalid state envelope: " + err);
	return env;
}

void assertEmbeddedAssetsMatch(const deluge::vst::ParsedStateEnvelope& expected,
                               const deluge::vst::ParsedStateEnvelope& actual,
                               const std::string& context) {
	check(actual.assets.size() == expected.assets.size(),
	      context + ": embedded asset count mismatch (expected " + std::to_string(expected.assets.size()) +
	          ", got " + std::to_string(actual.assets.size()) + ")");
	for (std::size_t i = 0; i < expected.assets.size(); ++i) {
		check(actual.assets[i].key == expected.assets[i].key,
		      context + ": embedded asset key mismatch at index " + std::to_string(i));
		check(actual.assets[i].kind == expected.assets[i].kind,
		      context + ": embedded asset kind mismatch at index " + std::to_string(i));
		check(actual.assets[i].encoding == expected.assets[i].encoding,
		      context + ": embedded asset encoding mismatch at index " + std::to_string(i));
		check(actual.assets[i].data == expected.assets[i].data,
		      context + ": embedded asset payload bytes mismatch for key '" + expected.assets[i].key + "'");
	}
}

std::string parsePatchNameFromStateXml(std::string_view stateBytes) {
	// JUCE VST3 wrapper appends a binary JUCEPrivateData trailer after </delugeVstState>.
	std::string_view xmlView = stateBytes;
	if (const auto endTag = xmlView.rfind("</delugeVstState>"); endTag != std::string_view::npos) {
		xmlView = xmlView.substr(0, endTag + std::string_view("</delugeVstState>").size());
	}
	const juce::String text(xmlView.data(), xmlView.size());
	auto parsed = juce::XmlDocument::parse(text);
	if (parsed != nullptr && parsed->hasTagName("delugeVstState") && parsed->hasAttribute("patchName")) {
		return parsed->getStringAttribute("patchName").toStdString();
	}
	return {};
}

bool stateXmlUsesSampleOrWavetableOsc(std::string_view stateXml) {
	const juce::String text(stateXml.data(), stateXml.size());
	auto parsed = juce::XmlDocument::parse(text);
	if (parsed == nullptr) {
		return false;
	}
	auto* soundEl = parsed->getChildByName("sound");
	if (soundEl == nullptr) {
		soundEl = parsed->getChildByName("synth");
	}
	if (soundEl == nullptr) {
		return false;
	}
	for (const char* oscTag : {"osc1", "osc2"}) {
		if (auto* oscEl = soundEl->getChildByName(oscTag)) {
			auto type = oscEl->getStringAttribute("type").toLowerCase();
			if (type.isEmpty()) {
				if (auto* typeEl = oscEl->getChildByName("type")) {
					type = typeEl->getAllSubText().trim().toLowerCase();
				}
			}
			if (type == "sample" || type == "wavetable") {
				return true;
			}
		}
	}
	return false;
}

void pumpMessageLoop(int ms = 35) {
	if (auto* mm = juce::MessageManager::getInstanceWithoutCreating()) {
		mm->runDispatchLoopUntil(ms);
	}
}

class HostPlayHead final : public juce::AudioPlayHead {
public:
	void setTransport(double bpm, bool isPlaying, double ppq, int64_t timeInSamples = 0) noexcept {
		bpm_ = bpm;
		playing_ = isPlaying;
		ppq_ = ppq;
		timeInSamples_ = timeInSamples;
	}

	void advanceSamples(int numSamples, double sampleRate) noexcept {
		if (playing_ && sampleRate > 0.0 && bpm_ > 0.0) {
			timeInSamples_ += static_cast<int64_t>(numSamples);
			ppq_ += (static_cast<double>(numSamples) / sampleRate) * (bpm_ / 60.0);
		}
	}

	juce::Optional<PositionInfo> getPosition() const override {
		PositionInfo info;
		info.setBpm(bpm_);
		info.setIsPlaying(playing_);
		info.setPpqPosition(ppq_);
		info.setTimeInSamples(timeInSamples_);
		info.setTimeSignature(TimeSignature{4, 4});
		return info;
	}

private:
	double bpm_{120.0};
	bool playing_{true};
	double ppq_{0.0};
	int64_t timeInSamples_{0};
};

juce::MemoryBlock wrapRawXmlAsVst3PluginState(std::string_view rawXml) {
	juce::XmlElement root("VST3PluginState");
	juce::MemoryBlock rawBytes(rawXml.data(), rawXml.size());
	root.createNewChildElement("IComponent")->addTextElement(rawBytes.toBase64Encoding());
	juce::MemoryBlock out;
	juce::AudioProcessor::copyXmlToBinary(root, out);
	return out;
}

std::unique_ptr<juce::AudioPluginInstance> loadVst3Bundle(juce::AudioPluginFormatManager& fmtMgr,
                                                          const std::filesystem::path& bundlePath,
                                                          double initialSampleRate, int initialBlockSize) {
	check(std::filesystem::exists(bundlePath), "VST3 bundle does not exist: " + bundlePath.string());

	juce::KnownPluginList knownPlugins;
	juce::OwnedArray<juce::PluginDescription> found;
	for (auto* fmt : fmtMgr.getFormats()) {
		if (fmt->getName().containsIgnoreCase("VST3")) {
			knownPlugins.scanAndAddFile(bundlePath.string(), false, found, *fmt);
		}
	}
	check(!found.isEmpty(), "Failed to scan VST3 bundle: " + bundlePath.string());

	juce::String err;
	auto inst = fmtMgr.createPluginInstance(*found[0], initialSampleRate, initialBlockSize, err);
	check(inst != nullptr, "Failed to instantiate VST3 bundle " + bundlePath.string() + ": " + err.toStdString());
	return inst;
}

juce::AudioProcessorParameter* findParamByName(juce::AudioProcessor& proc, std::string_view exactName) {
	for (auto* p : proc.getParameters()) {
		if (p != nullptr && p->getName(128).toStdString() == exactName) {
			return p;
		}
	}
	return nullptr;
}

void setHostParamNorm(juce::AudioProcessor& proc, std::string_view exactName, float normVal) {
	auto* p = findParamByName(proc, exactName);
	check(p != nullptr, "Missing VST3 parameter: " + std::string(exactName));
	p->setValueNotifyingHost(std::clamp(normVal, 0.0f, 1.0f));
}

void verifyEditorOpenClose(juce::AudioPluginInstance& inst, bool noGui) {
	if (noGui) {
		return;
	}
	check(inst.hasEditor(), "Plugin reports hasEditor() == false: " + inst.getName().toStdString());
	std::unique_ptr<juce::AudioProcessorEditor> editor(inst.createEditor());
	check(editor != nullptr, "createEditor() returned nullptr for " + inst.getName().toStdString());
	editor->setSize(900, 560);
	pumpMessageLoop(40);
	editor.reset();
	pumpMessageLoop(20);
}

struct AudioStats {
	double rmsL{0.0};
	double rmsR{0.0};
	double peakL{0.0};
	double peakR{0.0};
};

AudioStats measureStereo(const std::vector<float>& interleaved) {
	check(interleaved.size() % 2 == 0 && !interleaved.empty(), "Empty or non-stereo buffer");
	double sumSqL = 0.0;
	double sumSqR = 0.0;
	double peakL = 0.0;
	double peakR = 0.0;
	const std::size_t frames = interleaved.size() / 2;
	for (std::size_t i = 0; i < frames; ++i) {
		const float l = interleaved[i * 2];
		const float r = interleaved[i * 2 + 1];
		check(std::isfinite(l) && std::isfinite(r), "Non-finite audio sample detected");
		const double dl = static_cast<double>(l);
		const double dr = static_cast<double>(r);
		sumSqL += dl * dl;
		sumSqR += dr * dr;
		peakL = std::max(peakL, std::abs(dl));
		peakR = std::max(peakR, std::abs(dr));
	}
	return AudioStats{
	    .rmsL = std::sqrt(sumSqL / static_cast<double>(frames)),
	    .rmsR = std::sqrt(sumSqR / static_cast<double>(frames)),
	    .peakL = peakL,
	    .peakR = peakR,
	};
}

double computeRmsRange(const std::vector<float>& interleaved, std::size_t startFrame, std::size_t endFrame) {
	const std::size_t totalFrames = interleaved.size() / 2;
	const std::size_t s = std::min(startFrame, totalFrames);
	const std::size_t e = std::min(endFrame, totalFrames);
	if (e <= s) {
		return 0.0;
	}
	double sumSq = 0.0;
	for (std::size_t i = s; i < e; ++i) {
		const double l = static_cast<double>(interleaved[i * 2]);
		const double r = static_cast<double>(interleaved[i * 2 + 1]);
		check(std::isfinite(l) && std::isfinite(r), "Non-finite sample in RMS range");
		sumSq += 0.5 * (l * l + r * r);
	}
	return std::sqrt(sumSq / static_cast<double>(e - s));
}

std::vector<float> renderSynthSequence(juce::AudioPluginInstance& inst, HostPlayHead& playHead, double sampleRate,
                                       int blockSize, int totalFrames) {
	inst.setPlayHead(&playHead);
	inst.prepareToPlay(sampleRate, blockSize);
	pumpMessageLoop(30);

	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(totalFrames) * 2);
	juce::AudioBuffer<float> buf(2, blockSize);

	const int sustainEndFrame = static_cast<int>(sampleRate * 0.25);
	const int noteOffFrame = static_cast<int>(sampleRate * 0.30);
	bool sentNoteOn = false;
	bool sentMod = false;
	bool sentSustainOff = false;
	bool sentNoteOff = false;

	int pos = 0;
	while (pos < totalFrames) {
		const int n = std::min(blockSize, totalFrames - pos);
		buf.setSize(2, n, false, false, true);
		buf.clear();

		juce::MidiBuffer midi;
		if (!sentNoteOn) {
			midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
			midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
			midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(96)), 0);
			midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(92)), 0);
			sentNoteOn = true;
		}
		if (!sentMod && pos >= static_cast<int>(sampleRate * 0.08)) {
			midi.addEvent(juce::MidiMessage::pitchWheel(1, 10240), 0);
			sentMod = true;
		}
		if (!sentSustainOff && pos >= sustainEndFrame) {
			midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
			sentSustainOff = true;
		}
		if (!sentNoteOff && pos >= noteOffFrame) {
			midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
			midi.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
			midi.addEvent(juce::MidiMessage::noteOff(1, 67), 0);
			sentNoteOff = true;
		}

		inst.processBlock(buf, midi);
		playHead.advanceSamples(n, sampleRate);

		const float* l = buf.getReadPointer(0);
		const float* r = buf.getReadPointer(1);
		for (int i = 0; i < n; ++i) {
			check(std::isfinite(l[i]) && std::isfinite(r[i]), "Non-finite synth sample");
			out.push_back(l[i]);
			out.push_back(r[i]);
		}
		pos += n;
	}

	inst.releaseResources();
	inst.setPlayHead(nullptr);
	pumpMessageLoop(20);
	return out;
}

void runSynthTests(juce::AudioPluginFormatManager& fmtMgr, const std::filesystem::path& synthPath,
                   const std::filesystem::path& fixturesDir, bool noGui) {
	std::cout << "[DelugeSynth] Loading VST3 bundle: " << synthPath << '\n';
	HostPlayHead playHead;
	playHead.setTransport(120.0, true, 0.0);

	auto synth = loadVst3Bundle(fmtMgr, synthPath, 44100.0, 256);
	check(synth->getTotalNumOutputChannels() >= 2, "DelugeSynth must expose >= 2 output channels");
	check(synth->acceptsMidi(), "DelugeSynth must accept MIDI");

	verifyEditorOpenClose(*synth, noGui);

	constexpr std::array<const char*, 5> kPlayableFixtures = {
	    "va_subtractive_lead.xml",
	    "fm_bass.xml",
	    "ringmod_bell.xml",
	    "dx7_epiano.xml",
	    "fx_grain_mutable.xml",
	};

	for (const char* name : kPlayableFixtures) {
		const std::string rawXml = readFileUtf8(fixturesDir / name);
		const juce::MemoryBlock wrapped = wrapRawXmlAsVst3PluginState(rawXml);

		for (const auto& [sr, bs] : std::array<std::pair<double, int>, 2>{{{44100.0, 137}, {48000.0, 256}}}) {
			playHead.setTransport(120.0, true, 0.0);
			synth->setStateInformation(wrapped.getData(), static_cast<int>(wrapped.getSize()));
			pumpMessageLoop(30);

			const int totalFrames = static_cast<int>(sr * 1.15);
			const auto rendered = renderSynthSequence(*synth, playHead, sr, bs, totalFrames);
			const auto stats = measureStereo(rendered);
			check(stats.rmsL > 0.0005 && stats.rmsR > 0.0005,
			      std::string("Silent stereo output for ") + name + " at SR=" + std::to_string(sr));

			const double activeRms = computeRmsRange(
			    rendered, static_cast<std::size_t>(sr * 0.05), static_cast<std::size_t>(sr * 0.25));
			const double lateTailRms = computeRmsRange(
			    rendered, static_cast<std::size_t>(sr * 0.95), static_cast<std::size_t>(sr * 1.15));
			double peak = 0.0;
			for (float s : rendered) {
				peak = std::max(peak, static_cast<double>(std::abs(s)));
			}
			const double peakDb = 20.0 * std::log10(std::max(1e-12, peak));
			const double activeRmsDb = 20.0 * std::log10(std::max(1e-12, activeRms));
			std::cout << "    [level] " << name << " SR=" << sr << " peak=" << peakDb
			          << " dBFS activeRms=" << activeRmsDb << " dBFS\n";
			check(activeRms > 0.01, std::string("Active segment too quiet for ") + name);
			check(lateTailRms < activeRms * 0.75,
			      std::string("Tail did not decay after release for ") + name +
			          " (active=" + std::to_string(activeRms) + ", tail=" + std::to_string(lateTailRms) + ")");
		}

		// State round-trip via two freshly loaded VST3 instances at 44100 Hz
		auto synth1 = loadVst3Bundle(fmtMgr, synthPath, 44100.0, 256);
		playHead.setTransport(120.0, true, 0.0);
		synth1->setStateInformation(wrapped.getData(), static_cast<int>(wrapped.getSize()));
		pumpMessageLoop(30);
		juce::MemoryBlock savedState;
		synth1->getStateInformation(savedState);
		check(savedState.getSize() > 100, std::string("getStateInformation returned empty state for ") + name);

		playHead.setTransport(120.0, true, 0.0);
		const auto audio1 = renderSynthSequence(*synth1, playHead, 44100.0, 256, 44100 / 2);

		auto synth2 = loadVst3Bundle(fmtMgr, synthPath, 44100.0, 256);
		synth2->setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
		pumpMessageLoop(30);
		playHead.setTransport(120.0, true, 0.0);
		const auto audio2 = renderSynthSequence(*synth2, playHead, 44100.0, 256, 44100 / 2);
		check(audio1.size() == audio2.size(), "Round-trip audio size mismatch");

		double maxDiff = 0.0;
		for (std::size_t i = 0; i < audio1.size(); ++i) {
			maxDiff = std::max(maxDiff, std::abs(static_cast<double>(audio1[i]) - static_cast<double>(audio2[i])));
		}
		check(maxDiff < 1e-4, std::string("State round-trip audio mismatch for ") + name +
		                          " (maxDiff=" + std::to_string(maxDiff) + ")");
		std::cout << "  [PASS] " << name << " (44.1k/48k, decay, state round-trip maxDiff=" << maxDiff << ")\n";
	}

	// Missing sample fixture loads cleanly without crash and preserves finite output path
	{
		const std::string missingXml = readFileUtf8(fixturesDir / "missing_sample_patch.xml");
		const juce::MemoryBlock wrapped = wrapRawXmlAsVst3PluginState(missingXml);
		synth->setStateInformation(wrapped.getData(), static_cast<int>(wrapped.getSize()));
		pumpMessageLoop(30);
		playHead.setTransport(120.0, true, 0.0);
		const auto out = renderSynthSequence(*synth, playHead, 44100.0, 256, 4096);
		(void)measureStereo(out);
		std::cout << "  [PASS] missing_sample_patch.xml loaded without crash\n";
	}

	// Two simultaneously active instances with different patches produce distinct non-zero audio
	{
		HostPlayHead phA;
		HostPlayHead phB;
		auto instA = loadVst3Bundle(fmtMgr, synthPath, 44100.0, 256);
		auto instB = loadVst3Bundle(fmtMgr, synthPath, 44100.0, 256);
		const auto stateA = wrapRawXmlAsVst3PluginState(readFileUtf8(fixturesDir / "va_subtractive_lead.xml"));
		const auto stateB = wrapRawXmlAsVst3PluginState(readFileUtf8(fixturesDir / "fm_bass.xml"));
		instA->setStateInformation(stateA.getData(), static_cast<int>(stateA.getSize()));
		instB->setStateInformation(stateB.getData(), static_cast<int>(stateB.getSize()));
		pumpMessageLoop(30);

		instA->setPlayHead(&phA);
		instB->setPlayHead(&phB);
		instA->prepareToPlay(44100.0, 256);
		instB->prepareToPlay(44100.0, 256);
		pumpMessageLoop(30);

		std::vector<float> outA;
		std::vector<float> outB;
		juce::AudioBuffer<float> bufA(2, 256);
		juce::AudioBuffer<float> bufB(2, 256);
		for (int b = 0; b < 32; ++b) {
			bufA.clear();
			bufB.clear();
			juce::MidiBuffer midiA;
			juce::MidiBuffer midiB;
			if (b == 0) {
				midiA.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
				midiB.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
			}
			instA->processBlock(bufA, midiA);
			instB->processBlock(bufB, midiB);
			phA.advanceSamples(256, 44100.0);
			phB.advanceSamples(256, 44100.0);
			for (int i = 0; i < 256; ++i) {
				outA.push_back(bufA.getSample(0, i));
				outA.push_back(bufA.getSample(1, i));
				outB.push_back(bufB.getSample(0, i));
				outB.push_back(bufB.getSample(1, i));
			}
		}
		instA->releaseResources();
		instB->releaseResources();
		instA->setPlayHead(nullptr);
		instB->setPlayHead(nullptr);

		const auto statsA = measureStereo(outA);
		const auto statsB = measureStereo(outB);
		check(statsA.rmsL > 0.001 && statsB.rmsL > 0.001, "Concurrent instances produced silent audio");

		double diffSum = 0.0;
		for (std::size_t i = 0; i < outA.size(); ++i) {
			diffSum += std::abs(static_cast<double>(outA[i]) - static_cast<double>(outB[i]));
		}
		check(diffSum > 1.0, "Concurrent instances produced identical audio across different presets");
		std::cout << "  [PASS] 2 concurrent DelugeSynth instances isolated\n";
	}
}

std::vector<float> processFxSine(juce::AudioPluginInstance& inst, HostPlayHead& playHead, double sampleRate,
                                 int blockSize, int totalFrames, double freqHz, float amplitude = 0.4f) {
	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(totalFrames) * 2);
	juce::AudioBuffer<float> buf(2, blockSize);
	const double w = (2.0 * std::numbers::pi * freqHz) / sampleRate;

	int pos = 0;
	while (pos < totalFrames) {
		const int n = std::min(blockSize, totalFrames - pos);
		buf.setSize(2, n, false, false, true);
		for (int i = 0; i < n; ++i) {
			const float s = amplitude * static_cast<float>(std::sin(w * static_cast<double>(pos + i)));
			buf.setSample(0, i, s);
			buf.setSample(1, i, s);
		}
		juce::MidiBuffer emptyMidi;
		inst.processBlock(buf, emptyMidi);
		playHead.advanceSamples(n, sampleRate);

		const float* l = buf.getReadPointer(0);
		const float* r = buf.getReadPointer(1);
		for (int i = 0; i < n; ++i) {
			check(std::isfinite(l[i]) && std::isfinite(r[i]), "Non-finite FX sample");
			out.push_back(l[i]);
			out.push_back(r[i]);
		}
		pos += n;
	}
	return out;
}

std::vector<float> processFxImpulseAndSilence(juce::AudioPluginInstance& inst, HostPlayHead& playHead,
                                              double sampleRate, int blockSize, int totalFrames) {
	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(totalFrames) * 2);
	juce::AudioBuffer<float> buf(2, blockSize);

	int pos = 0;
	while (pos < totalFrames) {
		const int n = std::min(blockSize, totalFrames - pos);
		buf.setSize(2, n, false, false, true);
		buf.clear();
		if (pos == blockSize * 4) {
			for (int i = 0; i < n; ++i) {
				buf.setSample(0, i, 0.65f);
				buf.setSample(1, i, 0.65f);
			}
		}
		juce::MidiBuffer emptyMidi;
		inst.processBlock(buf, emptyMidi);
		playHead.advanceSamples(n, sampleRate);

		const float* l = buf.getReadPointer(0);
		const float* r = buf.getReadPointer(1);
		for (int i = 0; i < n; ++i) {
			check(std::isfinite(l[i]) && std::isfinite(r[i]), "Non-finite FX impulse sample");
			out.push_back(l[i]);
			out.push_back(r[i]);
		}
		pos += n;
	}
	return out;
}

void runFxTests(juce::AudioPluginFormatManager& fmtMgr, const std::filesystem::path& fxPath, bool noGui) {
	std::cout << "[DelugeFX] Loading VST3 bundle: " << fxPath << '\n';
	HostPlayHead playHead;
	playHead.setTransport(120.0, true, 0.0);

	auto fx = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 256);
	check(fx->getTotalNumInputChannels() >= 2 && fx->getTotalNumOutputChannels() >= 2,
	      "DelugeFX must expose stereo I/O");

	verifyEditorOpenClose(*fx, noGui);
	fx->setPlayHead(&playHead);

	// 1. Neutral pass-through unity gain (+/- 0.2 dB) at 44100 Hz and 48000 Hz
	for (const auto& [sr, bs] : std::array<std::pair<double, int>, 2>{{{44100.0, 137}, {48000.0, 256}}}) {
		fx->prepareToPlay(sr, bs);
		pumpMessageLoop(30);
		const auto out = processFxSine(*fx, playHead, sr, bs, static_cast<int>(sr * 0.4), 440.0, 0.4f);
		const std::size_t skipFrames = static_cast<std::size_t>(std::max(fx->getLatencySamples() + 1024, 2048));
		const double outRms = computeRmsRange(out, skipFrames, out.size() / 2);
		const double inRms = 0.4 / std::sqrt(2.0);
		const double gainDb = 20.0 * std::log10(std::max(1e-12, outRms / inRms));
		check(std::abs(gainDb) < 0.2,
		      "Neutral pass-through gain out of +/-0.2 dB at SR=" + std::to_string(sr) + " (" + std::to_string(gainDb) + " dB)");
		fx->releaseResources();
		std::cout << "  [PASS] Neutral unity pass-through at " << sr << " Hz (" << gainDb << " dB)\n";
	}

	// 2. LPF rolloff via host VST3 parameters
	{
		auto fxLpf = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 128);
		fxLpf->setPlayHead(&playHead);
		fxLpf->prepareToPlay(44100.0, 128);
		setHostParamNorm(*fxLpf, "LPF Frequency", 0.45f);
		pumpMessageLoop(35);

		// Flush the VST3 host-to-processor parameter queue with a warmup processBlock
		(void)processFxSine(*fxLpf, playHead, 44100.0, 128, 2048, 120.0);
		const auto lowOut = processFxSine(*fxLpf, playHead, 44100.0, 128, 12288, 120.0);
		const auto highOut = processFxSine(*fxLpf, playHead, 44100.0, 128, 12288, 9000.0);
		const double lowRms = computeRmsRange(lowOut, 4096, 12288);
		const double highRms = computeRmsRange(highOut, 4096, 12288);
		check(lowRms > 0.05 && lowRms > highRms * 4.0,
		      "LPF rolloff failed (120Hz=" + std::to_string(lowRms) + ", 9kHz=" + std::to_string(highRms) + ")");
		fxLpf->releaseResources();
		fxLpf->setPlayHead(nullptr);
		std::cout << "  [PASS] LPF rolloff (120Hz rms=" << lowRms << " vs 9kHz rms=" << highRms << ")\n";
	}

	// 3. Delay echo & ping-pong via host VST3 parameters
	{
		auto fxDelay = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 128);
		fxDelay->setPlayHead(&playHead);
		fxDelay->prepareToPlay(44100.0, 128);
		setHostParamNorm(*fxDelay, "Delay Feedback", 0.75f);
		setHostParamNorm(*fxDelay, "Delay Rate", 0.65f);
		setHostParamNorm(*fxDelay, "Delay Ping-Pong", 1.0f);
		pumpMessageLoop(35);

		const auto echoOut = processFxImpulseAndSilence(*fxDelay, playHead, 44100.0, 128, 32768);
		const double tailRms = computeRmsRange(echoOut, 2048, 32768);
		check(tailRms > 0.005, "Delay echo tail too quiet (" + std::to_string(tailRms) + ")");

		// Verify ping-pong produces distinct L/R echo channels
		double channelDiffSq = 0.0;
		for (std::size_t f = 2048; f < echoOut.size() / 2; ++f) {
			const double d = static_cast<double>(echoOut[f * 2]) - static_cast<double>(echoOut[f * 2 + 1]);
			channelDiffSq += d * d;
		}
		check(channelDiffSq > 1e-4, "Delay ping-pong L/R channels were identical");
		fxDelay->releaseResources();
		fxDelay->setPlayHead(nullptr);
		std::cout << "  [PASS] Delay echo tail + ping-pong L/R (rms=" << tailRms << ")\n";
	}

	// 4. Reverb tail via host VST3 parameters
	{
		auto fxRev = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 128);
		fxRev->setPlayHead(&playHead);
		fxRev->prepareToPlay(44100.0, 128);
		setHostParamNorm(*fxRev, "Reverb Model", 0.5f); // Mutable (index 1 of 3 choices -> 0.5 normalized)
		setHostParamNorm(*fxRev, "Reverb Send", 0.8f);
		setHostParamNorm(*fxRev, "Reverb Room Size", 0.85f);
		pumpMessageLoop(35);

		const auto revOut = processFxImpulseAndSilence(*fxRev, playHead, 44100.0, 128, 16384);
		const double revTail = computeRmsRange(revOut, 2048, 16384);
		check(revTail > 0.002, "Reverb tail too quiet (" + std::to_string(revTail) + ")");
		fxRev->releaseResources();
		fxRev->setPlayHead(nullptr);
		std::cout << "  [PASS] Reverb tail (rms=" << revTail << ")\n";
	}

	// 5. Compressor gain reduction & state round-trip
	{
		auto fxComp = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 128);
		fxComp->setPlayHead(&playHead);
		fxComp->prepareToPlay(44100.0, 128);

		const auto uncompOut = processFxSine(*fxComp, playHead, 44100.0, 128, 16384, 440.0, 0.7f);
		const double uncompRms = computeRmsRange(uncompOut, 4096, 16384);

		setHostParamNorm(*fxComp, "Compressor Threshold", 0.9f);
		setHostParamNorm(*fxComp, "Compressor Ratio", 0.9f);
		pumpMessageLoop(35);

		const auto compOut = processFxSine(*fxComp, playHead, 44100.0, 128, 16384, 440.0, 0.7f);
		const double compRms = computeRmsRange(compOut, 4096, 16384);
		check(compRms < uncompRms * 0.85,
		      "Compressor did not reduce loud signal (uncomp=" + std::to_string(uncompRms) +
		          ", comp=" + std::to_string(compRms) + ")");

		// Also tweak LPF (disable compressor first so dry passband level stays near 0.28) and verify state round-trip
		setHostParamNorm(*fxComp, "Compressor Bypass", 1.0f);
		setHostParamNorm(*fxComp, "LPF Frequency", 0.45f);
		pumpMessageLoop(35);
		(void)processFxSine(*fxComp, playHead, 44100.0, 128, 2048, 440.0, 0.4f);

		juce::MemoryBlock fxState;
		fxComp->getStateInformation(fxState);
		check(fxState.getSize() > 100, "DelugeFX getStateInformation returned empty state");
		fxComp->releaseResources();
		fxComp->setPlayHead(nullptr);

		auto fx2 = loadVst3Bundle(fmtMgr, fxPath, 44100.0, 128);
		fx2->setStateInformation(fxState.getData(), static_cast<int>(fxState.getSize()));
		pumpMessageLoop(35);
		fx2->setPlayHead(&playHead);
		fx2->prepareToPlay(44100.0, 128);
		(void)processFxSine(*fx2, playHead, 44100.0, 128, 2048, 120.0);

		const auto rtLow = processFxSine(*fx2, playHead, 44100.0, 128, 12288, 120.0);
		const auto rtHigh = processFxSine(*fx2, playHead, 44100.0, 128, 12288, 9000.0);
		const double rtLowRms = computeRmsRange(rtLow, 4096, 12288);
		const double rtHighRms = computeRmsRange(rtHigh, 4096, 12288);
		check(rtLowRms > 0.05 && rtLowRms > rtHighRms * 4.0,
		      "DelugeFX state round-trip did not preserve LPF rolloff (low=" + std::to_string(rtLowRms) +
		          ", high=" + std::to_string(rtHighRms) + ")");
		fx2->releaseResources();
		fx2->setPlayHead(nullptr);
		std::cout << "  [PASS] Compressor GR + FX state round-trip (comp=" << compRms << " vs dry=" << uncompRms << ")\n";
	}
	fx->setPlayHead(nullptr);
}

bool loadVstPresetViaExtensions(juce::AudioPluginInstance& inst, const juce::MemoryBlock& presetBytes) {
	struct PresetLoaderVisitor final : public juce::ExtensionsVisitor {
		explicit PresetLoaderVisitor(const juce::MemoryBlock& bytes) : presetBytes(bytes) {}
		void visitVST3Client(const VST3Client& client) override {
			visited = true;
			loaded = client.setPreset(presetBytes);
		}
		const juce::MemoryBlock& presetBytes;
		bool visited{false};
		bool loaded{false};
	};
	PresetLoaderVisitor visitor(presetBytes);
	inst.getExtensions(visitor);
	return visitor.visited && visitor.loaded;
}

void runVerifyVstPresetTests(juce::AudioPluginFormatManager& fmtMgr,
                             const std::filesystem::path& synthPath,
                             const std::vector<std::filesystem::path>& presetPaths,
                             bool allowSilent) {
	constexpr double kSampleRate = 44100.0;
	constexpr int kBlockSize = 256;
	constexpr int kTotalFrames = 44100 / 2;

	for (const auto& presetPath : presetPaths) {
		const juce::MemoryBlock presetBytes = readFileBytes(presetPath);
		const std::vector<uint8_t> inputCompBytes = extractVstPresetCompBytes(presetBytes);
		const deluge::vst::ParsedStateEnvelope inputEnv =
		    parseHostStateEnvelopeOrFail(inputCompBytes, "Input Comp " + presetPath.string());
		const std::string expectedPatchName = parsePatchNameFromStateXml(inputEnv.xml);
		const bool isSampleOsc = stateXmlUsesSampleOrWavetableOsc(inputEnv.xml);

		auto inst = loadVst3Bundle(fmtMgr, synthPath, kSampleRate, kBlockSize);
		check(inst->getTotalNumOutputChannels() >= 2, "DelugeSynth must expose >= 2 output channels");
		check(inst->acceptsMidi(), "DelugeSynth must accept MIDI");

		const bool loaded = loadVstPresetViaExtensions(*inst, presetBytes);
		check(loaded, "ExtensionsVisitor::VST3Client::setPreset returned false for " + presetPath.string());
		pumpMessageLoop(30);

		juce::MemoryBlock roundTripState;
		inst->getStateInformation(roundTripState);
		const std::vector<uint8_t> roundTripBytes = decodeRoundTripStateBytes(roundTripState);
		const deluge::vst::ParsedStateEnvelope roundTripEnv =
		    parseHostStateEnvelopeOrFail(roundTripBytes, "Round-trip state " + presetPath.string());
		assertEmbeddedAssetsMatch(inputEnv, roundTripEnv, "Round-trip " + presetPath.string());
		const std::string roundTripPatchName = parsePatchNameFromStateXml(roundTripEnv.xml);
		check(!roundTripPatchName.empty(),
		      "Missing <delugeVstState patchName> in round-trip state for " + presetPath.string());
		check(roundTripPatchName != "Init Default Synth",
		      "DelugeSynth fell back to Init Default Synth for " + presetPath.string());
		if (!expectedPatchName.empty()) {
			check(roundTripPatchName == expectedPatchName,
			      "patchName mismatch for " + presetPath.string() + ": expected '" + expectedPatchName +
			          "', got '" + roundTripPatchName + "'");
		}

		auto renderPresetMidi60 = [&](juce::AudioPluginInstance& plugin, double& outRms, double& outPeak) {
			HostPlayHead playHead;
			playHead.setTransport(120.0, true, 0.0);
			plugin.setPlayHead(&playHead);
			plugin.prepareToPlay(kSampleRate, kBlockSize);
			pumpMessageLoop(30);

			juce::AudioBuffer<float> buf(2, kBlockSize);
			const int noteOffFrame = static_cast<int>(kSampleRate * 0.25);
			bool sentNoteOn = false;
			bool sentNoteOff = false;
			double sumSq = 0.0;
			double peakLocal = 0.0;
			int pos = 0;

			while (pos < kTotalFrames) {
				const int n = std::min(kBlockSize, kTotalFrames - pos);
				buf.setSize(2, n, false, false, true);
				buf.clear();

				juce::MidiBuffer midi;
				if (!sentNoteOn) {
					midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
					sentNoteOn = true;
				}
				if (!sentNoteOff && pos >= noteOffFrame) {
					midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
					sentNoteOff = true;
				}

				plugin.processBlock(buf, midi);
				playHead.advanceSamples(n, kSampleRate);

				const float* l = buf.getReadPointer(0);
				const float* r = buf.getReadPointer(1);
				for (int i = 0; i < n; ++i) {
					check(std::isfinite(l[i]) && std::isfinite(r[i]),
					      "Non-finite audio sample for " + presetPath.string());
					check(std::abs(l[i]) <= 4.0f && std::abs(r[i]) <= 4.0f,
					      "Out-of-range audio sample (> 4.0) for " + presetPath.string());
					const double dl = static_cast<double>(l[i]);
					const double dr = static_cast<double>(r[i]);
					sumSq += 0.5 * (dl * dl + dr * dr);
					peakLocal = std::max(peakLocal, std::max(std::abs(dl), std::abs(dr)));
				}
				pos += n;
			}

			plugin.releaseResources();
			plugin.setPlayHead(nullptr);
			pumpMessageLoop(20);
			outRms = std::sqrt(sumSq / static_cast<double>(kTotalFrames));
			outPeak = peakLocal;
		};

		double rms = 0.0;
		double peak = 0.0;
		renderPresetMidi60(*inst, rms, peak);

		juce::MemoryBlock postRenderState;
		inst->getStateInformation(postRenderState);
		const std::vector<uint8_t> postRenderBytes = decodeRoundTripStateBytes(postRenderState);
		const deluge::vst::ParsedStateEnvelope postRenderEnv =
		    parseHostStateEnvelopeOrFail(postRenderBytes, "Post-render state " + presetPath.string());
		assertEmbeddedAssetsMatch(inputEnv, postRenderEnv, "Post-render " + presetPath.string());
		const std::string postRenderPatchName = parsePatchNameFromStateXml(postRenderEnv.xml);
		check(!postRenderPatchName.empty() && postRenderPatchName != "Init Default Synth",
		      "Post-render getStateInformation lost patchName for " + presetPath.string());
		if (!expectedPatchName.empty()) {
			check(postRenderPatchName == expectedPatchName,
			      "Post-render patchName mismatch for " + presetPath.string() + ": expected '" +
			          expectedPatchName + "', got '" + postRenderPatchName + "'");
		}

		// When embedded assets are present, also instantiate a second fresh VST3 instance from roundTripState
		// and confirm it decodes and renders non-silent audio end-to-end through JUCE's VST3 wrapper.
		if (!inputEnv.assets.empty()) {
			auto inst2 = loadVst3Bundle(fmtMgr, synthPath, kSampleRate, kBlockSize);
			inst2->setStateInformation(roundTripState.getData(), static_cast<int>(roundTripState.getSize()));
			pumpMessageLoop(30);
			double rms2 = 0.0;
			double peak2 = 0.0;
			renderPresetMidi60(*inst2, rms2, peak2);
			check(rms2 > 1e-4,
			      "Fresh-instance roundTripState reload rendered silent audio (rms2=" + std::to_string(rms2) +
			          ") for " + presetPath.string());
			check(peak2 <= 4.0, "Out-of-range audio sample (> 4.0) on roundTripState reload");
		}

		if (!allowSilent && (!isSampleOsc || !inputEnv.assets.empty())) {
			check(rms > 1e-4,
			      "Silent audio output (rms=" + std::to_string(rms) + ") for preset " +
			          presetPath.string() + " (patchName=" + roundTripPatchName + ")");
		}

		std::cout << "PRESET_OK file=\"" << presetPath.filename().string() << "\" patchName=\""
		          << roundTripPatchName << "\" sampleOsc=" << (isSampleOsc ? 1 : 0) << " rms=" << rms
		          << " peak=" << peak << " embeddedAssets=" << inputEnv.assets.size() << '\n';
	}
}

void runVerifyFxVstPresetTests(juce::AudioPluginFormatManager& fmtMgr,
                               const std::filesystem::path& fxPath,
                               const std::vector<std::filesystem::path>& presetPaths) {
	constexpr double kSampleRate = 44100.0;
	constexpr int kBlockSize = 256;
	constexpr int kSineFrames = 8192;
	constexpr int kImpulseFrames = 16384;

	for (const auto& presetPath : presetPaths) {
		const juce::MemoryBlock presetBytes = readFileBytes(presetPath);
		const std::string inputCompXml = extractVstPresetCompXml(presetBytes);
		const juce::String jIn(inputCompXml.data(), inputCompXml.size());
		auto inRoot = juce::XmlDocument::parse(jIn);
		check(inRoot != nullptr && inRoot->hasTagName("delugeFxPreset"),
		      "Input Comp chunk is not <delugeFxPreset> for " + presetPath.string());
		auto* inGe = inRoot->getChildByName("globalEffectable");
		check(inGe != nullptr,
		      "Input <delugeFxPreset> missing <globalEffectable> for " + presetPath.string());

		auto inst = loadVst3Bundle(fmtMgr, fxPath, kSampleRate, kBlockSize);
		check(inst->getTotalNumInputChannels() >= 2 && inst->getTotalNumOutputChannels() >= 2,
		      "DelugeFX must expose >= 2 stereo I/O channels");

		const bool loaded = loadVstPresetViaExtensions(*inst, presetBytes);
		check(loaded, "ExtensionsVisitor::VST3Client::setPreset returned false for " + presetPath.string());
		pumpMessageLoop(30);

		auto assertFxStateMatchesInput = [&](const std::string& xmlText, const std::string& stage) {
			const juce::String jState(xmlText.data(), xmlText.size());
			auto stateRoot = juce::XmlDocument::parse(jState);
			check(stateRoot != nullptr && stateRoot->hasTagName("delugeFxPreset"),
			      stage + " state missing <delugeFxPreset> for " + presetPath.string());
			auto* stateGe = stateRoot->getChildByName("globalEffectable");
			check(stateGe != nullptr,
			      stage + " <delugeFxPreset> missing <globalEffectable> for " + presetPath.string());

			for (const char* geAttr : {"modFXType", "lpfMode", "hpfMode", "filterRoute", "clippingAmount"}) {
				if (inGe->hasAttribute(geAttr)) {
					check(stateGe->hasAttribute(geAttr),
					      stage + " <globalEffectable> missing attribute '" + geAttr + "' for " +
					          presetPath.string());
					const auto expected = inGe->getStringAttribute(geAttr);
					const auto actual = stateGe->getStringAttribute(geAttr);
					check(actual == expected,
					      stage + " <globalEffectable " + geAttr + "> mismatch for " +
					          presetPath.string() + ": expected '" + expected.toStdString() +
					          "', got '" + actual.toStdString() + "'");
				}
			}

			for (const char* presetFloatAttr : {"wavefold", "sidechainDuck"}) {
				if (inRoot->hasAttribute(presetFloatAttr)) {
					check(stateRoot->hasAttribute(presetFloatAttr),
					      stage + " <delugeFxPreset> missing attribute '" + presetFloatAttr + "' for " +
					          presetPath.string());
					const double expected = inRoot->getDoubleAttribute(presetFloatAttr);
					const double actual = stateRoot->getDoubleAttribute(presetFloatAttr);
					check(std::abs(actual - expected) <= 1e-4,
					      stage + " <delugeFxPreset " + presetFloatAttr + "> mismatch for " +
					          presetPath.string() + ": expected " + std::to_string(expected) +
					          ", got " + std::to_string(actual));
				}
			}
		};

		juce::MemoryBlock roundTripState;
		inst->getStateInformation(roundTripState);
		const std::string roundTripXml = decodeRoundTripStateXml(roundTripState);
		assertFxStateMatchesInput(roundTripXml, "Round-trip");

		HostPlayHead playHead;
		playHead.setTransport(120.0, true, 0.0);
		inst->setPlayHead(&playHead);
		inst->prepareToPlay(kSampleRate, kBlockSize);
		pumpMessageLoop(30);

		// Flush any pending preset/parameter transitions before measuring steady-state response
		(void)processFxSine(*inst, playHead, kSampleRate, kBlockSize, 2048, 120.0, 0.35f);
		const auto lowOut = processFxSine(*inst, playHead, kSampleRate, kBlockSize, kSineFrames, 120.0, 0.35f);
		const auto highOut = processFxSine(*inst, playHead, kSampleRate, kBlockSize, kSineFrames, 9000.0, 0.35f);
		const auto impOut = processFxImpulseAndSilence(*inst, playHead, kSampleRate, kBlockSize, kImpulseFrames);

		inst->releaseResources();
		inst->setPlayHead(nullptr);
		pumpMessageLoop(20);

		const auto lowStats = measureStereo(lowOut);
		const auto highStats = measureStereo(highOut);
		const auto impStats = measureStereo(impOut);
		const double lowSteadyRms = computeRmsRange(lowOut, 2048, kSineFrames);
		const double highSteadyRms = computeRmsRange(highOut, 2048, kSineFrames);
		const double peakMax = std::max({lowStats.peakL, lowStats.peakR, highStats.peakL, highStats.peakR,
		                                 impStats.peakL, impStats.peakR});
		check(peakMax <= 4.0,
		      "Out-of-range FX audio sample (> 4.0) for " + presetPath.string());

		juce::MemoryBlock postRenderState;
		inst->getStateInformation(postRenderState);
		const std::string postRenderXml = decodeRoundTripStateXml(postRenderState);
		assertFxStateMatchesInput(postRenderXml, "Post-render");

		std::cout << "FX_PRESET_OK file=\"" << presetPath.filename().string() << "\" lowRms=" << lowSteadyRms
		          << " highRms=" << highSteadyRms << " peak=" << peakMax << '\n';
	}
}

void runDumpParamIds(juce::AudioPluginFormatManager& fmtMgr, const std::filesystem::path& pluginPath) {
	auto inst = loadVst3Bundle(fmtMgr, pluginPath, 44100.0, 256);
	for (auto* p : inst->getParameters()) {
		if (p == nullptr) {
			continue;
		}
		auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*>(p);
		const std::string paramIdStr =
		    (hosted != nullptr) ? hosted->getParameterID().toStdString() : std::to_string(p->getParameterIndex());
		std::cout << paramIdStr << '\t' << p->getName(256).toStdString() << '\n';
	}
}

juce::AudioProcessorParameter* findParamByIdInt(juce::AudioProcessor& proc, const std::string& idStr) {
	for (auto* p : proc.getParameters()) {
		if (p == nullptr) {
			continue;
		}
		if (auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*>(p)) {
			if (hosted->getParameterID().toStdString() == idStr) {
				return p;
			}
		}
	}
	return nullptr;
}

std::vector<float> renderSynthAutomationPass(juce::AudioPluginInstance& inst, double sampleRate, int blockSize,
                                             int totalFrames) {
	HostPlayHead playHead;
	playHead.setTransport(120.0, true, 0.0);
	inst.setPlayHead(&playHead);
	inst.prepareToPlay(sampleRate, blockSize);
	pumpMessageLoop(30);

	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(totalFrames) * 2);
	juce::AudioBuffer<float> buf(2, blockSize);
	bool sentNoteOn = false;
	int pos = 0;
	while (pos < totalFrames) {
		const int n = std::min(blockSize, totalFrames - pos);
		buf.setSize(2, n, false, false, true);
		buf.clear();
		juce::MidiBuffer midi;
		if (!sentNoteOn) {
			midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
			sentNoteOn = true;
		}
		inst.processBlock(buf, midi);
		playHead.advanceSamples(n, sampleRate);
		const float* l = buf.getReadPointer(0);
		const float* r = buf.getReadPointer(1);
		for (int i = 0; i < n; ++i) {
			check(std::isfinite(l[i]) && std::isfinite(r[i]), "Non-finite synth automation sample");
			out.push_back(l[i]);
			out.push_back(r[i]);
		}
		pos += n;
	}
	inst.releaseResources();
	inst.setPlayHead(nullptr);
	pumpMessageLoop(20);
	return out;
}

void runVerifyVst3Automation(juce::AudioPluginFormatManager& fmtMgr, const std::string& kind,
                              const std::filesystem::path& pluginPath, const std::filesystem::path& presetPath,
                              const std::string& paramIdIntStr, float valA, float valB) {
	check(kind == "synth" || kind == "fx", "Expected 'synth' or 'fx' for --verify-vst3-automation");
	const juce::MemoryBlock presetBytes = readFileBytes(presetPath);

	auto renderWithParam = [&](float normVal) -> std::vector<float> {
		auto inst = loadVst3Bundle(fmtMgr, pluginPath, 44100.0, 256);
		const bool loaded = loadVstPresetViaExtensions(*inst, presetBytes);
		check(loaded, "ExtensionsVisitor::VST3Client::setPreset returned false for " + presetPath.string());
		pumpMessageLoop(30);

		auto* targetParam = findParamByIdInt(*inst, paramIdIntStr);
		check(targetParam != nullptr, "Missing VST3 parameterID=" + paramIdIntStr + " in " + pluginPath.string());
		targetParam->setValueNotifyingHost(std::clamp(normVal, 0.0f, 1.0f));
		pumpMessageLoop(30);

		if (kind == "synth") {
			return renderSynthAutomationPass(*inst, 44100.0, 256, 44100 / 4);
		}
		HostPlayHead playHead;
		playHead.setTransport(120.0, true, 0.0);
		inst->setPlayHead(&playHead);
		inst->prepareToPlay(44100.0, 256);
		pumpMessageLoop(30);
		(void)processFxSine(*inst, playHead, 44100.0, 256, 2048, 2500.0, 0.4f);
		const auto imp = processFxImpulseAndSilence(*inst, playHead, 44100.0, 256, 16384);
		const auto high = processFxSine(*inst, playHead, 44100.0, 256, 8192, 6000.0, 0.4f);
		inst->releaseResources();
		inst->setPlayHead(nullptr);
		pumpMessageLoop(20);
		std::vector<float> combined = imp;
		combined.insert(combined.end(), high.begin(), high.end());
		return combined;
	};

	const auto audioA = renderWithParam(valA);
	const auto audioB = renderWithParam(valB);
	check(audioA.size() == audioB.size() && !audioA.empty(), "Automation render size mismatch");

	double diffSq = 0.0;
	double maxAbsDiff = 0.0;
	for (std::size_t i = 0; i < audioA.size(); ++i) {
		const double d = static_cast<double>(audioA[i]) - static_cast<double>(audioB[i]);
		diffSq += d * d;
		maxAbsDiff = std::max(maxAbsDiff, std::abs(d));
	}
	const double diffRms = std::sqrt(diffSq / static_cast<double>(audioA.size()));
	const auto statsA = measureStereo(audioA);
	const auto statsB = measureStereo(audioB);
	check(diffRms > 1e-4, "Automating parameterID=" + paramIdIntStr + " produced negligible audio difference (diffRms=" +
	                          std::to_string(diffRms) + ")");
	std::cout << "AUTO_OK kind=" << kind << " paramID=" << paramIdIntStr << " rmsA=" << statsA.rmsL
	          << " rmsB=" << statsB.rmsL << " diffRms=" << diffRms << " maxDiff=" << maxAbsDiff << '\n';
}

} // namespace

int main(int argc, char* argv[]) {
	bool noGui = false;
	bool verifyVstPreset = false;
	bool verifyFxVstPreset = false;
	bool dumpParamIds = false;
	bool verifyVst3Automation = false;
	bool allowSilent = false;
	std::vector<std::string> positional;
	for (int i = 1; i < argc; ++i) {
		const std::string_view arg(argv[i]);
		if (arg == "--no-gui") {
			noGui = true;
		}
		else if (arg == "--verify-vstpreset") {
			verifyVstPreset = true;
		}
		else if (arg == "--verify-fx-vstpreset") {
			verifyFxVstPreset = true;
		}
		else if (arg == "--dump-param-ids") {
			dumpParamIds = true;
		}
		else if (arg == "--verify-vst3-automation") {
			verifyVst3Automation = true;
		}
		else if (arg == "--allow-silent") {
			allowSilent = true;
		}
		else {
			positional.emplace_back(arg);
		}
	}

	const int modeCount = (verifyVstPreset ? 1 : 0) + (verifyFxVstPreset ? 1 : 0) + (dumpParamIds ? 1 : 0)
	                      + (verifyVst3Automation ? 1 : 0);
	if (modeCount > 1) {
		std::cerr << "Cannot combine --verify-vstpreset, --verify-fx-vstpreset, --dump-param-ids, and --verify-vst3-automation\n";
		return 2;
	}
	if (dumpParamIds) {
		if (positional.size() != 1) {
			std::cerr << "Usage: deluge_vst3_smoke_host [--no-gui] --dump-param-ids <plugin.vst3>\n";
			return 2;
		}
	}
	else if (verifyVst3Automation) {
		if (positional.size() != 6) {
			std::cerr << "Usage: deluge_vst3_smoke_host [--no-gui] --verify-vst3-automation <synth|fx> <plugin.vst3> <preset.vstpreset> <param_id_int> <val_a> <val_b>\n";
			return 2;
		}
	}
	else if (verifyVstPreset || verifyFxVstPreset) {
		if (positional.size() < 2) {
			std::cerr << "Usage:\n"
			             "  deluge_vst3_smoke_host [--no-gui] [--allow-silent] --verify-vstpreset "
			             "<DelugeSynth.vst3> <preset1.vstpreset> [preset2.vstpreset ...]\n"
			             "  deluge_vst3_smoke_host [--no-gui] --verify-fx-vstpreset "
			             "<DelugeFX.vst3> <preset1.vstpreset> [preset2.vstpreset ...]\n";
			return 2;
		}
	}
	else if (positional.size() != 3) {
		std::cerr << "Usage: deluge_vst3_smoke_host [--no-gui] <DelugeSynth.vst3> <DelugeFX.vst3> <fixtures_dir>\n";
		return 2;
	}

	try {
		juce::ScopedJuceInitialiser_GUI juceInit;
		juce::AudioPluginFormatManager fmtMgr;
		fmtMgr.addDefaultFormats();

		if (dumpParamIds) {
			runDumpParamIds(fmtMgr, std::filesystem::weakly_canonical(positional[0]));
			return 0;
		}
		if (verifyVst3Automation) {
			runVerifyVst3Automation(fmtMgr, positional[0], std::filesystem::weakly_canonical(positional[1]),
			                        std::filesystem::weakly_canonical(positional[2]), positional[3],
			                        std::stof(positional[4]), std::stof(positional[5]));
			return 0;
		}
		if (verifyVstPreset || verifyFxVstPreset) {
			const std::filesystem::path pluginPath = std::filesystem::weakly_canonical(positional[0]);
			std::vector<std::filesystem::path> presetPaths;
			presetPaths.reserve(positional.size() - 1);
			for (std::size_t i = 1; i < positional.size(); ++i) {
				presetPaths.push_back(std::filesystem::weakly_canonical(positional[i]));
			}
			if (verifyFxVstPreset) {
				runVerifyFxVstPresetTests(fmtMgr, pluginPath, presetPaths);
				std::cout << "ALL FX VSTPRESET CHECKS PASSED (" << presetPaths.size() << ")\n";
			}
			else {
				runVerifyVstPresetTests(fmtMgr, pluginPath, presetPaths, allowSilent);
				std::cout << "ALL VSTPRESET CHECKS PASSED (" << presetPaths.size() << ")\n";
			}
			return 0;
		}

		const std::filesystem::path synthPath = std::filesystem::weakly_canonical(positional[0]);
		const std::filesystem::path fxPath = std::filesystem::weakly_canonical(positional[1]);
		const std::filesystem::path fixturesDir = std::filesystem::weakly_canonical(positional[2]);

		runSynthTests(fmtMgr, synthPath, fixturesDir, noGui);
		runFxTests(fmtMgr, fxPath, noGui);

		std::cout << "ALL VST3 SMOKE HOST CHECKS PASSED\n";
		return 0;
	}
	catch (const std::exception& e) {
		std::cerr << "FAIL: " << e.what() << '\n';
		return 1;
	}
}
