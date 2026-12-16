#include "common/ui/osc_wave_display.h"
#include "common/ui/deluge_theme.h"
#include "dsp/oscillators/basic_waves.h"
#include "util/lookuptables/lookuptables.h"
#include "util/waves.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace deluge::vst::ui {

namespace {

constexpr int32_t kSafeTableIdx = 6; // sawWave215 / squareWave215 / analogSquare_215 / mysterySynthASaw_215
constexpr int32_t kSafeTableMag = 11;
constexpr uint32_t kSafeTableMask = (1u << kSafeTableMag) - 1u; // 2047 (tables have 2048 + 1 samples)
constexpr float kTwoPi = 6.28318530717958647692f;

[[nodiscard]] float sampleTable2048(const int16_t* table, double phase01) noexcept {
	if (table == nullptr) {
		return 0.0f;
	}
	const double wrapped = phase01 - std::floor(phase01);
	const double pos = wrapped * static_cast<double>(1u << kSafeTableMag);
	const uint32_t idx0 = static_cast<uint32_t>(pos) & kSafeTableMask;
	const uint32_t idx1 = idx0 + 1u; // Safe: all *Wave215 tables have 2049 elements (0..2048)
	const float frac = static_cast<float>(pos - std::floor(pos));
	const float s0 = static_cast<float>(table[idx0]) / 32768.0f;
	const float s1 = static_cast<float>(table[idx1]) / 32768.0f;
	return s0 + (s1 - s0) * frac;
}

[[nodiscard]] float sampleSineLut(double phase01) noexcept {
	const double wrapped = phase01 - std::floor(phase01);
	const double pos = wrapped * 256.0;
	const uint32_t idx0 = static_cast<uint32_t>(pos) & 255u;
	const uint32_t idx1 = idx0 + 1u; // sineWaveSmall[257]
	const float frac = static_cast<float>(pos - std::floor(pos));
	const float s0 = static_cast<float>(sineWaveSmall[idx0]) / 32767.0f;
	const float s1 = static_cast<float>(sineWaveSmall[idx1]) / 32767.0f;
	return s0 + (s1 - s0) * frac;
}

[[nodiscard]] float evalBaseOsc(OscType type, double phase01, float pulseWidth01, float waveIndex01) noexcept {
	const double wrapped = phase01 - std::floor(phase01);
	const float pwCentered = std::clamp(pulseWidth01, 0.0f, 1.0f) - 0.5f; // [-0.5, +0.5]
	const float pwAbs = std::abs(pwCentered) * 2.0f;                     // [0.0, 1.0]

	switch (type) {
	case OscType::SINE:
		return sampleSineLut(wrapped);

	case OscType::TRIANGLE: {
		const uint32_t p32 = static_cast<uint32_t>(wrapped * 4294967296.0);
		return static_cast<float>(getTriangle(p32)) / 2147483648.0f;
	}

	case OscType::SQUARE: {
		const int16_t* tbl = deluge::dsp::squareTables[kSafeTableIdx];
		if (tbl != nullptr) {
			if (pwAbs < 0.005f) {
				return sampleTable2048(tbl, wrapped);
			}
			// Match Deluge's waveRenderingFunctionPulse: multiply two phase-shifted square tables
			// at half frequency (oscillator.cpp:429-432, vector_rendering_function.h:59-107).
			const double halfP = wrapped * 0.5;
			const double shift = 0.5 * (0.5 - static_cast<double>(pwCentered) * 0.92);
			const float a = sampleTable2048(tbl, halfP);
			const float b = sampleTable2048(tbl, halfP + shift);
			return std::clamp(a * b * 2.15f, -1.0f, 1.0f);
		}
		const double duty = std::clamp(0.5 + static_cast<double>(pwCentered) * 0.9, 0.05, 0.95);
		return (wrapped < duty) ? 0.9f : -0.9f;
	}

	case OscType::ANALOG_SQUARE: {
		const int16_t* tbl = deluge::dsp::analogSquareTables[kSafeTableIdx];
		// Self-sync phase compression (oscillator.cpp:97-107)
		const double compressed = std::fmod(wrapped / (1.0 - 0.65 * static_cast<double>(pwAbs)), 1.0);
		if (tbl != nullptr) {
			return std::clamp(sampleTable2048(tbl, compressed) * 1.35f, -1.0f, 1.0f);
		}
		return (compressed < 0.5) ? 0.85f : -0.85f;
	}

	case OscType::SAW: {
		const int16_t* tbl = deluge::dsp::sawTables[kSafeTableIdx];
		// Phase-compression self-sync (oscillator.cpp:110-129), shifted by 0.5 cycle like retriggerPhase
		const double pShift = std::fmod(wrapped + 0.5, 1.0);
		const double compressed = std::fmod(pShift * (1.0 + 1.35 * static_cast<double>(pwAbs)), 1.0);
		if (tbl != nullptr) {
			return std::clamp(sampleTable2048(tbl, compressed) * 1.45f, -1.0f, 1.0f);
		}
		return static_cast<float>(1.0 - 2.0 * compressed);
	}

	case OscType::ANALOG_SAW_2: {
		const int16_t* tbl = deluge::dsp::analogSawTables[kSafeTableIdx];
		const double compressed = std::fmod(wrapped * (1.0 + 1.25 * static_cast<double>(pwAbs)), 1.0);
		if (tbl != nullptr) {
			return std::clamp(sampleTable2048(tbl, compressed) * 1.25f, -1.0f, 1.0f);
		}
		return static_cast<float>(1.0 - 2.0 * compressed);
	}

	case OscType::WAVETABLE: {
		// Smooth morph preview across harmonic tables driven by waveIndex01
		const float idx = std::clamp(waveIndex01, 0.0f, 1.0f);
		const float h1 = std::sin(static_cast<float>(wrapped) * kTwoPi);
		const float h2 = std::sin(static_cast<float>(wrapped) * kTwoPi * 2.0f) * 0.55f;
		const float h3 = std::sin(static_cast<float>(wrapped) * kTwoPi * 3.0f) * 0.35f;
		const float h5 = std::sin(static_cast<float>(wrapped) * kTwoPi * 5.0f) * 0.22f;
		const float morphed = (1.0f - idx) * (h1 + idx * h2) + idx * (h1 * 0.7f + h2 * 0.5f + h3 + h5);
		return std::clamp(morphed * 0.85f, -1.0f, 1.0f);
	}

	case OscType::SAMPLE: {
		// Representative sample waveform envelope preview
		const float carrier = std::sin(static_cast<float>(wrapped) * kTwoPi * 2.0f);
		const float mod = 0.55f * std::sin(static_cast<float>(wrapped) * kTwoPi * 5.0f + 0.4f);
		const float env = 0.35f + 0.65f * std::sin(static_cast<float>(wrapped) * 3.14159265f);
		return std::clamp((carrier + mod) * 0.58f * env, -1.0f, 1.0f);
	}

	case OscType::DX7: {
		// 6-op FM-like complex harmonic preview when shown in wave view (e.g., FM override)
		const float mod = 1.4f * std::sin(static_cast<float>(wrapped) * kTwoPi * 2.0f);
		return std::sin(static_cast<float>(wrapped) * kTwoPi + mod);
	}

	case OscType::INPUT_L:
	case OscType::INPUT_R:
	case OscType::INPUT_STEREO: {
		// Clean external input indicator wave (subtle harmonic sine)
		const float offset = (type == OscType::INPUT_R) ? 0.25f : 0.0f;
		return 0.65f * std::sin((static_cast<float>(wrapped) + offset) * kTwoPi);
	}
	}
	return 0.0f;
}

[[nodiscard]] bool sameParams(const OscWaveDisplay::Params& a, const OscWaveDisplay::Params& b) noexcept {
	return a.oscType == b.oscType && a.synthMode == b.synthMode
	       && std::abs(a.pulseWidth01 - b.pulseWidth01) < 1e-4f
	       && std::abs(a.waveIndex01 - b.waveIndex01) < 1e-4f
	       && std::abs(a.modAmount01 - b.modAmount01) < 1e-4f
	       && std::abs(a.modFeedback01 - b.modFeedback01) < 1e-4f
	       && std::abs(a.carrierFeedback01 - b.carrierFeedback01) < 1e-4f
	       && a.ringPartnerType == b.ringPartnerType
	       && std::abs(a.ringPartnerPw01 - b.ringPartnerPw01) < 1e-4f
	       && a.oscSync == b.oscSync;
}

} // namespace

OscWaveDisplay::OscWaveDisplay(juce::Colour waveColour) : waveColour_(waveColour) {}

void OscWaveDisplay::setParams(const Params& params) {
	if (!sameParams(params_, params)) {
		params_ = params;
		repaint();
	}
}

void OscWaveDisplay::setWaveColour(juce::Colour col) {
	if (waveColour_ != col) {
		waveColour_ = col;
		repaint();
	}
}

void OscWaveDisplay::generateCycleSamples(const Params& params, std::span<float> out, int numCycles) {
	if (out.empty()) {
		return;
	}
	const int cycles = std::max(1, numCycles);
	const double denom = static_cast<double>(std::max<std::size_t>(1u, out.size() - 1u));
	float prevMod = 0.0f;
	float prevCar = 0.0f;

	for (std::size_t i = 0; i < out.size(); ++i) {
		const double t = (static_cast<double>(i) / denom) * static_cast<double>(cycles);
		double phase01 = t - std::floor(t);
		if (params.oscSync && params.synthMode != SynthMode::FM) {
			phase01 = std::fmod(phase01 * 1.35, 1.0);
		}

		float sample = 0.0f;
		switch (params.synthMode) {
		case SynthMode::SUBTRACTIVE:
			sample = evalBaseOsc(params.oscType, phase01, params.pulseWidth01, params.waveIndex01);
			break;

		case SynthMode::FM: {
			const float modIndex = 0.35f + std::clamp(params.modAmount01, 0.0f, 1.0f) * 2.8f;
			const float modFb = std::clamp(params.modFeedback01, 0.0f, 1.0f) * 0.65f;
			const float carFb = std::clamp(params.carrierFeedback01, 0.0f, 1.0f) * 0.55f;
			const double modVal = std::sin(phase01 * static_cast<double>(kTwoPi) * 2.0 + static_cast<double>(modFb * prevMod));
			prevMod = static_cast<float>(modVal);
			const double carPhase = phase01 + static_cast<double>(modIndex) * modVal * 0.16
			                        + static_cast<double>(carFb * prevCar) * 0.15;
			sample = sampleSineLut(carPhase);
			prevCar = sample;
			break;
		}

		case SynthMode::RINGMOD: {
			const float c = evalBaseOsc(params.oscType, phase01, params.pulseWidth01, params.waveIndex01);
			const float m = evalBaseOsc(params.ringPartnerType, std::fmod(phase01 * 1.5, 1.0),
			                            params.ringPartnerPw01, params.waveIndex01);
			sample = c * m;
			break;
		}
		}

		if (!std::isfinite(sample)) {
			sample = 0.0f;
		}
		out[i] = std::clamp(sample, -1.05f, 1.05f);
	}
}

void OscWaveDisplay::generateCycleSamples(const Params& params, std::vector<float>& out, int numSamples,
                                          int numCycles) {
	out.resize(static_cast<std::size_t>(std::max(2, numSamples)));
	generateCycleSamples(params, std::span<float>(out), numCycles);
}

void OscWaveDisplay::paint(juce::Graphics& g) {
	const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(bounds, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

	const auto inner = bounds.reduced(3.0f, 4.0f);
	if (inner.getWidth() < 8.0f || inner.getHeight() < 8.0f) {
		return;
	}

	const float midY = inner.getCentreY();
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(inner.getX(), midY, inner.getRight(), midY, 1.0f);

	constexpr int kNumPts = 96;
	std::array<float, kNumPts> samples{};
	generateCycleSamples(params_, std::span<float>(samples), 2);

	const float ampScale = inner.getHeight() * 0.40f;

	juce::Path strokePath;
	strokePath.preallocateSpace(256);
	juce::Path fillPath;
	fillPath.preallocateSpace(256);

	for (int i = 0; i < kNumPts; ++i) {
		const float x = inner.getX() + (static_cast<float>(i) / static_cast<float>(kNumPts - 1)) * inner.getWidth();
		const float y = midY - samples[static_cast<std::size_t>(i)] * ampScale;
		if (i == 0) {
			strokePath.startNewSubPath(x, y);
			fillPath.startNewSubPath(x, midY);
			fillPath.lineTo(x, y);
		}
		else {
			strokePath.lineTo(x, y);
			fillPath.lineTo(x, y);
		}
	}
	fillPath.lineTo(inner.getRight(), midY);
	fillPath.closeSubPath();

	g.setColour(waveColour_.withAlpha(0.14f));
	g.fillPath(fillPath);
	g.setColour(waveColour_);
	g.strokePath(strokePath, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
	                                              juce::PathStrokeType::rounded));
}

} // namespace deluge::vst::ui
