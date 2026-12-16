#include "common/ui/gold_encoder.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst::ui {

namespace {
constexpr float kGoldStartRad = -juce::MathConstants<float>::pi * 0.75f;
constexpr float kGoldEndRad = juce::MathConstants<float>::pi * 0.75f;
} // namespace

void GoldEncoder::GoldDialLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                                        float sliderPosProportional, float rotaryStartAngle,
                                                        float rotaryEndAngle, juce::Slider& slider) {
	const float avail = static_cast<float>(juce::jmin(width, height));
	const float outerR = std::max(10.0f, avail * 0.44f);
	const float capR = outerR * 0.84f;
	const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
	const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
	const float pos = std::clamp(sliderPosProportional, 0.0f, 1.0f);
	const float angle = rotaryStartAngle + pos * (rotaryEndAngle - rotaryStartAngle);
	const float alpha = slider.isEnabled() ? 1.0f : 0.4f;

	// Outer bezel ring
	g.setColour(Theme::colour(Theme::kBgScope).withAlpha(alpha));
	g.fillEllipse(cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);
	g.setColour(Theme::colour(Theme::kGoldLight).withAlpha(0.35f * alpha));
	g.drawEllipse(cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f, 1.2f);

	// Brushed metallic gold body gradient
	juce::ColourGradient goldGrad(Theme::colour(Theme::kGoldHighlight).withAlpha(alpha),
	                              cx - capR * 0.45f, cy - capR * 0.5f,
	                              Theme::colour(Theme::kGoldShadow).withAlpha(alpha),
	                              cx + capR * 0.85f, cy + capR * 0.85f, true);
	goldGrad.addColour(0.52, Theme::colour(Theme::kGoldMid).withAlpha(alpha));
	g.setGradientFill(goldGrad);
	g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

	g.setColour(Theme::colour(Theme::kGoldLight).withAlpha(alpha));
	g.drawEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f, 1.0f);

	// Inner machined knurl ring
	const float knurlR = capR * 0.74f;
	g.setColour(Theme::colour(Theme::kWalnutDark).withAlpha(0.42f * alpha));
	g.drawEllipse(cx - knurlR, cy - knurlR, knurlR * 2.0f, knurlR * 2.0f, 1.0f);

	// Dark machined indicator notch
	const float ptrAngle = angle - juce::MathConstants<float>::halfPi;
	const float px0 = cx + (capR * 0.15f) * std::cos(ptrAngle);
	const float py0 = cy + (capR * 0.15f) * std::sin(ptrAngle);
	const float px1 = cx + (capR * 0.88f) * std::cos(ptrAngle);
	const float py1 = cy + (capR * 0.88f) * std::sin(ptrAngle);
	g.setColour(Theme::colour(0xff1E1407u).withAlpha(alpha));
	g.drawLine(px0, py0, px1, py1, 2.5f);
}

GoldEncoder::GoldEncoder(juce::String labelText, bool bipolar)
    : labelText_(std::move(labelText)), bipolar_(bipolar) {
	slider_.setLookAndFeel(&goldLaf_);
	slider_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
	slider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
	slider_.setRotaryParameters(kGoldStartRad, kGoldEndRad, true);
	slider_.onValueChange = [this]() { repaint(); };
	addAndMakeVisible(slider_);
}

GoldEncoder::~GoldEncoder() {
	clearBinding();
	slider_.setLookAndFeel(nullptr);
}

void GoldEncoder::bindParameter(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId) {
	clearBinding();
	if (apvts.getParameter(paramId) != nullptr) {
		attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, paramId, slider_);
	}
	repaint();
}

void GoldEncoder::clearBinding() {
	attachment_.reset();
}

void GoldEncoder::setValueFormatter(std::function<juce::String(double)> formatter) {
	formatter_ = std::move(formatter);
	repaint();
}

void GoldEncoder::paint(juce::Graphics& g) {
	const auto bounds = getLocalBounds().toFloat();
	const double minV = slider_.getMinimum();
	const double maxV = slider_.getMaximum();
	const double span = (maxV > minV) ? (maxV - minV) : 1.0;
	const float norm = static_cast<float>(std::clamp((slider_.getValue() - minV) / span, 0.0, 1.0));

	// 4-LED vertical amber/orange ladder on the left
	const float ladderX = bounds.getX() + 4.0f;
	const float dialTop = bounds.getY() + 2.0f;
	const float dialH = std::max(20.0f, bounds.getHeight() - 18.0f);
	const float ledSize = std::clamp((dialH - 12.0f) * 0.22f, 5.0f, 10.0f);
	const float ledGap = 3.0f;
	const float ladderTotalH = ledSize * 4.0f + ledGap * 3.0f;
	const float ladderY0 = dialTop + std::max(0.0f, (dialH - ladderTotalH) * 0.5f);

	const int litCount = static_cast<int>(std::round(norm * 4.0f));

	for (int idx = 0; idx < 4; ++idx) {
		const int rank = 4 - idx; // Top LED is rank 4 (orange), bottom LED is rank 1 (amber)
		const float ly = ladderY0 + static_cast<float>(idx) * (ledSize + ledGap);
		const juce::Rectangle<float> ledRect(ladderX, ly, ledSize, ledSize);
		const bool isLit = (rank <= litCount);

		if (isLit) {
			const juce::Colour ledCol = (rank == 4) ? Theme::colour(Theme::kGoldLedOrange)
			                                        : Theme::colour(Theme::kGoldLedAmber);
			g.setColour(ledCol.withAlpha(0.28f));
			g.fillRoundedRectangle(ledRect.expanded(1.5f), 2.5f);
			g.setColour(ledCol);
			g.fillRoundedRectangle(ledRect, 2.0f);
			g.setColour(Theme::colour(0xffFFD27Au));
			g.drawRoundedRectangle(ledRect, 2.0f, 1.0f);
		}
		else {
			g.setColour(Theme::colour(Theme::kGoldLedOff));
			g.fillRoundedRectangle(ledRect, 2.0f);
			g.setColour(Theme::colour(Theme::kGoldLedOffStroke));
			g.drawRoundedRectangle(ledRect, 2.0f, 1.0f);
		}
	}

	// Bottom label + readout
	auto bottom = bounds.withTop(bounds.getBottom() - 15.0f);
	juce::String readout;
	if (formatter_) {
		readout = formatter_(slider_.getValue());
	}
	else if (bipolar_) {
		const int pct = static_cast<int>(std::lround((norm - 0.5f) * 200.0f));
		readout = (pct == 0) ? "C" : ((pct < 0 ? "L" : "R") + juce::String(std::abs(pct)));
	}
	else {
		readout = juce::String(static_cast<int>(std::lround(norm * 100.0f))) + "%";
	}
	g.setColour(Theme::colour(Theme::kGoldLight));
	g.setFont(Theme::makeFont(9.5f, true, true));
	g.drawText(labelText_.toUpperCase() + " " + readout, bottom, juce::Justification::centred, true);
}

void GoldEncoder::resized() {
	auto r = getLocalBounds();
	r.removeFromBottom(16);
	r.removeFromLeft(18); // Space for 4-LED ladder
	slider_.setBounds(r);
}

} // namespace deluge::vst::ui
