#include "plugins/deluge_fx/FxRackView.h"
#include "common/ui/deluge_theme.h"
#include "model/mod_controllable/filters/filter_config.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

namespace Theme = ui::Theme;

namespace {

constexpr int kMinRackContentW = 940;
constexpr int kMinRackContentH = 490;

[[nodiscard]] float readRawParam(juce::AudioProcessorValueTreeState& apvts, const char* id,
                                 float fallback = 0.0f) noexcept {
	if (auto* v = apvts.getRawParameterValue(id)) {
		return v->load(std::memory_order_relaxed);
	}
	return fallback;
}

[[nodiscard]] int readChoiceParam(juce::AudioProcessorValueTreeState& apvts, const char* id, int maxIdx,
                                  int fallback = 0) noexcept {
	const float raw = readRawParam(apvts, id, static_cast<float>(fallback));
	return std::clamp(static_cast<int>(std::lround(raw)), 0, maxIdx);
}

[[nodiscard]] bool readBoolParam(juce::AudioProcessorValueTreeState& apvts, const char* id,
                                 bool fallback = false) noexcept {
	return readRawParam(apvts, id, fallback ? 1.0f : 0.0f) >= 0.5f;
}

} // namespace

// ============================================================================
// FxRackView::RackCanvas
// ============================================================================

void FxRackView::RackCanvas::paint(juce::Graphics& g) {
	g.fillAll(Theme::colour(Theme::kBgChassis));
	if (onPaint) {
		onPaint(g, getLocalBounds());
	}
}

void FxRackView::RackCanvas::resized() {
	if (onLayout && getWidth() > 0 && getHeight() > 0) {
		onLayout(getLocalBounds());
	}
}

// ============================================================================
// FxRackView
// ============================================================================

FxRackView::FxRackView(FxProcessor& processor) : processor_(processor) {
	viewport_.setViewedComponent(&canvas_, false);
	viewport_.setScrollBarsShown(true, true);
	addAndMakeVisible(viewport_);

	subBarTitle_.setText("DELUGE FX SIGNAL CHAIN -- 10 DEDICATED HARDWARE STAGES (COMPRESSOR & SIDECHAIN DUCKING SEPARATED)",
	                       juce::dontSendNotification);
	subBarTitle_.setFont(Theme::makeFont(9.5f, true, true));
	subBarTitle_.setColour(juce::Label::textColourId, Theme::colour(Theme::kPadCyan));
	canvas_.addAndMakeVisible(subBarTitle_);

	subBarHint_.setText("Drag filter/EQ handles or turn knobs  |  Live stage LEDs reflect DSP activity",
	                      juce::dontSendNotification);
	subBarHint_.setJustificationType(juce::Justification::centredRight);
	subBarHint_.setFont(Theme::makeFont(9.0f, false, true));
	subBarHint_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	canvas_.addAndMakeVisible(subBarHint_);

	// Stage 1: Dual Filter (9 params: lpf_mode, lpf_freq, lpf_res, lpf_morph, hpf_mode, hpf_freq, hpf_res, hpf_morph, filter_route)
	bindCombo(filterRoute_, "filter_route");
	bindCombo(lpfMode_, "lpf_mode");
	bindCombo(hpfMode_, "hpf_mode");
	filterCurve_.bindFrequencyParams(processor_.getApvts(), "lpf_freq", "hpf_freq");
	canvas_.addAndMakeVisible(filterCurve_);
	configureKnob(lpfFreqKnob_, "lpf_freq");
	configureKnob(lpfResKnob_, "lpf_res");
	configureKnob(lpfMorphKnob_, "lpf_morph");
	configureKnob(hpfFreqKnob_, "hpf_freq");
	configureKnob(hpfResKnob_, "hpf_res");
	configureKnob(hpfMorphKnob_, "hpf_morph");

	// Stage 2: Drive & Fold (2 params)
	canvas_.addAndMakeVisible(driveCurve_);
	configureKnob(wavefoldKnob_, "wavefold");
	configureKnob(clippingKnob_, "clipping");

	// Stage 3: Lo-Fi Crush (2 params)
	canvas_.addAndMakeVisible(lofiCurve_);
	configureKnob(srrKnob_, "srr");
	configureKnob(bitcrushKnob_, "bitcrush");

	// Stage 4: Mod FX / Grain (5 params)
	bindCombo(modfxType_, "modfx_type");
	canvas_.addAndMakeVisible(modCurve_);
	configureKnob(modfxRateKnob_, "modfx_rate");
	configureKnob(modfxDepthKnob_, "modfx_depth");
	configureKnob(modfxFeedbackKnob_, "modfx_feedback");
	configureKnob(modfxOffsetKnob_, "modfx_offset");

	// Stage 5: 2-Band EQ (4 params)
	eqCurve_.bindParams(processor_.getApvts(), "bass", "bass_freq", "treble", "treble_freq");
	canvas_.addAndMakeVisible(eqCurve_);
	configureKnob(bassKnob_, "bass");
	configureKnob(bassFreqKnob_, "bass_freq");
	configureKnob(trebleKnob_, "treble");
	configureKnob(trebleFreqKnob_, "treble_freq");

	// Stage 6: Delay (6 params)
	bindPadToggle(delayPingPong_, "delay_pingpong");
	bindPadToggle(delayAnalog_, "delay_analog");
	bindCombo(delaySync_, "delay_sync");
	bindCombo(delaySyncType_, "delay_sync_type");
	canvas_.addAndMakeVisible(delayCurve_);
	configureKnob(delayRateKnob_, "delay_rate");
	configureKnob(delayAmountKnob_, "delay_amount");

	// Stage 7: Stutter (5 params, momentary HOLD with ParameterAttachment + focusLost safety)
	boundParamIds_.emplace_back("stutter_trig");
	canvas_.addAndMakeVisible(stutterHoldPad_);
	if (auto* stutParam = processor_.getApvts().getParameter("stutter_trig")) {
		stutterHoldPad_.onStateChange = [this](bool active, float) {
			if (stutterHoldAtt_ != nullptr) {
				stutterHoldAtt_->setValueAsCompleteGesture(active ? 1.0f : 0.0f);
			}
			else if (auto* p = processor_.getApvts().getParameter("stutter_trig")) {
				p->setValueNotifyingHost(active ? 1.0f : 0.0f);
			}
			if (onParamReadout) {
				onParamReadout(active ? "HOLD" : " OFF");
			}
			refreshVisualizers();
		};
		stutterHoldAtt_ = std::make_unique<juce::ParameterAttachment>(
		    *stutParam,
		    [this](float v) {
			    stutterHoldPad_.setPadState(v >= 0.5f ? ui::RgbPadButton::PadState::Lit
			                                          : ui::RgbPadButton::PadState::Off);
		    },
		    nullptr);
		stutterHoldAtt_->sendInitialUpdate();
	}
	bindPadToggle(stutterQuantized_, "stutter_quantized");
	bindPadToggle(stutterReverse_, "stutter_reverse");
	bindPadToggle(stutterPingPong_, "stutter_pingpong");
	canvas_.addAndMakeVisible(stutterCurve_);
	configureKnob(stutterRateKnob_, "stutter_rate");

	// Stage 8: Reverb (7 params)
	bindCombo(reverbModel_, "reverb_model");
	canvas_.addAndMakeVisible(reverbCurve_);
	configureKnob(reverbAmountKnob_, "reverb_amount");
	configureKnob(reverbRoomKnob_, "reverb_room");
	configureKnob(reverbDampKnob_, "reverb_damp");
	configureKnob(reverbWidthKnob_, "reverb_width");
	configureKnob(reverbHpfKnob_, "reverb_hpf");
	configureKnob(reverbLpfKnob_, "reverb_lpf");

	// Stage 9: Compressor (separated card, 6 params)
	canvas_.addAndMakeVisible(compMeter_);
	configureKnob(compThreshKnob_, "comp_thresh");
	configureKnob(compRatioKnob_, "comp_ratio");
	configureKnob(compAttackKnob_, "comp_attack");
	configureKnob(compReleaseKnob_, "comp_release");
	configureKnob(compHpfKnob_, "comp_hpf");
	configureKnob(compBlendKnob_, "comp_blend");

	// Stage 10: Sidechain Duck (separated card, 4 params)
	bindCombo(sidechainSync_, "sidechain_sync");
	bindCombo(sidechainSyncType_, "sidechain_sync_type");
	canvas_.addAndMakeVisible(scMeter_);
	configureKnob(sidechainDuckKnob_, "sidechain_duck");
	configureKnob(sidechainShapeKnob_, "sidechain_shape");

	canvas_.onPaint = [this](juce::Graphics& g, juce::Rectangle<int> bounds) { paintRack(g, bounds); };
	canvas_.onLayout = [this](juce::Rectangle<int> bounds) { layoutRack(bounds); };

	canvas_.setSize(1044, 540);
	canvas_.resized();
	refreshVisualizers();
}

FxRackView::~FxRackView() {
	clearAllAttachments();
}

void FxRackView::clearAllAttachments() {
	for (auto* k : allKnobs_) {
		if (k != nullptr) {
			k->clearBinding();
		}
	}
	filterRoute_.attachment.reset();
	lpfMode_.attachment.reset();
	hpfMode_.attachment.reset();
	filterCurve_.clearBinding();

	modfxType_.attachment.reset();
	eqCurve_.clearBinding();

	delayPingPong_.attachment.reset();
	delayAnalog_.attachment.reset();
	delaySync_.attachment.reset();
	delaySyncType_.attachment.reset();

	stutterHoldAtt_.reset();
	stutterQuantized_.attachment.reset();
	stutterReverse_.attachment.reset();
	stutterPingPong_.attachment.reset();

	reverbModel_.attachment.reset();
	sidechainSync_.attachment.reset();
	sidechainSyncType_.attachment.reset();
}

std::vector<std::string> FxRackView::collectUiBoundParamIds() const {
	return boundParamIds_;
}

void FxRackView::bindCombo(ComboControl& ctrl, const char* paramId) {
	ctrl.paramId = paramId;
	boundParamIds_.emplace_back(paramId);
	auto& apvts = processor_.getApvts();
	if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter(paramId))) {
		ctrl.combo.addItemList(choice->choices, 1);
	}
	ctrl.combo.setJustificationType(juce::Justification::centredLeft);
	canvas_.addAndMakeVisible(ctrl.combo);
	if (apvts.getParameter(paramId) != nullptr) {
		ctrl.attachment =
		    std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, paramId, ctrl.combo);
	}
}

void FxRackView::bindPadToggle(PadToggleControl& ctrl, const char* paramId) {
	ctrl.paramId = paramId;
	boundParamIds_.emplace_back(paramId);
	auto& apvts = processor_.getApvts();
	canvas_.addAndMakeVisible(ctrl.pad);

	if (auto* param = apvts.getParameter(paramId)) {
		ctrl.pad.onStateChange = [this, &ctrl](bool active, float) {
			if (ctrl.attachment != nullptr) {
				ctrl.attachment->setValueAsCompleteGesture(active ? 1.0f : 0.0f);
			}
			else if (auto* p = processor_.getApvts().getParameter(ctrl.paramId)) {
				p->setValueNotifyingHost(active ? 1.0f : 0.0f);
			}
			refreshVisualizers();
		};
		ctrl.attachment = std::make_unique<juce::ParameterAttachment>(
		    *param,
		    [&ctrl](float newVal) {
			    ctrl.pad.setPadState(newVal >= 0.5f ? ui::RgbPadButton::PadState::Lit
			                                        : ui::RgbPadButton::PadState::Off);
		    },
		    nullptr);
		ctrl.attachment->sendInitialUpdate();
	}
}

void FxRackView::configureKnob(ui::DelugeKnob& knob, const char* paramId) {
	knob.bindParameter(processor_.getApvts(), paramId);
	canvas_.addAndMakeVisible(knob);
	allKnobs_.push_back(&knob);
	boundParamIds_.emplace_back(paramId);
	knob.slider().onValueChange = [this, &knob]() {
		emitKnobReadout(knob);
		refreshVisualizers();
	};
}

void FxRackView::emitKnobReadout(ui::DelugeKnob& knob) {
	if (!onParamReadout) {
		return;
	}
	const double val = knob.slider().getValue();
	const int pct = static_cast<int>(std::lround(knob.slider().valueToProportionOfLength(val) * 100.0));
	onParamReadout(juce::String(pct).paddedLeft('0', 3));
}

void FxRackView::updateTelemetry(uint16_t stageActiveMask, float compGrDb, float sidechainDuckGain) {
	const bool maskChanged = (stageActiveMask != lastStageActiveMask_);
	lastStageActiveMask_ = stageActiveMask;
	lastCompGrDb_ = compGrDb;
	lastSidechainDuckGain_ = sidechainDuckGain;
	refreshVisualizers();
	if (maskChanged) {
		canvas_.repaint();
	}
}

void FxRackView::refreshVisualizers() {
	auto& apvts = processor_.getApvts();

	// Stage 1: Dual Filter
	{
		ui::FilterCurveDisplay::Params fp;
		fp.lpfMode = ui::choiceIdxToLpfMode(readChoiceParam(apvts, "lpf_mode", 5, 1));
		fp.lpfFreq01 = readRawParam(apvts, "lpf_freq", 1.0f);
		fp.lpfRes01 = readRawParam(apvts, "lpf_res", 0.0f);
		fp.lpfMorph01 = readRawParam(apvts, "lpf_morph", 0.0f);
		fp.hpfMode = ui::choiceIdxToHpfMode(readChoiceParam(apvts, "hpf_mode", 3, 2));
		fp.hpfFreq01 = readRawParam(apvts, "hpf_freq", 0.0f);
		fp.hpfRes01 = readRawParam(apvts, "hpf_res", 0.0f);
		fp.hpfMorph01 = readRawParam(apvts, "hpf_morph", 0.0f);
		fp.route = static_cast<FilterRoute>(readChoiceParam(apvts, "filter_route", 2, 0));
		filterCurve_.setParams(fp);
	}

	// Stage 2..8 Mini visualizers & Stage 5 EQ
	driveCurve_.setAmounts(readRawParam(apvts, "wavefold", 0.0f),
	                       readRawParam(apvts, "clipping", 0.0f) / 15.0f);
	lofiCurve_.setAmounts(readRawParam(apvts, "srr", 0.0f), readRawParam(apvts, "bitcrush", 0.0f));
	modCurve_.setAmounts(readRawParam(apvts, "modfx_depth", 0.5f),
	                     readRawParam(apvts, "modfx_offset", 0.5f));

	ui::EqCurveDisplay::Params eqp;
	eqp.bassSigned = readRawParam(apvts, "bass", 0.0f);
	eqp.bassFreq01 = readRawParam(apvts, "bass_freq", 0.5f);
	eqp.trebleSigned = readRawParam(apvts, "treble", 0.0f);
	eqp.trebleFreq01 = readRawParam(apvts, "treble_freq", 0.5f);
	eqCurve_.setParams(eqp);

	delayCurve_.setAmounts(readRawParam(apvts, "delay_amount", 0.0f),
	                       readRawParam(apvts, "delay_rate", 0.5f));
	stutterCurve_.setAmounts(readBoolParam(apvts, "stutter_trig", false) ? 1.0f : 0.0f,
	                         readRawParam(apvts, "stutter_rate", 0.5f));
	reverbCurve_.setAmounts(readRawParam(apvts, "reverb_room", 0.6f),
	                        readRawParam(apvts, "reverb_amount", 0.0f));

	// Stage 9 & 10: Separated Compressor & Sidechain Duck visualizers
	ui::CompScMeter::Params cp;
	cp.compThresh01 = readRawParam(apvts, "comp_thresh", 0.0f);
	cp.compRatio01 = readRawParam(apvts, "comp_ratio", 0.5f);
	cp.compBlend01 = readRawParam(apvts, "comp_blend", 1.0f);
	cp.compGrDb = lastCompGrDb_;
	cp.sidechainDuck01 = readRawParam(apvts, "sidechain_duck", 0.0f);
	cp.sidechainShape01 = readRawParam(apvts, "sidechain_shape", 0.36f);
	cp.sidechainDuckGain = lastSidechainDuckGain_;
	compMeter_.setParams(cp);
	scMeter_.setParams(cp);
}

void FxRackView::paintRack(juce::Graphics& g, juce::Rectangle<int> bounds) {
	auto subBar = bounds.reduced(6, 4).withHeight(20).toFloat();
	g.setColour(Theme::colour(0xff101317u));
	g.fillRoundedRectangle(subBar, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawRoundedRectangle(subBar, 4.0f, 1.0f);

	static constexpr std::array<const char*, 10> kStageTitles = {
	    "1. DUAL FILTER", "2. DRIVE & FOLD", "3. LO-FI CRUSH", "4. MOD FX / GRAIN", "5. 2-BAND EQ",
	    "6. DELAY",       "7. STUTTER",      "8. REVERB",      "9. COMPRESSOR",    "10. SIDECHAIN DUCK",
	};
	for (int i = 0; i < 10; ++i) {
		const auto& box = stageBoxes_[static_cast<std::size_t>(i)];
		Theme::drawSilkscreenModuleBox(g, box);
		const bool active = (lastStageActiveMask_ & (1u << i)) != 0u;
		ui::drawStageLed(g, {box.getX() + 10.0f, box.getY() + 10.0f}, active);
		g.setColour(Theme::colour(Theme::kTextPrimary));
		g.setFont(Theme::makeFont(9.5f, true));
		const float rightPad = (i == 0) ? 92.0f
		                     : (i == 3) ? 84.0f
		                     : (i == 6) ? 60.0f
		                     : (i == 7) ? 80.0f
		                                : 14.0f;
		g.drawText(kStageTitles[static_cast<std::size_t>(i)],
		           juce::Rectangle<float>(box.getX() + 18.0f, box.getY() + 3.0f,
		                                  std::max(24.0f, box.getWidth() - 18.0f - rightPad), 14.0f),
		           juce::Justification::centredLeft, true);
	}

	// Silkscreen -> arrows between adjacent stages
	for (int r = 0; r < 2; ++r) {
		for (int col = 0; col < 4; ++col) {
			const auto& a = stageBoxes_[static_cast<std::size_t>(r * 5 + col)];
			const auto& b = stageBoxes_[static_cast<std::size_t>(r * 5 + col + 1)];
			Theme::drawSignalFlowArrow(g, {a.getRight() + 1.0f, a.getCentreY()},
			                           {b.getX() - 1.0f, b.getCentreY()});
		}
	}

	if (stageBoxes_[4].getWidth() > 0.0f && stageBoxes_[5].getWidth() > 0.0f) {
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(8.5f, false, true));
		const float midY = 0.5f * (stageBoxes_[0].getBottom() + stageBoxes_[5].getY()) - 6.0f;
		g.drawText("ROW 1 -> ROW 2: FILTER -> DRIVE & FOLD -> CRUSH -> MODFX -> EQ -> DELAY -> STUTTER -> REVERB -> COMPRESSOR -> SIDECHAIN DUCK",
		           juce::Rectangle<float>(stageBoxes_[0].getX(), midY,
		                                  stageBoxes_[4].getRight() - stageBoxes_[0].getX(), 12.0f),
		           juce::Justification::centred, true);
	}
}

void FxRackView::layoutRack(juce::Rectangle<int> bounds) {
	auto area = bounds.reduced(6, 4);
	auto subRow = area.removeFromTop(20).reduced(6, 0);
	subBarHint_.setBounds(subRow.removeFromRight(std::min(360, subRow.getWidth() / 2)));
	subBarTitle_.setBounds(subRow);
	area.removeFromTop(5);

	const int arrowW = 12;
	const int bridgeH = 16;
	const int rowH = std::max(180, (area.getHeight() - bridgeH) / 2);
	auto row1 = area.removeFromTop(rowH);
	area.removeFromTop(bridgeH);
	auto row2 = area;

	const int cardW = std::max(150, (row1.getWidth() - arrowW * 4) / 5);
	for (int i = 0; i < 5; ++i) {
		const int x = row1.getX() + i * (cardW + arrowW);
		const int w = (i == 4) ? std::max(150, row1.getRight() - x) : cardW;
		stageBoxes_[static_cast<std::size_t>(i)] = juce::Rectangle<int>(x, row1.getY(), w, row1.getHeight()).toFloat();
		stageBoxes_[static_cast<std::size_t>(5 + i)] = juce::Rectangle<int>(x, row2.getY(), w, row2.getHeight()).toFloat();
	}

	auto innerOf = [this](int idx) {
		auto r = stageBoxes_[static_cast<std::size_t>(idx)].toNearestInt().reduced(6, 5);
		r.removeFromTop(18);
		return r;
	};

	// 1. DUAL FILTER (route in header + lpf/hpf mode row + FilterCurveDisplay + 6 filter knobs in 3x2 grid)
	{
		const auto box = stageBoxes_[0].toNearestInt();
		filterRoute_.combo.setBounds(box.getRight() - 88, box.getY() + 2, 82, 16);
		auto r = innerOf(0);
		auto modeRow = r.removeFromTop(18);
		const int mw = std::max(50, (modeRow.getWidth() - 4) / 2);
		lpfMode_.combo.setBounds(modeRow.removeFromLeft(mw));
		modeRow.removeFromLeft(4);
		hpfMode_.combo.setBounds(modeRow);
		r.removeFromTop(3);
		const int knobH = std::clamp(r.getHeight() * 62 / 100, 108, 134);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		filterCurve_.setBounds(r);
		ui::layoutKnobGrid({&lpfFreqKnob_, &lpfResKnob_, &lpfMorphKnob_, &hpfFreqKnob_, &hpfResKnob_, &hpfMorphKnob_},
		                   kr, 3, 26, 36, 34, 44);
	}

	// 2. DRIVE & FOLD
	{
		auto r = innerOf(1);
		const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(4);
		driveCurve_.setBounds(r);
		ui::layoutKnobRow({&wavefoldKnob_, &clippingKnob_}, kr, 26, 36);
	}

	// 3. LO-FI CRUSH
	{
		auto r = innerOf(2);
		const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(4);
		lofiCurve_.setBounds(r);
		ui::layoutKnobRow({&srrKnob_, &bitcrushKnob_}, kr, 26, 36);
	}

	// 4. MOD FX / GRAIN
	{
		const auto box = stageBoxes_[3].toNearestInt();
		modfxType_.combo.setBounds(box.getRight() - 80, box.getY() + 2, 74, 16);
		auto r = innerOf(3);
		const int knobH = std::clamp(r.getHeight() * 60 / 100, 96, 130);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		modCurve_.setBounds(r);
		ui::layoutKnobGrid({&modfxRateKnob_, &modfxDepthKnob_, &modfxFeedbackKnob_, &modfxOffsetKnob_}, kr, 2, 26, 36,
		                   34, 44);
	}

	// 5. 2-BAND EQ
	{
		auto r = innerOf(4);
		const int knobH = std::clamp(r.getHeight() * 58 / 100, 96, 130);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		eqCurve_.setBounds(r);
		ui::layoutKnobGrid({&bassKnob_, &bassFreqKnob_, &trebleKnob_, &trebleFreqKnob_}, kr, 2, 26, 36, 34, 44);
	}

	// 6. DELAY
	{
		auto r = innerOf(5);
		auto padRow = r.removeFromTop(20);
		const int pw = std::max(50, (padRow.getWidth() - 4) / 2);
		delayPingPong_.pad.setBounds(padRow.removeFromLeft(pw));
		padRow.removeFromLeft(4);
		delayAnalog_.pad.setBounds(padRow);
		r.removeFromTop(3);
		auto syncRow = r.removeFromTop(20);
		const int sw = std::max(50, (syncRow.getWidth() - 4) / 2);
		delaySync_.combo.setBounds(syncRow.removeFromLeft(sw));
		syncRow.removeFromLeft(4);
		delaySyncType_.combo.setBounds(syncRow);
		r.removeFromTop(3);
		const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		delayCurve_.setBounds(r);
		ui::layoutKnobRow({&delayRateKnob_, &delayAmountKnob_}, kr, 26, 36);
	}

	// 7. STUTTER
	{
		const auto box = stageBoxes_[6].toNearestInt();
		stutterHoldPad_.setBounds(box.getRight() - 56, box.getY() + 2, 50, 16);
		auto r = innerOf(6);
		auto flagRow = r.removeFromTop(20);
		const int fw = std::max(38, (flagRow.getWidth() - 4) / 3);
		stutterQuantized_.pad.setBounds(flagRow.removeFromLeft(fw));
		flagRow.removeFromLeft(2);
		stutterReverse_.pad.setBounds(flagRow.removeFromLeft(fw));
		flagRow.removeFromLeft(2);
		stutterPingPong_.pad.setBounds(flagRow);
		r.removeFromTop(3);
		const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		stutterCurve_.setBounds(r);
		stutterRateKnob_.setBounds(kr.reduced(std::max(0, (kr.getWidth() - 78) / 2), 0));
	}

	// 8. REVERB
	{
		const auto box = stageBoxes_[7].toNearestInt();
		reverbModel_.combo.setBounds(box.getRight() - 76, box.getY() + 2, 70, 16);
		auto r = innerOf(7);
		const int knobH = std::clamp(r.getHeight() * 64 / 100, 108, 136);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		reverbCurve_.setBounds(r);
		ui::layoutKnobGrid({&reverbAmountKnob_, &reverbRoomKnob_, &reverbDampKnob_,
		                    &reverbWidthKnob_, &reverbHpfKnob_, &reverbLpfKnob_},
		                   kr, 3, 26, 36, 34, 44);
	}

	// 9. COMPRESSOR (separated card)
	{
		auto r = innerOf(8);
		const int knobH = std::clamp(r.getHeight() * 64 / 100, 108, 136);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		compMeter_.setBounds(r);
		ui::layoutKnobGrid({&compThreshKnob_, &compRatioKnob_, &compAttackKnob_,
		                    &compReleaseKnob_, &compHpfKnob_, &compBlendKnob_},
		                   kr, 3, 26, 36, 34, 44);
	}

	// 10. SIDECHAIN DUCK (separated card)
	{
		auto r = innerOf(9);
		auto syncRow = r.removeFromTop(20);
		const int sw = std::max(50, (syncRow.getWidth() - 4) / 2);
		sidechainSync_.combo.setBounds(syncRow.removeFromLeft(sw));
		syncRow.removeFromLeft(4);
		sidechainSyncType_.combo.setBounds(syncRow);
		r.removeFromTop(3);
		const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
		auto kr = r.removeFromBottom(knobH);
		r.removeFromBottom(3);
		scMeter_.setBounds(r);
		ui::layoutKnobRow({&sidechainDuckKnob_, &sidechainShapeKnob_}, kr, 26, 36);
	}
}

void FxRackView::resized() {
	const auto bounds = getLocalBounds();
	if (bounds.getWidth() <= 0 || bounds.getHeight() <= 0) {
		return;
	}
	viewport_.setBounds(bounds);
	const int sb = viewport_.getScrollBarThickness();
	const bool needH = bounds.getWidth() < kMinRackContentW;
	const bool needV = bounds.getHeight() < kMinRackContentH;
	const int cw = std::max(kMinRackContentW, bounds.getWidth() - (needV ? sb : 0));
	const int ch = std::max(kMinRackContentH, bounds.getHeight() - (needH ? sb : 0));
	canvas_.setSize(cw, ch);
	canvas_.resized();
}

} // namespace deluge::vst
