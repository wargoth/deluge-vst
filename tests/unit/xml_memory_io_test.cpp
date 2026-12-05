#include <catch2/catch_test_macros.hpp>

#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "host_shim/xml_memory_io.h"
#include "modulation/params/param_manager.h"
#include "storage/multi_range/multi_range.h"
#include "storage/multi_range/multisample_range.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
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

std::vector<int32_t> renderNoteSequence(deluge::vst::EngineContext& ctx, Song& song, deluge::vst::VstSound& sound,
                                        ParamManagerForTimeline& pm) {
	deluge::vst::ScopedEngineContext scope(ctx);
	currentSong = &song;

	constexpr int kBlockSize = 64;
	constexpr int kNumBlocks = 8;
	std::vector<int32_t> out;
	out.reserve(static_cast<std::size_t>(kBlockSize * kNumBlocks * 2));

	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);

	constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
	sound.noteOn(ms, 60, zeroMpe.data(), 0, 0, 0, 100, 16);

	for (int b = 0; b < kNumBlocks; ++b) {
		if (b == kNumBlocks / 2) {
			sound.noteOff(ms, 60);
		}
		std::fill(ctx.renderingMemory.begin(), ctx.renderingMemory.end(), StereoSample{0, 0});
		std::fill(ctx.reverbMemory.begin(), ctx.reverbMemory.end(), 0);
		auto outSpan = std::span<StereoSample>(ctx.renderingMemory.data(), kBlockSize);
		sound.render(ms, outSpan, ctx.reverbMemory.data(), 0);
		ctx.reverb.process(std::span<int32_t>(ctx.reverbMemory.data(), kBlockSize), outSpan);
		ctx.audioSampleTimer += kBlockSize;

		for (int i = 0; i < kBlockSize; ++i) {
			out.push_back(outSpan[i].l);
			out.push_back(outSpan[i].r);
		}
	}
	sound.killAllVoices();
	if (currentSong == &song) {
		currentSong = nullptr;
	}
	return out;
}

bool hasNonZeroAudio(const std::vector<int32_t>& samples) {
	for (int32_t s : samples) {
		if (s != 0) {
			return true;
		}
	}
	return false;
}

} // namespace

TEST_CASE("XmlMemoryIoTest: >64KB XML round-trip and concurrent 4-thread parsing", "[ws2][xml]") {
	// Build a valid >64KB XML document by padding with realistic unused XML metadata tags and extra comment payload.
	std::string baseXml = readFixture("va_subtractive_lead.xml");
	const std::size_t closePos = baseXml.rfind("</sound>");
	REQUIRE(closePos != std::string::npos);

	std::string padding;
	padding.reserve(72 * 1024);
	for (int i = 0; i < 600; ++i) {
		padding += "\t<customMetadataSlot index=\"";
		padding += std::to_string(i);
		padding += "\" payload=\"0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF\" />\n";
	}
	std::string largeXml = baseXml.substr(0, closePos) + padding + baseXml.substr(closePos);
	REQUIRE(largeXml.size() > 64 * 1024);

	// Test MemoryXMLSerializer -> >64KB growable std::string without 32KB truncation
	{
		deluge::vst::MemoryXMLSerializer ser;
		ser.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
		ser.writeOpeningTagBeginning("sound");
		ser.writeFirmwareVersion();
		ser.writeOpeningTagEnd();
		for (int i = 0; i < 900; ++i) {
			ser.writeOpeningTagBeginning("padItem", true);
			ser.writeAttribute("idx", i, false);
			ser.writeAttribute("data", "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF", false);
			ser.closeTag(true);
		}
		ser.writeClosingTag("sound");
		REQUIRE(ser.str().size() > 64 * 1024);
		REQUIRE(ser.str().ends_with("</sound>\n"));
	}

	// Single-thread baseline on >64KB XML
	std::vector<int32_t> baseline;
	{
		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;
		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;
		auto res = deluge::vst::loadSoundPatchFromXml(largeXml, *ctx, song, *sound, pm);
		REQUIRE(res.error == Error::NONE);
		REQUIRE(res.firmwareVersion == FirmwareVersion::community({1, 3, 0}));
		baseline = renderNoteSequence(*ctx, song, *sound, pm);
		REQUIRE(hasNonZeroAudio(baseline));
		sound.reset();
	}

	// 4-thread concurrent parsing & rendering under ASan + TSan
	constexpr int kThreads = 4;
	std::vector<std::thread> threads;
	std::vector<std::vector<int32_t>> threadOutputs(kThreads);
	std::vector<Error> threadErrors(kThreads, Error::UNSPECIFIED);
	threads.reserve(kThreads);

	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t]() {
			auto ctx = std::make_unique<deluge::vst::EngineContext>();
			Song song(ctx->song);
			deluge::vst::ScopedEngineContext scope(*ctx);
			currentSong = &song;
			auto sound = std::make_unique<deluge::vst::VstSound>();
			ParamManagerForTimeline pm;
			auto res = deluge::vst::loadSoundPatchFromXml(largeXml, *ctx, song, *sound, pm);
			threadErrors[t] = res.error;
			if (res.error == Error::NONE) {
				threadOutputs[t] = renderNoteSequence(*ctx, song, *sound, pm);
			}
			sound.reset();
			if (currentSong == &song) {
				currentSong = nullptr;
			}
		});
	}

	for (auto& th : threads) {
		th.join();
	}

	for (int t = 0; t < kThreads; ++t) {
		REQUIRE(threadErrors[t] == Error::NONE);
		REQUIRE(threadOutputs[t] == baseline);
	}
}

TEST_CASE("XmlMemoryIoTest: malformed and truncated XML rejected cleanly", "[ws2][xml][negative]") {
	const std::string malformed = readFixture("malformed_truncated.xml");
	auto ctx = std::make_unique<deluge::vst::EngineContext>();
	Song song(ctx->song);
	deluge::vst::ScopedEngineContext scope(*ctx);
	currentSong = &song;
	auto sound = std::make_unique<deluge::vst::VstSound>();
	ParamManagerForTimeline pm;

	auto res = deluge::vst::loadSoundPatchFromXml(malformed, *ctx, song, *sound, pm);
	REQUIRE(res.error != Error::NONE);

	auto emptyRes = deluge::vst::loadSoundPatchFromXml("", *ctx, song, *sound, pm);
	REQUIRE(emptyRes.error != Error::NONE);

	auto garbageRes = deluge::vst::loadSoundPatchFromXml("not xml at all <<<", *ctx, song, *sound, pm);
	REQUIRE(garbageRes.error != Error::NONE);

	// Stray closing tag after valid <defaultParams> (must fail XML structure check, not missing ParamManager)
	const std::string strayCloseXml =
	    R"(<?xml version="1.0" encoding="UTF-8"?><sound firmwareVersion="c1.3.0" mode="subtractive"><defaultParams volume="0x50000000" /></extra></sound>)";
	auto strayRes = deluge::vst::loadSoundPatchFromXml(strayCloseXml, *ctx, song, *sound, pm);
	REQUIRE(strayRes.error != Error::NONE);

	const std::string badSelfCloseXml =
	    R"(<?xml version="1.0" encoding="UTF-8"?><sound firmwareVersion="c1.3.0" mode="subtractive"><defaultParams volume="0x50000000" /garbage></sound>)";
	auto badSelfCloseRes = deluge::vst::loadSoundPatchFromXml(badSelfCloseXml, *ctx, song, *sound, pm);
	REQUIRE(badSelfCloseRes.error != Error::NONE);

	// Future earliestCompatibleFirmware check
	const std::string futureXml =
	    R"(<?xml version="1.0" encoding="UTF-8"?><sound firmwareVersion="99.0.0" earliestCompatibleFirmware="99.0.0" mode="subtractive"><defaultParams volume="0x50000000" /></sound>)";
	auto futureRes = deluge::vst::loadSoundPatchFromXml(futureXml, *ctx, song, *sound, pm, false);
	REQUIRE(futureRes.error == Error::FILE_FIRMWARE_VERSION_TOO_NEW);

	sound.reset();
	currentSong = nullptr;
}

TEST_CASE("XmlMemoryIoTest: missing sample & wavetable metadata preserved with warnings and silent osc",
          "[ws2][xml][missing_sample]") {
	const std::string xml = readFixture("missing_sample_patch.xml");

	std::string savedXml;
	{
		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;
		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;

		auto res = deluge::vst::loadSoundPatchFromXml(xml, *ctx, song, *sound, pm);
		REQUIRE(res.error == Error::NONE);
		REQUIRE(res.warnings.size() == 3);
		REQUIRE(sound->sources[0].oscType == OscType::SAMPLE);
		REQUIRE(sound->sources[0].ranges.getNumElements() == 1);
		auto* r0 = static_cast<MultisampleRange*>(sound->sources[0].ranges.getElement(0));
		REQUIRE(std::string(r0->sampleHolder.filePath.get()) == "SAMPLES/Synth/MissingPiano_C3.WAV");
		REQUIRE(r0->sampleHolder.startPos == 128);
		REQUIRE(r0->sampleHolder.endPos == 44100);
		REQUIRE(r0->sampleHolder.loopStartPos == 1024);
		REQUIRE(r0->sampleHolder.loopEndPos == 22050);

		REQUIRE(sound->sources[1].oscType == OscType::WAVETABLE);
		REQUIRE(sound->sources[1].ranges.getNumElements() == 2);
		REQUIRE(std::string(sound->sources[1].ranges.getElement(0)->getAudioFileHolder()->filePath.get())
		        == "SAMPLES/Wavetables/MissingBasic.WAV");
		REQUIRE(std::string(sound->sources[1].ranges.getElement(1)->getAudioFileHolder()->filePath.get())
		        == "SAMPLES/Wavetables/MissingBright.WAV");

		// Rendering produces finite silent output (osc has no loaded audio file)
		auto audio = renderNoteSequence(*ctx, song, *sound, pm);
		REQUIRE_FALSE(hasNonZeroAudio(audio));

		savedXml = deluge::vst::MemoryXMLSerializer::serializeSoundPatch(*sound, pm, &song);
		sound.reset();
		currentSong = nullptr;
	}

	// Reload serialized XML and confirm metadata survived intact
	{
		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;
		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;

		auto res = deluge::vst::loadSoundPatchFromXml(savedXml, *ctx, song, *sound, pm);
		REQUIRE(res.error == Error::NONE);
		REQUIRE(res.warnings.size() == 3);
		auto* r0 = static_cast<MultisampleRange*>(sound->sources[0].ranges.getElement(0));
		REQUIRE(std::string(r0->sampleHolder.filePath.get()) == "SAMPLES/Synth/MissingPiano_C3.WAV");
		REQUIRE(r0->sampleHolder.startPos == 128);
		REQUIRE(r0->sampleHolder.endPos == 44100);
		REQUIRE(r0->sampleHolder.loopStartPos == 1024);
		REQUIRE(r0->sampleHolder.loopEndPos == 22050);
		REQUIRE(std::string(sound->sources[1].ranges.getElement(0)->getAudioFileHolder()->filePath.get())
		        == "SAMPLES/Wavetables/MissingBasic.WAV");
		REQUIRE(std::string(sound->sources[1].ranges.getElement(1)->getAudioFileHolder()->filePath.get())
		        == "SAMPLES/Wavetables/MissingBright.WAV");

		sound.reset();
		currentSong = nullptr;
	}
}

TEST_CASE("XmlPresetRoundTrip: load -> render -> serialize -> reload bit-identical across all 5 synth fixtures",
          "[ws2][roundtrip]") {
	constexpr std::array<const char*, 5> kPlayableFixtures = {
	    "va_subtractive_lead.xml",
	    "fm_bass.xml",
	    "ringmod_bell.xml",
	    "dx7_epiano.xml",
	    "fx_grain_mutable.xml",
	};

	for (const char* fixtureName : kPlayableFixtures) {
		INFO("Fixture: " << fixtureName);
		const std::string origXml = readFixture(fixtureName);

		std::vector<int32_t> audioPass1;
		std::string roundTrippedXml;
		{
			auto ctx = std::make_unique<deluge::vst::EngineContext>();
			Song song(ctx->song);
			deluge::vst::ScopedEngineContext scope(*ctx);
			currentSong = &song;
			auto sound = std::make_unique<deluge::vst::VstSound>();
			ParamManagerForTimeline pm;

			auto res = deluge::vst::loadSoundPatchFromXml(origXml, *ctx, song, *sound, pm);
			REQUIRE(res.error == Error::NONE);
			REQUIRE(res.warnings.empty());

			audioPass1 = renderNoteSequence(*ctx, song, *sound, pm);
			REQUIRE(hasNonZeroAudio(audioPass1));

			roundTrippedXml = deluge::vst::MemoryXMLSerializer::serializeSoundPatch(*sound, pm, &song);
			REQUIRE(roundTrippedXml.find("<sound") != std::string::npos);
			REQUIRE(roundTrippedXml.find("</sound>") != std::string::npos);

			sound.reset();
			currentSong = nullptr;
		}

		std::vector<int32_t> audioPass2;
		{
			auto ctx = std::make_unique<deluge::vst::EngineContext>();
			Song song(ctx->song);
			deluge::vst::ScopedEngineContext scope(*ctx);
			currentSong = &song;
			auto sound = std::make_unique<deluge::vst::VstSound>();
			ParamManagerForTimeline pm;

			auto res = deluge::vst::loadSoundPatchFromXml(roundTrippedXml, *ctx, song, *sound, pm);
			REQUIRE(res.error == Error::NONE);
			REQUIRE(res.warnings.empty());

			audioPass2 = renderNoteSequence(*ctx, song, *sound, pm);
			sound.reset();
			currentSong = nullptr;
		}

		REQUIRE(audioPass1 == audioPass2);
	}
}

TEST_CASE("XmlMemoryIoTest: XML attribute escaping round-trip and integer overflow detection", "[ws2][xml][security]") {
	// 1. Attribute escaping & unescaping round-trip for &, <, >, ", '
	{
		deluge::vst::MemoryXMLSerializer ser;
		ser.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
		ser.writeOpeningTagBeginning("sound");
		ser.writeFirmwareVersion();
		ser.writeOpeningTagEnd();
		ser.writeOpeningTagBeginning("osc1", true);
		ser.writeAttribute("type", "sample", false);
		ser.writeAttribute("fileName", "SAMPLES/Tom & Jerry \"1\" <2>'s.WAV", false);
		ser.closeTag(true);
		ser.writeClosingTag("sound");

		const std::string& xml = ser.str();
		REQUIRE(xml.find("&amp;") != std::string::npos);
		REQUIRE(xml.find("&quot;") != std::string::npos);
		REQUIRE(xml.find("&lt;") != std::string::npos);
		REQUIRE(xml.find("&gt;") != std::string::npos);
		REQUIRE(xml.find("&apos;") != std::string::npos);

		auto ctx = std::make_unique<deluge::vst::EngineContext>();
		Song song(ctx->song);
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;
		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;
		REQUIRE(pm.setupWithPatching() == Error::NONE);
		deluge::vst::VstSound::initParams(&pm);

		auto res = deluge::vst::loadSoundPatchFromXml(xml, *ctx, song, *sound, pm);
		REQUIRE(res.error == Error::NONE);
		REQUIRE(sound->sources[0].ranges.getNumElements() == 1);
		auto* r0 = sound->sources[0].ranges.getElement(0);
		REQUIRE(std::string(r0->getAudioFileHolder()->filePath.get()) == "SAMPLES/Tom & Jerry \"1\" <2>'s.WAV");

		const std::string reserialized = deluge::vst::MemoryXMLSerializer::serializeSoundPatch(*sound, pm, &song);
		REQUIRE(reserialized.find("SAMPLES/Tom &amp; Jerry &quot;1&quot; &lt;2&gt;&apos;s.WAV") != std::string::npos);

		sound.reset();
		currentSong = nullptr;
	}

	// 2. Integer overflow in readTagOrAttributeValueInt() sets syntaxError_ and clamps cleanly instead of wrapping
	{
		deluge::vst::MemoryXMLDeserializer reader(R"(<sound transpose="99999999999999999999" cents="-99999999999999999999" />)");
		REQUIRE(reader.openRootTag("sound", "") == Error::NONE);
		REQUIRE(std::string(reader.readNextTagOrAttributeName()) == "transpose");
		const int32_t posVal = reader.readTagOrAttributeValueInt();
		REQUIRE(posVal == 2147483647);
		REQUIRE(reader.hasSyntaxError());

		deluge::vst::MemoryXMLDeserializer readerNeg(R"(<sound cents="-99999999999999999999" />)");
		REQUIRE(readerNeg.openRootTag("sound", "") == Error::NONE);
		REQUIRE(std::string(readerNeg.readNextTagOrAttributeName()) == "cents");
		const int32_t negVal = readerNeg.readTagOrAttributeValueInt();
		REQUIRE(negVal == -2147483648);
		REQUIRE(readerNeg.hasSyntaxError());
	}
}
