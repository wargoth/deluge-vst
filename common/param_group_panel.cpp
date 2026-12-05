#include "common/param_group_panel.h"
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
	if (std::abs(l - leftDb_) > 0.2f || std::abs(r - rightDb_) > 0.2f) {
		leftDb_ = l;
		rightDb_ = r;
		repaint();
	}
}

void StereoLevelMeter::paint(juce::Graphics& g) {
	auto bounds = getLocalBounds().toFloat().reduced(1.0f);
	g.setColour(juce::Colour(0xff14181f));
	g.fillRoundedRectangle(bounds, 3.0f);
	g.setColour(juce::Colour(0xff2d3544));
	g.drawRoundedRectangle(bounds, 3.0f, 1.0f);

	auto inner = bounds.reduced(3.0f);
	const float labelWidth = 24.0f;
	auto labelRect = inner.removeFromLeft(labelWidth);
	g.setColour(juce::Colour(0xff9aa8be));
	g.setFont(10.5f);
	g.drawText(title_, labelRect, juce::Justification::centredLeft);

	auto drawBar = [&](juce::Rectangle<float> barRect, float db) {
		g.setColour(juce::Colour(0xff232a36));
		g.fillRect(barRect);
		const float norm = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
		auto fill = barRect.withWidth(barRect.getWidth() * norm);
		juce::Colour col = (db > -1.0f) ? juce::Colour(0xffe05252)
		                 : (db > -9.0f) ? juce::Colour(0xffe6b84c)
		                                : juce::Colour(0xff49c48a);
		g.setColour(col);
		g.fillRect(fill);
	};

	const float h = (inner.getHeight() - 2.0f) * 0.5f;
	drawBar(inner.removeFromTop(h), leftDb_);
	inner.removeFromTop(2.0f);
	drawBar(inner.removeFromTop(h), rightDb_);
}

// ============================================================================
// DelugeLookAndFeel
// ============================================================================

DelugeLookAndFeel::DelugeLookAndFeel() {
	setColour(juce::ResizableWindow::backgroundColourId, juce::Colour(0xff161a22));
	setColour(juce::TextButton::buttonColourId, juce::Colour(0xff252c38));
	setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff3c78d8));
	setColour(juce::TextButton::textColourOffId, juce::Colour(0xffe4eaf3));
	setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff202632));
	setColour(juce::ComboBox::textColourId, juce::Colour(0xffe4eaf3));
	setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff3b4558));
	setColour(juce::Label::textColourId, juce::Colour(0xffcdd6e4));
	setColour(juce::TabbedComponent::backgroundColourId, juce::Colour(0xff181c24));
	setColour(juce::TabbedButtonBar::tabOutlineColourId, juce::Colour(0xff2c3442));
}

void DelugeLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                                         juce::Slider& /*slider*/) {
	const float radius = static_cast<float>(juce::jmin(width, height)) * 0.38f;
	const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
	const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
	const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

	g.setColour(juce::Colour(0xff232934));
	g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

	juce::Path track;
	track.addCentredArc(cx, cy, radius, radius, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
	g.setColour(juce::Colour(0xff384254));
	g.strokePath(track, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

	juce::Path arc;
	arc.addCentredArc(cx, cy, radius, radius, 0.0f, rotaryStartAngle, angle, true);
	g.setColour(juce::Colour(0xff5ba4ff));
	g.strokePath(arc, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

	juce::Path pointer;
	const float pLen = radius * 0.72f;
	const float pThick = 2.0f;
	pointer.addRectangle(-pThick * 0.5f, -pLen, pThick, pLen * 0.55f);
	pointer.applyTransform(juce::AffineTransform::rotation(angle).translated(cx, cy));
	g.setColour(juce::Colour(0xfff0f4fa));
	g.fillPath(pointer);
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
