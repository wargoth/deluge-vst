#include "common/ui/deluge_knob.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace deluge::vst::ui {

namespace {
constexpr float kRotaryStartRad = -juce::MathConstants<float>::pi * 0.75f;
constexpr float kRotaryEndRad = juce::MathConstants<float>::pi * 0.75f;
} // namespace

DelugeKnob::DelugeKnob(juce::String labelText, bool bipolar)
    : labelText_(std::move(labelText)), bipolar_(bipolar) {
	slider_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
	slider_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 14);
	slider_.setRotaryParameters(kRotaryStartRad, kRotaryEndRad, true);
	slider_.setNumDecimalPlacesToDisplay(2);
	slider_.setColour(juce::Slider::textBoxTextColourId, Theme::colour(Theme::kTextPrimary));
	slider_.setColour(juce::Slider::textBoxBackgroundColourId, Theme::colour(Theme::kBgScope));
	slider_.setColour(juce::Slider::textBoxOutlineColourId, Theme::colour(Theme::kSilkSubtle));
	if (bipolar_) {
		slider_.setDoubleClickReturnValue(true, 0.5);
	}
	addAndMakeVisible(slider_);
}

DelugeKnob::~DelugeKnob() {
	clearBinding();
}

void DelugeKnob::endActiveSliderGesture() noexcept {
	if (slider_.isMouseButtonDown()) {
		slider_.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),
		                                 slider_.getLocalPoint(this, juce::Point<float>()),
		                                 juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
		                                 &slider_, &slider_, juce::Time::getCurrentTime(),
		                                 juce::Point<float>(), juce::Time::getCurrentTime(), 1, false));
	}
}

void DelugeKnob::clearBinding() {
	endActiveSliderGesture();
	attachment_.reset();
	boundParamId_.clear();
}

void DelugeKnob::bindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId) {
	rebindParameter(apvts, paramId, {}, bipolar_);
}

void DelugeKnob::rebindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& newParamId,
                                 const juce::String& newLabel, bool bipolar) {
	// Strictly: end active gesture & reset attachment -> update metadata -> re-attach.
	clearBinding();
	bipolar_ = bipolar;
	if (newLabel.isNotEmpty()) {
		labelText_ = newLabel;
	}
	boundParamId_ = newParamId;
	if (apvts.getParameter(newParamId) != nullptr) {
		attachment_ =
		    std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, newParamId, slider_);
	}
	const int decimals = (slider_.getInterval() >= 1.0 - 1e-6) ? 0 : 2;
	slider_.setNumDecimalPlacesToDisplay(decimals);
	slider_.textFromValueFunction = [decimals](double v) {
		if (decimals == 0) {
			return juce::String(static_cast<long long>(std::llround(v)));
		}
		const double rounded = std::round(v * 100.0) / 100.0;
		const double clean = (std::abs(rounded) < 0.005) ? 0.0 : rounded;
		return juce::String(clean, 2);
	};
	slider_.updateText();
	if (bipolar_ && slider_.getMinimum() >= 0.0 && slider_.getMaximum() <= 1.0) {
		slider_.setDoubleClickReturnValue(true, 0.5);
	}
	else if (bipolar_ && slider_.getMinimum() < 0.0 && slider_.getMaximum() > 0.0) {
		slider_.setDoubleClickReturnValue(true, 0.0);
	}
	else {
		slider_.setDoubleClickReturnValue(false, 0.0);
	}
	resized();
	repaint();
}

void DelugeKnob::setLabelText(const juce::String& text) {
	if (labelText_ != text) {
		labelText_ = text;
		repaint();
	}
}

void DelugeKnob::setDimmedUnavailable(bool dimmed, const juce::String& reason) {
	if (dimmedUnavailable_ != dimmed || unavailableReason_ != reason) {
		dimmedUnavailable_ = dimmed;
		unavailableReason_ = reason;
		slider_.setEnabled(!dimmed);
		repaint();
	}
}

void DelugeKnob::setModSlots(const std::vector<ModSlotInfo>& slots) {
	const std::size_t count = std::min<std::size_t>(slots.size(), 3u);
	bool same = (modSlots_.size() == count);
	if (same) {
		for (std::size_t i = 0; i < count; ++i) {
			if (modSlots_[i].source != slots[i].source
			    || std::abs(modSlots_[i].depthSigned - slots[i].depthSigned) > 1e-4f
			    || modSlots_[i].bipolar != slots[i].bipolar || modSlots_[i].usable != slots[i].usable) {
				same = false;
				break;
			}
		}
	}
	if (same) {
		return;
	}
	modSlots_.assign(slots.begin(), slots.begin() + static_cast<std::ptrdiff_t>(count));
	resized();
	repaint();
}

std::array<juce::Rectangle<float>, 3> DelugeKnob::computeSlotBadgeRects() const noexcept {
	std::array<juce::Rectangle<float>, 3> rects{};
	const auto bounds = getLocalBounds().toFloat().reduced(1.5f, 0.0f);
	const float rowH = badgeRowH_;
	const float y = badgeRowY_;
	const float gap = (bounds.getWidth() < 56.0f) ? 1.5f : 2.0f;
	const float cellW = std::max(10.0f, (bounds.getWidth() - gap * 2.0f) / 3.0f);
	for (std::size_t i = 0; i < 3; ++i) {
		rects[i] = juce::Rectangle<float>(bounds.getX() + static_cast<float>(i) * (cellW + gap), y, cellW, rowH);
	}
	return rects;
}

int DelugeKnob::hitTestSlotBadge(juce::Point<float> pos) const noexcept {
	if (modSlots_.empty()) {
		return -1;
	}
	const auto rects = computeSlotBadgeRects();
	const int count = static_cast<int>(std::min<std::size_t>(modSlots_.size(), 3u));
	for (int i = 0; i < count; ++i) {
		if (rects[static_cast<std::size_t>(i)].contains(pos)) {
			return i;
		}
	}
	return -1;
}

void DelugeKnob::paint(juce::Graphics& g) {
	const auto bounds = getLocalBounds().toFloat();
	const float alpha = dimmedUnavailable_ ? 0.38f : 1.0f;

	// Header label
	auto labelRect = labelRect_.isEmpty() ? bounds.withHeight(13.0f).reduced(1.0f, 0.0f) : labelRect_;
	g.setColour(Theme::colour(Theme::kTextSecondary).withAlpha(alpha));
	g.setFont(Theme::makeFont(labelRect.getWidth() < 56.0f ? 8.8f : 9.5f, true));
	g.drawText(labelText_.toUpperCase(), labelRect, juce::Justification::centred, true);

	// Layered Massive-style modulation arcs around the slider rotary area
	if (!modSlots_.empty() && slider_.getWidth() > 10 && slider_.getHeight() > 16) {
		const auto sb = slider_.getBounds().toFloat();
		const float rotaryH = std::max(12.0f, sb.getHeight() - 14.0f);
		const float avail = std::min(sb.getWidth(), rotaryH);
		// Keep outer mod rings strictly inside the slider's rotary square (<= avail * 0.5f - 1.5f)
		const float baseR = std::max(8.0f, avail * 0.42f);
		const float maxAllowedR = std::max(baseR, avail * 0.5f - 1.5f);
		const float ringStep = std::min(3.0f, (maxAllowedR - baseR) / 3.0f);
		const float cx = sb.getCentreX();
		const float cy = sb.getY() + rotaryH * 0.5f;

		const double minV = slider_.getMinimum();
		const double maxV = slider_.getMaximum();
		const double span = (maxV > minV) ? (maxV - minV) : 1.0;
		const float normPos = static_cast<float>(std::clamp((slider_.getValue() - minV) / span, 0.0, 1.0));
		const float curAngle = kRotaryStartRad + normPos * (kRotaryEndRad - kRotaryStartRad);
		const float fullSweep = kRotaryEndRad - kRotaryStartRad;

		const std::size_t count = std::min<std::size_t>(modSlots_.size(), 3u);
		for (std::size_t i = 0; i < count; ++i) {
			const auto& slot = modSlots_[i];
			const float ringR = baseR + static_cast<float>(i + 1) * ringStep;
			const float delta = std::clamp(slot.depthSigned, -1.0f, 1.0f) * fullSweep;
			float a0 = curAngle;
			float a1 = curAngle + delta;
			if (slot.bipolar) {
				a0 = curAngle - std::abs(delta) * 0.5f;
				a1 = curAngle + std::abs(delta) * 0.5f;
			}
			a0 = std::clamp(a0, kRotaryStartRad, kRotaryEndRad);
			a1 = std::clamp(a1, kRotaryStartRad, kRotaryEndRad);
			if (a0 > a1) {
				std::swap(a0, a1);
			}
			if (std::abs(a1 - a0) > 0.015f) {
				juce::Path modArc;
				modArc.addCentredArc(cx, cy, ringR, ringR, 0.0f, a0, a1, true);
				const float slotAlpha = (slot.usable ? 0.92f : 0.35f) * alpha;
				g.setColour(Theme::colourForPatchSource(slot.source).withAlpha(slotAlpha));
				g.strokePath(modArc, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved,
				                                          juce::PathStrokeType::rounded));
			}
		}
	}

	// Draw up to 3 Massive-style numbered modulation slot badges beneath slider
	if (!modSlots_.empty()) {
		const auto rects = computeSlotBadgeRects();
		const std::size_t count = std::min<std::size_t>(modSlots_.size(), 3u);
		for (std::size_t i = 0; i < count; ++i) {
			const auto& slot = modSlots_[i];
			const auto& br = rects[i];
			const juce::Colour srcCol = Theme::colourForPatchSource(slot.source)
			                                .withAlpha((slot.usable ? 1.0f : 0.42f) * alpha);
			g.setColour(Theme::colour(Theme::kBgScope));
			g.fillRoundedRectangle(br, 2.5f);
			g.setColour(srcCol);
			g.drawRoundedRectangle(br, 2.5f, 1.0f);

			const bool compactCell = (br.getWidth() < 24.0f);
			const juce::String badgeText =
			    juce::String(static_cast<int>(i + 1)) + (compactCell ? "" : " ")
			    + Theme::shortLabelForPatchSource(slot.source);
			g.setFont(Theme::makeFont(br.getWidth() < 20.0f ? 7.5f : 8.0f, true, false));
			g.drawText(badgeText, br.reduced(0.5f, 0.0f), juce::Justification::centred, false);
		}
	}

	// Drag-and-drop feedback ring
	if (dropHover_ != DropHoverState::None) {
		const juce::Colour ringCol = (dropHover_ == DropHoverState::Allowed)
		                                 ? Theme::colourForPatchSource(hoverSource_)
		                                 : Theme::colour(Theme::kPadRed).withAlpha(0.75f);
		g.setColour(ringCol);
		g.drawRoundedRectangle(bounds.reduced(1.0f), 4.0f, 1.8f);
	}
}

void DelugeKnob::paintOverChildren(juce::Graphics& g) {
	if (!dimmedUnavailable_) {
		return;
	}
	const auto bounds = getLocalBounds().toFloat().reduced(2.0f);
	g.setColour(Theme::colour(Theme::kBgChassis).withAlpha(0.45f));
	g.fillRoundedRectangle(bounds, 4.0f);

	if (unavailableReason_.isNotEmpty()) {
		const auto badge = juce::Rectangle<float>(bounds.getCentreX() - 28.0f, bounds.getCentreY() - 8.0f,
		                                          56.0f, 16.0f);
		g.setColour(Theme::colour(Theme::kBgScope).withAlpha(0.90f));
		g.fillRoundedRectangle(badge, 3.0f);
		g.setColour(Theme::colour(Theme::kSilkLine));
		g.drawRoundedRectangle(badge, 3.0f, 1.0f);
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(8.5f, true, true));
		g.drawText(unavailableReason_, badge, juce::Justification::centred, true);
	}
}

void DelugeKnob::resized() {
	const auto bounds = getLocalBounds();
	if (bounds.getWidth() <= 0 || bounds.getHeight() <= 0) {
		return;
	}

	const bool tightCell = (bounds.getHeight() < 86);
	const int labelH = tightCell ? 12 : 13;
	const int tbH = tightCell ? 12 : 13;
	const int reservedBadgeH = (!tightCell || !modSlots_.empty()) ? 15 : 0;
	const int maxDialArea = std::max(24, bounds.getHeight() - labelH - tbH - reservedBadgeH);
	const int dialSize = std::clamp(std::min(bounds.getWidth(), maxDialArea), 24, 62);
	const int alignedStackH = labelH + dialSize + tbH + reservedBadgeH;
	const int stackTop = bounds.getY() + std::max(0, (bounds.getHeight() - alignedStackH) / 2);

	labelRect_ = juce::Rectangle<float>(static_cast<float>(bounds.getX()) + 1.0f, static_cast<float>(stackTop),
	                                    static_cast<float>(std::max(1, bounds.getWidth() - 2)),
	                                    static_cast<float>(labelH));

	const int sliderTop = stackTop + labelH;
	const int availBelowSlider = std::max(0, bounds.getBottom() - sliderTop);
	const int sliderH = std::max(24, std::min(availBelowSlider - (modSlots_.empty() ? 0 : 12), dialSize + tbH));
	const int tbW = std::max(1, std::min(58, bounds.getWidth() - 2));
	slider_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, tbW, tbH);
	slider_.setBounds(bounds.getX(), sliderTop, bounds.getWidth(), sliderH);

	const int badgeTop = std::min(bounds.getBottom() - 10, sliderTop + sliderH + 1);
	badgeRowY_ = static_cast<float>(std::max(sliderTop, badgeTop));
	badgeRowH_ = static_cast<float>(std::max(10, std::min(14, bounds.getBottom() - static_cast<int>(badgeRowY_))));
}

void DelugeKnob::mouseDown(const juce::MouseEvent& e) {
	const int hit = hitTestSlotBadge(e.position);
	if (hit >= 0 && hit < static_cast<int>(modSlots_.size())) {
		const PatchSource src = modSlots_[static_cast<std::size_t>(hit)].source;
		if (e.mods.isRightButtonDown() || e.mods.isAltDown()) {
			if (onModRemove) {
				onModRemove(src);
			}
			return;
		}
		activeBadgeDragIndex_ = hit;
		badgeDragStartY_ = e.position.y;
		badgeDragStartDepth_ = modSlots_[static_cast<std::size_t>(hit)].depthSigned;
		return;
	}
	Component::mouseDown(e);
}

void DelugeKnob::mouseDrag(const juce::MouseEvent& e) {
	if (activeBadgeDragIndex_ >= 0 && activeBadgeDragIndex_ < static_cast<int>(modSlots_.size())) {
		const float dy = badgeDragStartY_ - e.position.y;
		const float nextDepth = std::clamp(badgeDragStartDepth_ + dy / 70.0f, -1.0f, 1.0f);
		auto& slot = modSlots_[static_cast<std::size_t>(activeBadgeDragIndex_)];
		slot.depthSigned = nextDepth;
		repaint();
		if (onModDepthChange) {
			onModDepthChange(slot.source, nextDepth);
		}
		return;
	}
	Component::mouseDrag(e);
}

void DelugeKnob::mouseUp(const juce::MouseEvent& e) {
	if (activeBadgeDragIndex_ >= 0) {
		activeBadgeDragIndex_ = -1;
		return;
	}
	Component::mouseUp(e);
}

bool DelugeKnob::parseModSourceDrag(const juce::var& description, PatchSource& outSource) noexcept {
	if (!description.isString()) {
		return false;
	}
	const juce::String s = description.toString();
	if (!s.startsWith(kModSourceDragPrefix)) {
		return false;
	}
	const juce::String tail = s.fromFirstOccurrenceOf(kModSourceDragPrefix, false, false);
	char* endPtr = nullptr;
	const long parsed = std::strtol(tail.toRawUTF8(), &endPtr, 10);
	if (endPtr == tail.toRawUTF8() || parsed < 0 || parsed >= kNumPatchSources) {
		return false;
	}
	outSource = static_cast<PatchSource>(parsed);
	return true;
}

bool DelugeKnob::isInterestedInDragSource(const SourceDetails& dragSourceDetails) {
	PatchSource src = PatchSource::NONE;
	return parseModSourceDrag(dragSourceDetails.description, src);
}

void DelugeKnob::itemDragEnter(const SourceDetails& dragSourceDetails) {
	PatchSource src = PatchSource::NONE;
	if (!parseModSourceDrag(dragSourceDetails.description, src)) {
		dropHover_ = DropHoverState::None;
		hoverSource_ = PatchSource::NONE;
		repaint();
		return;
	}
	hoverSource_ = src;
	const bool allowed = !dimmedUnavailable_ && (!canAcceptModSource || canAcceptModSource(src));
	dropHover_ = allowed ? DropHoverState::Allowed : DropHoverState::Disallowed;
	repaint();
}

void DelugeKnob::itemDragExit(const SourceDetails& /*dragSourceDetails*/) {
	dropHover_ = DropHoverState::None;
	hoverSource_ = PatchSource::NONE;
	repaint();
}

void DelugeKnob::itemDropped(const SourceDetails& dragSourceDetails) {
	PatchSource src = PatchSource::NONE;
	const bool ok = parseModSourceDrag(dragSourceDetails.description, src);
	dropHover_ = DropHoverState::None;
	hoverSource_ = PatchSource::NONE;
	repaint();

	if (!ok || dimmedUnavailable_) {
		return;
	}
	if (canAcceptModSource && !canAcceptModSource(src)) {
		return;
	}
	if (onModDrop) {
		onModDrop(src);
	}
}

} // namespace deluge::vst::ui
