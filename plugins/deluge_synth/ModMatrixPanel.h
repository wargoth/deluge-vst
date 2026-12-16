#pragma once

#include "common/patch_cable_bridge.h"
#include "common/ui/deluge_theme.h"
#include "common/ui/mod_source_pill.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <array>
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace deluge::vst {

/// Modulation Matrix tab component:
/// 1. 32-cable scrollable table with Source pill, Destination selector, UNI/BI toggle,
///    bipolar -50..+50 depth slider, dimmed styling + tooltip when `!usable`,
///    read-only Depth Mod sub-source badge for 2nd-order cables, delete button,
///    and `+ Add Cable` bar.
/// 2. 15x8 (16x8 chassis) Deluge RGB Silicone Pad Grid (15 PatchSources + CLR x 8 key destinations).
class ModMatrixPanel final : public juce::Component {
public:
	static constexpr int kNumPadCols = 16; // 15 sources + 1 CLR column
	static constexpr int kNumPadRows = 8;

	explicit ModMatrixPanel(SynthProcessor& processor);
	~ModMatrixPanel() override;

	void updateFromSnapshot(const PatchCableSnapshot& snap);
	void setSelectedSource(PatchSource source);
	[[nodiscard]] PatchSource getSelectedSource() const noexcept { return selectedSource_; }

	/// Fired when the user selects/clicks a ModSourcePill in the matrix.
	std::function<void(PatchSource)> onSourceSelected;
	/// Fired after any cable mutation so parent view can refresh immediately.
	std::function<void()> onMatrixMutated;

	// Programmatic test & automation helpers
	bool addCableForTesting(PatchSource src, std::string_view apvtsDestId, float depthMinus50To50 = 25.0f);
	bool editCableDepthForTesting(int rowIndex, float depthMinus50To50);
	bool toggleCablePolarityForTesting(int rowIndex);
	bool deleteCableForTesting(int rowIndex);
	bool triggerRowDeleteButtonForTesting(int rowIndex);
	bool triggerRowPolButtonForTesting(int rowIndex);
	bool clickGridCellForTesting(int row0To7, int col0To15, bool shiftDown = false, bool rightClick = false);
	[[nodiscard]] int getRowCount() const noexcept { return static_cast<int>(rows_.size()); }
	[[nodiscard]] PatchCableSnapshot getCurrentSnapshot() const noexcept { return snapshot_; }

	void paint(juce::Graphics& g) override;
	void resized() override;

private:
	struct CableRowComponent : public juce::Component {
		explicit CableRowComponent(ModMatrixPanel& owner);
		~CableRowComponent() override = default;

		void setRowData(int index, const PatchCableEntry& entry, bool isSecondOrder, const juce::String& depthModText,
		                const std::vector<std::pair<int32_t, juce::String>>& validDests);
		void paint(juce::Graphics& g) override;
		void resized() override;

		ModMatrixPanel& owner;
		int rowIndex{0};
		PatchCableEntry entry{};
		bool secondOrder{false};

		ui::ModSourcePill sourcePill;
		juce::ComboBox destCombo;
		juce::TextButton polButton{"BI"};
		juce::Slider depthSlider;
		juce::Label depthModLabel;
		juce::TextButton deleteButton{"X"};
		bool updatingControls{false};
	};

	struct PadGridComponent : public juce::Component {
		explicit PadGridComponent(ModMatrixPanel& owner);
		~PadGridComponent() override = default;

		void paint(juce::Graphics& g) override;
		void mouseDown(const juce::MouseEvent& e) override;
		void mouseDrag(const juce::MouseEvent& e) override;
		void mouseUp(const juce::MouseEvent& e) override;

		[[nodiscard]] juce::Rectangle<float> gridBodyRect() const noexcept;
		bool hitTestCell(juce::Point<float> pos, int& outRow, int& outCol) const noexcept;

		ModMatrixPanel& owner;
		int dragRow{-1};
		int dragCol{-1};
		float dragStartY{0.0f};
		float dragStartDepth50{0.0f};
		bool dragWasEdit{false};
	};

	class RowListContainer : public juce::Component {
	public:
		std::vector<std::unique_ptr<CableRowComponent>> rows;
		int activeCount{0};
		void resized() override;
	};

	void rebuildRows();
	void populateAddSelectors();
	void onAddCableClicked();
	[[nodiscard]] std::vector<std::pair<int32_t, juce::String>> getValidDestOptions() const;
	[[nodiscard]] static int32_t q31ToDepth50(int32_t amountQ31) noexcept;
	[[nodiscard]] static int32_t depth50ToQ31(float depth50) noexcept;

	SynthProcessor& processor_;
	PatchCableSnapshot snapshot_{};
	PatchSource selectedSource_{PatchSource::NONE};

	// Left: 32-cable table
	juce::Label tableTitleLabel_;
	juce::Label countBadgeLabel_;
	juce::ComboBox addSourceCombo_;
	juce::ComboBox addDestCombo_;
	juce::TextButton addCableButton_{"+ Add Cable"};
	juce::Viewport tableViewport_;
	RowListContainer rowContainer_;
	std::vector<CableRowComponent*> rows_;

	// Right: 15x8 (+CLR) RGB pad grid
	juce::Label gridTitleLabel_;
	juce::Label gridSubLabel_;
	juce::Label gridLegendLabel_;
	PadGridComponent padGrid_;

	juce::Rectangle<float> leftCardBounds_;
	juce::Rectangle<float> rightCardBounds_;
};

} // namespace deluge::vst
