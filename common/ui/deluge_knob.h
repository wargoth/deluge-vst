#pragma once

#include "definitions_cxx.hpp"
#include <array>
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace deluge::vst::ui {

/// Massive-style modulation slot summary rendered as a colored ring arc + badge beneath DelugeKnob.
struct ModSlotInfo {
	PatchSource source{PatchSource::NONE};
	float depthSigned{0.0f}; // [-1.0, +1.0] normalized cable amount
	bool bipolar{true};
	bool usable{true};
};

/// Drag-and-drop payload prefix for ModSourcePill -> DelugeKnob cable creation.
inline constexpr const char* kModSourceDragPrefix = "deluge_mod_src:";

/// Hardware-styled rotary parameter knob with APVTS attachment, safe dynamic rebinding,
/// dimmed/N/A overlay, Massive-style layered modulation depth arcs + up to 3 slot badges,
/// and DragAndDropTarget support.
class DelugeKnob final : public juce::Component, public juce::DragAndDropTarget {
public:
	DelugeKnob(juce::String labelText, bool bipolar = false);
	~DelugeKnob() override;

	void bindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId);
	/// Safely unbinds previous attachment (ending any active gesture first) and attaches to `newParamId`.
	void rebindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& newParamId,
	                     const juce::String& newLabel = {}, bool bipolar = false);
	void clearBinding();

	void setLabelText(const juce::String& text);
	[[nodiscard]] const juce::String& getLabelText() const noexcept { return labelText_; }
	[[nodiscard]] const juce::String& getBoundParamId() const noexcept { return boundParamId_; }
	[[nodiscard]] bool isBipolar() const noexcept { return bipolar_; }

	void setDimmedUnavailable(bool dimmed, const juce::String& reason = "N/A");
	[[nodiscard]] bool isDimmedUnavailable() const noexcept { return dimmedUnavailable_; }

	void setModSlots(const std::vector<ModSlotInfo>& slots);
	[[nodiscard]] const std::vector<ModSlotInfo>& getModSlots() const noexcept { return modSlots_; }

	/// Optional filter to validate whether a dragged PatchSource can patch to this knob.
	std::function<bool(PatchSource)> canAcceptModSource;
	/// Fired when a ModSourcePill is dropped onto the knob (default depth e.g. +0.35f).
	std::function<void(PatchSource)> onModDrop;
	/// Fired when user vertically drags one of the up-to-3 slot badges to edit cable depth [-1, +1].
	std::function<void(PatchSource, float newDepthSigned)> onModDepthChange;
	/// Fired when user right-clicks or Alt-clicks a slot badge to remove the cable.
	std::function<void(PatchSource)> onModRemove;

	juce::Slider& slider() noexcept { return slider_; }
	const juce::Slider& slider() const noexcept { return slider_; }

	void paint(juce::Graphics& g) override;
	void paintOverChildren(juce::Graphics& g) override;
	void resized() override;

	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;

	// DragAndDropTarget
	bool isInterestedInDragSource(const SourceDetails& dragSourceDetails) override;
	void itemDragEnter(const SourceDetails& dragSourceDetails) override;
	void itemDragExit(const SourceDetails& dragSourceDetails) override;
	void itemDropped(const SourceDetails& dragSourceDetails) override;

	static bool parseModSourceDrag(const juce::var& description, PatchSource& outSource) noexcept;

private:
	enum class DropHoverState : uint8_t {
		None,
		Allowed,
		Disallowed,
	};

	[[nodiscard]] std::array<juce::Rectangle<float>, 3> computeSlotBadgeRects() const noexcept;
	[[nodiscard]] int hitTestSlotBadge(juce::Point<float> pos) const noexcept;
	void endActiveSliderGesture() noexcept;

	juce::String labelText_;
	juce::String boundParamId_;
	juce::String unavailableReason_;
	bool bipolar_{false};
	bool dimmedUnavailable_{false};

	juce::Slider slider_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
	std::vector<ModSlotInfo> modSlots_;
	juce::Rectangle<float> labelRect_;
	float badgeRowY_{0.0f};
	float badgeRowH_{14.0f};

	DropHoverState dropHover_{DropHoverState::None};
	PatchSource hoverSource_{PatchSource::NONE};
	int activeBadgeDragIndex_{-1};
	float badgeDragStartY_{0.0f};
	float badgeDragStartDepth_{0.0f};
};

} // namespace deluge::vst::ui
