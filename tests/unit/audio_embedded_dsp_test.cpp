#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "deluge/dsp/oscillators/oscillator.h"
#include "host_shim/embedded_audio_bank.h"
#include "host_shim/engine_context.h"
#include "host_shim/memory_shim.h"
#include "host_shim/model/sample/sample.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model/voice/voice_sample.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/storage/audio/audio_memory_decoder.h"
#include "host_shim/storage/wave_table/fft_portable.h"
#include "host_shim/storage/wave_table/wave_table.h"
#include "host_shim/vst_sound.h"
#include "host_shim/xml_memory_io.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace {

void appendU16LE(std::vector<uint8_t>& out, uint16_t v) {
	out.push_back(static_cast<uint8_t>(v & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendU32LE(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back(static_cast<uint8_t>(v & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void appendU16BE(std::vector<uint8_t>& out, uint16_t v) {
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void appendU32BE(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void appendFourcc(std::vector<uint8_t>& out, const char (&id)[5]) {
	out.insert(out.end(), id, id + 4);
}

struct WavChunkSpec {
	char id[5];
	std::vector<uint8_t> data;
};

std::vector<uint8_t> buildWavContainer(const std::vector<WavChunkSpec>& chunks) {
	std::vector<uint8_t> body;
	appendFourcc(body, "WAVE");
	for (const auto& c : chunks) {
		appendFourcc(body, c.id);
		appendU32LE(body, static_cast<uint32_t>(c.data.size()));
		body.insert(body.end(), c.data.begin(), c.data.end());
		if ((c.data.size() & 1u) != 0u) {
			body.push_back(0);
		}
	}
	std::vector<uint8_t> wav;
	appendFourcc(wav, "RIFF");
	appendU32LE(wav, static_cast<uint32_t>(body.size()));
	wav.insert(wav.end(), body.begin(), body.end());
	return wav;
}

std::vector<uint8_t> makeWavFmtChunk(uint16_t formatTag, uint16_t channels, uint32_t sampleRate, uint16_t bitsPerSample) {
	std::vector<uint8_t> fmt;
	const uint16_t blockAlign = static_cast<uint16_t>(channels * (bitsPerSample >> 3));
	const uint32_t byteRate = sampleRate * blockAlign;
	appendU16LE(fmt, formatTag);
	appendU16LE(fmt, channels);
	appendU32LE(fmt, sampleRate);
	appendU32LE(fmt, byteRate);
	appendU16LE(fmt, blockAlign);
	appendU16LE(fmt, bitsPerSample);
	return fmt;
}

std::vector<uint8_t> makeWavExtensibleFmtChunk(uint16_t channels, uint32_t sampleRate, uint16_t bitsPerSample,
                                               bool isFloat) {
	std::vector<uint8_t> fmt = makeWavFmtChunk(0xFFFE, channels, sampleRate, bitsPerSample);
	appendU16LE(fmt, 22);
	appendU16LE(fmt, bitsPerSample);
	appendU32LE(fmt, channels == 1 ? 4u : 3u);
	const uint8_t subformat[16] = {
	    static_cast<uint8_t>(isFloat ? 0x03 : 0x01),
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
	    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
	};
	fmt.insert(fmt.end(), std::begin(subformat), std::end(subformat));
	return fmt;
}

void encodeIeeeExtended80(uint32_t sampleRate, std::vector<uint8_t>& out) {
	// Valid for positive integer sample rates in [5000, 192000].
	uint32_t exp = 16383u + 31u;
	uint32_t mant = sampleRate;
	while ((mant & 0x80000000u) == 0u) {
		mant <<= 1;
		--exp;
	}
	appendU16BE(out, static_cast<uint16_t>(exp));
	appendU32BE(out, mant);
	appendU32BE(out, 0u);
}

std::vector<uint8_t> buildAiffContainer(const std::vector<WavChunkSpec>& chunks, bool aifc = false) {
	std::vector<uint8_t> body;
	appendFourcc(body, aifc ? "AIFC" : "AIFF");
	for (const auto& c : chunks) {
		appendFourcc(body, c.id);
		appendU32BE(body, static_cast<uint32_t>(c.data.size()));
		body.insert(body.end(), c.data.begin(), c.data.end());
		if ((c.data.size() & 1u) != 0u) {
			body.push_back(0);
		}
	}
	std::vector<uint8_t> aiff;
	appendFourcc(aiff, "FORM");
	appendU32BE(aiff, static_cast<uint32_t>(body.size()));
	aiff.insert(aiff.end(), body.begin(), body.end());
	return aiff;
}

std::vector<uint8_t> makeAiffCommChunk(int16_t channels, uint32_t numFrames, uint16_t bitsPerSample, uint32_t sampleRate,
                                       const char* aifcCompression = nullptr) {
	std::vector<uint8_t> comm;
	appendU16BE(comm, static_cast<uint16_t>(channels));
	appendU32BE(comm, numFrames);
	appendU16BE(comm, bitsPerSample);
	encodeIeeeExtended80(sampleRate, comm);
	if (aifcCompression != nullptr) {
		comm.insert(comm.end(), aifcCompression, aifcCompression + 4);
	}
	return comm;
}

deluge::vst::DecodedAudioBuffer makeSineWavetableBuffer(uint32_t cycleSize, uint32_t numCycles = 1,
                                                      uint32_t explicitCycleSize = 0) {
	deluge::vst::DecodedAudioBuffer buf;
	buf.numChannels = 1;
	buf.sampleRate = 44100;
	buf.numFrames = cycleSize * numCycles;
	buf.explicitWaveTableCycleSize = explicitCycleSize;
	buf.isExplicitWaveTable = (explicitCycleSize != 0);
	buf.pcmInterleaved.resize(buf.numFrames);
	for (uint32_t c = 0; c < numCycles; ++c) {
		for (uint32_t i = 0; i < cycleSize; ++i) {
			const double phase = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(cycleSize);
			const double val = std::sin(phase);
			buf.pcmInterleaved[c * cycleSize + i] = static_cast<int32_t>(std::llround(val * 2147483647.0));
		}
	}
	return buf;
}

deluge::vst::DecodedAudioBuffer makeSineThenSawWavetable(uint32_t cycleSize) {
	deluge::vst::DecodedAudioBuffer buf;
	buf.numChannels = 1;
	buf.sampleRate = 44100;
	buf.numFrames = cycleSize * 2u;
	buf.explicitWaveTableCycleSize = cycleSize;
	buf.isExplicitWaveTable = true;
	buf.pcmInterleaved.resize(buf.numFrames);
	for (uint32_t i = 0; i < cycleSize; ++i) {
		const double phase = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(cycleSize);
		buf.pcmInterleaved[i] = static_cast<int32_t>(std::llround(std::sin(phase) * 2147483647.0));
		// Band-limited-ish 16-harmonic saw so high-frequency energy clearly exceeds pure sine.
		double saw = 0.0;
		for (int h = 1; h <= 16; ++h) {
			saw += (1.0 / static_cast<double>(h)) * std::sin(phase * static_cast<double>(h));
		}
		saw *= 0.5;
		buf.pcmInterleaved[cycleSize + i] = static_cast<int32_t>(std::llround(saw * 2147483647.0));
	}
	return buf;
}

struct SpectrumCheck {
	double fundamentalRatio{0.0};
	double harmonicEnergyAboveFundamental{0.0};
	int peakBin{0};
};

SpectrumCheck analyzeSpectrum(const std::vector<int32_t>& pcm, double expectedFreqHz, double sampleRate) {
	const std::size_t n = pcm.size();
	std::vector<double> time(n);
	for (std::size_t i = 0; i < n; ++i) {
		// Apply Hann window to minimize spectral leakage on non-integer bin frequencies.
		const double w = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n)));
		time[i] = (static_cast<double>(pcm[i]) / 2147483648.0) * w;
	}
	std::vector<std::complex<double>> freq((n >> 1) + 1u);
	std::vector<std::complex<double>> scratch;
	REQUIRE(deluge::vst::fft::r2c(time, freq, scratch));

	const double binHz = sampleRate / static_cast<double>(n);
	const int expectedBin = static_cast<int>(std::llround(expectedFreqHz / binHz));

	int peakBin = 1;
	double peakMag = 0.0;
	double totalEnergy = 0.0;
	double fundEnergy = 0.0;
	double aboveFundEnergy = 0.0;

	for (std::size_t k = 1; k < freq.size(); ++k) {
		const double mag = std::abs(freq[k]);
		const double e = mag * mag;
		totalEnergy += e;
		if (mag > peakMag) {
			peakMag = mag;
			peakBin = static_cast<int>(k);
		}
		if (std::abs(static_cast<int>(k) - expectedBin) <= 2) {
			fundEnergy += e;
		} else if (static_cast<int>(k) > expectedBin + 2) {
			aboveFundEnergy += e;
		}
	}

	SpectrumCheck out;
	out.peakBin = peakBin;
	out.fundamentalRatio = (totalEnergy > 0.0) ? (fundEnergy / totalEnergy) : 0.0;
	out.harmonicEnergyAboveFundamental = (totalEnergy > 0.0) ? (aboveFundEnergy / totalEnergy) : 0.0;
	return out;
}

std::vector<int32_t> renderNoteToMono(deluge::vst::EngineContext& ctx, Song& song, deluge::vst::VstSound& sound,
                                      ParamManagerForTimeline& pm, int32_t midiNote, int numBlocks, int blockSize) {
	deluge::vst::ScopedEngineContext scope(ctx);
	currentSong = &song;

	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);

	constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
	sound.noteOn(ms, midiNote, zeroMpe.data(), 0, 0, 0, 127, 16);

	std::vector<int32_t> out;
	out.reserve(static_cast<std::size_t>(numBlocks * blockSize));
	for (int b = 0; b < numBlocks; ++b) {
		std::fill(ctx.renderingMemory.begin(), ctx.renderingMemory.end(), StereoSample{0, 0});
		std::fill(ctx.reverbMemory.begin(), ctx.reverbMemory.end(), 0);
		auto outSpan = std::span<StereoSample>(ctx.renderingMemory.data(), static_cast<std::size_t>(blockSize));
		sound.render(ms, outSpan, ctx.reverbMemory.data(), 0);
		ctx.audioSampleTimer += static_cast<uint32_t>(blockSize);
		for (int i = 0; i < blockSize; ++i) {
			out.push_back(outSpan[static_cast<std::size_t>(i)].l);
		}
	}

	sound.killAllVoices();
	if (currentSong == &song) {
		currentSong = nullptr;
	}
	return out;
}

void initWavetablePatch(deluge::vst::EngineContext& ctx, Song& song, deluge::vst::VstSound& sound,
                        ParamManagerForTimeline& pm, SynthMode synthMode = SynthMode::SUBTRACTIVE) {
	deluge::vst::ScopedEngineContext scope(ctx);
	currentSong = &song;

	REQUIRE(pm.setupWithPatching() == Error::NONE);
	deluge::vst::VstSound::initParams(&pm);
	sound.setupAsDefaultSynth(&pm);
	sound.synthMode = synthMode;
	sound.numUnison = 1;
	sound.transpose = 0;
	sound.lpfMode = FilterMode::OFF;
	sound.hpfMode = FilterMode::OFF;
	sound.sources[0].setOscType(OscType::WAVETABLE);
	sound.sources[0].transpose = 0;
	sound.sources[0].setCents(0);
	sound.sources[1].setOscType(OscType::SINE);
	sound.sources[1].transpose = 0;
	sound.sources[1].setCents(0);

	auto* patched = pm.getPatchedParamSet();
	patched->params[deluge::modulation::params::LOCAL_VOLUME].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(-2147483648);
	patched->params[deluge::modulation::params::LOCAL_OSC_A_WAVE_INDEX].setCurrentValueBasicForSetup(-2147483648);
	patched->params[deluge::modulation::params::LOCAL_ENV_0_ATTACK].setCurrentValueBasicForSetup(-2147483648);
	patched->params[deluge::modulation::params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::GLOBAL_VOLUME_POST_FX].setCurrentValueBasicForSetup(0x40000000);
	pm.getPatchCableSet()->numPatchCables = 0;
	REQUIRE(pm.ensureExpressionParamSetExists());

	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
	auto* patchCableSet = pm.getPatchCableSet();
	patchCableSet->setupPatching(ms->addParamCollectionAndId(patchCableSet, pm.getPatchCableSetSummary(), 0));
	sound.patcher.performInitialPatching(sound, pm);
	sound.reassessRenderSkippingStatus(ms->addSoundFlags());
}

void initSamplePatch(deluge::vst::EngineContext& ctx, Song& song, deluge::vst::VstSound& sound,
                     ParamManagerForTimeline& pm, SampleRepeatMode repeatMode = SampleRepeatMode::CUT,
                     bool reversed = false, InterpolationMode interpMode = InterpolationMode::SMOOTH) {
	deluge::vst::ScopedEngineContext scope(ctx);
	currentSong = &song;

	REQUIRE(pm.setupWithPatching() == Error::NONE);
	deluge::vst::VstSound::initParams(&pm);
	sound.setupAsDefaultSynth(&pm);
	sound.synthMode = SynthMode::SUBTRACTIVE;
	sound.numUnison = 1;
	sound.transpose = 0;
	sound.lpfMode = FilterMode::OFF;
	sound.hpfMode = FilterMode::OFF;
	sound.sources[0].setOscType(OscType::SAMPLE);
	sound.sources[0].repeatMode = repeatMode;
	sound.sources[0].sampleControls.reversed = reversed;
	sound.sources[0].sampleControls.interpolationMode = interpMode;
	sound.sources[0].transpose = 0;
	sound.sources[0].setCents(0);
	sound.sources[1].setOscType(OscType::SINE);
	sound.sources[1].transpose = 0;
	sound.sources[1].setCents(0);

	auto* patched = pm.getPatchedParamSet();
	patched->params[deluge::modulation::params::LOCAL_VOLUME].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(-2147483648);
	patched->params[deluge::modulation::params::LOCAL_ENV_0_ATTACK].setCurrentValueBasicForSetup(-2147483648);
	patched->params[deluge::modulation::params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(0x7FFFFFFF);
	patched->params[deluge::modulation::params::GLOBAL_VOLUME_POST_FX].setCurrentValueBasicForSetup(0x40000000);
	pm.getPatchCableSet()->numPatchCables = 0;
	REQUIRE(pm.ensureExpressionParamSetExists());

	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
	auto* patchCableSet = pm.getPatchCableSet();
	patchCableSet->setupPatching(ms->addParamCollectionAndId(patchCableSet, pm.getPatchCableSetSummary(), 0));
	sound.patcher.performInitialPatching(sound, pm);
	sound.reassessRenderSkippingStatus(ms->addSoundFlags());
}

std::vector<StereoSample> renderNoteToStereo(deluge::vst::EngineContext& ctx, Song& song, deluge::vst::VstSound& sound,
                                             ParamManagerForTimeline& pm, int32_t midiNote, int numBlocks,
                                             int blockSize) {
	deluge::vst::ScopedEngineContext scope(ctx);
	currentSong = &song;

	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);

	constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
	sound.noteOn(ms, midiNote, zeroMpe.data(), 0, 0, 0, 127, 16);

	std::vector<StereoSample> out;
	out.reserve(static_cast<std::size_t>(numBlocks * blockSize));
	for (int b = 0; b < numBlocks; ++b) {
		std::fill(ctx.renderingMemory.begin(), ctx.renderingMemory.end(), StereoSample{0, 0});
		std::fill(ctx.reverbMemory.begin(), ctx.reverbMemory.end(), 0);
		auto outSpan = std::span<StereoSample>(ctx.renderingMemory.data(), static_cast<std::size_t>(blockSize));
		sound.render(ms, outSpan, ctx.reverbMemory.data(), 0);
		ctx.audioSampleTimer += static_cast<uint32_t>(blockSize);
		out.insert(out.end(), outSpan.begin(), outSpan.end());
	}

	sound.killAllVoices();
	if (currentSong == &song) {
		currentSong = nullptr;
	}
	return out;
}

double computeRmsNormalized(std::span<const int32_t> pcm) {
	if (pcm.empty()) {
		return 0.0;
	}
	double sumSq = 0.0;
	for (const int32_t s : pcm) {
		const double f = static_cast<double>(s) / 2147483648.0;
		sumSq += f * f;
	}
	return std::sqrt(sumSq / static_cast<double>(pcm.size()));
}

std::vector<uint8_t> makeSineWavBytes(double freqHz, uint32_t sampleRate, uint32_t numFrames, int32_t numChannels,
                                      uint16_t bitsPerSample, bool isFloat = false) {
	std::vector<uint8_t> data;
	const uint16_t bytesPerSamp = static_cast<uint16_t>(bitsPerSample >> 3);
	data.reserve(static_cast<std::size_t>(numFrames) * static_cast<std::size_t>(numChannels) * bytesPerSamp);

	for (uint32_t i = 0; i < numFrames; ++i) {
		const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
		const double vL = 0.8 * std::sin(2.0 * std::numbers::pi * freqHz * t);
		const double vR = 0.4 * std::cos(2.0 * std::numbers::pi * freqHz * t);
		for (int32_t ch = 0; ch < numChannels; ++ch) {
			const double v = (ch == 0) ? vL : vR;
			if (isFloat) {
				appendU32LE(data, std::bit_cast<uint32_t>(static_cast<float>(v)));
			}
			else if (bitsPerSample == 8) {
				const int32_t u = std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 127.0)) + 128, 0, 255);
				data.push_back(static_cast<uint8_t>(u));
			}
			else if (bitsPerSample == 16) {
				const int32_t s =
				    std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 32767.0)), -32768, 32767);
				appendU16LE(data, static_cast<uint16_t>(static_cast<int16_t>(s)));
			}
			else if (bitsPerSample == 24) {
				const int32_t s = std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 8388607.0)),
				                                      -8388608, 8388607);
				const uint32_t u = static_cast<uint32_t>(s);
				data.push_back(static_cast<uint8_t>(u & 0xFFu));
				data.push_back(static_cast<uint8_t>((u >> 8) & 0xFFu));
				data.push_back(static_cast<uint8_t>((u >> 16) & 0xFFu));
			}
			else if (bitsPerSample == 32) {
				const int64_t s = std::clamp<int64_t>(std::llround(v * 2147483647.0),
				                                      std::numeric_limits<int32_t>::min(),
				                                      std::numeric_limits<int32_t>::max());
				appendU32LE(data, static_cast<uint32_t>(static_cast<int32_t>(s)));
			}
		}
	}

	return buildWavContainer({
	    {"fmt ", makeWavFmtChunk(static_cast<uint16_t>(isFloat ? 3 : 1), static_cast<uint16_t>(numChannels), sampleRate,
	                             bitsPerSample)},
	    {"data", std::move(data)},
	});
}

std::vector<uint8_t> makeSineAiffBytes(double freqHz, uint32_t sampleRate, uint32_t numFrames, int32_t numChannels,
                                       uint16_t bitsPerSample) {
	std::vector<uint8_t> ssnd;
	appendU32BE(ssnd, 0u);
	appendU32BE(ssnd, 0u);
	for (uint32_t i = 0; i < numFrames; ++i) {
		const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
		const double vL = 0.8 * std::sin(2.0 * std::numbers::pi * freqHz * t);
		const double vR = 0.4 * std::cos(2.0 * std::numbers::pi * freqHz * t);
		for (int32_t ch = 0; ch < numChannels; ++ch) {
			const double v = (ch == 0) ? vL : vR;
			if (bitsPerSample == 8) {
				const int32_t s =
				    std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 127.0)), -128, 127);
				ssnd.push_back(static_cast<uint8_t>(static_cast<int8_t>(s)));
			}
			else if (bitsPerSample == 16) {
				const int32_t s =
				    std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 32767.0)), -32768, 32767);
				appendU16BE(ssnd, static_cast<uint16_t>(static_cast<int16_t>(s)));
			}
			else if (bitsPerSample == 24) {
				const int32_t s = std::clamp<int32_t>(static_cast<int32_t>(std::llround(v * 8388607.0)),
				                                      -8388608, 8388607);
				const uint32_t u = static_cast<uint32_t>(s);
				ssnd.push_back(static_cast<uint8_t>((u >> 16) & 0xFFu));
				ssnd.push_back(static_cast<uint8_t>((u >> 8) & 0xFFu));
				ssnd.push_back(static_cast<uint8_t>(u & 0xFFu));
			}
		}
	}
	return buildAiffContainer({
	    {"COMM", makeAiffCommChunk(static_cast<int16_t>(numChannels), numFrames, bitsPerSample, sampleRate)},
	    {"SSND", std::move(ssnd)},
	});
}

std::unique_ptr<Sample> makeSampleFromMemoryBytes(std::span<const uint8_t> bytes) {
	deluge::vst::DecodedAudioBuffer buf;
	REQUIRE(deluge::vst::decodeAudioFromMemory(bytes, buf) == Error::NONE);
	auto sample = std::make_unique<Sample>();
	REQUIRE(sample->initFromDecodedAudio(buf) == Error::NONE);
	return sample;
}

std::unique_ptr<Sample> makeMonoRampSample(uint32_t numFrames, uint32_t sampleRate = 44100) {
	deluge::vst::DecodedAudioBuffer buf;
	buf.numChannels = 1;
	buf.sampleRate = sampleRate;
	buf.numFrames = numFrames;
	buf.pcmInterleaved.resize(numFrames);
	for (uint32_t i = 0; i < numFrames; ++i) {
		const double v = (numFrames > 1) ? (-0.8 + 1.6 * static_cast<double>(i) / static_cast<double>(numFrames - 1)) : 0.8;
		buf.pcmInterleaved[i] = static_cast<int32_t>(std::llround(v * 2147483647.0));
	}
	auto sample = std::make_unique<Sample>();
	REQUIRE(sample->initFromDecodedAudio(buf) == Error::NONE);
	return sample;
}

} // namespace

TEST_CASE("EmbeddedAudioDspTest: WAV decoder supports 8u/16/24/32 PCM, 32f, extensible, odd chunks, clm, smpl, inst",
          "[ws1][decoder][wav]") {
	using namespace deluge::vst;

	// 1. 8-bit unsigned mono WAV + odd-sized JUNK chunk + clm <!>0512 + smpl loop (dwEnd inclusive -> +1) + inst
	{
		std::vector<uint8_t> pcm8 = {128, 255, 0, 192}; // 0, ~+1, -1, +0.5
		std::vector<uint8_t> junk = {'A', 'B', 'C'};    // odd size 3 -> 1 pad byte
		std::vector<uint8_t> clm = {'<', '!', '>', '0', '5', '1', '2', ' '};
		std::vector<uint8_t> smpl(36 + 24, 0);
		// numLoops = 1 at offset 28
		smpl[28] = 1;
		// loop start = 1, loop end = 2 (inclusive -> 3)
		smpl[36 + 8] = 1;
		smpl[36 + 12] = 2;
		std::vector<uint8_t> inst = {60, 0, 0, 0, 127, 0, 127};

		const auto wav = buildWavContainer({
		    {"JUNK", junk},
		    {"fmt ", makeWavFmtChunk(1, 1, 44100, 8)},
		    {"clm ", clm},
		    {"smpl", smpl},
		    {"inst", inst},
		    {"data", pcm8},
		});

		DecodedAudioBuffer decoded;
		std::string err;
		REQUIRE(decodeAudioFromMemory(wav, decoded, &err) == Error::NONE);
		REQUIRE(err.empty());
		REQUIRE(decoded.numChannels == 1);
		REQUIRE(decoded.sampleRate == 44100);
		REQUIRE(decoded.numFrames == 4);
		REQUIRE(decoded.pcmInterleaved[0] == 0);
		REQUIRE(decoded.pcmInterleaved[1] == (127 << 24));
		REQUIRE(decoded.pcmInterleaved[2] == std::numeric_limits<int32_t>::min());
		REQUIRE(decoded.isExplicitWaveTable);
		REQUIRE(decoded.explicitWaveTableCycleSize == 512);
		REQUIRE(decoded.fileLoopStartSamples == 1);
		REQUIRE(decoded.fileLoopEndSamples == 3);
		REQUIRE(decoded.hasMidiNoteFromFile);
		REQUIRE(decoded.midiNoteFromFile == Catch::Approx(60.0f));
	}

	// 1b. Variable-digit Serum/clm chunks (3-digit <!>256 and 5-digit <!>16384)
	{
		const std::vector<uint8_t> pcm16 = {0, 0, 0, 0};
		for (const auto& [clmStr, expectedCycle] :
		     std::array<std::pair<std::string_view, uint32_t>, 2>{
		         {{"<!>256 10000000", 256u}, {"<!>16384 10000000", 16384u}}}) {
			std::vector<uint8_t> clm(clmStr.begin(), clmStr.end());
			const auto wav = buildWavContainer({
			    {"fmt ", makeWavFmtChunk(1, 1, 44100, 16)},
			    {"clm ", clm},
			    {"data", pcm16},
			});
			DecodedAudioBuffer d;
			REQUIRE(decodeAudioFromMemory(wav, d) == Error::NONE);
			REQUIRE(d.isExplicitWaveTable);
			REQUIRE(d.explicitWaveTableCycleSize == expectedCycle);
		}
	}

	// 2. 16-bit and 24-bit stereo WAV
	{
		std::vector<uint8_t> pcm16;
		appendU16LE(pcm16, static_cast<uint16_t>(static_cast<int16_t>(16384)));
		appendU16LE(pcm16, static_cast<uint16_t>(static_cast<int16_t>(-16384)));
		const auto wav16 = buildWavContainer({
		    {"fmt ", makeWavFmtChunk(1, 2, 48000, 16)},
		    {"data", pcm16},
		});
		DecodedAudioBuffer d16;
		REQUIRE(decodeAudioFromMemory(wav16, d16) == Error::NONE);
		REQUIRE(d16.numChannels == 2);
		REQUIRE(d16.sampleRate == 48000);
		REQUIRE(d16.numFrames == 1);
		REQUIRE(d16.pcmInterleaved[0] == (16384 << 16));
		REQUIRE(d16.pcmInterleaved[1] == (-16384 * 65536));

		std::vector<uint8_t> pcm24 = {0x00, 0x00, 0x40, 0x00, 0x00, 0xC0}; // +0.5, -0.5
		const auto wav24 = buildWavContainer({
		    {"fmt ", makeWavFmtChunk(1, 1, 96000, 24)},
		    {"data", pcm24},
		});
		DecodedAudioBuffer d24;
		REQUIRE(decodeAudioFromMemory(wav24, d24) == Error::NONE);
		REQUIRE(d24.numFrames == 2);
		REQUIRE(d24.pcmInterleaved[0] == 0x40000000);
		REQUIRE(d24.pcmInterleaved[1] == static_cast<int32_t>(0xC0000000u));
	}

	// 3. 32-bit int + 32-bit float (including NaN/Inf sanitization) + WAVE_FORMAT_EXTENSIBLE (0xFFFE)
	{
		std::vector<uint8_t> pcm32;
		appendU32LE(pcm32, 0x40000000u);
		const auto wav32 = buildWavContainer({
		    {"fmt ", makeWavExtensibleFmtChunk(1, 192000, 32, false)},
		    {"data", pcm32},
		});
		DecodedAudioBuffer d32;
		REQUIRE(decodeAudioFromMemory(wav32, d32) == Error::NONE);
		REQUIRE(d32.sampleRate == 192000);
		REQUIRE(d32.pcmInterleaved[0] == 0x40000000);

		std::vector<uint8_t> pcmFloat;
		appendU32LE(pcmFloat, std::bit_cast<uint32_t>(0.5f));
		appendU32LE(pcmFloat, std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN()));
		appendU32LE(pcmFloat, std::bit_cast<uint32_t>(std::numeric_limits<float>::infinity()));
		appendU32LE(pcmFloat, std::bit_cast<uint32_t>(-1.5f));
		const auto wavF = buildWavContainer({
		    {"fmt ", makeWavExtensibleFmtChunk(1, 44100, 32, true)},
		    {"data", pcmFloat},
		});
		DecodedAudioBuffer dF;
		REQUIRE(decodeAudioFromMemory(wavF, dF) == Error::NONE);
		REQUIRE(dF.numFrames == 4);
		REQUIRE(dF.pcmInterleaved[0] == 0x40000000);
		REQUIRE(dF.pcmInterleaved[1] == 0);
		REQUIRE(dF.pcmInterleaved[2] == 0);
		REQUIRE(dF.pcmInterleaved[3] == std::numeric_limits<int32_t>::min());
	}
}

TEST_CASE("EmbeddedAudioDspTest: AIFF & AIFC decoder supports 8s/16/24/32 PCM, sowt, SSND offset, MARK/INST loops",
          "[ws1][decoder][aiff]") {
	using namespace deluge::vst;

	// 1. 8-bit signed AIFF with SSND offset=4 and MARK/INST sustain loop
	{
		std::vector<uint8_t> ssnd;
		appendU32BE(ssnd, 4u); // offset = 4
		appendU32BE(ssnd, 0u); // blockSize
		ssnd.insert(ssnd.end(), {0xAA, 0xBB, 0xCC, 0xDD}); // 4 offset padding bytes
		ssnd.push_back(static_cast<uint8_t>(int8_t{-64}));
		ssnd.push_back(static_cast<uint8_t>(int8_t{64}));
		ssnd.push_back(static_cast<uint8_t>(int8_t{127}));

		std::vector<uint8_t> mark;
		appendU16BE(mark, 2);
		appendU16BE(mark, 10);
		appendU32BE(mark, 1);
		mark.push_back(3);
		mark.insert(mark.end(), {'b', 'e', 'g'}); // 1 + 3 = 4 (even)
		appendU16BE(mark, 20);
		appendU32BE(mark, 3);
		mark.push_back(2);
		mark.insert(mark.end(), {'e', 'n', 0}); // 1 + 2 + 1 pad = 4 (even)

		std::vector<uint8_t> inst(20, 0);
		inst[0] = 69;
		inst[8] = 0;
		inst[9] = 1; // sustain playMode = ForwardLooping
		inst[10] = 0;
		inst[11] = 10;
		inst[12] = 0;
		inst[13] = 20;

		const auto aiff = buildAiffContainer({
		    {"COMM", makeAiffCommChunk(1, 3, 8, 44100)},
		    {"MARK", mark},
		    {"INST", inst},
		    {"SSND", ssnd},
		});

		DecodedAudioBuffer decoded;
		REQUIRE(decodeAudioFromMemory(aiff, decoded) == Error::NONE);
		REQUIRE(decoded.numChannels == 1);
		REQUIRE(decoded.sampleRate == 44100);
		REQUIRE(decoded.numFrames == 3);
		REQUIRE(decoded.pcmInterleaved[0] == (-64 * (1 << 24)));
		REQUIRE(decoded.pcmInterleaved[1] == (64 << 24));
		REQUIRE(decoded.pcmInterleaved[2] == (127 << 24));
		REQUIRE(decoded.fileLoopStartSamples == 1);
		REQUIRE(decoded.fileLoopEndSamples == 3);
		REQUIRE(decoded.hasMidiNoteFromFile);
		REQUIRE(decoded.midiNoteFromFile == Catch::Approx(69.0f));
	}

	// 2. 24-bit big-endian AIFF & 16/32-bit AIFC (NONE and sowt)
	{
		std::vector<uint8_t> ssnd24;
		appendU32BE(ssnd24, 0u);
		appendU32BE(ssnd24, 0u);
		ssnd24.insert(ssnd24.end(), {0x40, 0x00, 0x00, 0xC0, 0x00, 0x00});
		const auto aiff24 = buildAiffContainer({
		    {"COMM", makeAiffCommChunk(2, 1, 24, 48000)},
		    {"SSND", ssnd24},
		});
		DecodedAudioBuffer d24;
		REQUIRE(decodeAudioFromMemory(aiff24, d24) == Error::NONE);
		REQUIRE(d24.numChannels == 2);
		REQUIRE(d24.sampleRate == 48000);
		REQUIRE(d24.numFrames == 1);
		REQUIRE(d24.pcmInterleaved[0] == 0x40000000);
		REQUIRE(d24.pcmInterleaved[1] == static_cast<int32_t>(0xC0000000u));

		std::vector<uint8_t> ssndSowt;
		appendU32BE(ssndSowt, 0u);
		appendU32BE(ssndSowt, 0u);
		appendU32LE(ssndSowt, 0x20000000u);
		const auto aifcSowt = buildAiffContainer(
		    {
		        {"COMM", makeAiffCommChunk(1, 1, 32, 44100, "sowt")},
		        {"SSND", ssndSowt},
		    },
		    true);
		DecodedAudioBuffer dSowt;
		REQUIRE(decodeAudioFromMemory(aifcSowt, dSowt) == Error::NONE);
		REQUIRE(dSowt.pcmInterleaved[0] == 0x20000000);
	}

	// 3. AIFF SSND trailing block padding bytes allowed when COMM sampleFrames <= maxAvailFrames,
	//    and rejected when COMM sampleFrames > maxAvailFrames
	{
		std::vector<uint8_t> ssndPadded;
		appendU32BE(ssndPadded, 0u);
		appendU32BE(ssndPadded, 512u);
		// 2 mono 16-bit frames (4 bytes) + 3 trailing padding bytes (unaligned to 2-byte frameBytes)
		appendU16BE(ssndPadded, 0x4000u);
		appendU16BE(ssndPadded, 0xC000u);
		ssndPadded.insert(ssndPadded.end(), {0xDE, 0xAD, 0xBE});

		const auto paddedAiff = buildAiffContainer({
		    {"COMM", makeAiffCommChunk(1, 2, 16, 44100)},
		    {"SSND", ssndPadded},
		});
		DecodedAudioBuffer dPad;
		REQUIRE(decodeAudioFromMemory(paddedAiff, dPad) == Error::NONE);
		REQUIRE(dPad.numFrames == 2);
		REQUIRE(dPad.pcmInterleaved[0] == 0x40000000);
		REQUIRE(dPad.pcmInterleaved[1] == static_cast<int32_t>(0xC0000000u));

		const auto tooShortAiff = buildAiffContainer({
		    {"COMM", makeAiffCommChunk(1, 5, 16, 44100)},
		    {"SSND", ssndPadded},
		});
		REQUIRE(decodeAudioFromMemory(tooShortAiff, dPad) == Error::FILE_CORRUPTED);
	}
}

TEST_CASE("EmbeddedAudioDspTest: decoder rejects malformed, truncated, unsupported, and >64 MiB inputs",
          "[ws1][decoder][negative]") {
	using namespace deluge::vst;
	DecodedAudioBuffer out;
	std::string err;

	// Empty / truncated header
	REQUIRE(decodeAudioFromMemory({}, out, &err) == Error::FILE_CORRUPTED);
	REQUIRE(!err.empty());

	// Non-RIFF/FORM
	const std::array<uint8_t, 12> badMagic = {'O', 'g', 'g', 'S', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
	REQUIRE(decodeAudioFromMemory(badMagic, out, &err) == Error::FILE_UNSUPPORTED);

	// Zero frames
	const auto zeroWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 1, 44100, 16)},
	    {"data", {}},
	});
	REQUIRE(decodeAudioFromMemory(zeroWav, out, &err) == Error::FILE_CORRUPTED);

	// Sample rate out of range [5000, 192000]
	const auto lowSrWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 1, 4000, 16)},
	    {"data", {0, 0}},
	});
	REQUIRE(decodeAudioFromMemory(lowSrWav, out, &err) == Error::FILE_UNSUPPORTED);

	const auto highSrWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 1, 200000, 16)},
	    {"data", {0, 0}},
	});
	REQUIRE(decodeAudioFromMemory(highSrWav, out, &err) == Error::FILE_UNSUPPORTED);

	// 3 channels rejected
	const auto triWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 3, 44100, 16)},
	    {"data", {0, 0, 0, 0, 0, 0}},
	});
	REQUIRE(decodeAudioFromMemory(triWav, out, &err) == Error::FILE_UNSUPPORTED);

	// Truncated chunk claiming more bytes than container
	auto truncWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 1, 44100, 16)},
	    {"data", {1, 2, 3, 4}},
	});
	truncWav.resize(truncWav.size() - 2);
	REQUIRE(decodeAudioFromMemory(truncWav, out, &err) == Error::FILE_CORRUPTED);

	// Oversized (> 16,777,216 mono frames * 1 byte = > 16 MiB 8-bit WAV -> > 64 MiB decoded int32_t PCM)
	// Craft a minimal valid 8-bit WAV header declaring 16,777,217 bytes of data, with a backing buffer large enough
	// so chunk bounds pass and frame-cap check triggers Error::FILE_TOO_BIG.
	{
		std::vector<uint8_t> bigData(16777217u, 128u);
		const auto bigWav = buildWavContainer({
		    {"fmt ", makeWavFmtChunk(1, 1, 44100, 8)},
		    {"data", std::move(bigData)},
		});
		REQUIRE(decodeAudioFromMemory(bigWav, out, &err) == Error::FILE_TOO_BIG);
	}
}

TEST_CASE("EmbeddedAudioDspTest: portable FFT round-trip and single-bin sine/impulse spectra", "[ws1][fft]") {
	using namespace deluge::vst::fft;

	for (const std::size_t n : {8u, 64u, 256u, 2048u, 4096u, 8192u}) {
		std::vector<double> input(n);
		for (std::size_t i = 0; i < n; ++i) {
			const double t = static_cast<double>(i) / static_cast<double>(n);
			input[i] = 0.7 * std::sin(2.0 * std::numbers::pi * 3.0 * t)
			           - 0.25 * std::cos(2.0 * std::numbers::pi * 2.0 * t);
		}
		std::vector<std::complex<double>> freq((n >> 1) + 1u);
		std::vector<double> recon(n);
		std::vector<std::complex<double>> scratch;

		REQUIRE(r2c(input, freq, scratch));
		REQUIRE(c2r(freq, recon, scratch));

		double maxErr = 0.0;
		for (std::size_t i = 0; i < n; ++i) {
			maxErr = std::max(maxErr, std::abs(recon[i] - input[i]));
		}
		REQUIRE(maxErr < 1e-12);

		// Verify bin 3 imaginary peak == -0.7 * N / 2 and bin 2 real peak == -0.25 * N / 2
		REQUIRE(freq[3].imag() == Catch::Approx(-0.7 * static_cast<double>(n) * 0.5).margin(1e-9));
		REQUIRE(freq[2].real() == Catch::Approx(-0.25 * static_cast<double>(n) * 0.5).margin(1e-9));
	}

	// Unit impulse spectrum has constant magnitude 1 across all bins in both FFT and non-power-of-2 dftR2C.
	{
		std::vector<double> imp(64, 0.0);
		imp[0] = 1.0;
		std::vector<std::complex<double>> freq(33);
		std::vector<std::complex<double>> scratch;
		REQUIRE(r2c(imp, freq, scratch));
		for (const auto& bin : freq) {
			REQUIRE(bin.real() == Catch::Approx(1.0).margin(1e-12));
			REQUIRE(bin.imag() == Catch::Approx(0.0).margin(1e-12));
		}
	}
	{
		constexpr std::size_t nNonPow2 = 150u;
		std::vector<double> sine(nNonPow2);
		for (std::size_t i = 0; i < nNonPow2; ++i) {
			sine[i] = std::sin(2.0 * std::numbers::pi * 4.0 * static_cast<double>(i) / static_cast<double>(nNonPow2));
		}
		std::vector<std::complex<double>> freq((nNonPow2 >> 1) + 1u);
		REQUIRE(dftR2C(sine, freq));
		REQUIRE(std::abs(freq[4]) == Catch::Approx(0.5 * static_cast<double>(nNonPow2)).margin(1e-9));
		REQUIRE(std::abs(freq[3]) < 1e-9);
		REQUIRE(std::abs(freq[5]) < 1e-9);
	}
}

TEST_CASE("EmbeddedAudioDspTest: WaveTable single-cycle (2048, 1500, >8192), morphing, band-limiting, sync, RingMod, key-split, RT-safety",
          "[ws1][wavetable]") {
	using namespace deluge::vst;

	// 1. Single-cycle 2048, non-pow2 1500, >8192 (16384), and large non-pow2 (65535) sine wavetables at MIDI 60
	for (const uint32_t cycleSize : {2048u, 1500u, 16384u, 65535u}) {
		auto wt = std::make_unique<WaveTable>();
		auto buf = makeSineWavetableBuffer(cycleSize, 1, cycleSize);
		REQUIRE(wt->buildFromDecodedAudio(buf) == Error::NONE);
		REQUIRE(wt->isPlayable());
		REQUIRE(wt->getNumCycles() == 1);
		REQUIRE(!wt->getBands().empty());
		REQUIRE(wt->getBands().front().cycleSizeMagnitude <= 13);

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initWavetablePatch(*ctx, song, *sound, pm);

		auto* range = static_cast<MultiWaveTableRange*>(sound->sources[0].getOrCreateFirstRange());
		REQUIRE(range != nullptr);
		range->waveTableHolder.setAudioFile(wt.get());

		const auto pcm = renderNoteToMono(*ctx, song, *sound, pm, 60, 64, 64);
		const auto spec = analyzeSpectrum(pcm, 261.625565, 44100.0);
		REQUIRE(spec.fundamentalRatio > 0.98);
		REQUIRE(spec.harmonicEnergyAboveFundamental < 0.01);

		{
			ScopedEngineContext scope(*ctx);
			sound.reset();
			currentSong = nullptr;
		}
	}

	// 2. Multi-cycle morphing across extreme waveIndex values [-2^31 .. +2^31 - 1]
	{
		auto wt = std::make_unique<WaveTable>();
		auto buf = makeSineThenSawWavetable(2048);
		REQUIRE(wt->buildFromDecodedAudio(buf) == Error::NONE);
		REQUIRE(wt->getNumCycles() == 2);

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initWavetablePatch(*ctx, song, *sound, pm);

		auto* range = static_cast<MultiWaveTableRange*>(sound->sources[0].getOrCreateFirstRange());
		range->waveTableHolder.setAudioFile(wt.get());

		auto* patched = pm.getPatchedParamSet();

		// Wave position at minimum (-2^31) -> pure sine cycle 0
		patched->params[deluge::modulation::params::LOCAL_OSC_A_WAVE_INDEX].setCurrentValueBasicForSetup(
		    std::numeric_limits<int32_t>::min());
		const auto pcmSine = renderNoteToMono(*ctx, song, *sound, pm, 60, 64, 64);
		const auto specSine = analyzeSpectrum(pcmSine, 261.625565, 44100.0);

		// Wave position at maximum (+2^31 - 1) -> saw cycle 1 (no signed overflow/OOB)
		patched->params[deluge::modulation::params::LOCAL_OSC_A_WAVE_INDEX].setCurrentValueBasicForSetup(
		    std::numeric_limits<int32_t>::max());
		const auto pcmSaw = renderNoteToMono(*ctx, song, *sound, pm, 60, 64, 64);
		const auto specSaw = analyzeSpectrum(pcmSaw, 261.625565, 44100.0);

		REQUIRE(specSine.harmonicEnergyAboveFundamental < 0.02);
		REQUIRE(specSaw.harmonicEnergyAboveFundamental > 0.25);

		// Dynamic morph sweep (non-zero waveIndexIncrement) across opposing-polarity full-scale cycles,
		// explicitly crossing both upper (>= maxWaveIndexScaled) and lower (< 0) boundaries without uint32 wrap-around.
		{
			DecodedAudioBuffer oppBuf;
			oppBuf.numChannels = 1;
			oppBuf.sampleRate = 44100;
			oppBuf.numFrames = 2048 * 3;
			oppBuf.explicitWaveTableCycleSize = 2048;
			oppBuf.isExplicitWaveTable = true;
			oppBuf.pcmInterleaved.resize(oppBuf.numFrames);
			for (uint32_t i = 0; i < 2048; ++i) {
				oppBuf.pcmInterleaved[i] = std::numeric_limits<int32_t>::min();
				oppBuf.pcmInterleaved[2048 + i] = std::numeric_limits<int32_t>::max();
				oppBuf.pcmInterleaved[4096 + i] = std::numeric_limits<int32_t>::min();
			}
			auto wtOpp = std::make_unique<WaveTable>();
			REQUIRE(wtOpp->buildFromDecodedAudio(oppBuf) == Error::NONE);

			// Ascending sweep starting near cycle 1->2 boundary and saturating into cycle 2 (INT32_MIN < 0)
			std::array<int32_t, 64> ascOut{};
			wtOpp->render(ascOut.data(), 64, 0x01000000u, 0, false, 0, 0, 0, 0, 0x3C000000, 0x02000000);
			REQUIRE(ascOut[0] > 0);  // starts near cycle 1 (INT32_MAX)
			REQUIRE(ascOut[63] < 0); // reaches & clamps cleanly at cycle 2 (INT32_MIN) without snapping back to cycle 1

			// Descending sweep starting near cycle 0->1 boundary and saturating into cycle 0 (INT32_MIN < 0)
			std::array<int32_t, 64> descOut{};
			wtOpp->render(descOut.data(), 64, 0x01000000u, 0, false, 0, 0, 0, 0, 0x10000000, -0x02000000);
			REQUIRE(descOut[0] < 0);
			// Once clamped at cycle 0, remaining tail samples must stay constant at cycle 0 (no wrap to +INT32_MAX)
			for (std::size_t i = 20; i < descOut.size(); ++i) {
				REQUIRE(descOut[i] < 0);
				REQUIRE(descOut[i] == descOut[20]);
			}

			// Downward wavetable morphing via LFO/env (negative waveIndexIncrement) inside [cycle 0, cycle 2]:
			// Verify no signed left-shift UB and output transitions from cycle 1 (+INT32_MAX) down toward cycle 0 (INT32_MIN).
			std::array<int32_t, 32> negMorphOut{};
			wtOpp->render(negMorphOut.data(), 32, 0x01000000u, 0, false, 0, 0, 0, 0, 0x3C000000, -0x01800000);
			REQUIRE(negMorphOut[0] > 0);
			REQUIRE(negMorphOut[31] < 0);
		}

		// Excessive numCycles (> kWavetableMaxNumCycles) is cleanly rejected
		{
			DecodedAudioBuffer hugeCycles;
			hugeCycles.numChannels = 1;
			hugeCycles.sampleRate = 44100;
			hugeCycles.explicitWaveTableCycleSize = 8;
			hugeCycles.isExplicitWaveTable = true;
			hugeCycles.numFrames = static_cast<uint32_t>(kWavetableMaxNumCycles + 1) * 8u;
			hugeCycles.pcmInterleaved.assign(hugeCycles.numFrames, 0);
			auto wtHuge = std::make_unique<WaveTable>();
			REQUIRE(wtHuge->buildFromDecodedAudio(hugeCycles) == Error::FILE_NOT_LOADABLE_AS_WAVETABLE);
		}

		{
			ScopedEngineContext scope(*ctx);
			sound.reset();
			currentSong = nullptr;
		}
	}

	// 3. High note band-limiting (MIDI 96 / 108) selects reduced-harmonic bands without Nyquist blowup
	{
		auto wt = std::make_unique<WaveTable>();
		// Single-cycle saw with harmonics all the way up to 1000
		DecodedAudioBuffer rawSaw;
		rawSaw.numChannels = 1;
		rawSaw.sampleRate = 44100;
		rawSaw.numFrames = 2048;
		rawSaw.pcmInterleaved.resize(2048);
		for (uint32_t i = 0; i < 2048; ++i) {
			const double v = (static_cast<double>(i) / 1024.0) - 1.0;
			rawSaw.pcmInterleaved[i] = static_cast<int32_t>(std::llround(v * 2147483647.0));
		}
		REQUIRE(wt->buildFromDecodedAudio(rawSaw) == Error::NONE);

		// Render directly via WaveTable::render at MIDI 96 (~2093 Hz -> phaseInc ~ 2.04e8) and MIDI 108 (~4186 Hz)
		std::array<int32_t, 2048> out96{};
		std::array<int32_t, 2048> out108{};
		const uint32_t inc96 = static_cast<uint32_t>((2093.0045 / 44100.0) * 4294967296.0);
		const uint32_t inc108 = static_cast<uint32_t>((4186.0090 / 44100.0) * 4294967296.0);
		wt->render(out96.data(), 2048, inc96, 0, false, 0, 0, 0, 0, 0, 0);
		wt->render(out108.data(), 2048, inc108, 0, false, 0, 0, 0, 0, 0, 0);

		const std::vector<int32_t> vec96(out96.begin(), out96.end());
		const auto spec96 = analyzeSpectrum(vec96, 2093.0045, 44100.0);
		REQUIRE(spec96.fundamentalRatio > 0.45);

		const std::vector<int32_t> vec108(out108.begin(), out108.end());
		const auto spec108 = analyzeSpectrum(vec108, 4186.0090, 44100.0);
		// Fundamental + harmonics <= Nyquist (~5th harmonic for 4186 Hz @ 44.1 kHz); fundamental dominates cleanly
		REQUIRE(spec108.fundamentalRatio > 0.45);
	}

	// 4. Hard osc sync (including resetterPhaseIncrement == 0 guard) & RingMod (playable + missing wavetable)
	{
		auto wt = std::make_unique<WaveTable>();
		REQUIRE(wt->buildFromDecodedAudio(makeSineWavetableBuffer(2048)) == Error::NONE);

		// Direct guard check: doOscSync=true with resetterPhaseIncrement=0 must not divide by zero
		std::array<int32_t, 64> syncBuf{};
		const uint32_t nextPhase = wt->render(syncBuf.data(), 64, 0x02000000u, 0, true, 0, 0, 0, 0, 0, 0);
		REQUIRE(nextPhase == (0x02000000u * 64u));

		// RingMod playable wavetable vs missing/null wavetable
		auto ctx = std::make_unique<EngineContext>();
		ScopedEngineContext scope(*ctx);
		std::array<int32_t, 64> rmPlayable{};
		std::fill(rmPlayable.begin(), rmPlayable.end(), 12345);
		uint32_t phaseA = 0;
		deluge::dsp::Oscillator::renderOsc(OscType::WAVETABLE, 0, rmPlayable.data(), rmPlayable.data() + 64, 64,
		                                   0x02000000u, 0, &phaseA, false, 0, false, 0, 0, 0, 0, 0, wt.get());
		bool anyNonZero = false;
		for (int32_t s : rmPlayable) {
			if (s != 0) {
				anyNonZero = true;
				break;
			}
		}
		REQUIRE(anyNonZero);

		// Missing wavetable in RingMod (!applyAmplitude) must zero-fill bufferStart
		std::array<int32_t, 64> rmMissing{};
		std::fill(rmMissing.begin(), rmMissing.end(), 0x12345678);
		uint32_t phaseB = 0;
		deluge::dsp::Oscillator::renderOsc(OscType::WAVETABLE, 0, rmMissing.data(), rmMissing.data() + 64, 64,
		                                   0x02000000u, 0, &phaseB, false, 0, false, 0, 0, 0, 0, 0, nullptr);
		for (int32_t s : rmMissing) {
			REQUIRE(s == 0);
		}
	}

	// 5. <wavetableRanges> key-split selects distinct wavetables for MIDI 48 vs MIDI 72 + RtAllocGuard check
	{
		auto wtLow = std::make_unique<WaveTable>();
		auto wtHigh = std::make_unique<WaveTable>();
		REQUIRE(wtLow->buildFromDecodedAudio(makeSineWavetableBuffer(2048)) == Error::NONE);
		// Second wavetable: 2nd harmonic (octave up)
		DecodedAudioBuffer harmonic2;
		harmonic2.numChannels = 1;
		harmonic2.sampleRate = 44100;
		harmonic2.numFrames = 2048;
		harmonic2.pcmInterleaved.resize(2048);
		for (uint32_t i = 0; i < 2048; ++i) {
			const double p = 2.0 * std::numbers::pi * 2.0 * static_cast<double>(i) / 2048.0;
			harmonic2.pcmInterleaved[i] = static_cast<int32_t>(std::llround(std::sin(p) * 2147483647.0));
		}
		REQUIRE(wtHigh->buildFromDecodedAudio(harmonic2) == Error::NONE);

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initWavetablePatch(*ctx, song, *sound, pm);

		{
			ScopedEngineContext scope(*ctx);
			sound->sources[0].ranges.ensureEnoughSpaceAllocated(2);
			auto* r0 = sound->sources[0].ranges.insertMultiRange(0);
			REQUIRE(r0 != nullptr);
			r0->topNote = 60;
			r0->getAudioFileHolder()->setAudioFile(wtLow.get());
			auto* r1 = sound->sources[0].ranges.insertMultiRange(1);
			REQUIRE(r1 != nullptr);
			r1->topNote = 32767;
			r1->getAudioFileHolder()->setAudioFile(wtHigh.get());
		}

		// Note 48 uses wtLow (fundamental ~130.81 Hz); Note 72 uses wtHigh (2nd harmonic ~1046.50 Hz instead of 523.25 Hz)
		const auto pcmLow = renderNoteToMono(*ctx, song, *sound, pm, 48, 64, 64);
		const auto specLow = analyzeSpectrum(pcmLow, 130.8128, 44100.0);
		REQUIRE(specLow.fundamentalRatio > 0.95);

		const auto pcmHigh = renderNoteToMono(*ctx, song, *sound, pm, 72, 64, 64);
		const auto specHigh2x = analyzeSpectrum(pcmHigh, 1046.502, 44100.0);
		REQUIRE(specHigh2x.fundamentalRatio > 0.95);

		// 6. Zero RT allocations under RtAllocGuard (asserting hasGlobalNewRtTrap() in non-sanitizer builds)
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define DELUGE_VST_WT_TEST_SANITIZER 1
#endif
#endif
#else
#define DELUGE_VST_WT_TEST_SANITIZER 1
#endif
#ifndef DELUGE_VST_WT_TEST_SANITIZER
		REQUIRE(hasGlobalNewRtTrap());
#endif

		{
			ScopedEngineContext scope(*ctx);
			currentSong = &song;
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
			constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};

			resetRtAllocViolationCounts();
			{
				RtAllocGuard rtGuard;
				sound->noteOn(ms, 48, zeroMpe.data(), 0, 0, 0, 127, 16);
				sound->noteOn(ms, 72, zeroMpe.data(), 0, 0, 0, 127, 16);
				for (int b = 0; b < 16; ++b) {
					std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
					std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
					auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
					sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
					ctx->audioSampleTimer += 64;
				}
				sound->killAllVoices();
			}
			REQUIRE(getRtAllocViolationCount() == 0);
			REQUIRE(getRtDeallocViolationCount() == 0);

			sound.reset();
			currentSong = nullptr;
		}
	}
}

TEST_CASE("EmbeddedAudioDspTest: Sample formats, pitch, non-44.1kHz rate, headroom, and SampleHolderForVoice",
          "[ws2][sample][pitch]") {
	using namespace deluge::vst;

	// SampleHolderForVoice pre-2.1 mSec conversion + clamping + getLengthInSamplesAtSystemSampleRate
	{
		auto sample48k = makeSampleFromMemoryBytes(makeSineWavBytes(440.0, 48000, 48000, 1, 16));
		SampleHolderForVoice holder;
		holder.startMSec = 100;
		holder.endMSec = 500;
		holder.loopStartPos = 1000;
		holder.loopEndPos = 999999; // invalid > length -> cleared to 0
		holder.setAudioFile(sample48k.get());
		holder.onSampleAttached(false, FirmwareVersion::official({2, 0, 0}));

		REQUIRE(holder.startPos == 4800);
		REQUIRE(holder.endPos == 24000);
		REQUIRE(holder.loopStartPos == 1000);
		REQUIRE(holder.loopEndPos == 0);
		REQUIRE(holder.neutralPhaseIncrement
		        == static_cast<int32_t>((48000ULL << 24) / static_cast<uint64_t>(kSampleRate)));
		// 19200 frames at 48 kHz == 17640 frames at 44.1 kHz
		REQUIRE(holder.getLengthInSamplesAtSystemSampleRate() == 17640);
	}

	// Headroom baseline: VA sine at MIDI 60
	double vaRms = 0.0;
	{
		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm);
		{
			ScopedEngineContext scope(*ctx);
			sound->sources[0].setOscType(OscType::SINE);
		}
		const auto vaPcm = renderNoteToMono(*ctx, song, *sound, pm, 60, 64, 64);
		vaRms = computeRmsNormalized(vaPcm);
		REQUIRE(vaRms > 0.005);
		{
			ScopedEngineContext scope(*ctx);
			sound.reset();
			currentSong = nullptr;
		}
	}

	// Mono & stereo WAV (8u/16/24/32 PCM, 32f) and AIFF (16/24) play cleanly at MIDI 60 & MIDI 72 (2x)
	struct FormatSpec {
		bool isAiff;
		int32_t channels;
		uint16_t bits;
		bool isFloat;
		uint32_t sampleRate;
	};
	const std::array<FormatSpec, 9> specs = {{
	    {false, 1, 8, false, 44100},
	    {false, 1, 16, false, 44100},
	    {false, 2, 16, false, 44100},
	    {false, 1, 24, false, 44100},
	    {false, 1, 32, false, 44100},
	    {false, 2, 32, true, 44100},
	    {true, 1, 8, false, 44100},
	    {true, 1, 16, false, 44100},
	    {true, 2, 24, false, 48000},
	}};

	for (const auto& sp : specs) {
		const auto raw = sp.isAiff ? makeSineAiffBytes(440.0, sp.sampleRate, sp.sampleRate / 2, sp.channels, sp.bits)
		                           : makeSineWavBytes(440.0, sp.sampleRate, sp.sampleRate / 2, sp.channels, sp.bits,
		                                              sp.isFloat);
		auto sample = makeSampleFromMemoryBytes(raw);

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::LOOP);

		{
			ScopedEngineContext scope(*ctx);
			auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
			REQUIRE(range != nullptr);
			range->sampleHolder.setAudioFile(sample.get());
			range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
		}

		// MIDI 60 -> 440 Hz (even for 48 kHz source!)
		const auto pcm60 = renderNoteToMono(*ctx, song, *sound, pm, 60, 64, 64);
		const auto spec60 = analyzeSpectrum(pcm60, 440.0, 44100.0);
		REQUIRE(spec60.fundamentalRatio > 0.90);
		const double sampleRms = computeRmsNormalized(pcm60);
		// Healthy headroom within ~6 dB of VA sine (no -18 dB shift bug)
		REQUIRE(sampleRms > vaRms * 0.35);

		// MIDI 72 -> 880 Hz (2x speed)
		const auto pcm72 = renderNoteToMono(*ctx, song, *sound, pm, 72, 64, 64);
		const auto spec72 = analyzeSpectrum(pcm72, 880.0, 44100.0);
		REQUIRE(spec72.fundamentalRatio > 0.85);

		{
			ScopedEngineContext scope(*ctx);
			sound.reset();
			currentSong = nullptr;
		}
	}
}

TEST_CASE("EmbeddedAudioDspTest: Sample 4 channel/unison combinations and renderInStereo=false condensing",
          "[ws2][sample][stereo]") {
	using namespace deluge::vst;

	auto monoSample = makeSampleFromMemoryBytes(makeSineWavBytes(330.0, 44100, 16384, 1, 16));
	auto stereoSample = makeSampleFromMemoryBytes(makeSineWavBytes(330.0, 44100, 16384, 2, 16));

	for (const bool useStereoSample : {false, true}) {
		for (const bool stereoUnison : {false, true}) {
			for (const bool renderInStereo : {true, false}) {
				auto ctx = std::make_unique<EngineContext>();
				ctx->renderInStereo = renderInStereo;
				Song song(ctx->song);
				std::unique_ptr<VstSound> sound;
				{
					ScopedEngineContext scope(*ctx);
					sound = std::make_unique<VstSound>();
				}
				ParamManagerForTimeline pm;
				initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::LOOP);

				{
					ScopedEngineContext scope(*ctx);
					auto* msStorage = new ModelStackStorage();
					auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage->raw(), &song, sound.get(),
					                                                          nullptr, &pm);
					sound->setNumUnison(stereoUnison ? 4 : 1, ms->addSoundFlags());
					sound->setUnisonStereoSpread(stereoUnison ? 50 : 0);
					delete msStorage;

					auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
					range->sampleHolder.setAudioFile(useStereoSample ? stereoSample.get() : monoSample.get());
					range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
				}

				// Note 64 (~415 Hz resampled) and Note 60 (native)
				const auto stereo60 = renderNoteToStereo(*ctx, song, *sound, pm, 60, 16, 64);
				const auto stereo64 = renderNoteToStereo(*ctx, song, *sound, pm, 64, 16, 64);
				double energyL = 0.0;
				double energyR = 0.0;
				for (const auto& s : stereo60) {
					energyL += std::abs(static_cast<double>(s.l));
					energyR += std::abs(static_cast<double>(s.r));
				}
				for (const auto& s : stereo64) {
					energyL += std::abs(static_cast<double>(s.l));
					energyR += std::abs(static_cast<double>(s.r));
				}
				REQUIRE(energyL > 0.0);
				REQUIRE(energyR > 0.0);
				if (!renderInStereo) {
					for (std::size_t idx = 0; idx < stereo60.size(); ++idx) {
						REQUIRE(stereo60[idx].l == stereo60[idx].r);
					}
					for (std::size_t idx = 0; idx < stereo64.size(); ++idx) {
						REQUIRE(stereo64[idx].l == stereo64[idx].r);
					}
				}

				{
					ScopedEngineContext scope(*ctx);
					sound.reset();
					currentSong = nullptr;
				}
			}
		}
	}
}

TEST_CASE("EmbeddedAudioDspTest: Sample ONCE auto-release regression (1-frame & 32-frame) and LOOP tail exit",
          "[ws2][sample][loop][regression]") {
	using namespace deluge::vst;

	// 1. ONCE 1-frame and 32-frame short sample with release stage (regression for voice.cpp:973 SIGFPE)
	for (const uint32_t frames : {1u, 32u}) {
		auto shortSample = makeMonoRampSample(frames);
		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::ONCE);
		// Mid release stage so hasReleaseStage() == true (LOCAL_ENV_0_RELEASE <= 18359)
		pm.getPatchedParamSet()->params[deluge::modulation::params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    -1800000000);

		{
			ScopedEngineContext scope(*ctx);
			auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
			range->sampleHolder.setAudioFile(shortSample.get());
			range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());

			currentSong = &song;
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
			constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
			sound->noteOn(ms, 60, zeroMpe.data(), 0, 0, 0, 127, 16);

			for (int b = 0; b < 32; ++b) {
				std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
				std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
				auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
				sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
				ctx->audioSampleTimer += 64;
			}

			REQUIRE(sound->voices().empty());
			REQUIRE(ctx->voiceSamplePool.inUse() == 0);
			sound.reset();
			currentSong = nullptr;
		}
	}

	// 2. LOOP sustains continuously while held, and loopStart/loopEnd exits loop on noteOff to finish tail
	{
		// Sample of 2048 frames: [0..1024) amplitude +0.5, [1024..2048) amplitude -0.5; loop [256..768)
		DecodedAudioBuffer buf;
		buf.numChannels = 1;
		buf.sampleRate = 44100;
		buf.numFrames = 2048;
		buf.pcmInterleaved.resize(2048);
		for (uint32_t i = 0; i < 1024; ++i) {
			buf.pcmInterleaved[i] = 0x40000000;
		}
		for (uint32_t i = 1024; i < 2048; ++i) {
			buf.pcmInterleaved[i] = -0x40000000;
		}
		auto loopSample = std::make_unique<Sample>();
		REQUIRE(loopSample->initFromDecodedAudio(buf) == Error::NONE);

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::CUT);
		pm.getPatchedParamSet()->params[deluge::modulation::params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    -1600000000);

		{
			ScopedEngineContext scope(*ctx);
			auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
			range->sampleHolder.loopStartPos = 256;
			range->sampleHolder.loopEndPos = 768;
			range->sampleHolder.setAudioFile(loopSample.get());
			range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());

			currentSong = &song;
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
			constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
			sound->noteOn(ms, 60, zeroMpe.data(), 0, 0, 0, 127, 16);

			// Hold for 4096 samples (> sample length) — stays active inside positive loop [256..768)
			bool sawPositiveInLoop = false;
			for (int b = 0; b < 64; ++b) {
				std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
				std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
				auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
				sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
				ctx->audioSampleTimer += 64;
				if (b >= 32 && outSpan[32].l > 0) {
					sawPositiveInLoop = true;
				}
			}
			REQUIRE(sawPositiveInLoop);
			REQUIRE(!sound->voices().empty());

			// Release note: exits loop and traverses negative tail [1024..2048), then unassigns cleanly
			sound->noteOff(ms, 60);
			bool sawNegativeTail = false;
			for (int b = 0; b < 64; ++b) {
				std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
				std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
				auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
				sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
				ctx->audioSampleTimer += 64;
				for (const auto& st : outSpan) {
					if (st.l < -1000) {
						sawNegativeTail = true;
					}
				}
			}
			REQUIRE(sawNegativeTail);
			REQUIRE(sound->voices().empty());
			sound.reset();
			currentSong = nullptr;
		}
	}
}

TEST_CASE("EmbeddedAudioDspTest: Sample reversed, sampleRanges multisample, LINEAR/SMOOTH & setNumUnison pool leak, STRETCH, RT-safety",
          "[ws2][sample][unison][rt]") {
	using namespace deluge::vst;

	// 1. reversed="1" produces time-reversed waveform
	{
		auto rampSample = makeMonoRampSample(512);
		auto ctxFwd = std::make_unique<EngineContext>();
		auto ctxRev = std::make_unique<EngineContext>();
		Song songFwd(ctxFwd->song);
		Song songRev(ctxRev->song);
		std::unique_ptr<VstSound> soundFwd;
		std::unique_ptr<VstSound> soundRev;
		{
			ScopedEngineContext s1(*ctxFwd);
			soundFwd = std::make_unique<VstSound>();
		}
		{
			ScopedEngineContext s2(*ctxRev);
			soundRev = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pmFwd;
		ParamManagerForTimeline pmRev;
		initSamplePatch(*ctxFwd, songFwd, *soundFwd, pmFwd, SampleRepeatMode::CUT, false);
		initSamplePatch(*ctxRev, songRev, *soundRev, pmRev, SampleRepeatMode::CUT, true);

		{
			ScopedEngineContext s1(*ctxFwd);
			auto* rFwd = static_cast<MultisampleRange*>(soundFwd->sources[0].getOrCreateFirstRange());
			rFwd->sampleHolder.setAudioFile(rampSample.get());
			rFwd->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
		}
		{
			ScopedEngineContext s2(*ctxRev);
			auto* rRev = static_cast<MultisampleRange*>(soundRev->sources[0].getOrCreateFirstRange());
			rRev->sampleHolder.setAudioFile(rampSample.get());
			rRev->sampleHolder.onSampleAttached(true, FirmwareVersion::current());
		}

		const auto pcmFwd = renderNoteToMono(*ctxFwd, songFwd, *soundFwd, pmFwd, 60, 8, 64);
		const auto pcmRev = renderNoteToMono(*ctxRev, songRev, *soundRev, pmRev, 60, 8, 64);
		// Note: Voice::render skips first block (justCreated=false->true), so audio starts at index 64;
		// ramp goes from negative to positive in forward vs positive to negative in reversed.
		REQUIRE(pcmFwd[70] < 0);
		REQUIRE(pcmFwd[500] > 0);
		REQUIRE(pcmRev[70] > 0);
		REQUIRE(pcmRev[500] < 0);

		{
			ScopedEngineContext s1(*ctxFwd);
			soundFwd.reset();
			currentSong = nullptr;
		}
		{
			ScopedEngineContext s2(*ctxRev);
			soundRev.reset();
			currentSong = nullptr;
		}
	}

	// 2. <sampleRanges> multisample selects distinct samples and applies per-range transpose/cents
	{
		auto sLow = makeSampleFromMemoryBytes(makeSineWavBytes(220.0, 44100, 16384, 1, 16));
		auto sHigh = makeSampleFromMemoryBytes(makeSineWavBytes(440.0, 44100, 16384, 1, 16));

		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::LOOP);

		{
			ScopedEngineContext scope(*ctx);
			sound->sources[0].ranges.ensureEnoughSpaceAllocated(2);
			auto* r0 = static_cast<MultisampleRange*>(sound->sources[0].ranges.insertMultiRange(0));
			REQUIRE(r0 != nullptr);
			r0->topNote = 60;
			r0->sampleHolder.transpose = 0;
			r0->sampleHolder.setAudioFile(sLow.get());
			r0->sampleHolder.onSampleAttached(false, FirmwareVersion::current());

			auto* r1 = static_cast<MultisampleRange*>(sound->sources[0].ranges.insertMultiRange(1));
			REQUIRE(r1 != nullptr);
			r1->topNote = 32767;
			r1->sampleHolder.transpose = -12; // MIDI 72 with -12 transpose plays sHigh at 1x (440 Hz)
			r1->sampleHolder.setCents(0);
			r1->sampleHolder.setAudioFile(sHigh.get());
			r1->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
		}

		// MIDI 48 (-1 octave relative to 60 on 220 Hz) -> 110 Hz
		const auto pcmLow = renderNoteToMono(*ctx, song, *sound, pm, 48, 64, 64);
		const auto specLow = analyzeSpectrum(pcmLow, 110.0, 44100.0);
		REQUIRE(specLow.fundamentalRatio > 0.85);

		// MIDI 72 (+1 octave minus 12 transpose on 440 Hz) -> 440 Hz
		const auto pcmHigh = renderNoteToMono(*ctx, song, *sound, pm, 72, 64, 64);
		const auto specHigh = analyzeSpectrum(pcmHigh, 440.0, 44100.0);
		REQUIRE(specHigh.fundamentalRatio > 0.85);

		{
			ScopedEngineContext scope(*ctx);
			sound.reset();
			currentSong = nullptr;
		}
	}

	// 3. LINEAR & SMOOTH interpolation + dynamic setNumUnison 1->4->1 pool leak regression + STRETCH fallback
	{
		auto sineSample = makeSampleFromMemoryBytes(makeSineWavBytes(440.0, 44100, 16384, 1, 16));
		for (const InterpolationMode mode : {InterpolationMode::LINEAR, InterpolationMode::SMOOTH}) {
			auto ctx = std::make_unique<EngineContext>();
			Song song(ctx->song);
			std::unique_ptr<VstSound> sound;
			{
				ScopedEngineContext scope(*ctx);
				sound = std::make_unique<VstSound>();
			}
			ParamManagerForTimeline pm;
			initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::LOOP, false, mode);
			{
				ScopedEngineContext scope(*ctx);
				auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
				range->sampleHolder.setAudioFile(sineSample.get());
				range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
			}

			const auto pcm67 = renderNoteToMono(*ctx, song, *sound, pm, 67, 64, 64);
			const auto spec67 = analyzeSpectrum(pcm67, 440.0 * std::pow(2.0, 7.0 / 12.0), 44100.0);
			REQUIRE(spec67.fundamentalRatio > 0.85);

			// Dynamic setNumUnison 1 -> 4 -> 1 while voice is active (red-then-green for sound.cpp:3183 leak)
			{
				ScopedEngineContext scope(*ctx);
				currentSong = &song;
				ModelStackStorage msStorage;
				auto* ms =
				    setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
				constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
				sound->noteOn(ms, 67, zeroMpe.data(), 0, 0, 0, 127, 16);
				REQUIRE(ctx->voiceSamplePool.inUse() == 1);

				for (int n = 2; n <= 4; ++n) {
					sound->setNumUnison(n, ms->addSoundFlags());
				}
				REQUIRE(ctx->voiceSamplePool.inUse() == 4);

				for (int b = 0; b < 4; ++b) {
					std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
					std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
					auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
					sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
					ctx->audioSampleTimer += 64;
				}

				sound->setNumUnison(1, ms->addSoundFlags());
				REQUIRE(ctx->voiceSamplePool.inUse() == 1);

				sound->killAllVoices();
				REQUIRE(ctx->voiceSamplePool.inUse() == 0);
				sound.reset();
				currentSong = nullptr;
			}
		}

		// SampleRepeatMode::STRETCH plays pitched audio gracefully without crash/SIGFPE
		{
			auto ctx = std::make_unique<EngineContext>();
			Song song(ctx->song);
			std::unique_ptr<VstSound> sound;
			{
				ScopedEngineContext scope(*ctx);
				sound = std::make_unique<VstSound>();
			}
			ParamManagerForTimeline pm;
			initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::STRETCH);
			{
				ScopedEngineContext scope(*ctx);
				sound->sources[0].sampleControls.pitchAndSpeedAreIndependent = true;
				auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
				range->sampleHolder.setAudioFile(sineSample.get());
				range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());
			}
			const auto pcmStretch = renderNoteToMono(*ctx, song, *sound, pm, 65, 32, 64);
			REQUIRE(computeRmsNormalized(pcmStretch) > 0.01);
			{
				ScopedEngineContext scope(*ctx);
				sound.reset();
				currentSong = nullptr;
			}
		}
	}

	// 4. Zero RT allocations under RtAllocGuard across 48 overlapping sample notes with voice stealing & 4-voice stereo unison
	{
		auto stereoSample = makeSampleFromMemoryBytes(makeSineWavBytes(261.63, 44100, 16384, 2, 16));
		auto ctx = std::make_unique<EngineContext>();
		Song song(ctx->song);
		std::unique_ptr<VstSound> sound;
		{
			ScopedEngineContext scope(*ctx);
			sound = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::LOOP);

		{
			ScopedEngineContext scope(*ctx);
			currentSong = &song;
			ModelStackStorage msStorage;
			auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
			sound->setNumUnison(4, ms->addSoundFlags());
			sound->setUnisonStereoSpread(50);

			auto* range = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
			range->sampleHolder.setAudioFile(stereoSample.get());
			range->sampleHolder.onSampleAttached(false, FirmwareVersion::current());

#ifndef DELUGE_VST_WT_TEST_SANITIZER
			REQUIRE(hasGlobalNewRtTrap());
#endif
			constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
			resetRtAllocViolationCounts();
			{
				RtAllocGuard rtGuard;
				for (int n = 0; n < 48; ++n) {
					sound->noteOn(ms, 36 + (n % 36), zeroMpe.data(), 0, 0, 0, 127, 16);
					std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
					std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
					auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
					sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
					ctx->audioSampleTimer += 64;
				}
				sound->killAllVoices();
			}
			REQUIRE(getRtAllocViolationCount() == 0);
			REQUIRE(getRtDeallocViolationCount() == 0);
			REQUIRE(ctx->voiceSamplePool.inUse() == 0);

			sound.reset();
			currentSong = nullptr;
		}
	}

	// 5. Native <-> Resampled SMOOTH mid-note transition + resampled loop-wrap lookbehind continuity
	{
		auto sineSample = makeSampleFromMemoryBytes(makeSineWavBytes(440.0, 44100, 1024, 1, 16));
		auto ctx = std::make_unique<EngineContext>();
		ScopedEngineContext scope(*ctx);

		VoiceSamplePlaybackGuide guide;
		SampleHolderForVoice holder;
		holder.setAudioFile(sineSample.get());
		holder.loopStartPos = 100;
		holder.loopEndPos = 200;
		holder.onSampleAttached(false, FirmwareVersion::current());
		guide.audioFileHolder = &holder;
		guide.setupPlaybackBounds(false);

		VoiceSample vs;
		vs.noteOn(&guide, 0, 1);
		REQUIRE(vs.setupClusersForInitialPlay(&guide, sineSample.get(), 0, false, 1));

		std::array<int32_t, 64> buf{};
		// Start at native 1:1 rate, then pitch-modulate into SMOOTH resampled mode mid-note
		REQUIRE(vs.render(&guide, buf.data(), 32, sineSample.get(), 1, LoopType::LOW_LEVEL,
		                  static_cast<uint32_t>(kMaxSampleValue), static_cast<uint32_t>(kMaxSampleValue), 0x08000000,
		                  0, 16, InterpolationMode::SMOOTH, 1));
		std::fill(buf.begin(), buf.end(), 0);
		REQUIRE(vs.render(&guide, buf.data(), 64, sineSample.get(), 1, LoopType::LOW_LEVEL,
		                  static_cast<uint32_t>(kMaxSampleValue) + 0x00800000u,
		                  static_cast<uint32_t>(kMaxSampleValue), 0x08000000, 0, 16, InterpolationMode::SMOOTH, 1));
		REQUIRE(computeRmsNormalized(buf) > 0.05);
		// Render across multiple [100..200) loop wraps in SMOOTH mode: lookbehind taps [9..15] must remain populated
		// when wrapping back to loopStart (not zeroed by wrapOrClampFrameForLookaround).
		for (int b = 0; b < 4; ++b) {
			std::fill(buf.begin(), buf.end(), 0);
			REQUIRE(vs.render(&guide, buf.data(), 64, sineSample.get(), 1, LoopType::LOW_LEVEL,
			                  static_cast<uint32_t>(kMaxSampleValue) + 0x00800000u,
			                  static_cast<uint32_t>(kMaxSampleValue), 0x08000000, 0, 16, InterpolationMode::SMOOTH, 1));
			REQUIRE(computeRmsNormalized(buf) > 0.05);
		}
		// Force a direct resampled loop wrap right onto loopStart+1 and verify lookbehind taps [9..15] are non-zero.
		vs.currentFramePos = 198;
		vs.oscPos = 0;
		std::fill(buf.begin(), buf.end(), 0);
		REQUIRE(vs.render(&guide, buf.data(), 4, sineSample.get(), 1, LoopType::LOW_LEVEL, 0x02000000u,
		                  static_cast<uint32_t>(kMaxSampleValue), 0x08000000, 0, 16, InterpolationMode::SMOOTH, 1));
		bool hasNonZeroLookbehind = false;
		for (int t = 9; t < 16; ++t) {
			if (vs.interpolator_.buffer_l[t] != 0) {
				hasNonZeroLookbehind = true;
				break;
			}
		}
		REQUIRE(hasNonZeroLookbehind);

		// Verify noteOffWhenLoopEndPointExists marks reprime and switches cleanly into unlooped tail
		guide.noteOffReceived = true;
		REQUIRE(vs.noteOffWhenLoopEndPointExists(nullptr, &guide));
		REQUIRE(vs.interpolatorNeedsReprime);
		std::fill(buf.begin(), buf.end(), 0);
		REQUIRE(vs.render(&guide, buf.data(), 16, sineSample.get(), 1, LoopType::NONE, 0x02000000u,
		                  static_cast<uint32_t>(kMaxSampleValue), 0x08000000, 0, 16, InterpolationMode::SMOOTH, 1));
		REQUIRE(!vs.interpolatorNeedsReprime);

		// Switch back to native rate cleanly
		std::fill(buf.begin(), buf.end(), 0);
		REQUIRE(vs.render(&guide, buf.data(), 32, sineSample.get(), 1, LoopType::NONE,
		                  static_cast<uint32_t>(kMaxSampleValue), static_cast<uint32_t>(kMaxSampleValue), 0x08000000,
		                  0, 16, InterpolationMode::SMOOTH, 1));
		REQUIRE(computeRmsNormalized(std::span<const int32_t>(buf.data(), 32)) > 0.05);

		// Also verify unplayable sample leaves voicePart inactive without crashing or leaking voiceSamplePool
		Sample unplayableSample;
		unplayableSample.unplayable = true;
		Song song(ctx->song);
		auto sound = std::make_unique<VstSound>();
		ParamManagerForTimeline pm;
		initSamplePatch(*ctx, song, *sound, pm, SampleRepeatMode::CUT);
		currentSong = &song;
		auto* r = static_cast<MultisampleRange*>(sound->sources[0].getOrCreateFirstRange());
		r->sampleHolder.setAudioFile(&unplayableSample);
		ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
		constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
		sound->noteOn(ms, 60, zeroMpe.data(), 0, 0, 0, 127, 16);
		REQUIRE(ctx->voiceSamplePool.inUse() == 0);
		for (int b = 0; b < 4; ++b) {
			std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
			std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
			auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), 64);
			sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
		}
		REQUIRE(ctx->voiceSamplePool.inUse() == 0);
		sound->killAllVoices();
		REQUIRE(ctx->voiceSamplePool.inUse() == 0);
		sound.reset();
		currentSong = nullptr;
	}
}

TEST_CASE("EmbeddedAudioDspTest: loadSoundPatchFromXml attaches embedded audio, preserves fileName, and enables LFO pitch cable",
          "[ws3][embedded]") {
	using namespace deluge::vst;

	// Build an embedded sample (16-bit mono 440 Hz sine) and wavetable (2048-sample single-cycle sine)
	const std::vector<uint8_t> sampleWav = makeSineWavBytes(440.0, 44100, 16384, 1, 16);
	std::vector<uint8_t> wtPcm;
	wtPcm.reserve(2048 * 2);
	for (int i = 0; i < 2048; ++i) {
		const double phase = 2.0 * std::numbers::pi * static_cast<double>(i) / 2048.0;
		const auto s = static_cast<int16_t>(std::llround(std::sin(phase) * 32767.0));
		wtPcm.push_back(static_cast<uint8_t>(s & 0xFF));
		wtPcm.push_back(static_cast<uint8_t>((s >> 8) & 0xFF));
	}
	const std::vector<uint8_t> wtWav = buildWavContainer({
	    {"fmt ", makeWavFmtChunk(1, 1, 44100, 16)},
	    {"data", wtPcm},
	});

	EmbeddedAssetArchive archive;
	archive.assets.push_back({"SAMPLES/Test/Sine440.wav", kAssetKindSample, kAssetEncodingRaw, sampleWav});
	archive.assets.push_back({"SAMPLES/WT/PureSine.wav", kAssetKindWavetable, kAssetEncodingRaw, wtWav});

	const std::string patchXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound
	firmwareVersion="c1.3.0"
	earliestCompatibleFirmware="4.1.0"
	polyphonic="poly"
	voicePriority="1"
	mode="subtractive"
	modFXType="none"
	lpfMode="24dB"
	hpfMode="HPLadder"
	filterRoute="H2L"
	maxVoices="8">
	<osc1
		type="sample"
		loopMode="2"
		reversed="0"
		timeStretchEnable="0"
		timeStretchAmount="0"
		fileName="samples\\test//SINE440.WAV">
		<zone startSamplePos="0" endSamplePos="16384" />
	</osc1>
	<osc2
		type="wavetable"
		transpose="0"
		cents="0"
		retrigPhase="-1"
		fileName="SAMPLES/WT/PureSine.wav" />
	<lfo1 type="sine" syncLevel="0" syncType="0" />
	<lfo2 type="triangle" syncLevel="0" syncType="0" />
	<lfo3 type="triangle" syncLevel="0" syncType="0" />
	<lfo4 type="triangle" syncLevel="0" syncType="0" />
	<unison num="1" detune="8" spread="0" />
	<defaultParams
		oscAVolume="0x7FFFFFFF"
		oscBVolume="0x80000000"
		volume="0x7FFFFFFF"
		lpfFrequency="0x7FFFFFFF"
		lpfResonance="0x80000000"
		lfo1Rate="0x40000000">
		<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0xA0000000" />
		<patchCables>
			<patchCable source="lfo1" destination="oscAPitch" amount="0x30000000" />
		</patchCables>
	</defaultParams>
</sound>)xml";

	// 1. Verify attachment, fileName preservation, and LFO->oscAPitch cable activation (proving attachment ran before setupPatching)
	auto ctx = std::make_unique<EngineContext>();
	Song song(ctx->song);
	std::unique_ptr<VstSound> sound;
	{
		ScopedEngineContext scope(*ctx);
		sound = std::make_unique<VstSound>();
	}
	ParamManagerForTimeline pm;
	EmbeddedAudioBank bank;

	const XmlLoadResult res =
	    loadSoundPatchFromXml(patchXml, *ctx, song, *sound, pm, false, &archive, &bank);
	REQUIRE(res.error == Error::NONE);
	REQUIRE(res.warnings.empty());
	REQUIRE(bank.sampleCount() == 1);
	REQUIRE(bank.waveTableCount() == 1);

	auto* osc1Range = sound->sources[0].ranges.getElement(0);
	auto* osc2Range = sound->sources[1].ranges.getElement(0);
	REQUIRE(osc1Range != nullptr);
	REQUIRE(osc2Range != nullptr);
	REQUIRE(osc1Range->getAudioFileHolder()->audioFile != nullptr);
	REQUIRE(osc2Range->getAudioFileHolder()->audioFile != nullptr);
	REQUIRE(std::string(osc1Range->getAudioFileHolder()->audioFile->filePath.get()) == "SAMPLES/Test/Sine440.wav");
	REQUIRE(std::string(osc2Range->getAudioFileHolder()->audioFile->filePath.get()) == "SAMPLES/WT/PureSine.wav");

	// Verify LFO1 -> oscAPitch cable is usable and sound rendering produces finite modulated audio
	// (confirming attachment ran before setupPatching / reassessRenderSkippingStatus / rendering).
	auto* pcs = pm.getPatchCableSet();
	REQUIRE(pcs != nullptr);
	REQUIRE(pcs->numUsablePatchCables >= 1);
	bool foundLfoPitchCable = false;
	for (int32_t c = 0; c < pcs->numUsablePatchCables; ++c) {
		if (pcs->patchCables[c].from == PatchSource::LFO_GLOBAL_1
		    && pcs->patchCables[c].destinationParamDescriptor.getJustTheParam()
		           == deluge::modulation::params::LOCAL_OSC_A_PITCH_ADJUST) {
			foundLfoPitchCable = true;
			break;
		}
	}
	REQUIRE(foundLfoPitchCable);
	const auto modulatedPcm = renderNoteToMono(*ctx, song, *sound, pm, 60, 16, 64);
	REQUIRE(computeRmsNormalized(modulatedPcm) > 0.001);

	// Serialized XML must preserve fileName attributes (not empty "")
	std::string serializedXml;
	{
		ScopedEngineContext scope(*ctx);
		currentSong = &song;
		serializedXml = MemoryXMLSerializer::serializeSoundPatch(*sound, pm, &song);
		currentSong = nullptr;
	}
	REQUIRE(serializedXml.find("SAMPLES/Test/Sine440.wav") != std::string::npos);
	REQUIRE(serializedXml.find("SAMPLES/WT/PureSine.wav") != std::string::npos);

	// 2. Also verify STRETCH / timeStretch emits non-fatal warning while attaching sample
	const std::string stretchXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0" polyphonic="poly" mode="subtractive">
	<osc1 type="sample" loopMode="3" timeStretchEnable="1" timeStretchAmount="4" fileName="SAMPLES/Test/Sine440.wav">
		<zone startSamplePos="0" endSamplePos="16384" />
	</osc1>
	<osc2 type="none" />
	<defaultParams oscAVolume="0x7FFFFFFF" volume="0x50000000" lpfFrequency="0x7FFFFFFF" />
</sound>)xml";
	{
		auto ctx2 = std::make_unique<EngineContext>();
		Song song2(ctx2->song);
		std::unique_ptr<VstSound> sound2;
		{
			ScopedEngineContext scope(*ctx2);
			sound2 = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pm2;
		EmbeddedAudioBank bank2;
		const XmlLoadResult res2 =
		    loadSoundPatchFromXml(stretchXml, *ctx2, song2, *sound2, pm2, false, &archive, &bank2);
		REQUIRE(res2.error == Error::NONE);
		REQUIRE(res2.warnings.size() == 1);
		REQUIRE(res2.warnings[0].find("STRETCH") != std::string::npos);
		REQUIRE(sound2->sources[0].ranges.getElement(0)->getAudioFileHolder()->audioFile != nullptr);
		{
			ScopedEngineContext scope(*ctx2);
			sound2.reset();
			currentSong = nullptr;
		}
	}

	// 3. Reversed sample with loop points (loopStartPos == 0 and loopStartPos == 1 with loopEndPos > 0) + noteOff tail exit
	for (const uint32_t loopStart : {0u, 1u}) {
		DecodedAudioBuffer buf;
		buf.numChannels = 1;
		buf.sampleRate = 44100;
		buf.numFrames = 2048;
		buf.pcmInterleaved.resize(2048);
		// Reversed playback starts at frame 2047 -> enters loop [1023..loopStart], wraps to 1023 at loopEndFrame (loopStart - 1).
		// On noteOff, loop exits and tail [loopStart-1..0] plays if loopStart > 0.
		for (uint32_t i = 0; i < 2048; ++i) {
			buf.pcmInterleaved[i] = (i == 0 && loopStart == 1) ? -0x40000000 : 0x40000000;
		}
		auto revSample = std::make_unique<Sample>();
		REQUIRE(revSample->initFromDecodedAudio(buf) == Error::NONE);

		auto ctxRev = std::make_unique<EngineContext>();
		Song songRev(ctxRev->song);
		std::unique_ptr<VstSound> soundRev;
		{
			ScopedEngineContext scope(*ctxRev);
			soundRev = std::make_unique<VstSound>();
		}
		ParamManagerForTimeline pmRev;
		initSamplePatch(*ctxRev, songRev, *soundRev, pmRev, SampleRepeatMode::CUT, true);
		pmRev.getPatchedParamSet()->params[deluge::modulation::params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    -1600000000);

		{
			ScopedEngineContext scope(*ctxRev);
			auto* range = static_cast<MultisampleRange*>(soundRev->sources[0].getOrCreateFirstRange());
			range->sampleHolder.loopStartPos = loopStart;
			range->sampleHolder.loopEndPos = 1024;
			range->sampleHolder.setAudioFile(revSample.get());
			range->sampleHolder.onSampleAttached(true, FirmwareVersion::current());

			currentSong = &songRev;
			ModelStackStorage msStorage;
			auto* ms =
			    setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &songRev, soundRev.get(), nullptr, &pmRev);
			constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
			soundRev->noteOn(ms, 60, zeroMpe.data(), 0, 0, 0, 127, 16);

			REQUIRE_FALSE(soundRev->voices().empty());
			const auto& guide = soundRev->voices().front()->guides[0];
			REQUIRE(guide.hasLoopEndPoint);
			REQUIRE(guide.loopEndFrame == static_cast<int64_t>(loopStart) - 1);
			REQUIRE(guide.getLoopingType(soundRev->sources[0]) == LoopType::LOW_LEVEL);

			// Hold past full sample duration (4096 samples > 2048): voice must keep sustaining via reversed loop
			for (int b = 0; b < 64; ++b) {
				std::fill(ctxRev->renderingMemory.begin(), ctxRev->renderingMemory.end(), StereoSample{0, 0});
				std::fill(ctxRev->reverbMemory.begin(), ctxRev->reverbMemory.end(), 0);
				auto outSpan = std::span<StereoSample>(ctxRev->renderingMemory.data(), 64);
				soundRev->render(ms, outSpan, ctxRev->reverbMemory.data(), 0);
				ctxRev->audioSampleTimer += 64;
			}
			REQUIRE_FALSE(soundRev->voices().empty());

			// Release note: exits loop cleanly and terminates once reaching endFrame (-1)
			soundRev->noteOff(ms, 60);
			REQUIRE(guide.getLoopingType(soundRev->sources[0]) == LoopType::NONE);
			for (int b = 0; b < 64; ++b) {
				std::fill(ctxRev->renderingMemory.begin(), ctxRev->renderingMemory.end(), StereoSample{0, 0});
				std::fill(ctxRev->reverbMemory.begin(), ctxRev->reverbMemory.end(), 0);
				auto outSpan = std::span<StereoSample>(ctxRev->renderingMemory.data(), 64);
				soundRev->render(ms, outSpan, ctxRev->reverbMemory.data(), 0);
				ctxRev->audioSampleTimer += 64;
			}
			REQUIRE(soundRev->voices().empty());
			soundRev.reset();
			currentSong = nullptr;
		}
	}

	// 4. Late sample start on SampleRepeatMode::LOOP without explicit loopEndPos wraps within [startFrame, endFrame)
	{
		auto sineSample = makeSampleFromMemoryBytes(makeSineWavBytes(440.0, 44100, 512, 1, 16));
		auto ctxLate = std::make_unique<EngineContext>();
		ScopedEngineContext scope(*ctxLate);

		Source source;
		source.setOscType(OscType::SAMPLE);
		source.repeatMode = SampleRepeatMode::LOOP;

		SampleHolderForVoice holder;
		holder.setAudioFile(sineSample.get());
		holder.startPos = 100;
		holder.endPos = 300;
		holder.loopStartPos = 0;
		holder.loopEndPos = 0;
		holder.onSampleAttached(false, FirmwareVersion::current());

		VoiceSamplePlaybackGuide guide;
		guide.audioFileHolder = &holder;
		guide.setupPlaybackBounds(false);
		REQUIRE_FALSE(guide.hasLoopEndPoint);
		REQUIRE(guide.getLoopingType(source) == LoopType::LOW_LEVEL);

		VoiceSample vs;
		vs.noteOn(&guide, 500, 1);
		REQUIRE(vs.attemptLateSampleStart(&guide, sineSample.get(), 450, 64, guide.getLoopingType(source))
		        == LateStartAttemptStatus::SUCCESS);
		// startFrame=100, endFrame=300, loopLen=200: 100 + 450 = 550 -> 100 + ((550 - 300) % 200) = 150
		REQUIRE(vs.currentFramePos == 150);

		// Verify CUT mode still returns FAILURE when past endFrame
		source.repeatMode = SampleRepeatMode::CUT;
		REQUIRE(vs.attemptLateSampleStart(&guide, sineSample.get(), 450, 64, guide.getLoopingType(source))
		        == LateStartAttemptStatus::FAILURE);
	}

	{
		ScopedEngineContext scope(*ctx);
		sound.reset();
		currentSong = nullptr;
	}
}
