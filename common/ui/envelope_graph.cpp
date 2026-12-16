#include "common/ui/envelope_graph.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst::ui {

namespace {

[[nodiscard]] bool sameEnvParams(const EnvelopeGraph::Params& a, const EnvelopeGraph::Params& b) noexcept {
	return std::abs(a.attack01 - b.attack01) < 1e-4f
	       && std::abs(a.decay01 - b.decay01) < 1e-4f
	       && std::abs(a.sustain01 - b.sustain01) < 1e-4f
	       && std::abs(a.release01 - b.release01) < 1e-4f
	       && std::abs(a.liveLevel01 - b.liveLevel01) < 1e-3f;
}

} // namespace

EnvelopeGraph::EnvelopeGraph(juce::Colour lineColour) : lineColour_(lineColour) {}

EnvelopeGraph::~EnvelopeGraph() {
	endHandleGesture();
	clearBinding();
}

void EnvelopeGraph::setParams(const Params& params) {
	if (!sameEnvParams(params_, params)) {
		params_ = params;
		repaint();
	}
}

void EnvelopeGraph::setLineColour(juce::Colour col) {
	if (lineColour_ != col) {
		lineColour_ = col;
		repaint();
	}
}

void EnvelopeGraph::bindParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& attackId,
                               const juce::String& decayId, const juce::String& sustainId,
                               const juce::String& releaseId) {
	clearBinding();
	if (auto* p = apvts.getParameter(attackId)) {
		attackAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.attack01 - n) > 1e-4f) {
				    params_.attack01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(decayId)) {
		decayAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.decay01 - n) > 1e-4f) {
				    params_.decay01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(sustainId)) {
		sustainAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.sustain01 - n) > 1e-4f) {
				    params_.sustain01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
	if (auto* p = apvts.getParameter(releaseId)) {
		releaseAttach_ = std::make_unique<juce::ParameterAttachment>(
		    *p,
		    [this](float newVal) {
			    const float n = std::clamp(newVal, 0.0f, 1.0f);
			    if (std::abs(params_.release01 - n) > 1e-4f) {
				    params_.release01 = n;
				    repaint();
			    }
		    },
		    nullptr);
	}
}

void EnvelopeGraph::clearBinding() {
	endHandleGesture();
	attackAttach_.reset();
	decayAttach_.reset();
	sustainAttach_.reset();
	releaseAttach_.reset();
}

EnvelopeGraph::Breakpoints EnvelopeGraph::computeBreakpoints(const Params& params,
                                                             juce::Rectangle<float> bounds) noexcept {
	const auto inner = bounds.reduced(8.0f, 6.0f);
	const float w = std::max(40.0f, inner.getWidth());
	const float h = std::max(16.0f, inner.getHeight());

	const float x0 = inner.getX();
	const float yb = inner.getBottom();
	const float yt = inner.getY();

	const float a = std::clamp(params.attack01, 0.0f, 1.0f);
	const float d = std::clamp(params.decay01, 0.0f, 1.0f);
	const float s = std::clamp(params.sustain01, 0.0f, 1.0f);
	const float r = std::clamp(params.release01, 0.0f, 1.0f);

	// Allocate horizontal segments strictly monotonically across [x0, inner.getRight()]:
	// Attack <= 0.27w, Decay <= 0.27w, Sustain hold >= 0.19w, Release <= 0.27w
	const float segA = a * (w * 0.27f);
	const float segD = d * (w * 0.27f);
	const float segS = w * 0.19f;
	const float segR = r * (w * 0.27f);

	const float ax = x0 + segA;
	const float dx = ax + segD;
	const float sy = yb - s * h;
	const float sx = dx + segS;
	const float rx = std::min(inner.getRight(), sx + segR);

	Breakpoints bp;
	bp.start = {x0, yb};
	bp.attackPeak = {ax, yt};
	bp.decaySustain = {dx, sy};
	bp.sustainEnd = {sx, sy};
	bp.releaseEnd = {rx, yb};
	return bp;
}

juce::Rectangle<float> EnvelopeGraph::plotArea() const noexcept {
	return getLocalBounds().toFloat().reduced(1.0f);
}

void EnvelopeGraph::beginHandleGesture(DragHandle handle) {
	if (activeHandle_ != DragHandle::None) {
		endHandleGesture();
	}
	activeHandle_ = handle;
	switch (handle) {
	case DragHandle::Attack:
		if (attackAttach_ != nullptr) {
			attackAttach_->beginGesture();
			gestureA_ = true;
		}
		break;
	case DragHandle::DecaySustain:
		if (decayAttach_ != nullptr) {
			decayAttach_->beginGesture();
			gestureD_ = true;
		}
		if (sustainAttach_ != nullptr) {
			sustainAttach_->beginGesture();
			gestureS_ = true;
		}
		break;
	case DragHandle::Release:
		if (releaseAttach_ != nullptr) {
			releaseAttach_->beginGesture();
			gestureR_ = true;
		}
		break;
	case DragHandle::None:
		break;
	}
	if (handle != DragHandle::None && onGestureBegin) {
		onGestureBegin();
	}
}

void EnvelopeGraph::endHandleGesture() noexcept {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	if (gestureA_ && attackAttach_ != nullptr) {
		attackAttach_->endGesture();
	}
	if (gestureD_ && decayAttach_ != nullptr) {
		decayAttach_->endGesture();
	}
	if (gestureS_ && sustainAttach_ != nullptr) {
		sustainAttach_->endGesture();
	}
	if (gestureR_ && releaseAttach_ != nullptr) {
		releaseAttach_->endGesture();
	}
	gestureA_ = gestureD_ = gestureS_ = gestureR_ = false;
	activeHandle_ = DragHandle::None;
	if (onGestureEnd) {
		onGestureEnd();
	}
}

void EnvelopeGraph::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto area = plotArea();
	if (area.getWidth() < 24.0f || area.getHeight() < 16.0f) {
		return;
	}

	const Breakpoints bp = computeBreakpoints(params_, area);

	// Subtle sustain reference line
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(bp.decaySustain.x, bp.decaySustain.y, bp.sustainEnd.x, bp.sustainEnd.y, 1.0f);

	// Exponential-style Deluge envelope path (curved attack, exp decay, flat sustain, exp release)
	juce::Path curve;
	curve.preallocateSpace(64);
	curve.startNewSubPath(bp.start);

	// Attack curve (getDecay4 inverted: concave rise like Deluge Envelope::render)
	if (bp.attackPeak.x - bp.start.x > 0.5f) {
		curve.quadraticTo(bp.start.x + (bp.attackPeak.x - bp.start.x) * 0.35f,
		                  bp.attackPeak.y + (bp.start.y - bp.attackPeak.y) * 0.18f,
		                  bp.attackPeak.x, bp.attackPeak.y);
	}
	else {
		curve.lineTo(bp.attackPeak);
	}

	// Decay curve (exp drop toward sustain)
	if (bp.decaySustain.x - bp.attackPeak.x > 0.5f) {
		curve.quadraticTo(bp.attackPeak.x + (bp.decaySustain.x - bp.attackPeak.x) * 0.32f,
		                  bp.decaySustain.y - (bp.decaySustain.y - bp.attackPeak.y) * 0.14f,
		                  bp.decaySustain.x, bp.decaySustain.y);
	}
	else {
		curve.lineTo(bp.decaySustain);
	}

	curve.lineTo(bp.sustainEnd);

	// Release curve (exp drop toward 0)
	if (bp.releaseEnd.x - bp.sustainEnd.x > 0.5f) {
		curve.quadraticTo(bp.sustainEnd.x + (bp.releaseEnd.x - bp.sustainEnd.x) * 0.35f,
		                  bp.releaseEnd.y - (bp.releaseEnd.y - bp.sustainEnd.y) * 0.16f,
		                  bp.releaseEnd.x, bp.releaseEnd.y);
	}
	else {
		curve.lineTo(bp.releaseEnd);
	}

	juce::Path fill(curve);
	fill.lineTo(bp.releaseEnd.x, bp.start.y);
	fill.lineTo(bp.start);
	fill.closeSubPath();

	g.setColour(lineColour_.withAlpha(0.15f));
	g.fillPath(fill);
	g.setColour(lineColour_);
	g.strokePath(curve, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved,
	                                         juce::PathStrokeType::rounded));

	// Live level cursor bar when active
	if (params_.liveLevel01 >= 0.0f) {
		const float lv = std::clamp(params_.liveLevel01, 0.0f, 1.0f);
		const float cy = bp.start.y - lv * (bp.start.y - bp.attackPeak.y);
		g.setColour(Theme::colour(Theme::kPadMint).withAlpha(0.75f));
		g.drawLine(bp.start.x, cy, bp.releaseEnd.x, cy, 1.2f);
	}

	auto drawDot = [&](juce::Point<float> pt, bool active) {
		const float r = active ? 5.2f : 4.0f;
		g.setColour(lineColour_.withAlpha(0.28f));
		g.fillEllipse(pt.x - (r + 2.0f), pt.y - (r + 2.0f), (r + 2.0f) * 2.0f, (r + 2.0f) * 2.0f);
		g.setColour(lineColour_);
		g.fillEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
		g.setColour(Theme::colour(Theme::kTextBright));
		g.drawEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.1f);
	};

	drawDot(bp.attackPeak, activeHandle_ == DragHandle::Attack);
	drawDot(bp.decaySustain, activeHandle_ == DragHandle::DecaySustain);
	drawDot(bp.releaseEnd, activeHandle_ == DragHandle::Release);
}

void EnvelopeGraph::mouseDown(const juce::MouseEvent& e) {
	const auto area = plotArea();
	const Breakpoints bp = computeBreakpoints(params_, area);
	const float da = e.position.getDistanceFrom(bp.attackPeak);
	const float dd = e.position.getDistanceFrom(bp.decaySustain);
	const float dr = e.position.getDistanceFrom(bp.releaseEnd);

	DragHandle chosen = DragHandle::Attack;
	float best = da;
	if (dd < best) {
		best = dd;
		chosen = DragHandle::DecaySustain;
	}
	if (dr < best) {
		chosen = DragHandle::Release;
	}

	beginHandleGesture(chosen);
	mouseDrag(e);
}

void EnvelopeGraph::mouseDrag(const juce::MouseEvent& e) {
	if (activeHandle_ == DragHandle::None) {
		return;
	}
	const auto inner = plotArea().reduced(8.0f, 6.0f);
	const float w = std::max(40.0f, inner.getWidth());
	const float h = std::max(16.0f, inner.getHeight());
	const float segAMax = w * 0.27f;
	const float segDMax = w * 0.27f;
	const float segS = w * 0.19f;
	const float segRMax = w * 0.27f;

	switch (activeHandle_) {
	case DragHandle::Attack: {
		const float nextA = std::clamp((e.position.x - inner.getX()) / segAMax, 0.0f, 1.0f);
		params_.attack01 = nextA;
		if (attackAttach_ != nullptr) {
			attackAttach_->setValueAsPartOfGesture(nextA);
		}
		break;
	}
	case DragHandle::DecaySustain: {
		const float ax = inner.getX() + params_.attack01 * segAMax;
		const float nextD = std::clamp((e.position.x - ax) / segDMax, 0.0f, 1.0f);
		const float nextS = std::clamp((inner.getBottom() - e.position.y) / h, 0.0f, 1.0f);
		params_.decay01 = nextD;
		params_.sustain01 = nextS;
		if (decayAttach_ != nullptr) {
			decayAttach_->setValueAsPartOfGesture(nextD);
		}
		if (sustainAttach_ != nullptr) {
			sustainAttach_->setValueAsPartOfGesture(nextS);
		}
		break;
	}
	case DragHandle::Release: {
		const float sx = inner.getX() + params_.attack01 * segAMax + params_.decay01 * segDMax + segS;
		const float nextR = std::clamp((e.position.x - sx) / segRMax, 0.0f, 1.0f);
		params_.release01 = nextR;
		if (releaseAttach_ != nullptr) {
			releaseAttach_->setValueAsPartOfGesture(nextR);
		}
		break;
	}
	case DragHandle::None:
		break;
	}

	if (onAdsrChanged) {
		onAdsrChanged(params_.attack01, params_.decay01, params_.sustain01, params_.release01);
	}
	repaint();
}

void EnvelopeGraph::mouseUp(const juce::MouseEvent& /*e*/) {
	endHandleGesture();
	repaint();
}

void EnvelopeGraph::focusLost(FocusChangeType /*cause*/) {
	endHandleGesture();
	repaint();
}

} // namespace deluge::vst::ui
