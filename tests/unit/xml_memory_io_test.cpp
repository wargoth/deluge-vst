#include <catch2/catch_test_macros.hpp>

#include "host_shim/embedded_audio_bank.h"
#include "host_shim/engine_context.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "host_shim/vst_state_envelope.h"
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

	// Malformed duplicate `type` attributes (`wavetable` then `sample`) with embedded assets must not crash or mis-cast holder
	{
		const std::string dupTypeXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0" mode="subtractive">
	<osc1 type="wavetable" type="sample" fileName="SAMPLES/Test/Dup.wav" />
	<defaultParams volume="0x50000000" />
</sound>)xml";
		deluge::vst::EmbeddedAssetArchive archive;
		// Minimal valid 16-bit mono 1-frame WAV
		std::vector<uint8_t> wav = {
		    'R', 'I', 'F', 'F', 38, 0, 0, 0, 'W', 'A', 'V', 'E',
		    'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 1, 0, 2, 0, 16, 0,
		    'd', 'a', 't', 'a', 2, 0, 0, 0, 0, 0,
		};
		archive.assets.push_back({"SAMPLES/Test/Dup.wav", deluge::vst::kAssetKindSample, deluge::vst::kAssetEncodingRaw, std::move(wav)});
		auto dupSound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline dupPm;
		deluge::vst::EmbeddedAudioBank dupBank;
		auto dupRes =
		    deluge::vst::loadSoundPatchFromXml(dupTypeXml, *ctx, song, *dupSound, dupPm, false, &archive, &dupBank);
		REQUIRE(dupRes.error == Error::NONE);
		dupSound.reset();
	}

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

namespace {

std::vector<uint8_t> makeGoldenDvstBytes() {
	return {
	    0x44, 0x56, 0x53, 0x54, // magic = "DVST"
	    0x02, 0x00, 0x00, 0x00, // version = 2
	    0x00, 0x00, 0x00, 0x00, // flags = 0
	    0x30, 0x00, 0x00, 0x00, // xml_length = 48
	    0x02, 0x00, 0x00, 0x00, // asset_count = 2
	    0x00, 0x00, 0x00, 0x00, // reserved = 0
	    // XML bytes (48 bytes): <delugeVstState version="1" patchName="Golden"/>
	    0x3C, 0x64, 0x65, 0x6C, 0x75, 0x67, 0x65, 0x56, 0x73, 0x74, 0x53, 0x74,
	    0x61, 0x74, 0x65, 0x20, 0x76, 0x65, 0x72, 0x73, 0x69, 0x6F, 0x6E, 0x3D,
	    0x22, 0x31, 0x22, 0x20, 0x70, 0x61, 0x74, 0x63, 0x68, 0x4E, 0x61, 0x6D,
	    0x65, 0x3D, 0x22, 0x47, 0x6F, 0x6C, 0x64, 0x65, 0x6E, 0x22, 0x2F, 0x3E,
	    // Record 0: key="SAMPLES/Piano/C3.aif" (len=20), kind=1, enc=0, data="SMP\x00" (len=4)
	    0x14, 0x00, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00,
	    0x53, 0x41, 0x4D, 0x50, 0x4C, 0x45, 0x53, 0x2F, 0x50, 0x69,
	    0x61, 0x6E, 0x6F, 0x2F, 0x43, 0x33, 0x2E, 0x61, 0x69, 0x66,
	    0x53, 0x4D, 0x50, 0x00,
	    // Record 1: key="SAMPLES/Wavetables/Saw.wav" (len=26), kind=2, enc=0, data="WT\x01\x02" (len=4)
	    0x1A, 0x00, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00,
	    0x53, 0x41, 0x4D, 0x50, 0x4C, 0x45, 0x53, 0x2F, 0x57, 0x61,
	    0x76, 0x65, 0x74, 0x61, 0x62, 0x6C, 0x65, 0x73, 0x2F, 0x53,
	    0x61, 0x77, 0x2E, 0x77, 0x61, 0x76,
	    0x57, 0x54, 0x01, 0x02,
	};
}

void writeU32LETest(std::vector<uint8_t>& buf, std::size_t off, uint32_t v) {
	buf[off] = static_cast<uint8_t>(v & 0xFFu);
	buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
	buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
	buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

std::vector<uint8_t> makeJucePrivateDataFooter(std::span<const uint8_t> privatePayload, bool withLeadingZeroInt64) {
	std::vector<uint8_t> footer;
	if (withLeadingZeroInt64) {
		footer.insert(footer.end(), 8, 0);
	}
	footer.insert(footer.end(), privatePayload.begin(), privatePayload.end());
	const uint64_t sz = static_cast<uint64_t>(privatePayload.size());
	for (int i = 0; i < 8; ++i) {
		footer.push_back(static_cast<uint8_t>((sz >> (8 * i)) & 0xFFu));
	}
	const std::string_view magic = "JUCEPrivateData";
	footer.insert(footer.end(), magic.begin(), magic.end());
	return footer;
}

} // namespace

TEST_CASE("XmlMemoryIoTest: DVST v2 envelope canonicalization, golden vector, round-trip, and JUCE footer",
          "[ws0][dvst]") {
	using namespace deluge::vst;

	// Canonicalization parity with deluge2daw
	REQUIRE(canonicalizeAssetKey("  \\\\SAMPLES//Wavetables///Saw.wav\t ") == "SAMPLES/Wavetables/Saw.wav");
	REQUIRE(canonicalizeAssetKey("///SAMPLES/A.WAV") == "SAMPLES/A.WAV");
	REQUIRE(canonicalizeAssetKey("   ///  ").empty());
	REQUIRE(canonicalizeAssetKey(std::string_view("SAMPLES/bad\0.wav", 16)).empty());
	REQUIRE(canonicalizeAssetKeyLower(" \\\\SAMPLES//Wavetables//Saw.wav ") == "samples/wavetables/saw.wav");

	constexpr std::string_view kGoldenXml = R"(<delugeVstState version="1" patchName="Golden"/>)";
	const std::vector<uint8_t> goldenBytes = makeGoldenDvstBytes();

	// 1. v1 passthrough (empty assets -> plain UTF-8 XML bytes)
	{
		std::string err;
		const auto v1Bytes = serializeStateEnvelope(kGoldenXml, {}, &err);
		REQUIRE(err.empty());
		REQUIRE(v1Bytes.size() == kGoldenXml.size());
		REQUIRE(std::string(reinterpret_cast<const char*>(v1Bytes.data()), v1Bytes.size()) == kGoldenXml);

		ParsedStateEnvelope parsed;
		REQUIRE(parseStateEnvelope(v1Bytes, parsed, &err));
		REQUIRE(err.empty());
		REQUIRE_FALSE(parsed.isBinaryEnvelope);
		REQUIRE(parsed.xml == kGoldenXml);
		REQUIRE(parsed.assets.empty());
	}

	// 2. v2 deterministic golden byte vector match + round-trip
	{
		std::vector<EmbeddedAudioAssetRecord> inputAssets = {
		    EmbeddedAudioAssetRecord{" \\\\SAMPLES//Wavetables//Saw.wav ", kAssetKindWavetable, kAssetEncodingRaw,
		                             {0x57, 0x54, 0x01, 0x02}},
		    EmbeddedAudioAssetRecord{"/SAMPLES/Piano/C3.aif", kAssetKindSample, kAssetEncodingRaw,
		                             {0x53, 0x4D, 0x50, 0x00}},
		};
		std::string err;
		const auto encoded = serializeStateEnvelope(kGoldenXml, inputAssets, &err);
		REQUIRE(err.empty());
		REQUIRE(encoded == goldenBytes);

		ParsedStateEnvelope parsed;
		REQUIRE(parseStateEnvelope(encoded, parsed, &err));
		REQUIRE(err.empty());
		REQUIRE(parsed.isBinaryEnvelope);
		REQUIRE(parsed.xml == kGoldenXml);
		REQUIRE(parsed.assets.size() == 2);
		REQUIRE(parsed.assets[0].key == "SAMPLES/Piano/C3.aif");
		REQUIRE(parsed.assets[0].kind == kAssetKindSample);
		REQUIRE(parsed.assets[0].encoding == kAssetEncodingRaw);
		REQUIRE(parsed.assets[0].data == std::vector<uint8_t>{0x53, 0x4D, 0x50, 0x00});
		REQUIRE(parsed.assets[1].key == "SAMPLES/Wavetables/Saw.wav");
		REQUIRE(parsed.assets[1].kind == kAssetKindWavetable);
		REQUIRE(parsed.assets[1].encoding == kAssetEncodingRaw);
		REQUIRE(parsed.assets[1].data == std::vector<uint8_t>{0x57, 0x54, 0x01, 0x02});
	}

	// 3. Valid JUCEPrivateData trailing footer accepted ONLY when allowTrailingJuceFooter == true
	{
		const std::array<uint8_t, 10> privData{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A};
		for (bool withZeroPrefix : {false, true}) {
			std::vector<uint8_t> withFooter = goldenBytes;
			const auto footer = makeJucePrivateDataFooter(privData, withZeroPrefix);
			withFooter.insert(withFooter.end(), footer.begin(), footer.end());

			ParsedStateEnvelope parsed;
			std::string err;
			REQUIRE_FALSE(parseStateEnvelope(withFooter, parsed, &err, false));
			REQUIRE_FALSE(err.empty());

			REQUIRE(parseStateEnvelope(withFooter, parsed, &err, true));
			REQUIRE(err.empty());
			REQUIRE(parsed.isBinaryEnvelope);
			REQUIRE(parsed.xml == kGoldenXml);
			REQUIRE(parsed.assets.size() == 2);
		}

		// Minimal 23-byte empty JUCEPrivateData footer (0-byte private payload)
		std::vector<uint8_t> minFooterBytes = goldenBytes;
		const auto minFooter = makeJucePrivateDataFooter({}, false);
		REQUIRE(minFooter.size() == 23);
		minFooterBytes.insert(minFooterBytes.end(), minFooter.begin(), minFooter.end());
		ParsedStateEnvelope parsed;
		std::string err;
		REQUIRE(parseStateEnvelope(minFooterBytes, parsed, &err, true));
		REQUIRE(err.empty());
		REQUIRE(parsed.assets.size() == 2);
	}
}

TEST_CASE("XmlMemoryIoTest: DVST v2 negative validation cases", "[ws0][dvst][negative]") {
	using namespace deluge::vst;

	const std::vector<uint8_t> golden = makeGoldenDvstBytes();
	ParsedStateEnvelope out;
	std::string err;

	// 1. Truncated header / truncated payload
	REQUIRE_FALSE(parseStateEnvelope(std::span<const uint8_t>(golden).first(12), out, &err));
	REQUIRE_FALSE(err.empty());
	REQUIRE_FALSE(parseStateEnvelope(std::span<const uint8_t>(golden).first(golden.size() - 1), out, &err));

	// 2. Bad version
	{
		auto buf = golden;
		writeU32LETest(buf, 4, 3);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 3. Nonzero flags
	{
		auto buf = golden;
		writeU32LETest(buf, 8, 1);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 4. Nonzero reserved
	{
		auto buf = golden;
		writeU32LETest(buf, 20, 42);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 5. Overflow / out-of-bounds xml_length & > kMaxEmbeddedXmlBytes
	{
		auto buf = golden;
		writeU32LETest(buf, 12, 0xFFFFFFFFu);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));

		writeU32LETest(buf, 12, static_cast<uint32_t>(kMaxEmbeddedXmlBytes + 1));
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 6. Oversized asset_count
	{
		auto buf = golden;
		writeU32LETest(buf, 16, static_cast<uint32_t>(kMaxEmbeddedAssets + 1));
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 7. Record-level failures: NUL in key, invalid kind, invalid encoding, overflow data_length, oversized blob
	const std::size_t rec0Off = kDvstHeaderSize + 48;
	{
		auto buf = golden;
		buf[rec0Off + 8 + 7] = '\0';
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		buf[rec0Off + 2] = 3;
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		buf[rec0Off + 3] = 1;
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		writeU32LETest(buf, rec0Off + 4, 0xFFFFFFFFu);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		writeU32LETest(buf, rec0Off + 4, static_cast<uint32_t>(kMaxEmbeddedAssetBytes + 1));
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		buf[rec0Off] = 0;
		buf[rec0Off + 1] = 0;
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		auto buf = golden;
		writeU32LETest(buf, rec0Off + 4, 0u);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}
	{
		// Multi-record sum exceeding kMaxEmbeddedTotalBytes while each record <= kMaxEmbeddedAssetBytes
		std::vector<uint8_t> buf(kDvstHeaderSize + 1, 0);
		buf[0] = 'D';
		buf[1] = 'V';
		buf[2] = 'S';
		buf[3] = 'T';
		writeU32LETest(buf, 4, kDvstVersion);
		writeU32LETest(buf, 12, 1u);
		writeU32LETest(buf, 16, 3u);
		buf[kDvstHeaderSize] = '<';
		for (int i = 0; i < 3; ++i) {
			const std::string key = "SAMPLES/t" + std::to_string(i) + ".wav";
			const uint32_t sz = (i < 2) ? static_cast<uint32_t>(kMaxEmbeddedAssetBytes) : 1u;
			buf.push_back(static_cast<uint8_t>(key.size()));
			buf.push_back(0);
			buf.push_back(kAssetKindSample);
			buf.push_back(kAssetEncodingRaw);
			const std::size_t lenOff = buf.size();
			buf.insert(buf.end(), 4, 0);
			writeU32LETest(buf, lenOff, sz);
			buf.insert(buf.end(), key.begin(), key.end());
			if (i < 2) {
				buf.insert(buf.end(), sz, 0);
			}
		}
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
		REQUIRE(err.find("total embedded asset bytes") != std::string::npos);
	}

	// 8. Duplicate case-insensitive keys in raw envelope
	{
		const std::size_t rec1Off = rec0Off + 8 + 20 + 4;
		std::vector<uint8_t> buf(golden.begin(), golden.begin() + static_cast<std::ptrdiff_t>(rec1Off));
		// Record header matching record 0 length (20), kind=1, enc=0, data_len=4
		buf.insert(buf.end(), {0x14, 0x00, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00});
		const std::string lowerKey = "samples/piano/c3.aif";
		buf.insert(buf.end(), lowerKey.begin(), lowerKey.end());
		buf.insert(buf.end(), {'D', 'U', 'P', '!'});
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err));
	}

	// 9. Arbitrary trailing garbage rejected even when allowTrailingJuceFooter == true
	{
		auto buf = golden;
		buf.push_back(0xAA);
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err, false));
		REQUIRE_FALSE(parseStateEnvelope(buf, out, &err, true));

		// Fake trailer ending with "JUCEPrivateData" but mismatched length field
		auto badFooter = golden;
		const std::array<uint8_t, 4> payload{1, 2, 3, 4};
		auto footer = makeJucePrivateDataFooter(payload, false);
		// Corrupt encoded privateDataSize at footer[4..11]
		footer[4] = 0xFF;
		badFooter.insert(badFooter.end(), footer.begin(), footer.end());
		REQUIRE_FALSE(parseStateEnvelope(badFooter, out, &err, true));

		// Fake 31-byte trailer where leading 8 bytes are non-zero (must be rejected by JUCE 8 int64(0) prefix check)
		auto badPrefixFooter = golden;
		auto footerWithPrefix = makeJucePrivateDataFooter(payload, true);
		footerWithPrefix[0] = 0x01;
		badPrefixFooter.insert(badPrefixFooter.end(), footerWithPrefix.begin(), footerWithPrefix.end());
		REQUIRE_FALSE(parseStateEnvelope(badPrefixFooter, out, &err, true));
	}

	// 10. Serializer negative validation
	{
		std::vector<EmbeddedAudioAssetRecord> dup = {
		    {"SAMPLES/A.wav", kAssetKindSample, kAssetEncodingRaw, {1}},
		    {"samples/a.wav", kAssetKindSample, kAssetEncodingRaw, {2}},
		};
		REQUIRE(serializeStateEnvelope("<delugeVstState/>", dup, &err).empty());
		REQUIRE_FALSE(err.empty());

		std::vector<EmbeddedAudioAssetRecord> badKind = {
		    {"SAMPLES/A.wav", 9, kAssetEncodingRaw, {1}},
		};
		REQUIRE(serializeStateEnvelope("<delugeVstState/>", badKind, &err).empty());

		std::vector<EmbeddedAudioAssetRecord> badEnc = {
		    {"SAMPLES/A.wav", kAssetKindSample, 2, {1}},
		};
		REQUIRE(serializeStateEnvelope("<delugeVstState/>", badEnc, &err).empty());

		std::vector<EmbeddedAudioAssetRecord> emptyData = {
		    {"SAMPLES/A.wav", kAssetKindSample, kAssetEncodingRaw, {}},
		};
		REQUIRE(serializeStateEnvelope("<delugeVstState/>", emptyData, &err).empty());

		std::vector<EmbeddedAudioAssetRecord> nulKey = {
		    {std::string("SAMPLES/bad\0.wav", 16), kAssetKindSample, kAssetEncodingRaw, {1}},
		};
		REQUIRE(serializeStateEnvelope("<delugeVstState/>", nulKey, &err).empty());
	}
}
