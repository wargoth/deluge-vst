#pragma once

#include "definitions_cxx.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>
#include <vector>

namespace deluge::vst::ui {

/// Pure-2D 6-operator DX7 algorithm routing visualizer driven directly by `FmCore::algorithms[32]`,
/// with interactive OP1..OP6 enable toggles, Feedback 0..7 badge, Engine Mode selector, and FM-mode override badge.
class Dx7AlgoScope final : public juce::Component {
public:
	enum class EngineMode : uint8_t {
		Auto = 0,
		Modern = 1,
		MkI = 2,
	};

	struct OpBox {
		int opNumber{1}; // 1..6 (OP1..OP6)
		juce::Rectangle<float> rect;
		bool isCarrier{false};
		bool hasFeedbackIn{false};
		bool hasFeedbackOut{false};
		int column{0};
		int row{0};
	};

	struct RoutingEdge {
		int fromOp{1}; // modulator (1..6)
		int toOp{1};   // destination op (1..6)
	};

	struct AlgorithmLayout {
		int algorithmIndex{0}; // 0..31
		std::array<OpBox, 6> ops{};
		std::vector<RoutingEdge> edges;
		int feedbackOp{0}; // 1..6 (0 if none)
	};

	Dx7AlgoScope();
	~Dx7AlgoScope() override = default;

	void setAlgorithm(int algoNumber1To32);
	[[nodiscard]] int getAlgorithm() const noexcept { return algoIndex_ + 1; }

	void setFeedback(int feedback0To7);
	[[nodiscard]] int getFeedback() const noexcept { return feedback_; }

	void setOpMask(uint8_t mask6Bits);
	[[nodiscard]] uint8_t getOpMask() const noexcept { return opMask_; }
	void setOpEnabled(int op1To6, bool enabled);
	[[nodiscard]] bool isOpEnabled(int op1To6) const noexcept;

	void setEngineMode(EngineMode mode);
	[[nodiscard]] EngineMode getEngineMode() const noexcept { return engineMode_; }

	void setFmModeOverride(bool overrideActive);
	[[nodiscard]] bool isFmModeOverride() const noexcept { return fmModeOverride_; }

	/// Computes non-overlapping, in-bounds OP1..OP6 box rects and directed modulation edges
	/// directly from `FmCore::algorithms[algoIndex]` (clamped 0..31).
	static AlgorithmLayout computeAlgorithmLayout(int algoIndex0To31, juce::Rectangle<float> bounds);

	std::function<void(uint8_t newOpMask)> onOpMaskChanged;
	std::function<void(int newFeedback0To7)> onFeedbackChanged;
	std::function<void(EngineMode)> onEngineModeChanged;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;

private:
	[[nodiscard]] juce::Rectangle<float> diagramArea() const noexcept;
	[[nodiscard]] juce::Rectangle<float> feedbackBadgeRect() const noexcept;
	[[nodiscard]] juce::Rectangle<float> engineBadgeRect() const noexcept;
	[[nodiscard]] std::array<juce::Rectangle<float>, 6> opToggleRects() const noexcept;

	int algoIndex_{4}; // Default Alg #5 (1-based 5 -> 0-based 4)
	int feedback_{5};
	uint8_t opMask_{0x3Fu};
	EngineMode engineMode_{EngineMode::Auto};
	bool fmModeOverride_{false};
};

} // namespace deluge::vst::ui
