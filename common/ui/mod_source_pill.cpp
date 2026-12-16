#include "common/ui/mod_source_pill.h"
#include "common/ui/deluge_knob.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst::ui {

ModSourcePill::ModSourcePill(PatchSource source, juce::String labelOverride)
    : source_(source),
      label_(labelOverride.isNotEmpty() ? std::move(labelOverride) : juce::String(Theme::pillNameForPatchSource(source))) {
	setMouseCursor(juce::MouseCursor::DraggingHandCursor);
}

void ModSourcePill::setSource(PatchSource source, const juce::String& labelOverride) {
	const juce::String nextLabel =
	    labelOverride.isNotEmpty() ? labelOverride : juce::String(Theme::pillNameForPatchSource(source));
	if (source_ != source || label_ != nextLabel) {
		source_ = source;
		label_ = nextLabel;
		repaint();
	}
}

void ModSourcePill::setCableCount(int count) {
	const int clamped = std::max(0, count);
	if (cableCount_ != clamped) {
		cableCount_ = clamped;
		repaint();
	}
}

void ModSourcePill::setActivityLevel(float level01) {
	const float clamped = std::clamp(level01, 0.0f, 1.0f);
	if (std::abs(activityLevel_ - clamped) > 0.02f) {
		activityLevel_ = clamped;
		repaint();
	}
}

void ModSourcePill::setSelected(bool selected) {
	if (selected_ != selected) {
		selected_ = selected;
		repaint();
	}
}

void ModSourcePill::paint(juce::Graphics& g) {
	const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
	const juce::Colour srcCol = Theme::colourForPatchSource(source_);
	const bool active = selected_ || cableCount_ > 0;

	g.setColour(active ? srcCol.withAlpha(0.16f) : Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(bounds, 4.0f);

	g.setColour(selected_ ? srcCol.brighter(0.25f) : (active ? srcCol : srcCol.withAlpha(0.55f)));
	g.drawRoundedRectangle(bounds, 4.0f, selected_ ? 1.5f : 1.0f);

	// Bottom live activity meter strip
	if (activityLevel_ > 0.01f && bounds.getWidth() > 8.0f) {
		const float barW = (bounds.getWidth() - 6.0f) * activityLevel_;
		g.setColour(srcCol.withAlpha(0.75f));
		g.fillRoundedRectangle(bounds.getX() + 3.0f, bounds.getBottom() - 3.0f, barW, 1.8f, 0.9f);
	}

	auto inner = bounds.reduced(5.0f, 2.0f);

	// Crosshair drag handle icon on left
	auto crossArea = inner.removeFromLeft(11.0f);
	const float cx = crossArea.getCentreX();
	const float cy = crossArea.getCentreY();
	g.setColour(srcCol);
	g.drawLine(cx - 3.5f, cy, cx + 3.5f, cy, 1.4f);
	g.drawLine(cx, cy - 3.5f, cx, cy + 3.5f, 1.4f);
	g.drawEllipse(cx - 2.2f, cy - 2.2f, 4.4f, 4.4f, 0.9f);

	inner.removeFromLeft(3.0f);

	// Cable count badge on right when > 0
	if (cableCount_ > 0 && inner.getWidth() > 26.0f) {
		auto badgeRect = inner.removeFromRight(14.0f).withSizeKeepingCentre(13.0f, 12.0f);
		g.setColour(srcCol);
		g.fillRoundedRectangle(badgeRect, 3.0f);
		g.setColour(Theme::colour(0xff0A0D12u));
		g.setFont(Theme::makeFont(8.5f, true, true));
		g.drawText(juce::String(cableCount_), badgeRect, juce::Justification::centred, false);
		inner.removeFromRight(2.0f);
	}

	g.setColour(Theme::colour(Theme::kTextPrimary));
	g.setFont(Theme::makeFont(10.0f, true, true));
	g.drawText(label_, inner, juce::Justification::centredLeft, true);
}

void ModSourcePill::mouseDown(const juce::MouseEvent& /*e*/) {
	dragStarted_ = false;
}

void ModSourcePill::mouseDrag(const juce::MouseEvent& e) {
	if (!dragStarted_ && source_ != PatchSource::NONE && e.getDistanceFromDragStart() >= 3) {
		if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this)) {
			dragStarted_ = true;
			const juce::String payload =
			    juce::String(kModSourceDragPrefix) + juce::String(util::to_underlying(source_));
			container->startDragging(payload, this);
		}
	}
}

void ModSourcePill::mouseUp(const juce::MouseEvent& e) {
	if (!dragStarted_ && getLocalBounds().contains(e.getPosition())) {
		if (onClicked) {
			onClicked(source_);
		}
	}
	dragStarted_ = false;
}

} // namespace deluge::vst::ui
