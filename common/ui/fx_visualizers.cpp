#include "common/ui/fx_visualizers.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::vst::ui {

namespace {

constexpr float kEqMinHz = 20.0f;
constexpr float kEqMaxHz = 20000.0f;
constexpr float kEqLogMin = 1.30102999566f;
constexpr float kEqLogMax = 4.30102999566f;
constexpr float kEqMinDb = -15.0f;
constexpr float kEqMaxDb = 15.0f;

[[nodiscard]] bool sameEqParams(const EqCurveDisplay::Params& a, const EqCurveDisplay::Params& b) noexcept {
	return std::abs(a.bassSigned - b.bassSigned) < 1e-4f
	       && std::abs(a.bassFreq01 - b.bassFreq01) < 1e-4f
	       && std::abs(a.trebleSigned - b.trebleSigned) < 1e-4f
	       && std::abs(a.trebleFreq01 - b.trebleFreq01) < 1e-4f;
}

[[nodiscard]] bool sameCompParams(const CompScMeter::Params& a, const CompScMeter::Params& b) noexcept {
	return std::abs(a.compThresh01 - b.compThresh01) < 1e-4f
	       && std::abs(a.compRatio01 - b.compRatio01) < 1e-4f
	       && std::abs(a.compBlend01 - b.compBlend01) < 1e-4f
	       && std::abs(a.compGrDb - b.compGrDb) < 1e-2f
	       && std::abs(a.sidechainDuck01 - b.sidechainDuck01) < 1e-4f
	       && std::abs(a.sidechainShape01 - b.sidechainShape01) < 1e-4f
	       && std::abs(a.sidechainDuckGain - b.sidechainDuckGain) < 1e-3f;
}

} // namespace

// ============================================================================
// Shared FX Helpers & MiniFxCurveDisplay
// ============================================================================

FilterMode choiceIdxToLpfMode(int idx) noexcept {
	switch (idx) {
	case 0:
		return FilterMode::TRANSISTOR_12DB;
	case 1:
		return FilterMode::TRANSISTOR_24DB;
	case 2:
		return FilterMode::TRANSISTOR_24DB_DRIVE;
	case 3:
		return FilterMode::SVF_BAND;
	case 4:
		return FilterMode::SVF_NOTCH;
	default:
		return FilterMode::OFF;
	}
}

FilterMode choiceIdxToHpfMode(int idx) noexcept {
	switch (idx) {
	case 0:
		return FilterMode::SVF_BAND;
	case 1:
		return FilterMode::SVF_NOTCH;
	case 2:
		return FilterMode::HPLADDER;
	default:
		return FilterMode::OFF;
	}
}

void drawStageLed(juce::Graphics& g, juce::Point<float> center, bool active) {
	if (active) {
		g.setColour(Theme::colour(Theme::kPadMint).withAlpha(0.28f));
		g.fillEllipse(center.x - 5.5f, center.y - 5.5f, 11.0f, 11.0f);
		g.setColour(Theme::colour(Theme::kPadMint));
	}
	else {
		g.setColour(Theme::colour(0xff2D343Eu));
	}
	g.fillEllipse(center.x - 3.4f, center.y - 3.4f, 6.8f, 6.8f);
}

void layoutKnobRow(const std::vector<DelugeKnob*>& knobs, juce::Rectangle<int> bounds, int minCellWFloor,
                   int minCellWCap) {
	if (knobs.empty() || bounds.getWidth() <= 0 || bounds.getHeight() <= 0) {
		return;
	}
	const int n = static_cast<int>(knobs.size());
	const int gap = 2;
	const int minCellW = std::min(minCellWCap, std::max(minCellWFloor, (bounds.getWidth() - gap * (n - 1)) / n));
	const int cellW = std::max(minCellW, (bounds.getWidth() - gap * (n - 1)) / n);
	int x = bounds.getX();
	for (int i = 0; i < n; ++i) {
		const int w = (i == n - 1) ? std::max(minCellW, bounds.getRight() - x) : cellW;
		knobs[static_cast<std::size_t>(i)]->setBounds(x, bounds.getY(), w, bounds.getHeight());
		x += w + gap;
	}
}

void layoutKnobGrid(const std::vector<DelugeKnob*>& knobs, juce::Rectangle<int> bounds, int cols,
                    int minCellWFloor, int minCellWCap, int minCellHFloor, int minCellHCap) {
	if (knobs.empty() || cols <= 0 || bounds.getWidth() <= 0 || bounds.getHeight() <= 0) {
		return;
	}
	const int total = static_cast<int>(knobs.size());
	const int rows = (total + cols - 1) / cols;
	const int gapX = 2;
	const int gapY = 2;
	const int minCellW = std::min(minCellWCap, std::max(minCellWFloor, (bounds.getWidth() - gapX * (cols - 1)) / cols));
	const int minCellH = std::min(minCellHCap, std::max(minCellHFloor, (bounds.getHeight() - gapY * (rows - 1)) / rows));
	const int cellW = std::max(minCellW, (bounds.getWidth() - gapX * (cols - 1)) / cols);
	const int cellH = std::max(minCellH, (bounds.getHeight() - gapY * (rows - 1)) / rows);
	for (int i = 0; i < total; ++i) {
		const int r = i / cols;
		const int c = i % cols;
		const int x = bounds.getX() + c * (cellW + gapX);
		const int y = bounds.getY() + r * (cellH + gapY);
		const int w = (c == cols - 1) ? std::max(minCellW, bounds.getRight() - x) : cellW;
		const int h = (r == rows - 1) ? std::max(minCellH, bounds.getBottom() - y) : cellH;
		knobs[static_cast<std::size_t>(i)]->setBounds(x, y, w, h);
	}
}

MiniFxCurveDisplay::MiniFxCurveDisplay(Kind kind) : kind_(kind) {}

void MiniFxCurveDisplay::setAmounts(float a, float b) {
	if (std::abs(amtA_ - a) > 1e-3f || std::abs(amtB_ - b) > 1e-3f) {
		amtA_ = a;
		amtB_ = b;
		repaint();
	}
}

void MiniFxCurveDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 3.5f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 3.5f, 1.0f);

	const auto r = outer.reduced(5.0f, 4.0f);
	if (r.getWidth() < 16.0f || r.getHeight() < 12.0f) {
		return;
	}

	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(r.getX(), r.getCentreY(), r.getRight(), r.getCentreY(), 1.0f);

	switch (kind_) {
	case Kind::DriveFold: {
		juce::Path p;
		const float drive = 1.0f + amtA_ * 4.5f + amtB_ * 2.5f;
		for (int i = 0; i <= 40; ++i) {
			const float u = static_cast<float>(i) / 40.0f;
			const float xIn = (u - 0.5f) * 2.0f;
			const float yOut = std::tanh(std::sin(xIn * drive * 0.7f) * (1.0f + amtB_));
			const float px = r.getX() + u * r.getWidth();
			const float py = r.getCentreY() - yOut * (r.getHeight() * 0.44f);
			if (i == 0) {
				p.startNewSubPath(px, py);
			}
			else {
				p.lineTo(px, py);
			}
		}
		g.setColour(Theme::colour(Theme::kPadAmber));
		g.strokePath(p, juce::PathStrokeType(1.8f));
		break;
	}
	case Kind::LofiCrush: {
		const int steps = std::max(4, 16 - static_cast<int>(amtA_ * 10.0f));
		const int levels = std::max(2, 12 - static_cast<int>(amtB_ * 9.0f));
		juce::Path p;
		for (int i = 0; i <= steps; ++i) {
			const float u = static_cast<float>(i) / static_cast<float>(steps);
			float v = std::sin(u * 6.2831853f);
			v = std::round(v * static_cast<float>(levels)) / static_cast<float>(levels);
			const float px = r.getX() + u * r.getWidth();
			const float py = r.getCentreY() - v * (r.getHeight() * 0.42f);
			if (i == 0) {
				p.startNewSubPath(px, py);
			}
			else {
				p.lineTo(px, p.getCurrentPosition().y);
				p.lineTo(px, py);
			}
		}
		g.setColour(Theme::colour(Theme::kPadCyan));
		g.strokePath(p, juce::PathStrokeType(1.6f));
		break;
	}
	case Kind::ModFx: {
		juce::Path p1;
		juce::Path p2;
		const float depth = 0.15f + amtA_ * 0.32f;
		for (int i = 0; i <= 40; ++i) {
			const float u = static_cast<float>(i) / 40.0f;
			const float px = r.getX() + u * r.getWidth();
			const float py1 = r.getCentreY() - std::sin(u * 12.566f) * (r.getHeight() * depth);
			const float py2 = r.getCentreY() - std::sin(u * 12.566f + 1.2f + amtB_ * 2.0f) * (r.getHeight() * depth);
			if (i == 0) {
				p1.startNewSubPath(px, py1);
				p2.startNewSubPath(px, py2);
			}
			else {
				p1.lineTo(px, py1);
				p2.lineTo(px, py2);
			}
		}
		g.setColour(Theme::colour(Theme::kPadCyan));
		g.strokePath(p1, juce::PathStrokeType(1.6f));
		g.setColour(Theme::colour(Theme::kPadMagenta).withAlpha(0.78f));
		g.strokePath(p2, juce::PathStrokeType(1.3f));
		break;
	}
	case Kind::Delay: {
		const float fb = std::clamp(amtA_, 0.1f, 0.95f);
		for (int tap = 0; tap < 5; ++tap) {
			const float tx = r.getX() + (static_cast<float>(tap) + 0.5f) * (r.getWidth() / 5.0f);
			const float amp = std::pow(fb, static_cast<float>(tap) * 0.7f);
			const float h = std::max(3.0f, amp * r.getHeight() * 0.85f);
			g.setColour((tap % 2 == 0) ? Theme::colour(Theme::kPadCyan) : Theme::colour(Theme::kPadMagenta));
			g.drawLine(tx, r.getBottom(), tx, r.getBottom() - h, 2.8f);
		}
		break;
	}
	case Kind::Stutter: {
		const int slices = 6;
		const float sw = r.getWidth() / static_cast<float>(slices);
		for (int i = 0; i < slices; ++i) {
			const float alpha = (amtA_ > 0.5f) ? (0.45f + 0.45f * (i % 2 == 0 ? 1.0f : 0.6f)) : 0.25f;
			const auto cell = juce::Rectangle<float>(r.getX() + static_cast<float>(i) * sw, r.getY() + 2.0f,
			                                         std::max(3.0f, sw - 3.0f), r.getHeight() - 4.0f);
			g.setColour(Theme::colour(Theme::kPadAmber).withAlpha(alpha));
			g.fillRoundedRectangle(cell, 2.0f);
			g.setColour(Theme::colour(Theme::kPadAmber));
			g.drawRoundedRectangle(cell, 2.0f, 1.0f);
		}
		break;
	}
	case Kind::Reverb: {
		juce::Path p;
		p.startNewSubPath(r.getX(), r.getBottom());
		const float decayScale = 0.25f + amtA_ * 0.75f;
		for (int i = 0; i <= 32; ++i) {
			const float u = static_cast<float>(i) / 32.0f;
			const float env = std::exp(-u * (4.0f - decayScale * 2.6f));
			const float px = r.getX() + u * r.getWidth();
			const float py = r.getBottom() - env * r.getHeight() * 0.90f;
			p.lineTo(px, py);
		}
		g.setColour(Theme::colour(Theme::kPadCyan));
		g.strokePath(p, juce::PathStrokeType(1.7f));
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(8.0f, true, true));
		g.drawText("TAIL", r, juce::Justification::topRight, false);
		break;
	}
	}
}

// ============================================================================
// EqCurveDisplay
// ============================================================================

EqCurveDisplay::EqCurveDisplay() = default;

EqCurveDisplay::~EqCurveDisplay() {
	endHandleGesture();
	clearBinding();
}

void EqCurveDisplay::setParams(const Params& params) {
	Params clamped;
	clamped.bassSigned = std::clamp(params.bassSigned, -1.0f, 1.0f);
	clamped.bassFreq01 = std::clamp(params.bassFreq01, 0.0f, 1.0f);
	clamped.trebleSigned = std::clamp(params.trebleSigned, -1.0f, 1.0f);
	clamped.trebleFreq01 = std::clamp(params.trebleFreq01, 0.0f, 1.0f);
	if (!sameEqParams(params_, clamped)) {
		params_ = clamped;
		repaint();
	}
}

void EqCurveDisplay::bindParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& bassId,
                                const juce::String& bassFreqId, const juce::String& trebleId,
                                const juce::String& trebleFreqId) {
	clearBinding();
	if (auto* p = apvts.getParameter(bassId)) {
		bassAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float s = std::clamp(newVal, -1.0f, 1.0f);
			    if (std::abs(params_.bassSigned - s) > 1e-4f) {
				    params_.bassSigned = s;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(bassFreqId)) {
		bassFreqAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.bassFreq01 - n) > 1e-4f) {
				    params_.bassFreq01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(trebleId)) {
		trebleAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float s = std::clamp(newVal, -1.0f, 1.0f);
			    if (std::abs(params_.trebleSigned - s) > 1e-4f) {
				    params_.trebleSigned = s;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(trebleFreqId)) {
		trebleFreqAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.trebleFreq01 - n) > 1e-4f) {
				    params_.trebleFreq01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
}

void EqCurveDisplay::clearBinding() {
	endHandleGesture();
	bassAttach_.reset();
	bassFreqAttach_.reset();
	trebleAttach_.reset();
	trebleFreqAttach_.reset();
}

float EqCurveDisplay::bassFreqNormToHz(float norm01) noexcept {
	// ModControllableAudio::processFX: getExp(120000000, (val >> 5) * 6) -> ~55 Hz .. 440 Hz shelf
	const float n = std::clamp(norm01, 0.0f, 1.0f);
	return 50.0f * std::pow(8.5f, n);
}

float EqCurveDisplay::trebleFreqNormToHz(float norm01) noexcept {
	// ModControllableAudio::processFX: getExp(700000000, (val >> 5) * 6) -> ~1.2 kHz .. 11 kHz shelf
	const float n = std::clamp(norm01, 0.0f, 1.0f);
	return 1100.0f * std::pow(10.0f, n);
}

float EqCurveDisplay::computeResponseDb(const Params& params, float freqHz) noexcept {
	const float f = std::max(1.0f, freqHz);
	const float fBass = bassFreqNormToHz(params.bassFreq01);
	const float fTreble = trebleFreqNormToHz(params.trebleFreq01);

	// ModControllableAudio::processFX / doEQ quadratic shelf gain mapping
	// bass = -1 -> cut (-12 dB), bass = 0 -> 0 dB, bass = +1 -> boost (+12 dB)
	const float bSigned = std::clamp(params.bassSigned, -1.0f, 1.0f);
	const float tSigned = std::clamp(params.trebleSigned, -1.0f, 1.0f);
	const float bGainDb = bSigned * 12.0f;
	const float tGainDb = tSigned * 12.0f;

	// First-order low-shelf and high-shelf transition matching Deluge's 1-pole bassOnly/withoutTreble filters
	const float wBass = 1.0f / (1.0f + (f / fBass) * (f / fBass));
	const float wTreble = ((f / fTreble) * (f / fTreble)) / (1.0f + (f / fTreble) * (f / fTreble));

	return std::clamp(bGainDb * wBass + tGainDb * wTreble, kEqMinDb, kEqMaxDb);
}

juce::Rectangle<float> EqCurveDisplay::plotArea() const noexcept {
	return getLocalBounds().toFloat().reduced(5.0f, 5.0f);
}

float EqCurveDisplay::hzToX(float hz, juce::Rectangle<float> area) const noexcept {
	const float clamped = std::clamp(hz, kEqMinHz, kEqMaxHz);
	const float norm = (std::log10(clamped) - kEqLogMin) / (kEqLogMax - kEqLogMin);
	return area.getX() + norm * area.getWidth();
}

float EqCurveDisplay::dbToY(float db, juce::Rectangle<float> area) const noexcept {
	const float norm = std::clamp((db - kEqMinDb) / (kEqMaxDb - kEqMinDb), 0.0f, 1.0f);
	return area.getBottom() - norm * area.getHeight();
}

juce::Point<float> EqCurveDisplay::bassHandlePos(juce::Rectangle<float> area) const noexcept {
	const float hz = bassFreqNormToHz(params_.bassFreq01);
	return {hzToX(hz, area), dbToY(params_.bassSigned * 12.0f, area)};
}

juce::Point<float> EqCurveDisplay::trebleHandlePos(juce::Rectangle<float> area) const noexcept {
	const float hz = trebleFreqNormToHz(params_.trebleFreq01);
	return {hzToX(hz, area), dbToY(params_.trebleSigned * 12.0f, area)};
}

void EqCurveDisplay::beginHandleGesture(DragHandle handle) {
	if (activeHandle_ != DragHandle::None) {
		endHandleGesture();
	}
	activeHandle_ = handle;
	const bool isTreble = (handle == DragHandle::Treble);
	if (auto* gp = isTreble ? trebleAttach_.get() : bassAttach_.get()) {
		gp->beginGesture();
		gestureGain_ = true;
	}
	if (auto* fp = isTreble ? trebleFreqAttach_.get() : bassFreqAttach_.get()) {
		fp->beginGesture();
		gestureFreq_ = true;
	}
	if (onGestureBegin) {
		onGestureBegin(isTreble);
	}
}

void EqCurveDisplay::endHandleGesture() noexcept {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	const bool isTreble = (activeHandle_ == DragHandle::Treble);
	if (gestureGain_) {
		if (auto* gp = isTreble ? trebleAttach_.get() : bassAttach_.get()) {
			gp->endGesture();
		}
		gestureGain_ = false;
	}
	if (gestureFreq_) {
		if (auto* fp = isTreble ? trebleFreqAttach_.get() : bassFreqAttach_.get()) {
			fp->endGesture();
		}
		gestureFreq_ = false;
	}
	activeHandle_ = DragHandle::None;
	if (onGestureEnd) {
		onGestureEnd(isTreble);
	}
}

void EqCurveDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 3.5f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 3.5f, 1.0f);

	const auto area = plotArea();
	if (area.getWidth() < 12.0f || area.getHeight() < 10.0f) {
		return;
	}

	const float y0 = dbToY(0.0f, area);
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(area.getX(), y0, area.getRight(), y0, 1.0f);

	constexpr int kNumPts = 64;
	juce::Path curve;
	curve.preallocateSpace(128);
	for (int i = 0; i < kNumPts; ++i) {
		const float u = static_cast<float>(i) / static_cast<float>(kNumPts - 1);
		const float hz = std::pow(10.0f, kEqLogMin + u * (kEqLogMax - kEqLogMin));
		const float db = computeResponseDb(params_, hz);
		const float x = area.getX() + u * area.getWidth();
		const float y = dbToY(db, area);
		if (i == 0) {
			curve.startNewSubPath(x, y);
		}
		else {
			curve.lineTo(x, y);
		}
	}

	g.setColour(Theme::colour(Theme::kPadMint));
	g.strokePath(curve, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
	                                         juce::PathStrokeType::rounded));

	auto drawNode = [&](juce::Point<float> pt, juce::Colour col, bool active) {
		const float r = active ? 4.8f : 3.8f;
		g.setColour(col);
		g.fillEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
		g.setColour(Theme::colour(Theme::kTextBright));
		g.drawEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.0f);
	};

	drawNode(bassHandlePos(area), Theme::colour(Theme::kPadMint), activeHandle_ == DragHandle::Bass);
	drawNode(trebleHandlePos(area), Theme::colour(Theme::kPadCyan), activeHandle_ == DragHandle::Treble);
}

void EqCurveDisplay::mouseDown(const juce::MouseEvent& e) {
	const auto area = plotArea();
	const float db = e.position.getDistanceFrom(bassHandlePos(area));
	const float dt = e.position.getDistanceFrom(trebleHandlePos(area));
	beginHandleGesture((dt < db) ? DragHandle::Treble : DragHandle::Bass);
	mouseDrag(e);
}

void EqCurveDisplay::mouseDrag(const juce::MouseEvent& e) {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	const auto area = plotArea();
	const float normX = std::clamp((e.position.x - area.getX()) / std::max(1.0f, area.getWidth()), 0.0f, 1.0f);
	const float hz = std::pow(10.0f, kEqLogMin + normX * (kEqLogMax - kEqLogMin));
	const float normY = std::clamp((area.getBottom() - e.position.y) / std::max(1.0f, area.getHeight()), 0.0f, 1.0f);
	const float db = kEqMinDb + normY * (kEqMaxDb - kEqMinDb);
	const float signedGain = std::clamp(db / 12.0f, -1.0f, 1.0f);

	if (activeHandle_ == DragHandle::Bass) {
		const float nextFreq = std::clamp(std::log(std::max(50.0f, hz) / 50.0f) / std::log(8.5f), 0.0f, 1.0f);
		params_.bassSigned = signedGain;
		params_.bassFreq01 = nextFreq;
		if (bassAttach_ != nullptr) {
			bassAttach_->setValueAsPartOfGesture(signedGain);
		}
		if (bassFreqAttach_ != nullptr) {
			bassFreqAttach_->setValueAsPartOfGesture(nextFreq);
		}
		if (onBassChanged) {
			onBassChanged(params_.bassSigned, params_.bassFreq01);
		}
	}
	else {
		const float nextFreq = std::clamp(std::log(std::max(1100.0f, hz) / 1100.0f) / std::log(10.0f), 0.0f, 1.0f);
		params_.trebleSigned = signedGain;
		params_.trebleFreq01 = nextFreq;
		if (trebleAttach_ != nullptr) {
			trebleAttach_->setValueAsPartOfGesture(signedGain);
		}
		if (trebleFreqAttach_ != nullptr) {
			trebleFreqAttach_->setValueAsPartOfGesture(nextFreq);
		}
		if (onTrebleChanged) {
			onTrebleChanged(params_.trebleSigned, params_.trebleFreq01);
		}
	}
	repaint();
}

void EqCurveDisplay::mouseUp(const juce::MouseEvent& /*e*/) {
	endHandleGesture();
	repaint();
}

void EqCurveDisplay::focusLost(FocusChangeType /*cause*/) {
	endHandleGesture();
	repaint();
}

// ============================================================================
// CompScMeter
// ============================================================================

CompScMeter::CompScMeter(Mode mode) : mode_(mode) {}

void CompScMeter::setMode(Mode mode) {
	if (mode_ != mode) {
		mode_ = mode;
		repaint();
	}
}

void CompScMeter::setParams(const Params& params) {
	if (!sameCompParams(params_, params)) {
		params_ = params;
		repaint();
	}
}

float CompScMeter::computeTransferOutDb(float inputDb, float thresh01, float ratio01, float blend01) noexcept {
	const float inDb = std::clamp(inputDb, -48.0f, 0.0f);
	const float t = std::clamp(thresh01, 0.0f, 1.0f);
	if (t <= 0.001f) {
		return inDb;
	}
	// RMSFeedbackCompressor::setThreshold: threshold = 1 - 0.8 * thresh01 (linear 1.0 down to 0.2 -> 0 dB..-14 dB,
	// expanded visual threshold down to -32 dB across full knob travel for clear curve readability)
	const float threshDb = -t * 32.0f;
	const float fraction = 0.5f + std::clamp(ratio01, 0.0f, 1.0f) * 0.5f;
	const float ratio = 1.0f / std::max(1.0f / 256.0f, 1.0f - fraction);
	float wetDb = inDb;
	if (inDb > threshDb) {
		wetDb = threshDb + (inDb - threshDb) / ratio;
	}
	const float blend = std::clamp(blend01, 0.0f, 1.0f);
	return inDb + blend * (wetDb - inDb);
}

float CompScMeter::computeSidechainDuckCurve(float phase01, float duck01, float shape01) noexcept {
	const float p = std::clamp(phase01 - std::floor(phase01), 0.0f, 1.0f);
	const float depth = std::clamp(duck01, 0.0f, 1.0f);
	const float shape = std::clamp(shape01, 0.0f, 1.0f);
	if (depth <= 0.001f) {
		return 1.0f;
	}
	// SideChain::render: rapid attack dip at beat start (0..0.08), followed by shaped recovery
	// where shape controls exponential vs linear release curvature.
	constexpr float kAttackEnd = 0.08f;
	float env01 = 0.0f; // 0 = full duck, 1 = recovered
	if (p < kAttackEnd) {
		const float u = p / kAttackEnd;
		env01 = 1.0f - u * u;
	}
	else {
		const float u = (p - kAttackEnd) / (1.0f - kAttackEnd);
		const float expPower = 0.45f + (1.0f - shape) * 2.2f;
		env01 = std::pow(u, expPower);
	}
	return std::clamp(1.0f - depth * (1.0f - env01), 0.0f, 1.0f);
}

void CompScMeter::paintCompressor(juce::Graphics& g, juce::Rectangle<float> bounds) const {
	auto r = bounds.reduced(4.0f, 4.0f);
	if (r.getWidth() < 16.0f || r.getHeight() < 16.0f) {
		return;
	}

	// Gain reduction bar at top (grows right-to-left like Deluge / bus GR meters)
	auto grBar = r.removeFromTop(7.0f);
	g.setColour(Theme::colour(0xff1A1F28u));
	g.fillRoundedRectangle(grBar, 2.0f);
	const float grAbs = std::clamp(std::abs(params_.compGrDb), 0.0f, 24.0f);
	const float grNorm = grAbs / 24.0f;
	if (grNorm > 0.005f) {
		const float fillW = grBar.getWidth() * grNorm;
		g.setColour(Theme::colour(Theme::kPadAmber));
		g.fillRoundedRectangle(grBar.getRight() - fillW, grBar.getY(), fillW, grBar.getHeight(), 2.0f);
	}

	r.removeFromTop(2.0f);
	auto textRow = r.removeFromTop(11.0f);
	const bool compOff = (params_.compThresh01 <= 0.001f);
	const juce::String grTxt = compOff
	                               ? "COMP OFF (TH=0)"
	                               : ("GR -" + juce::String(grAbs, 1) + " dB");
	g.setColour(compOff ? Theme::colour(Theme::kTextMuted) : Theme::colour(Theme::kTextSecondary));
	g.setFont(Theme::makeFont(8.5f, true, true));
	g.drawText(grTxt, textRow, juce::Justification::centredLeft, true);

	if (r.getHeight() < 8.0f) {
		return;
	}

	// Unity reference diagonal
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(r.getX(), r.getBottom(), r.getRight(), r.getY(), 1.0f);

	// Transfer curve (-48..0 dB)
	constexpr int kPts = 24;
	juce::Path transfer;
	transfer.preallocateSpace(64);
	for (int i = 0; i < kPts; ++i) {
		const float u = static_cast<float>(i) / static_cast<float>(kPts - 1);
		const float inDb = -48.0f + u * 48.0f;
		const float outDb = computeTransferOutDb(inDb, params_.compThresh01, params_.compRatio01, params_.compBlend01);
		const float v = std::clamp((outDb + 48.0f) / 48.0f, 0.0f, 1.0f);
		const float px = r.getX() + u * r.getWidth();
		const float py = r.getBottom() - v * r.getHeight();
		if (i == 0) {
			transfer.startNewSubPath(px, py);
		}
		else {
			transfer.lineTo(px, py);
		}
	}
	g.setColour(compOff ? Theme::colour(Theme::kTextMuted) : Theme::colour(Theme::kPadMint));
	g.strokePath(transfer, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved,
	                                            juce::PathStrokeType::rounded));
}

void CompScMeter::paintSidechain(juce::Graphics& g, juce::Rectangle<float> bounds) const {
	auto r = bounds.reduced(4.0f, 4.0f);
	if (r.getWidth() < 16.0f || r.getHeight() < 12.0f) {
		return;
	}

	// Top live ducking gain readout & mini bar
	auto topRow = r.removeFromTop(10.0f);
	const float duckAmt = std::clamp(1.0f - params_.sidechainDuckGain, 0.0f, 1.0f);
	g.setColour(Theme::colour(Theme::kTextMuted));
	g.setFont(Theme::makeFont(8.0f, true, true));
	g.drawText("DUCK " + juce::String(static_cast<int>(std::lround(params_.sidechainDuck01 * 100.0f))) + "%",
	           topRow, juce::Justification::centredLeft, true);

	if (duckAmt > 0.01f) {
		auto bar = topRow.removeFromRight(std::min(48.0f, topRow.getWidth() * 0.45f)).reduced(0.0f, 2.0f);
		g.setColour(Theme::colour(0xff1A1F28u));
		g.fillRoundedRectangle(bar, 1.5f);
		g.setColour(Theme::colour(Theme::kPadMagenta));
		g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * duckAmt), 1.5f);
	}

	r.removeFromTop(2.0f);
	if (r.getHeight() < 8.0f) {
		return;
	}

	// Plot 2 cycles of the sidechain ducking envelope curve
	constexpr int kPts = 64;
	juce::Path curve;
	curve.preallocateSpace(128);
	juce::Path fill;
	fill.preallocateSpace(128);

	const float effectiveDuck = std::max(params_.sidechainDuck01, duckAmt);
	for (int i = 0; i < kPts; ++i) {
		const float u = static_cast<float>(i) / static_cast<float>(kPts - 1);
		const float gain = computeSidechainDuckCurve(u * 2.0f, effectiveDuck, params_.sidechainShape01);
		const float px = r.getX() + u * r.getWidth();
		const float py = r.getBottom() - gain * r.getHeight();
		if (i == 0) {
			curve.startNewSubPath(px, py);
			fill.startNewSubPath(px, r.getBottom());
			fill.lineTo(px, py);
		}
		else {
			curve.lineTo(px, py);
			fill.lineTo(px, py);
		}
	}
	fill.lineTo(r.getRight(), r.getBottom());
	fill.closeSubPath();

	const juce::Colour col = Theme::colour(Theme::kPadMagenta);
	g.setColour(col.withAlpha(0.14f));
	g.fillPath(fill);
	g.setColour(col);
	g.strokePath(curve, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
	                                         juce::PathStrokeType::rounded));
}

void CompScMeter::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 3.5f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 3.5f, 1.0f);

	switch (mode_) {
	case Mode::Compressor:
		paintCompressor(g, outer);
		break;
	case Mode::Sidechain:
		paintSidechain(g, outer);
		break;
	case Mode::Combined: {
		auto left = outer;
		auto right = left.removeFromRight(outer.getWidth() * 0.5f);
		g.setColour(Theme::colour(Theme::kSilkSubtle));
		g.drawLine(right.getX(), outer.getY() + 3.0f, right.getX(), outer.getBottom() - 3.0f, 1.0f);
		paintCompressor(g, left);
		paintSidechain(g, right);
		break;
	}
	}
}

} // namespace deluge::vst::ui
