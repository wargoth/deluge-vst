#include "common/param_group_panel.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

namespace {
float linearToDbClamped(float linear) noexcept {
	if (linear <= 1e-5f) {
		return -60.0f;
	}
	return std::clamp(20.0f * std::log10(linear), -60.0f, 3.0f);
}
} // namespace

// ============================================================================
// StereoLevelMeter
// ============================================================================

StereoLevelMeter::StereoLevelMeter(juce::String titleText) : title_(std::move(titleText)) {}

void StereoLevelMeter::setLevels(float leftLinear, float rightLinear) noexcept {
	const float l = linearToDbClamped(leftLinear);
	const float r = linearToDbClamped(rightLinear);

	auto updatePeak = [](float levelDb, float& peakDb, int& holdFrames) {
		if (levelDb >= peakDb) {
			peakDb = levelDb;
			holdFrames = 24;
			return true;
		}
		if (holdFrames > 0) {
			--holdFrames;
			return false;
		}
		if (peakDb > -60.0f) {
			peakDb = std::max(levelDb, peakDb - 1.5f);
			return true;
		}
		return false;
	};

	const bool peakChangedL = updatePeak(l, leftPeakDb_, leftHoldFrames_);
	const bool peakChangedR = updatePeak(r, rightPeakDb_, rightHoldFrames_);

	if (std::abs(l - leftDb_) > 0.2f || std::abs(r - rightDb_) > 0.2f || peakChangedL || peakChangedR) {
		leftDb_ = l;
		rightDb_ = r;
		repaint();
	}
}

void StereoLevelMeter::paint(juce::Graphics& g) {
	namespace Theme = ui::Theme;
	auto bounds = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(bounds, 3.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(bounds, 3.0f, 1.0f);

	auto inner = bounds.reduced(3.5f, 3.0f);
	if (title_.isNotEmpty() && inner.getWidth() > 48.0f) {
		auto labelRect = inner.removeFromLeft(22.0f);
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(9.5f, true, true));
		g.drawText(title_, labelRect, juce::Justification::centredLeft, false);
		inner.removeFromLeft(2.0f);
	}

	auto drawSegmentedBar = [&](juce::Rectangle<float> barRect, float db, float peakDb) {
		constexpr int kNumSegs = 12;
		const float gap = 1.5f;
		const float totalW = barRect.getWidth();
		const float segW = std::max(1.5f, (totalW - gap * static_cast<float>(kNumSegs - 1)) / static_cast<float>(kNumSegs));
		const float norm = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
		const int litCount = static_cast<int>(std::round(norm * static_cast<float>(kNumSegs)));
		const float peakNorm = std::clamp((peakDb + 60.0f) / 60.0f, 0.0f, 1.0f);
		const int peakIdx = (peakDb > -59.5f) ? std::clamp(static_cast<int>(std::ceil(peakNorm * static_cast<float>(kNumSegs))) - 1, 0, kNumSegs - 1) : -1;

		for (int i = 0; i < kNumSegs; ++i) {
			const float sx = barRect.getX() + static_cast<float>(i) * (segW + gap);
			const juce::Rectangle<float> segRect(sx, barRect.getY(), segW, barRect.getHeight());
			const juce::Colour litCol = (i >= kNumSegs - 2) ? Theme::colour(Theme::kPadRed)
			                          : (i >= kNumSegs - 5) ? Theme::colour(Theme::kPadAmber)
			                                                : Theme::colour(Theme::kPadMint);
			if (i < litCount) {
				g.setColour(litCol);
			}
			else if (i == peakIdx) {
				g.setColour(litCol.brighter(0.25f));
			}
			else {
				g.setColour(Theme::colour(0xff1A2029u));
			}
			g.fillRoundedRectangle(segRect, 1.0f);
		}
	};

	const float h = std::max(2.0f, (inner.getHeight() - 2.0f) * 0.5f);
	drawSegmentedBar(inner.removeFromTop(h), leftDb_, leftPeakDb_);
	inner.removeFromTop(2.0f);
	drawSegmentedBar(inner.removeFromTop(h), rightDb_, rightPeakDb_);
}

// ============================================================================
// ParamGroupPanel
// ============================================================================

void ParamGroupPanel::ControlCell::resized() {
	auto r = getLocalBounds().reduced(2);
	label.setBounds(r.removeFromBottom(16));
	if (slider) {
		slider->setBounds(r);
	}
	else if (combo) {
		combo->setBounds(r.reduced(2, std::max(0, (r.getHeight() - 24) / 2)));
	}
	else if (toggle) {
		toggle->setBounds(r.reduced(4, std::max(0, (r.getHeight() - 24) / 2)));
	}
}

void ParamGroupPanel::GridContainer::resized() {
	const int w = getWidth();
	constexpr int kCellW = 112;
	constexpr int kCellH = 82;
	const int cols = std::max(1, w / kCellW);
	const int actualCellW = w / cols;

	for (std::size_t i = 0; i < cells.size(); ++i) {
		const int col = static_cast<int>(i) % cols;
		const int row = static_cast<int>(i) / cols;
		cells[i]->setBounds(col * actualCellW, row * kCellH, actualCellW, kCellH);
	}
}

ParamGroupPanel::ParamGroupPanel(juce::AudioProcessorValueTreeState& apvts,
                                 const std::vector<ParamDescriptorMeta>& items) {
	viewport_.setViewedComponent(&grid_, false);
	viewport_.setScrollBarsShown(true, false);
	addAndMakeVisible(viewport_);

	controls_.reserve(items.size());
	grid_.cells.reserve(items.size());

	for (const auto& item : items) {
		auto cell = std::make_unique<ControlCell>();
		cell->kind = item.controlKind;
		cell->label.setText(item.name, juce::dontSendNotification);
		cell->label.setJustificationType(juce::Justification::centred);
		cell->label.setFont(juce::Font(juce::FontOptions(11.0f)));
		cell->addAndMakeVisible(cell->label);

		auto* rawParam = apvts.getParameter(item.id);

		if (item.controlKind == ParamControlKind::RotaryFloat) {
			cell->slider = std::make_unique<juce::Slider>(juce::Slider::RotaryVerticalDrag,
			                                              juce::Slider::TextBoxBelow);
			cell->slider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 56, 14);
			cell->slider->setNumDecimalPlacesToDisplay(2);
			cell->addAndMakeVisible(*cell->slider);
			if (rawParam != nullptr) {
				cell->sliderAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
				    apvts, item.id, *cell->slider);
			}
		}
		else if (item.controlKind == ParamControlKind::ComboChoice) {
			cell->combo = std::make_unique<juce::ComboBox>();
			if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(rawParam)) {
				cell->combo->addItemList(choice->choices, 1);
			}
			cell->addAndMakeVisible(*cell->combo);
			if (rawParam != nullptr) {
				cell->comboAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
				    apvts, item.id, *cell->combo);
			}
		}
		else {
			cell->toggle = std::make_unique<juce::ToggleButton>("On");
			cell->addAndMakeVisible(*cell->toggle);
			if (rawParam != nullptr) {
				cell->buttonAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
				    apvts, item.id, *cell->toggle);
			}
		}

		grid_.addAndMakeVisible(*cell);
		grid_.cells.push_back(cell.get());
		controls_.push_back(std::move(cell));
	}
}

ParamGroupPanel::~ParamGroupPanel() {
	controls_.clear();
}

void ParamGroupPanel::paint(juce::Graphics& g) {
	g.fillAll(juce::Colour(0xff181c24));
}

void ParamGroupPanel::resized() {
	viewport_.setBounds(getLocalBounds().reduced(4));
	const int viewW = std::max(120, viewport_.getWidth() - viewport_.getScrollBarThickness());
	constexpr int kCellW = 112;
	constexpr int kCellH = 82;
	const int cols = std::max(1, viewW / kCellW);
	const int rows = (static_cast<int>(controls_.size()) + cols - 1) / cols;
	const int contentH = std::max(viewport_.getHeight(), rows * kCellH + 8);
	grid_.setSize(viewW, contentH);
	grid_.resized();
}

// ============================================================================
// XmlPasteModalContent
// ============================================================================

XmlPasteModalContent::XmlPasteModalContent(juce::String initialXml,
                                           std::function<void(const juce::String&)> onApply)
    : onApply_(std::move(onApply)) {
	editor_.setMultiLine(true);
	editor_.setReturnKeyStartsNewLine(true);
	editor_.setScrollbarsShown(true);
	editor_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
	editor_.setText(initialXml, false);
	addAndMakeVisible(editor_);

	applyButton_.onClick = [this]() {
		if (onApply_) {
			onApply_(editor_.getText());
		}
		if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) {
			dw->exitModalState(1);
		}
	};
	cancelButton_.onClick = [this]() {
		if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) {
			dw->exitModalState(0);
		}
	};
	addAndMakeVisible(applyButton_);
	addAndMakeVisible(cancelButton_);
	setSize(620, 420);
}

void XmlPasteModalContent::resized() {
	auto r = getLocalBounds().reduced(8);
	auto bottom = r.removeFromBottom(32);
	applyButton_.setBounds(bottom.removeFromRight(100));
	bottom.removeFromRight(8);
	cancelButton_.setBounds(bottom.removeFromRight(90));
	r.removeFromBottom(8);
	editor_.setBounds(r);
}

} // namespace deluge::vst
