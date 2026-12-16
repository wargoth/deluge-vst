#include "common/ui/dx7_algo_scope.h"
#include "common/ui/deluge_theme.h"
#include "dsp/dx/fm_core.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::vst::ui {

namespace {

constexpr const char* engineModeLabel(Dx7AlgoScope::EngineMode mode) noexcept {
	switch (mode) {
	case Dx7AlgoScope::EngineMode::Auto:
		return "AUTO";
	case Dx7AlgoScope::EngineMode::Modern:
		return "MODERN";
	case Dx7AlgoScope::EngineMode::MkI:
		return "MKI";
	}
	return "AUTO";
}

} // namespace

Dx7AlgoScope::Dx7AlgoScope() = default;

void Dx7AlgoScope::setAlgorithm(int algoNumber1To32) {
	const int idx = std::clamp(algoNumber1To32 - 1, 0, 31);
	if (algoIndex_ != idx) {
		algoIndex_ = idx;
		repaint();
	}
}

void Dx7AlgoScope::setFeedback(int feedback0To7) {
	const int fb = std::clamp(feedback0To7, 0, 7);
	if (feedback_ != fb) {
		feedback_ = fb;
		repaint();
	}
}

void Dx7AlgoScope::setOpMask(uint8_t mask6Bits) {
	const uint8_t masked = static_cast<uint8_t>(mask6Bits & 0x3Fu);
	if (opMask_ != masked) {
		opMask_ = masked;
		repaint();
	}
}

void Dx7AlgoScope::setOpEnabled(int op1To6, bool enabled) {
	const int bit = std::clamp(op1To6 - 1, 0, 5);
	const uint8_t next = enabled ? static_cast<uint8_t>(opMask_ | (1u << bit))
	                             : static_cast<uint8_t>(opMask_ & ~(1u << bit));
	setOpMask(next);
}

bool Dx7AlgoScope::isOpEnabled(int op1To6) const noexcept {
	const int bit = std::clamp(op1To6 - 1, 0, 5);
	return (opMask_ & (1u << bit)) != 0u;
}

void Dx7AlgoScope::setEngineMode(EngineMode mode) {
	if (engineMode_ != mode) {
		engineMode_ = mode;
		repaint();
	}
}

void Dx7AlgoScope::setFmModeOverride(bool overrideActive) {
	if (fmModeOverride_ != overrideActive) {
		fmModeOverride_ = overrideActive;
		repaint();
	}
}

Dx7AlgoScope::AlgorithmLayout Dx7AlgoScope::computeAlgorithmLayout(int algoIndex0To31,
                                                                   juce::Rectangle<float> bounds) {
	AlgorithmLayout layout;
	layout.algorithmIndex = std::clamp(algoIndex0To31, 0, 31);
	const FmAlgorithm& alg = FmCore::algorithms[layout.algorithmIndex];

	// FmCore::algorithms executes ops[0..5] in reverse DX7 order:
	// ops[0] = OP6, ops[1] = OP5, ops[2] = OP4, ops[3] = OP3, ops[4] = OP2, ops[5] = OP1.
	// Note: outbus == 0 -> audio output (carrier); outbus == 1 or 2 -> internal modulation bus 1 or 2.
	std::array<std::vector<int>, 3> busWriters;   // bus -> op indices 0..5 currently contributing
	std::array<std::vector<int>, 6> children;     // modulator op index -> list of target op indices
	std::array<bool, 6> isCarrier{};

	for (int i = 0; i < 6; ++i) {
		const int flags = alg.ops[i];
		const int inbus = (flags >> 4) & 3;
		const int outbus = flags & 3;
		const bool add = (flags & OUT_BUS_ADD) != 0;

		isCarrier[static_cast<std::size_t>(i)] = (outbus == 0);

		if (inbus > 0) {
			for (int src : busWriters[static_cast<std::size_t>(inbus)]) {
				children[static_cast<std::size_t>(src)].push_back(i);
				// Add edge in 1-based DX7 operator numbering (OP1..OP6)
				layout.edges.push_back({6 - src, 6 - i});
			}
		}

		if (outbus > 0) {
			if (!add) {
				busWriters[static_cast<std::size_t>(outbus)].clear();
			}
			busWriters[static_cast<std::size_t>(outbus)].push_back(i);
		}
	}

	// Compute topological depth (row from bottom: carriers at row 0, modulators above).
	// Iterate in reverse topological order (5 down to 0 -> OP1 down to OP6) and repeat
	// until convergence because feedback/cross-bus edges can reference higher-indexed ops.
	std::array<int, 6> depthFromCarrier{};
	for (int pass = 0; pass < 6; ++pass) {
		for (int i = 5; i >= 0; --i) {
			if (isCarrier[static_cast<std::size_t>(i)]) {
				depthFromCarrier[static_cast<std::size_t>(i)] = 0;
			}
			else {
				int best = 1;
				for (int dst : children[static_cast<std::size_t>(i)]) {
					best = std::max(best, depthFromCarrier[static_cast<std::size_t>(dst)] + 1);
				}
				depthFromCarrier[static_cast<std::size_t>(i)] = best;
			}
		}
	}

	int maxDepth = 0;
	for (int d : depthFromCarrier) {
		maxDepth = std::max(maxDepth, d);
	}

	// Group operators into rows (0 = top-most modulator row, maxDepth = carrier row).
	std::array<std::vector<int>, 6> rowBuckets;
	for (int i = 5; i >= 0; --i) { // OP1..OP6 left-to-right natural order
		const int row = maxDepth - depthFromCarrier[static_cast<std::size_t>(i)];
		rowBuckets[static_cast<std::size_t>(std::clamp(row, 0, 5))].push_back(i);
	}

	const int numRows = maxDepth + 1;
	int maxCols = 1;
	for (int r = 0; r < numRows; ++r) {
		maxCols = std::max(maxCols, static_cast<int>(rowBuckets[static_cast<std::size_t>(r)].size()));
	}

	const auto inner = bounds.reduced(6.0f, 4.0f);
	const float availW = std::max(24.0f, inner.getWidth());
	const float availH = std::max(24.0f, inner.getHeight());

	const float gapX = std::max(3.0f, std::min(10.0f, availW * 0.03f));
	const float gapY = std::max(2.0f, std::min(6.0f, availH * 0.04f));

	const float boxW = std::clamp((availW - gapX * static_cast<float>(std::max(1, maxCols - 1)))
	                                  / static_cast<float>(maxCols),
	                              14.0f, 32.0f);
	const float boxH = std::clamp((availH - gapY * static_cast<float>(std::max(1, numRows - 1)))
	                                  / static_cast<float>(numRows),
	                              8.0f, 18.0f);

	const float totalH = static_cast<float>(numRows) * boxH + static_cast<float>(numRows - 1) * gapY;
	const float startY = inner.getY() + std::max(0.0f, (availH - totalH) * 0.5f);

	for (int r = 0; r < numRows; ++r) {
		const auto& bucket = rowBuckets[static_cast<std::size_t>(r)];
		const int count = static_cast<int>(bucket.size());
		const float rowW = static_cast<float>(count) * boxW + static_cast<float>(std::max(0, count - 1)) * gapX;
		const float startX = inner.getX() + std::max(0.0f, (availW - rowW) * 0.5f);
		const float y = startY + static_cast<float>(r) * (boxH + gapY);

		for (int c = 0; c < count; ++c) {
			const int i = bucket[static_cast<std::size_t>(c)];
			const int opNum = 6 - i; // 1..6
			const float x = startX + static_cast<float>(c) * (boxW + gapX);
			const int flags = alg.ops[i];

			OpBox box;
			box.opNumber = opNum;
			box.rect = juce::Rectangle<float>(x, y, boxW, boxH).getIntersection(bounds);
			box.isCarrier = isCarrier[static_cast<std::size_t>(i)];
			box.hasFeedbackIn = (flags & FB_IN) != 0;
			box.hasFeedbackOut = (flags & FB_OUT) != 0;
			box.column = c;
			box.row = r;

			if (box.hasFeedbackOut) {
				layout.feedbackOp = opNum;
			}
			layout.ops[static_cast<std::size_t>(opNum - 1)] = box;
		}
	}

	return layout;
}

juce::Rectangle<float> Dx7AlgoScope::diagramArea() const noexcept {
	const auto outer = getLocalBounds().toFloat().reduced(2.0f);
	auto r = outer;
	r.removeFromTop(20.0f);    // header badges (ALG, FB, ENG)
	r.removeFromBottom(20.0f); // OP1..OP6 interactive toggle strip
	return r;
}

juce::Rectangle<float> Dx7AlgoScope::feedbackBadgeRect() const noexcept {
	const auto outer = getLocalBounds().toFloat().reduced(4.0f);
	return juce::Rectangle<float>(outer.getCentreX() - 24.0f, outer.getY(), 46.0f, 16.0f);
}

juce::Rectangle<float> Dx7AlgoScope::engineBadgeRect() const noexcept {
	const auto outer = getLocalBounds().toFloat().reduced(4.0f);
	return juce::Rectangle<float>(outer.getRight() - 54.0f, outer.getY(), 54.0f, 16.0f);
}

std::array<juce::Rectangle<float>, 6> Dx7AlgoScope::opToggleRects() const noexcept {
	std::array<juce::Rectangle<float>, 6> rects{};
	const auto outer = getLocalBounds().toFloat().reduced(4.0f);
	const float y = outer.getBottom() - 16.0f;
	const float gap = 2.0f;
	const float cellW = std::max(14.0f, (outer.getWidth() - gap * 5.0f) / 6.0f);
	for (std::size_t i = 0; i < 6; ++i) {
		rects[i] = juce::Rectangle<float>(outer.getX() + static_cast<float>(i) * (cellW + gap), y, cellW, 15.0f);
	}
	return rects;
}

void Dx7AlgoScope::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(fmModeOverride_ ? Theme::colour(Theme::kPadAmber).withAlpha(0.75f)
	                            : Theme::colour(Theme::kPadAmber).withAlpha(0.45f));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	// Top bar: ALG #N | FB:N | Engine Mode
	const auto hdr = outer.reduced(4.0f, 3.0f).withHeight(16.0f);
	g.setColour(Theme::colour(Theme::kGoldHighlight));
	g.setFont(Theme::makeFont(9.5f, true, true));
	g.drawText("ALG #" + juce::String(algoIndex_ + 1), hdr.withWidth(60.0f), juce::Justification::centredLeft, false);

	const auto fbRect = feedbackBadgeRect();
	g.setColour(Theme::colour(Theme::kBgWell));
	g.fillRoundedRectangle(fbRect, 3.0f);
	g.setColour(Theme::colour(Theme::kPadMagenta).withAlpha(0.7f));
	g.drawRoundedRectangle(fbRect, 3.0f, 1.0f);
	g.setColour(Theme::colour(Theme::kPadAmber));
	g.setFont(Theme::makeFont(8.5f, true, true));
	g.drawText("FB:" + juce::String(feedback_), fbRect, juce::Justification::centred, false);

	const auto engRect = engineBadgeRect();
	g.setColour(Theme::colour(Theme::kBgWell));
	g.fillRoundedRectangle(engRect, 3.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(engRect, 3.0f, 1.0f);
	g.setColour(Theme::colour(Theme::kTextSecondary));
	g.drawText(engineModeLabel(engineMode_), engRect, juce::Justification::centred, false);

	// Algorithm routing diagram
	const auto area = diagramArea();
	const AlgorithmLayout layout = computeAlgorithmLayout(algoIndex_, area);

	// Edges
	g.setColour(Theme::colour(Theme::kSilkBracket));
	for (const auto& edge : layout.edges) {
		const auto& fromBox = layout.ops[static_cast<std::size_t>(edge.fromOp - 1)].rect;
		const auto& toBox = layout.ops[static_cast<std::size_t>(edge.toOp - 1)].rect;
		if (!fromBox.isEmpty() && !toBox.isEmpty()) {
			g.drawLine(fromBox.getCentreX(), fromBox.getBottom(), toBox.getCentreX(), toBox.getY(), 1.3f);
		}
	}

	// Feedback routing: self-loop on single operator or multi-op loop from FB_OUT back to FB_IN
	{
		const OpBox* fbInBox = nullptr;
		const OpBox* fbOutBox = nullptr;
		for (const auto& box : layout.ops) {
			if (box.hasFeedbackOut && box.hasFeedbackIn) {
				fbInBox = &box;
				if (fbOutBox == nullptr) {
					fbOutBox = &box;
				}
			}
			else {
				if (box.hasFeedbackIn && fbInBox == nullptr) {
					fbInBox = &box;
				}
				if (box.hasFeedbackOut) {
					fbOutBox = &box;
				}
			}
		}
		if (fbOutBox != nullptr && fbInBox != nullptr && !fbOutBox->rect.isEmpty() && !fbInBox->rect.isEmpty()) {
			const bool fbEnabled = isOpEnabled(fbOutBox->opNumber) && isOpEnabled(fbInBox->opNumber);
			g.setColour(Theme::colour(Theme::kPadMagenta).withAlpha(fbEnabled ? 0.9f : 0.35f));
			juce::Path fbArc;
			fbArc.preallocateSpace(32);
			if (fbOutBox->opNumber == fbInBox->opNumber) {
				const float rx = fbOutBox->rect.getRight();
				const float ry = fbOutBox->rect.getCentreY();
				fbArc.startNewSubPath(rx, fbOutBox->rect.getY() + 2.0f);
				fbArc.cubicTo(rx + 8.0f, ry - 6.0f, rx + 8.0f, ry + 6.0f, rx, fbOutBox->rect.getBottom() - 2.0f);
			}
			else {
				const float outRx = fbOutBox->rect.getRight();
				const float outCy = fbOutBox->rect.getCentreY();
				const float inRx = fbInBox->rect.getRight();
				const float inCy = fbInBox->rect.getCentreY();
				const float loopX = std::max(outRx, inRx) + 10.0f;
				fbArc.startNewSubPath(outRx, outCy);
				fbArc.cubicTo(loopX, outCy, loopX, inCy, inRx, inCy);
			}
			g.strokePath(fbArc, juce::PathStrokeType(1.2f));
		}
	}

	// Operator boxes
	for (const auto& box : layout.ops) {
		if (box.rect.isEmpty()) {
			continue;
		}
		const bool enabled = isOpEnabled(box.opNumber);
		const juce::Colour stroke = !enabled ? Theme::colour(Theme::kTextMuted).withAlpha(0.45f)
		                                     : (box.isCarrier ? Theme::colour(Theme::kPadCyan)
		                                                      : Theme::colour(Theme::kPadAmber));
		const juce::Colour fill = !enabled ? Theme::colour(Theme::kBgChassis)
		                                   : stroke.withAlpha(0.18f);

		g.setColour(fill);
		g.fillRoundedRectangle(box.rect, 2.5f);
		g.setColour(stroke);
		g.drawRoundedRectangle(box.rect, 2.5f, 1.2f);

		g.setColour(enabled ? Theme::colour(Theme::kTextPrimary) : Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(std::clamp(box.rect.getHeight() * 0.72f, 7.0f, 9.0f), true, true));
		g.drawText(juce::String(box.opNumber), box.rect, juce::Justification::centred, false);
	}

	// Interactive OP1..OP6 toggle strip at bottom
	const auto toggleRects = opToggleRects();
	for (int i = 0; i < 6; ++i) {
		const int opNum = i + 1;
		const bool enabled = isOpEnabled(opNum);
		const bool isCar = layout.ops[static_cast<std::size_t>(i)].isCarrier;
		const auto& r = toggleRects[static_cast<std::size_t>(i)];
		const juce::Colour accent = isCar ? Theme::colour(Theme::kPadCyan) : Theme::colour(Theme::kPadAmber);

		g.setColour(enabled ? accent.withAlpha(0.18f) : Theme::colour(Theme::kBgChassis));
		g.fillRoundedRectangle(r, 2.5f);
		g.setColour(enabled ? accent : Theme::colour(Theme::kSilkSubtle));
		g.drawRoundedRectangle(r, 2.5f, 1.0f);
		g.setColour(enabled ? Theme::colour(Theme::kTextPrimary) : Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(8.0f, true, true));
		g.drawText("OP" + juce::String(opNum), r, juce::Justification::centred, false);
	}

	// FM-mode override badge when SynthMode::FM overrides OscType::DX7
	if (fmModeOverride_) {
		const auto badge = outer.reduced(6.0f).withHeight(18.0f).withY(outer.getCentreY() - 9.0f);
		g.setColour(Theme::colour(0xff261808u).withAlpha(0.92f));
		g.fillRoundedRectangle(badge, 3.0f);
		g.setColour(Theme::colour(Theme::kPadAmber));
		g.drawRoundedRectangle(badge, 3.0f, 1.0f);
		g.setColour(Theme::colour(0xffFFD06Bu));
		g.setFont(Theme::makeFont(8.0f, true, true));
		g.drawText("FM MODE OVERRIDES OscType::DX7 -> 2-Mod/2-Car FM", badge.reduced(3.0f, 0.0f),
		           juce::Justification::centred, true);
	}
}

void Dx7AlgoScope::mouseDown(const juce::MouseEvent& e) {
	if (feedbackBadgeRect().contains(e.position)) {
		setFeedback((feedback_ + 1) % 8);
		if (onFeedbackChanged) {
			onFeedbackChanged(feedback_);
		}
		return;
	}
	if (engineBadgeRect().contains(e.position)) {
		const int next = (static_cast<int>(engineMode_) + 1) % 3;
		setEngineMode(static_cast<EngineMode>(next));
		if (onEngineModeChanged) {
			onEngineModeChanged(engineMode_);
		}
		return;
	}
	const auto toggleRects = opToggleRects();
	for (int i = 0; i < 6; ++i) {
		if (toggleRects[static_cast<std::size_t>(i)].contains(e.position)) {
			const int opNum = i + 1;
			setOpEnabled(opNum, !isOpEnabled(opNum));
			if (onOpMaskChanged) {
				onOpMaskChanged(opMask_);
			}
			return;
		}
	}
	// Also allow clicking the diagram operator box directly
	const auto layout = computeAlgorithmLayout(algoIndex_, diagramArea());
	for (const auto& box : layout.ops) {
		if (box.rect.contains(e.position)) {
			setOpEnabled(box.opNumber, !isOpEnabled(box.opNumber));
			if (onOpMaskChanged) {
				onOpMaskChanged(opMask_);
			}
			return;
		}
	}
}

} // namespace deluge::vst::ui
