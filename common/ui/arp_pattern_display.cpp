#include "common/ui/arp_pattern_display.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst::ui {

namespace {

constexpr const char* arpNoteModeLabel(ArpNoteMode mode) noexcept {
	switch (mode) {
	case ArpNoteMode::UP:
		return "UP";
	case ArpNoteMode::DOWN:
		return "DOWN";
	case ArpNoteMode::UP_DOWN:
		return "UP/DOWN";
	case ArpNoteMode::RANDOM:
		return "RANDOM";
	case ArpNoteMode::WALK1:
		return "WALK 1";
	case ArpNoteMode::WALK2:
		return "WALK 2";
	case ArpNoteMode::WALK3:
		return "WALK 3";
	case ArpNoteMode::AS_PLAYED:
		return "AS PLAYED";
	case ArpNoteMode::PATTERN:
		return "PATTERN";
	}
	return "UP";
}

[[nodiscard]] bool sameArpParams(const ArpPatternDisplay::Params& a,
                                   const ArpPatternDisplay::Params& b) noexcept {
	return a.notePattern == b.notePattern && a.sequenceLength == b.sequenceLength && a.octaves == b.octaves
	       && std::abs(a.gate01 - b.gate01) < 1e-4f && a.noteMode == b.noteMode
	       && a.activeStepIndex == b.activeStepIndex;
}

} // namespace

ArpPatternDisplay::ArpPatternDisplay() = default;

void ArpPatternDisplay::setParams(const Params& params) {
	Params normalized = params;
	normalized.sequenceLength = std::clamp(normalized.sequenceLength, 0, 50);
	normalized.octaves = std::clamp(normalized.octaves, 1, 8);
	normalized.gate01 = std::clamp(normalized.gate01, 0.0f, 1.0f);
	normalized.activeStepIndex = (normalized.activeStepIndex < 0)
	                                 ? -1
	                                 : std::clamp(normalized.activeStepIndex, 0, kNumSteps - 1);
	for (auto& v : normalized.notePattern) {
		v = static_cast<int8_t>(std::clamp<int>(v, 0, kMaxPatternValue));
	}
	if (!sameArpParams(params_, normalized)) {
		params_ = normalized;
		repaint();
	}
}

void ArpPatternDisplay::setNotePattern(const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>& pattern) {
	Params next = params_;
	next.notePattern = pattern;
	setParams(next);
}

void ArpPatternDisplay::setActiveStepIndex(int stepIndex) {
	const int clamped = (stepIndex < 0) ? -1 : std::clamp(stepIndex, 0, kNumSteps - 1);
	if (params_.activeStepIndex != clamped) {
		params_.activeStepIndex = clamped;
		repaint();
	}
}

int ArpPatternDisplay::effectiveSequenceSteps(int sequenceLength0To50) noexcept {
	const int clamped = std::clamp(sequenceLength0To50, 0, 50);
	return (clamped > 0) ? std::min(clamped, kNumSteps) : kNumSteps;
}

juce::Rectangle<float> ArpPatternDisplay::gridArea() const noexcept {
	auto r = getLocalBounds().toFloat().reduced(6.0f, 4.0f);
	r.removeFromTop(16.0f);    // header banner
	r.removeFromBottom(14.0f); // step numbers
	return r;
}

int ArpPatternDisplay::hitTestStep(juce::Point<float> pos) const noexcept {
	const auto area = gridArea();
	if (!area.contains(pos) || area.getWidth() < 16.0f) {
		return -1;
	}
	const float relX = pos.x - area.getX();
	const int idx = static_cast<int>((relX / area.getWidth()) * static_cast<float>(kNumSteps));
	return std::clamp(idx, 0, kNumSteps - 1);
}

void ArpPatternDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto hdr = outer.reduced(6.0f, 3.0f).withHeight(15.0f);
	const int activeLen = effectiveSequenceSteps(params_.sequenceLength);
	const juce::String lenText = (params_.sequenceLength > 0)
	                                 ? (juce::String(params_.sequenceLength) + " STEPS")
	                                 : "0 (FREE)";
	const juce::String title = juce::String("PATTERN: ") + arpNoteModeLabel(params_.noteMode)
	                           + "  |  " + juce::String(params_.octaves) + " OCT  |  " + lenText
	                           + "  |  GATE " + juce::String(static_cast<int>(std::lround(params_.gate01 * 100.0f)))
	                           + "%";
	g.setColour(Theme::colour(Theme::kGoldHighlight));
	g.setFont(Theme::makeFont(9.0f, true, true));
	g.drawText(title, hdr, juce::Justification::centredLeft, true);

	const auto area = gridArea();
	if (area.getWidth() < 32.0f || area.getHeight() < 16.0f) {
		return;
	}

	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(area.getX(), area.getBottom(), area.getRight(), area.getBottom(), 1.0f);

	const float stepW = area.getWidth() / static_cast<float>(kNumSteps);
	const float maxBarW = std::max(4.0f, stepW - 4.0f);
	const float barW = std::clamp(maxBarW * (0.35f + 0.65f * params_.gate01), 4.0f, maxBarW);

	for (int i = 0; i < kNumSteps; ++i) {
		const bool inSeq = (i < activeLen);
		const bool isLiveStep = (i == params_.activeStepIndex);
		const int patVal = std::clamp<int>(params_.notePattern[static_cast<std::size_t>(i)], 0, kMaxPatternValue);

		float level01 = 0.25f;
		if (params_.noteMode == ArpNoteMode::PATTERN) {
			level01 = static_cast<float>(patVal + 1) / static_cast<float>(kMaxPatternValue + 1);
		}
		else {
			const int span = std::max(2, params_.octaves + 2);
			int seqIdx = i;
			switch (params_.noteMode) {
			case ArpNoteMode::DOWN:
				seqIdx = (kNumSteps - 1) - i;
				break;
			case ArpNoteMode::UP_DOWN:
				seqIdx = (i < 8) ? i : (15 - i);
				break;
			case ArpNoteMode::RANDOM:
			case ArpNoteMode::WALK1:
			case ArpNoteMode::WALK2:
			case ArpNoteMode::WALK3:
				seqIdx = (i * 5 + patVal) % span;
				break;
			case ArpNoteMode::UP:
			case ArpNoteMode::AS_PLAYED:
			case ArpNoteMode::PATTERN:
				break;
			}
			level01 = static_cast<float>((seqIdx % span) + 1) / static_cast<float>(span);
		}

		const float barH = std::max(8.0f, level01 * (area.getHeight() - 4.0f));
		const float bx = area.getX() + static_cast<float>(i) * stepW + 2.0f;
		const float by = area.getBottom() - barH;
		const juce::Rectangle<float> barRect(bx, by, barW, barH);

		juce::Colour barCol = isLiveStep ? Theme::colour(Theme::kPadMint)
		                    : ((i % 4 == 0) ? Theme::colour(Theme::kPadAmber) : Theme::colour(Theme::kPadCyan));
		const float alpha = !inSeq ? 0.18f : (isLiveStep ? 0.98f : 0.78f);

		g.setColour(barCol.withAlpha(alpha));
		g.fillRoundedRectangle(barRect, 2.5f);
		if (isLiveStep) {
			g.setColour(Theme::colour(Theme::kTextBright));
			g.drawRoundedRectangle(barRect, 2.5f, 1.3f);
		}

		const juce::Rectangle<float> numRect(area.getX() + static_cast<float>(i) * stepW, area.getBottom() + 1.0f,
		                                     stepW, 13.0f);
		g.setColour(inSeq ? Theme::colour(Theme::kTextSecondary) : Theme::colour(Theme::kTextMuted).withAlpha(0.4f));
		g.setFont(Theme::makeFont(8.5f, isLiveStep, true));
		const int shownVal = (params_.noteMode == ArpNoteMode::PATTERN) ? (patVal + 1) : (i + 1);
		g.drawText(juce::String(shownVal), numRect, juce::Justification::centred, false);
	}
}

void ArpPatternDisplay::applyStepEditAt(int stepIndex, float y, bool incrementOnClick) {
	if (stepIndex < 0 || stepIndex >= kNumSteps) {
		return;
	}
	const auto area = gridArea();
	int8_t nextVal = params_.notePattern[static_cast<std::size_t>(stepIndex)];
	if (incrementOnClick) {
		nextVal = static_cast<int8_t>((nextVal + 1) % (kMaxPatternValue + 1));
	}
	else {
		const float normY = std::clamp((area.getBottom() - y) / std::max(1.0f, area.getHeight()), 0.0f, 1.0f);
		nextVal = static_cast<int8_t>(std::clamp<int>(
		    static_cast<int>(std::lround(normY * static_cast<float>(kMaxPatternValue))), 0, kMaxPatternValue));
	}

	if (params_.notePattern[static_cast<std::size_t>(stepIndex)] != nextVal) {
		params_.notePattern[static_cast<std::size_t>(stepIndex)] = nextVal;
		repaint();
		if (onPatternChanged) {
			onPatternChanged(params_.notePattern);
		}
	}
}

void ArpPatternDisplay::mouseDown(const juce::MouseEvent& e) {
	dragStep_ = hitTestStep(e.position);
	dragged_ = false;
}

void ArpPatternDisplay::mouseDrag(const juce::MouseEvent& e) {
	if (dragStep_ < 0 && e.getDistanceFromDragStart() < 3) {
		return;
	}
	dragged_ = true;
	const int hit = hitTestStep(e.position);
	const int step = (hit >= 0) ? hit : dragStep_;
	applyStepEditAt(step, e.position.y, false);
}

void ArpPatternDisplay::mouseUp(const juce::MouseEvent& e) {
	if (!dragged_ && dragStep_ >= 0) {
		applyStepEditAt(dragStep_, e.position.y, true);
	}
	dragStep_ = -1;
	dragged_ = false;
}

} // namespace deluge::vst::ui
