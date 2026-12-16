#include "common/ui/lfo_graph.h"
#include "common/ui/deluge_theme.h"
#include "util/lookuptables/lookuptables.h"
#include "util/waves.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::vst::ui {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

// Deterministic representative sequences matching LFO::render for S&H, Random Walk, and Warbler
constexpr std::array<float, 8> kShSteps{0.72f, -0.42f, 0.88f, -0.64f, 0.24f, -0.82f, 0.56f, -0.25f};
constexpr std::array<float, 8> kRwSteps{0.10f, 0.34f, 0.16f, 0.58f, 0.42f, 0.06f, -0.38f, -0.12f};

} // namespace

LfoGraph::LfoGraph(juce::Colour waveColour) : waveColour_(waveColour) {}

void LfoGraph::setLfoType(LFOType type) {
	if (type_ != type) {
		type_ = type;
		repaint();
	}
}

void LfoGraph::setLivePhase(float phase01OrNegative) {
	if (phase01OrNegative < 0.0f) {
		if (livePhase01_ >= 0.0f) {
			livePhase01_ = -1.0f;
			repaint();
		}
		return;
	}
	const float wrapped = phase01OrNegative - std::floor(phase01OrNegative);
	if (livePhase01_ < 0.0f || std::abs(livePhase01_ - wrapped) > 0.01f) {
		livePhase01_ = wrapped;
		repaint();
	}
}

void LfoGraph::setWaveColour(juce::Colour col) {
	if (waveColour_ != col) {
		waveColour_ = col;
		repaint();
	}
}

float LfoGraph::evaluateShape(LFOType type, float phase01) noexcept {
	const float p = phase01 - std::floor(phase01);
	const uint32_t p32 = static_cast<uint32_t>(static_cast<double>(p) * 4294967296.0);

	switch (type) {
	case LFOType::SINE: {
		const uint32_t idx = (p32 >> 24) & 255u;
		return static_cast<float>(sineWaveSmall[idx]) / 32767.0f;
	}
	case LFOType::TRIANGLE:
		return static_cast<float>(getTriangle(p32)) / 2147483648.0f;

	case LFOType::SQUARE:
		return (p < 0.5f) ? 0.90f : -0.90f;

	case LFOType::SAW:
		return static_cast<float>(static_cast<int32_t>(p32)) / 2147483648.0f;

	case LFOType::SAMPLE_AND_HOLD: {
		const std::size_t idx = std::min<std::size_t>(kShSteps.size() - 1u,
		                                              static_cast<std::size_t>(p * static_cast<float>(kShSteps.size())));
		return kShSteps[idx];
	}
	case LFOType::RANDOM_WALK: {
		const float scaled = p * static_cast<float>(kRwSteps.size() - 1u);
		const std::size_t idx0 = static_cast<std::size_t>(scaled);
		const std::size_t idx1 = std::min(idx0 + 1u, kRwSteps.size() - 1u);
		const float frac = scaled - static_cast<float>(idx0);
		return kRwSteps[idx0] + (kRwSteps[idx1] - kRwSteps[idx0]) * frac;
	}
	case LFOType::WARBLER: {
		// Smooth 2nd-order interpolated wobble matching LFO::warble visual feel
		const float s1 = 0.62f * std::sin(p * kTwoPi);
		const float s2 = 0.34f * std::sin(p * kTwoPi * 3.0f + 0.7f);
		return std::clamp(s1 + s2, -1.0f, 1.0f);
	}
	}
	return 0.0f;
}

void LfoGraph::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto area = outer.reduced(5.0f, 5.0f);
	if (area.getWidth() < 12.0f || area.getHeight() < 12.0f) {
		return;
	}

	const float midY = area.getCentreY();
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(area.getX(), midY, area.getRight(), midY, 1.0f);

	constexpr int kNumPts = 88;
	const float amp = area.getHeight() * 0.40f;
	juce::Path curve;
	curve.preallocateSpace(256);
	juce::Path fill;
	fill.preallocateSpace(256);

	for (int i = 0; i < kNumPts; ++i) {
		const float u = static_cast<float>(i) / static_cast<float>(kNumPts - 1);
		float v = 0.0f;
		if (type_ == LFOType::SAMPLE_AND_HOLD || type_ == LFOType::RANDOM_WALK || type_ == LFOType::WARBLER) {
			v = evaluateShape(type_, u);
		}
		else {
			v = evaluateShape(type_, u * 2.0f);
		}
		const float x = area.getX() + u * area.getWidth();
		const float y = midY - v * amp;

		if (i == 0) {
			curve.startNewSubPath(x, y);
			fill.startNewSubPath(x, midY);
			fill.lineTo(x, y);
		}
		else {
			curve.lineTo(x, y);
			fill.lineTo(x, y);
		}
	}
	fill.lineTo(area.getRight(), midY);
	fill.closeSubPath();

	g.setColour(waveColour_.withAlpha(0.14f));
	g.fillPath(fill);
	g.setColour(waveColour_);
	g.strokePath(curve, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved,
	                                         juce::PathStrokeType::rounded));

	if (livePhase01_ >= 0.0f) {
		const float cx = area.getX() + std::clamp(livePhase01_, 0.0f, 1.0f) * area.getWidth();
		g.setColour(Theme::colour(Theme::kModLfoLocal).withAlpha(0.75f));
		g.drawLine(cx, area.getY(), cx, area.getBottom(), 1.5f);
	}
}

} // namespace deluge::vst::ui
