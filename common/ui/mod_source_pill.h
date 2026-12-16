#pragma once

#include "definitions_cxx.hpp"
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui {

/// Massive-style color-coded modulation source pill with crosshair drag handle
/// (`DragAndDropContainer::startDragging`), live activity bar, and cable count badge.
class ModSourcePill final : public juce::Component {
public:
	explicit ModSourcePill(PatchSource source = PatchSource::NONE, juce::String labelOverride = {});
	~ModSourcePill() override = default;

	[[nodiscard]] PatchSource getSource() const noexcept { return source_; }
	void setSource(PatchSource source, const juce::String& labelOverride = {});

	void setCableCount(int count);
	[[nodiscard]] int getCableCount() const noexcept { return cableCount_; }

	void setActivityLevel(float level01);
	[[nodiscard]] float getActivityLevel() const noexcept { return activityLevel_; }

	void setSelected(bool selected);
	[[nodiscard]] bool isSelected() const noexcept { return selected_; }

	std::function<void(PatchSource)> onClicked;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;

private:
	PatchSource source_{PatchSource::NONE};
	juce::String label_;
	int cableCount_{0};
	float activityLevel_{0.0f};
	bool selected_{false};
	bool dragStarted_{false};
};

} // namespace deluge::vst::ui
