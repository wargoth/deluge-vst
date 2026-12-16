#include "common/ui/filter_curve_display.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::vst::ui {

namespace {

constexpr float kMinHz = 20.0f;
constexpr float kMaxHz = 20000.0f;
constexpr float kMinDb = -24.0f;
constexpr float kMaxDb = 18.0f;
constexpr float kLogMinHz = 1.30102999566f; // log10(20)
constexpr float kLogMaxHz = 4.30102999566f; // log10(20000)

[[nodiscard]] float dbToGain(float db) noexcept {
	return std::pow(10.0f, db / 20.0f);
}

[[nodiscard]] float gainToDb(float linearGain) noexcept {
	return 20.0f * std::log10(std::max(1e-5f, linearGain));
}

[[nodiscard]] bool sameFilterParams(const FilterCurveDisplay::Params& a,
                                    const FilterCurveDisplay::Params& b) noexcept {
	return a.lpfMode == b.lpfMode && a.hpfMode == b.hpfMode && a.route == b.route
	       && std::abs(a.lpfFreq01 - b.lpfFreq01) < 1e-4f
	       && std::abs(a.lpfRes01 - b.lpfRes01) < 1e-4f
	       && std::abs(a.lpfMorph01 - b.lpfMorph01) < 1e-4f
	       && std::abs(a.hpfFreq01 - b.hpfFreq01) < 1e-4f
	       && std::abs(a.hpfRes01 - b.hpfRes01) < 1e-4f
	       && std::abs(a.hpfMorph01 - b.hpfMorph01) < 1e-4f
	       && std::abs(a.lpfModExcursion01 - b.lpfModExcursion01) < 1e-4f
	       && std::abs(a.hpfModExcursion01 - b.hpfModExcursion01) < 1e-4f;
}

} // namespace

FilterCurveDisplay::FilterCurveDisplay() = default;

FilterCurveDisplay::~FilterCurveDisplay() {
	endDragGesture();
	clearBinding();
}

void FilterCurveDisplay::setParams(const Params& params) {
	if (!sameFilterParams(params_, params)) {
		params_ = params;
		repaint();
	}
}

void FilterCurveDisplay::bindFrequencyParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& lpfFreqId,
                                             const juce::String& hpfFreqId) {
	clearBinding();
	if (auto* p = apvts.getParameter(lpfFreqId)) {
		lpfFreqAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.lpfFreq01 - n) > 1e-4f) {
				    params_.lpfFreq01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(hpfFreqId)) {
		hpfFreqAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.hpfFreq01 - n) > 1e-4f) {
				    params_.hpfFreq01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
}

void FilterCurveDisplay::clearBinding() {
	endDragGesture();
	lpfFreqAttach_.reset();
	hpfFreqAttach_.reset();
}

float FilterCurveDisplay::freqNormToHz(float norm01) noexcept {
	const float n = std::clamp(norm01, 0.0f, 1.0f);
	const float logHz = kLogMinHz + n * (kLogMaxHz - kLogMinHz);
	return std::clamp(std::pow(10.0f, logHz), kMinHz, kMaxHz);
}

float FilterCurveDisplay::hzToFreqNorm(float hz) noexcept {
	const float clamped = std::clamp(hz, kMinHz, kMaxHz);
	return std::clamp((std::log10(clamped) - kLogMinHz) / (kLogMaxHz - kLogMinHz), 0.0f, 1.0f);
}

float FilterCurveDisplay::computeSingleFilterMagnitudeDb(FilterMode mode, float cutoff01, float res01, float morph01,
                                                        float freqHz, bool isHpfSlot) noexcept {
	const float f = std::max(1.0f, freqHz);
	const float fc = freqNormToHz(cutoff01);
	const float r = std::clamp(res01, 0.0f, 1.0f);
	const float morph = std::clamp(morph01, 0.0f, 1.0f);
	const float ratio = f / std::max(1.0f, fc);

	// Q / resonance peaking factor
	const float q = 0.707f + r * 7.5f;

	switch (mode) {
	case FilterMode::OFF:
		return 0.0f;

	case FilterMode::TRANSISTOR_12DB: {
		// 2-pole lowpass magnitude: 1 / sqrt((1 - w^2)^2 + (w/Q)^2)
		const float w2 = ratio * ratio;
		const float denom = std::sqrt((1.0f - w2) * (1.0f - w2) + (ratio / q) * (ratio / q));
		return std::clamp(gainToDb(1.0f / std::max(1e-4f, denom)), -60.0f, kMaxDb);
	}

	case FilterMode::TRANSISTOR_24DB:
	case FilterMode::TRANSISTOR_24DB_DRIVE: {
		// 4-pole ladder lowpass with resonance peak near cutoff and slight drive mid lift
		const float w2 = ratio * ratio;
		const float singlePoleDenom = std::sqrt(1.0f + w2);
		const float slope4 = 1.0f / (singlePoleDenom * singlePoleDenom * singlePoleDenom * singlePoleDenom);
		const float resPeak = 1.0f + r * 3.8f * std::exp(-std::pow(std::log2(std::max(0.05f, ratio)), 2.0f) * 3.2f);
		const float driveGain = (mode == FilterMode::TRANSISTOR_24DB_DRIVE) ? (1.0f + morph * 0.45f) : 1.0f;
		return std::clamp(gainToDb(slope4 * resPeak * driveGain), -72.0f, kMaxDb);
	}

	case FilterMode::HPLADDER: {
		// 2-to-4 pole highpass ladder with resonance peak
		const float invRatio = 1.0f / std::max(1e-4f, ratio);
		const float w2 = invRatio * invRatio;
		const float denom = std::sqrt((1.0f - w2) * (1.0f - w2) + (invRatio / q) * (invRatio / q));
		const float pass = 1.0f / std::max(1e-4f, denom);
		return std::clamp(gainToDb(pass), -48.0f, kMaxDb);
	}

	case FilterMode::SVF_BAND: {
		// SVF morphs LP -> BP -> HP in LPF slot, or HP -> BP -> LP in HPF slot (svf.cpp:60-73, filter_set.cpp:185).
		// At neutral morph == 0, show bandpass; morphing sweeps smoothly toward HP (LPF slot) or LP (HPF slot).
		const float w2 = ratio * ratio;
		const float denom = std::sqrt((1.0f - w2) * (1.0f - w2) + (ratio / q) * (ratio / q));
		const float bp = (ratio / std::max(0.25f, q * 0.45f)) / std::max(1e-4f, denom);
		const float lp = 1.0f / std::max(1e-4f, denom);
		const float hp = w2 / std::max(1e-4f, denom);
		const float target = isHpfSlot ? lp : hp;
		const float resp = (1.0f - morph) * bp + morph * target;
		return std::clamp(gainToDb(resp), -48.0f, kMaxDb);
	}

	case FilterMode::SVF_NOTCH: {
		// Notch (band-reject) with morph toward LP/HP (filter_set.cpp:185, svf.cpp:75)
		const float effMorph = isHpfSlot ? (1.0f - morph) : morph;
		const float w2 = ratio * ratio;
		const float denom = std::sqrt((1.0f - w2) * (1.0f - w2) + (ratio / q) * (ratio / q));
		const float notch = std::abs(1.0f - w2) / std::max(1e-4f, denom);
		const float lp = 1.0f / std::max(1e-4f, denom);
		const float hp = w2 / std::max(1e-4f, denom);
		const float resp = (1.0f - effMorph) * notch + effMorph * (isHpfSlot ? lp : hp);
		return std::clamp(gainToDb(std::max(0.015f, resp)), -48.0f, kMaxDb);
	}
	}
	return 0.0f;
}

float FilterCurveDisplay::computeMagnitudeDb(const Params& params, float freqHz) noexcept {
	const bool lpfOn = (params.lpfMode != FilterMode::OFF);
	const bool hpfOn = (params.hpfMode != FilterMode::OFF);
	if (!lpfOn && !hpfOn) {
		return 0.0f;
	}

	const float lpfDb = lpfOn ? computeSingleFilterMagnitudeDb(params.lpfMode, params.lpfFreq01, params.lpfRes01,
	                                                           params.lpfMorph01, freqHz, false)
	                          : 0.0f;
	const float hpfDb = hpfOn ? computeSingleFilterMagnitudeDb(params.hpfMode, params.hpfFreq01, params.hpfRes01,
	                                                           params.hpfMorph01, freqHz, true)
	                          : 0.0f;

	switch (params.route) {
	case FilterRoute::HIGH_TO_LOW:
	case FilterRoute::LOW_TO_HIGH:
		return std::clamp(lpfDb + hpfDb, -72.0f, kMaxDb);

	case FilterRoute::PARALLEL: {
		// FilterSet::renderLong sums both parallel paths (0.5x weighting for normalized plot)
		const float gL = lpfOn ? dbToGain(lpfDb) : 0.0f;
		const float gH = hpfOn ? dbToGain(hpfDb) : 0.0f;
		const float sum = (lpfOn && hpfOn) ? (0.5f * (gL + gH)) : (gL + gH);
		return std::clamp(gainToDb(sum), -72.0f, kMaxDb);
	}
	}
	return 0.0f;
}

juce::Rectangle<float> FilterCurveDisplay::plotArea() const noexcept {
	return getLocalBounds().toFloat().reduced(6.0f, 5.0f);
}

float FilterCurveDisplay::hzToX(float hz, juce::Rectangle<float> area) const noexcept {
	return area.getX() + hzToFreqNorm(hz) * area.getWidth();
}

float FilterCurveDisplay::dbToY(float db, juce::Rectangle<float> area) const noexcept {
	const float norm = std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0f, 1.0f);
	return area.getBottom() - norm * area.getHeight();
}

float FilterCurveDisplay::xToNormFreq(float x, juce::Rectangle<float> area) const noexcept {
	return std::clamp((x - area.getX()) / std::max(1.0f, area.getWidth()), 0.0f, 1.0f);
}

juce::Point<float> FilterCurveDisplay::computeLpfHandlePos(juce::Rectangle<float> area) const noexcept {
	const float hz = freqNormToHz(params_.lpfFreq01);
	const float x = hzToX(hz, area);
	const float db = computeMagnitudeDb(params_, hz);
	const float y = dbToY(std::clamp(db, kMinDb, kMaxDb), area);
	return {x, y};
}

juce::Point<float> FilterCurveDisplay::computeHpfHandlePos(juce::Rectangle<float> area) const noexcept {
	const float hz = freqNormToHz(params_.hpfFreq01);
	const float x = hzToX(hz, area);
	const float db = computeMagnitudeDb(params_, hz);
	const float y = dbToY(std::clamp(db, kMinDb, kMaxDb), area);
	return {x, y};
}

void FilterCurveDisplay::beginDragGesture(DragHandle handle) {
	if (activeHandle_ != DragHandle::None) {
		endDragGesture();
	}
	activeHandle_ = handle;
	const bool isHpf = (handle == DragHandle::Hpf);
	if (auto* att = isHpf ? hpfFreqAttach_.get() : lpfFreqAttach_.get()) {
		att->beginGesture();
		apvtsGestureActive_ = true;
	}
	if (onGestureBegin) {
		onGestureBegin(isHpf);
	}
}

void FilterCurveDisplay::endDragGesture() noexcept {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	const bool isHpf = (activeHandle_ == DragHandle::Hpf);
	if (apvtsGestureActive_) {
		if (auto* att = isHpf ? hpfFreqAttach_.get() : lpfFreqAttach_.get()) {
			att->endGesture();
		}
		apvtsGestureActive_ = false;
	}
	activeHandle_ = DragHandle::None;
	if (onGestureEnd) {
		onGestureEnd(isHpf);
	}
}

void FilterCurveDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto area = plotArea();
	if (area.getWidth() < 12.0f || area.getHeight() < 12.0f) {
		return;
	}

	// Subtle log-frequency grid lines (100 Hz, 1 kHz, 10 kHz) and 0 dB line
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	for (float gridHz : {100.0f, 1000.0f, 10000.0f}) {
		const float gx = hzToX(gridHz, area);
		g.drawLine(gx, area.getY(), gx, area.getBottom(), 1.0f);
	}
	const float y0Db = dbToY(0.0f, area);
	g.drawLine(area.getX(), y0Db, area.getRight(), y0Db, 1.0f);

	// Optional modulation excursion shading around cutoffs
	if (std::abs(params_.lpfModExcursion01) > 0.01f && params_.lpfMode != FilterMode::OFF) {
		const float x0 = hzToX(freqNormToHz(params_.lpfFreq01), area);
		const float x1 = hzToX(freqNormToHz(params_.lpfFreq01 + params_.lpfModExcursion01), area);
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(0.14f));
		g.fillRect(juce::Rectangle<float>::leftTopRightBottom(std::min(x0, x1), area.getY(),
		                                                      std::max(x0, x1), area.getBottom()));
	}
	if (std::abs(params_.hpfModExcursion01) > 0.01f && params_.hpfMode != FilterMode::OFF) {
		const float x0 = hzToX(freqNormToHz(params_.hpfFreq01), area);
		const float x1 = hzToX(freqNormToHz(params_.hpfFreq01 + params_.hpfModExcursion01), area);
		g.setColour(Theme::colour(Theme::kPadMagenta).withAlpha(0.14f));
		g.fillRect(juce::Rectangle<float>::leftTopRightBottom(std::min(x0, x1), area.getY(),
		                                                      std::max(x0, x1), area.getBottom()));
	}

	constexpr int kNumPts = 96;
	juce::Path curvePath;
	curvePath.preallocateSpace(256);
	juce::Path fillPath;
	fillPath.preallocateSpace(256);

	for (int i = 0; i < kNumPts; ++i) {
		const float norm = static_cast<float>(i) / static_cast<float>(kNumPts - 1);
		const float hz = freqNormToHz(norm);
		const float db = std::clamp(computeMagnitudeDb(params_, hz), kMinDb, kMaxDb);
		const float x = area.getX() + norm * area.getWidth();
		const float y = dbToY(db, area);

		if (i == 0) {
			curvePath.startNewSubPath(x, y);
			fillPath.startNewSubPath(x, area.getBottom());
			fillPath.lineTo(x, y);
		}
		else {
			curvePath.lineTo(x, y);
			fillPath.lineTo(x, y);
		}
	}
	fillPath.lineTo(area.getRight(), area.getBottom());
	fillPath.closeSubPath();

	const bool bothOff = (params_.lpfMode == FilterMode::OFF && params_.hpfMode == FilterMode::OFF);
	const juce::Colour lineCol = bothOff ? Theme::colour(Theme::kTextMuted) : Theme::colour(Theme::kPadCyan);
	g.setColour(lineCol.withAlpha(0.13f));
	g.fillPath(fillPath);
	g.setColour(lineCol);
	g.strokePath(curvePath, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved,
	                                             juce::PathStrokeType::rounded));

	// Draggable glowing handles
	auto drawHandle = [&](juce::Point<float> pt, juce::Colour col, bool active) {
		const float r = active ? 6.0f : 4.8f;
		g.setColour(col.withAlpha(0.28f));
		g.fillEllipse(pt.x - (r + 2.5f), pt.y - (r + 2.5f), (r + 2.5f) * 2.0f, (r + 2.5f) * 2.0f);
		g.setColour(col);
		g.fillEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
		g.setColour(Theme::colour(Theme::kTextBright));
		g.drawEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.3f);
	};

	if (params_.hpfMode != FilterMode::OFF) {
		drawHandle(computeHpfHandlePos(area), Theme::colour(Theme::kPadMagenta),
		           activeHandle_ == DragHandle::Hpf);
	}
	if (params_.lpfMode != FilterMode::OFF) {
		drawHandle(computeLpfHandlePos(area), Theme::colour(Theme::kPadCyan),
		           activeHandle_ == DragHandle::Lpf);
	}
}

void FilterCurveDisplay::mouseDown(const juce::MouseEvent& e) {
	const auto area = plotArea();
	const bool lpfOn = (params_.lpfMode != FilterMode::OFF);
	const bool hpfOn = (params_.hpfMode != FilterMode::OFF);
	if (!lpfOn && !hpfOn) {
		return;
	}

	const auto lpfPt = computeLpfHandlePos(area);
	const auto hpfPt = computeHpfHandlePos(area);
	const float distLpf = lpfOn ? e.position.getDistanceFrom(lpfPt) : 1e9f;
	const float distHpf = hpfOn ? e.position.getDistanceFrom(hpfPt) : 1e9f;

	const DragHandle chosen = (distHpf < distLpf) ? DragHandle::Hpf : DragHandle::Lpf;
	beginDragGesture(chosen);

	const float nextFreq = xToNormFreq(e.position.x, area);
	if (chosen == DragHandle::Hpf) {
		params_.hpfFreq01 = nextFreq;
		if (hpfFreqAttach_ != nullptr) {
			hpfFreqAttach_->setValueAsPartOfGesture(nextFreq);
		}
		if (onHpfFreqChange) {
			onHpfFreqChange(nextFreq);
		}
	}
	else {
		params_.lpfFreq01 = nextFreq;
		if (lpfFreqAttach_ != nullptr) {
			lpfFreqAttach_->setValueAsPartOfGesture(nextFreq);
		}
		if (onLpfFreqChange) {
			onLpfFreqChange(nextFreq);
		}
	}
	repaint();
}

void FilterCurveDisplay::mouseDrag(const juce::MouseEvent& e) {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	const auto area = plotArea();
	const float nextFreq = xToNormFreq(e.position.x, area);
	if (activeHandle_ == DragHandle::Hpf) {
		if (std::abs(params_.hpfFreq01 - nextFreq) > 1e-4f) {
			params_.hpfFreq01 = nextFreq;
			if (hpfFreqAttach_ != nullptr) {
				hpfFreqAttach_->setValueAsPartOfGesture(nextFreq);
			}
			if (onHpfFreqChange) {
				onHpfFreqChange(nextFreq);
			}
			repaint();
		}
	}
	else {
		if (std::abs(params_.lpfFreq01 - nextFreq) > 1e-4f) {
			params_.lpfFreq01 = nextFreq;
			if (lpfFreqAttach_ != nullptr) {
				lpfFreqAttach_->setValueAsPartOfGesture(nextFreq);
			}
			if (onLpfFreqChange) {
				onLpfFreqChange(nextFreq);
			}
			repaint();
		}
	}
}

void FilterCurveDisplay::mouseUp(const juce::MouseEvent& /*e*/) {
	endDragGesture();
	repaint();
}

void FilterCurveDisplay::focusLost(FocusChangeType /*cause*/) {
	endDragGesture();
	repaint();
}

} // namespace deluge::vst::ui
