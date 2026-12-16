#include "plugins/deluge_synth/SynthMainView.h"
#include "common/ui/deluge_theme.h"
#include "gui/menu_item/value_scaling.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/patch/patch_cable.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace deluge::vst {

namespace Theme = ui::Theme;
namespace params = deluge::modulation::params;

namespace {

constexpr int32_t kMaxCableQ31 = 1073741824;

[[nodiscard]] int32_t signedNormToCableQ31(float depthSigned) noexcept {
	const double clamped = std::clamp(static_cast<double>(depthSigned), -1.0, 1.0);
	const long long q = std::llround(clamped * static_cast<double>(kMaxCableQ31));
	return static_cast<int32_t>(std::clamp<long long>(q, -kMaxCableQ31, kMaxCableQ31));
}

[[nodiscard]] float cableQ31ToSignedNorm(int32_t q31) noexcept {
	return static_cast<float>(std::clamp(static_cast<double>(q31) / static_cast<double>(kMaxCableQ31), -1.0, 1.0));
}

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

[[nodiscard]] const char* lpfShortName(int idx) noexcept {
	switch (idx) {
	case 0:
		return "12dB";
	case 1:
		return "24dB";
	case 2:
		return "24dB Drive";
	case 3:
		return "SVF Band";
	case 4:
		return "SVF Notch";
	default:
		return "Off";
	}
}

[[nodiscard]] const char* hpfShortName(int idx) noexcept {
	switch (idx) {
	case 0:
		return "SVF Band";
	case 1:
		return "SVF Notch";
	case 2:
		return "HP Lad";
	default:
		return "Off";
	}
}

[[nodiscard]] const char* routeShortName(int idx) noexcept {
	switch (idx) {
	case 1:
		return "L->H";
	case 2:
		return "Par";
	default:
		return "H->L";
	}
}

} // namespace

// ============================================================================
// SynthMainView::ScrollableTabPage
// ============================================================================

SynthMainView::ScrollableTabPage::ScrollableTabPage(int minContentW, int minContentH)
    : minW_(minContentW), minH_(minContentH) {
	viewport_.setViewedComponent(&content_, false);
	viewport_.setScrollBarsShown(true, true);
	addAndMakeVisible(viewport_);
}

void SynthMainView::ScrollableTabPage::setPaintCallback(std::function<void(juce::Graphics&, juce::Rectangle<int>)> fn) {
	content_.onPaint = std::move(fn);
}

void SynthMainView::ScrollableTabPage::setLayoutCallback(std::function<void(juce::Rectangle<int>)> fn) {
	content_.onLayout = std::move(fn);
}

void SynthMainView::ScrollableTabPage::resized() {
	const auto bounds = getLocalBounds();
	if (bounds.getWidth() <= 0 || bounds.getHeight() <= 0) {
		return;
	}
	viewport_.setBounds(bounds);
	const int sb = viewport_.getScrollBarThickness();
	const int cw = std::max(minW_, bounds.getWidth() - (bounds.getHeight() < minH_ ? sb : 0));
	const int ch = std::max(minH_, bounds.getHeight() - (bounds.getWidth() < minW_ ? sb : 0));
	content_.setSize(cw, ch);
	content_.resized();
}

void SynthMainView::ScrollableTabPage::ContentCanvas::paint(juce::Graphics& g) {
	g.fillAll(Theme::colour(Theme::kBgChassis));
	if (onPaint) {
		onPaint(g, getLocalBounds());
	}
}

void SynthMainView::ScrollableTabPage::ContentCanvas::resized() {
	if (onLayout && getWidth() > 0 && getHeight() > 0) {
		onLayout(getLocalBounds());
	}
}

// ============================================================================
// SynthMainView::UnisonStackDisplay
// ============================================================================

void SynthMainView::UnisonStackDisplay::setValues(int numVoices, int detune, int spread) {
	const int n = std::clamp(numVoices, 1, 8);
	const int d = std::clamp(detune, 0, 50);
	const int s = std::clamp(spread, 0, 50);
	if (numVoices_ != n || detune_ != d || spread_ != s) {
		numVoices_ = n;
		detune_ = d;
		spread_ = s;
		repaint();
	}
}

void SynthMainView::UnisonStackDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto area = outer.reduced(8.0f, 6.0f);
	if (area.getWidth() < 32.0f || area.getHeight() < 24.0f) {
		return;
	}

	g.setColour(Theme::colour(Theme::kGoldHighlight));
	g.setFont(Theme::makeFont(9.5f, true, true));
	g.drawText("UNISON STACK: " + juce::String(numVoices_) + " VOICES  |  DETUNE " + juce::String(detune_)
	               + "  |  SPREAD " + juce::String(spread_),
	           area.withHeight(14.0f), juce::Justification::centredLeft, true);

	const float cx = area.getCentreX();
	const float yTop = area.getY() + 20.0f;
	const float yBot = area.getBottom() - 4.0f;
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(cx, yTop, cx, yBot, 1.0f);

	const float sprNorm = static_cast<float>(spread_) / 50.0f;
	const float detNorm = static_cast<float>(detune_) / 50.0f;
	const float maxHalfW = area.getWidth() * (0.08f + 0.38f * std::max(sprNorm, detNorm * 0.6f));
	for (int v = 0; v < numVoices_; ++v) {
		const float off = (numVoices_ == 1) ? 0.0f : (static_cast<float>(v) / static_cast<float>(numVoices_ - 1) - 0.5f) * 2.0f;
		const float x = cx + off * maxHalfW;
		const float h = (yBot - yTop) * (1.0f - std::abs(off) * detNorm * 0.32f);
		const juce::Colour col = (off < -0.05f) ? Theme::colour(Theme::kPadCyan)
		                       : (off > 0.05f)  ? Theme::colour(Theme::kPadMagenta)
		                                        : Theme::colour(Theme::kPadMint);
		g.setColour(col);
		g.drawLine(x, yBot, x, yBot - h, 4.0f);
	}
}

// ============================================================================
// SynthMainView
// ============================================================================

SynthMainView::SynthMainView(SynthProcessor& processor)
    : processor_(processor), matrixPanel_(processor) {
	tabs_.setTabBarDepth(30);
	tabs_.setOutline(0);

	buildSynthTab();
	buildMatrixTab();
	buildFxTab();
	buildArpTab();
	buildGlbTab();

	const juce::Colour bg = Theme::colour(Theme::kBgChassis);
	tabs_.addTab("SYNTH", bg, synthPage_.get(), false);
	tabs_.addTab("MATRIX", bg, &matrixPanel_, false);
	tabs_.addTab("FX", bg, fxPage_.get(), false);
	tabs_.addTab("ARP", bg, arpPage_.get(), false);
	tabs_.addTab("GLB", bg, glbPage_.get(), false);
	addAndMakeVisible(tabs_);

	// Pre-layout hidden tabs at default size so unvisited child components have valid bounds
	synthPage_->setSize(1124, 642);
	matrixPanel_.setSize(1124, 642);
	fxPage_->setSize(1124, 642);
	arpPage_->setSize(1124, 642);
	glbPage_->setSize(1124, 642);
	synthPage_->resized();
	matrixPanel_.resized();
	fxPage_->resized();
	arpPage_->resized();
	glbPage_->resized();

	refreshFromProcessor();
}

SynthMainView::~SynthMainView() {
	clearAllAttachments();
	tabs_.clearTabs();
}

void SynthMainView::clearAllAttachments() {
	for (auto* k : allKnobs_) {
		if (k != nullptr) {
			k->clearBinding();
		}
	}
	auto clearCombo = [](ComboControl& c) { c.attachment.reset(); };
	auto clearPad = [](PadToggleControl& p) { p.attachment.reset(); };

	clearCombo(osc1Type_);
	clearCombo(osc2Type_);
	clearPad(oscSync_);
	clearPad(mod2ToMod1_);
	clearCombo(lpfMode_);
	clearCombo(filterRoute_);
	clearCombo(hpfMode_);
	filterCurve_.clearBinding();
	envGraph_.clearBinding();
	lfoTypeAtt_.reset();
	clearCombo(lfo1Sync_);
	clearCombo(lfo1SyncType_);

	clearCombo(modfxType_);
	eqCurve_.clearBinding();
	clearPad(delayPingPong_);
	clearPad(delayAnalog_);
	clearCombo(delaySync_);
	clearCombo(delaySyncType_);
	stutterHoldAtt_.reset();
	clearPad(stutterQuantized_);
	clearPad(stutterReverse_);
	clearPad(stutterPingPong_);
	clearCombo(reverbModel_);
	clearCombo(sidechainSync_);
	clearCombo(sidechainSyncType_);

	clearCombo(arpMode_);
	clearCombo(arpNoteMode_);
	clearCombo(arpOctMode_);
	clearCombo(arpSync_);
	clearCombo(arpSyncType_);
	clearCombo(arpMpeVelocity_);
	clearPad(arpRandLock_);

	clearPad(mpeEnabled_);
	clearCombo(synthMode_);
	clearCombo(polyphony_);
}

void SynthMainView::bindCombo(ComboControl& ctrl, const char* paramId, juce::Component& parent) {
	ctrl.paramId = paramId;
	allBoundParamIds_.emplace_back(paramId);
	auto& apvts = processor_.getApvts();
	if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter(paramId))) {
		ctrl.combo.addItemList(choice->choices, 1);
	}
	ctrl.combo.setJustificationType(juce::Justification::centredLeft);
	parent.addAndMakeVisible(ctrl.combo);
	if (apvts.getParameter(paramId) != nullptr) {
		ctrl.attachment =
		    std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, paramId, ctrl.combo);
	}
}

void SynthMainView::bindPadToggle(PadToggleControl& ctrl, const char* paramId, juce::Component& parent) {
	ctrl.paramId = paramId;
	allBoundParamIds_.emplace_back(paramId);
	auto& apvts = processor_.getApvts();
	parent.addAndMakeVisible(ctrl.pad);

	if (auto* param = apvts.getParameter(paramId)) {
		ctrl.pad.onStateChange = [this, &ctrl](bool active, float) {
			if (ctrl.attachment != nullptr) {
				ctrl.attachment->setValueAsCompleteGesture(active ? 1.0f : 0.0f);
			}
			else if (auto* p = processor_.getApvts().getParameter(ctrl.paramId)) {
				p->setValueNotifyingHost(active ? 1.0f : 0.0f);
			}
			refreshFromProcessor();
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

void SynthMainView::configureKnob(ui::DelugeKnob& knob, const char* paramId, juce::Component& parent, bool supportsMod) {
	knob.bindParameter(processor_.getApvts(), paramId);
	parent.addAndMakeVisible(knob);
	allKnobs_.push_back(&knob);
	allBoundParamIds_.emplace_back(paramId);
	if (supportsMod) {
		wireKnobModCallbacks(knob, paramId);
	}
	knob.slider().onValueChange = [this, &knob]() { updateHoverReadout(knob); };
}

void SynthMainView::wireKnobModCallbacks(ui::DelugeKnob& knob, std::string paramId) {
	const int32_t baseEngineId = SynthParamBridge::patchedEngineParamIdForApvtsId(paramId);
	if (baseEngineId < 0) {
		return;
	}
	knob.canAcceptModSource = [this, paramId](PatchSource src) {
		const int32_t destParam = SynthParamBridge::resolveModDestParamId(paramId, src);
		if (destParam < 0) {
			return false;
		}
		ParamDescriptor desc;
		desc.setToHaveParamOnly(destParam);
		return processor_.canSourcePatchToParam(src, desc.data);
	};
	knob.onModDrop = [this, paramId](PatchSource src) {
		const int32_t destParam = SynthParamBridge::resolveModDestParamId(paramId, src);
		if (destParam < 0) {
			return;
		}
		ParamDescriptor desc;
		desc.setToHaveParamOnly(destParam);
		if (processor_.pushModCommand(src, desc.data, signedNormToCableQ31(0.35f))) {
			refreshFromProcessor();
			if (onCableSummaryChanged) {
				onCableSummaryChanged();
			}
		}
	};
	knob.onModDepthChange = [this, paramId](PatchSource src, float depthSigned) {
		const int32_t destParam = SynthParamBridge::resolveModDestParamId(paramId, src);
		if (destParam < 0) {
			return;
		}
		ParamDescriptor desc;
		desc.setToHaveParamOnly(destParam);
		const int32_t q31 = signedNormToCableQ31(depthSigned);
		if (q31 != 0) {
			(void)processor_.pushModCommand(src, desc.data, q31);
		}
		else {
			(void)processor_.deleteModCable(src, desc.data);
		}
		refreshFromProcessor();
		if (onCableSummaryChanged) {
			onCableSummaryChanged();
		}
	};
	knob.onModRemove = [this, paramId](PatchSource src) {
		const int32_t destParam = SynthParamBridge::resolveModDestParamId(paramId, src);
		if (destParam < 0) {
			return;
		}
		ParamDescriptor desc;
		desc.setToHaveParamOnly(destParam);
		if (processor_.deleteModCable(src, desc.data)) {
			refreshFromProcessor();
			if (onCableSummaryChanged) {
				onCableSummaryChanged();
			}
		}
	};
}

void SynthMainView::updateHoverReadout(ui::DelugeKnob& knob) {
	if (!onHoveredParamText) {
		return;
	}
	const double val = knob.slider().getValue();
	const int pct = static_cast<int>(std::lround(knob.slider().valueToProportionOfLength(val) * 100.0));
	onHoveredParamText(juce::String(pct).paddedLeft('0', 3));
}

void SynthMainView::setSelectedModSource(PatchSource src) {
	selectedModSource_ = (selectedModSource_ == src) ? PatchSource::NONE : src;
	for (auto& pill : exprModPills_) {
		pill.setSelected(pill.getSource() == selectedModSource_);
	}
	for (auto& pill : envHeaderPills_) {
		pill.setSelected(pill.getSource() == selectedModSource_);
	}
	for (auto& pill : lfoHeaderPills_) {
		pill.setSelected(pill.getSource() == selectedModSource_);
	}
	scHeaderPill_.setSelected(scHeaderPill_.getSource() == selectedModSource_);
	matrixPanel_.setSelectedSource(selectedModSource_);
}

// ============================================================================
// TAB 1: SYNTH
// ============================================================================

void SynthMainView::buildSynthTab() {
	synthPage_ = std::make_unique<ScrollableTabPage>(1020, 560);
	auto& c = synthPage_->content();

	modeBannerLabel_.setFont(Theme::makeFont(10.5f, true));
	modeBannerLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kPadCyan));
	c.addAndMakeVisible(modeBannerLabel_);

	modeBannerHintLabel_.setText("Select DX7 in Osc 1/2 for 6-Op FM; header mode FM = 2-Mod/2-Car FM",
	                               juce::dontSendNotification);
	modeBannerHintLabel_.setJustificationType(juce::Justification::centredRight);
	modeBannerHintLabel_.setFont(Theme::makeFont(9.5f, false, true));
	modeBannerHintLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextSecondary));
	c.addAndMakeVisible(modeBannerHintLabel_);

	// OSC 1
	osc1HeaderLabel_.setText("OSC 1", juce::dontSendNotification);
	osc1HeaderLabel_.setFont(Theme::makeFont(10.0f, true));
	osc1HeaderLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	c.addAndMakeVisible(osc1HeaderLabel_);

	bindCombo(osc1Type_, "osc1_type", c);
	c.addAndMakeVisible(osc1WaveDisplay_);
	osc1Dx7Scope_.onOpMaskChanged = [this](uint8_t mask) { processor_.setDx7OpMask(0, mask); };
	osc1Dx7Scope_.onFeedbackChanged = [this](int fb) { processor_.setDx7Feedback(0, static_cast<uint8_t>(fb)); };
	osc1Dx7Scope_.onEngineModeChanged = [this](ui::Dx7AlgoScope::EngineMode m) {
		processor_.setDx7EngineMode(0, static_cast<uint8_t>(m));
		glbDx7EngineCombo_.setSelectedId(static_cast<int>(m) + 1, juce::dontSendNotification);
	};
	c.addChildComponent(osc1Dx7Scope_);

	osc1Dx7FmNote_.setText("FM MODE OVERRIDES OscType::DX7 -> 2-Mod/2-Car FM", juce::dontSendNotification);
	osc1Dx7FmNote_.setFont(Theme::makeFont(8.5f, true, true));
	osc1Dx7FmNote_.setColour(juce::Label::backgroundColourId, Theme::colour(0xff261808u));
	osc1Dx7FmNote_.setColour(juce::Label::textColourId, Theme::colour(0xffFFD06Bu));
	osc1Dx7FmNote_.setJustificationType(juce::Justification::centred);
	c.addChildComponent(osc1Dx7FmNote_);

	configureKnob(osc1VolKnob_, "osc1_vol", c);
	configureKnob(osc1PwKnob_, "osc1_pw", c);
	configureKnob(osc1WaveKnob_, "osc1_wave", c);
	configureKnob(osc1SemiKnob_, "osc1_transpose", c, false);
	configureKnob(osc1CentsKnob_, "osc1_cents", c, false);
	configureKnob(mod1VolKnob_, "mod1_vol", c);
	configureKnob(mod1FbKnob_, "mod1_fb", c);
	configureKnob(car1FbKnob_, "car1_fb", c);

	// OSC 2 & MIX
	osc2HeaderLabel_.setText("OSC 2 & MIX", juce::dontSendNotification);
	osc2HeaderLabel_.setFont(Theme::makeFont(10.0f, true));
	osc2HeaderLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	c.addAndMakeVisible(osc2HeaderLabel_);

	bindPadToggle(oscSync_, "osc_sync", c);
	bindCombo(osc2Type_, "osc2_type", c);
	c.addAndMakeVisible(osc2WaveDisplay_);
	osc2Dx7Scope_.onOpMaskChanged = [this](uint8_t mask) { processor_.setDx7OpMask(1, mask); };
	osc2Dx7Scope_.onFeedbackChanged = [this](int fb) { processor_.setDx7Feedback(1, static_cast<uint8_t>(fb)); };
	osc2Dx7Scope_.onEngineModeChanged = [this](ui::Dx7AlgoScope::EngineMode m) {
		processor_.setDx7EngineMode(1, static_cast<uint8_t>(m));
		glbDx7EngineCombo_.setSelectedId(static_cast<int>(m) + 1, juce::dontSendNotification);
	};
	c.addChildComponent(osc2Dx7Scope_);

	osc2Dx7FmNote_.setText("FM MODE OVERRIDES OscType::DX7 -> 2-Mod/2-Car FM", juce::dontSendNotification);
	osc2Dx7FmNote_.setFont(Theme::makeFont(8.5f, true, true));
	osc2Dx7FmNote_.setColour(juce::Label::backgroundColourId, Theme::colour(0xff261808u));
	osc2Dx7FmNote_.setColour(juce::Label::textColourId, Theme::colour(0xffFFD06Bu));
	osc2Dx7FmNote_.setJustificationType(juce::Justification::centred);
	c.addChildComponent(osc2Dx7FmNote_);

	configureKnob(osc2VolKnob_, "osc2_vol", c);
	configureKnob(osc2PwKnob_, "osc2_pw", c);
	configureKnob(osc2WaveKnob_, "osc2_wave", c);
	configureKnob(osc2SemiKnob_, "osc2_transpose", c, false);
	configureKnob(osc2CentsKnob_, "osc2_cents", c, false);
	configureKnob(noiseVolKnob_, "noise_vol", c);
	configureKnob(mod2VolKnob_, "mod2_vol", c);
	configureKnob(mod2FbKnob_, "mod2_fb", c);
	configureKnob(car2FbKnob_, "car2_fb", c);
	bindPadToggle(mod2ToMod1_, "mod2_to_mod1", c);

	// DUAL FILTER
	filterHeaderLabel_.setText("DUAL FILTER", juce::dontSendNotification);
	filterHeaderLabel_.setFont(Theme::makeFont(10.0f, true));
	filterHeaderLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	c.addAndMakeVisible(filterHeaderLabel_);

	bindCombo(lpfMode_, "lpf_mode", c);
	bindCombo(filterRoute_, "filter_route", c);
	bindCombo(hpfMode_, "hpf_mode", c);
	filterCurve_.bindFrequencyParams(processor_.getApvts(), "lpf_freq", "hpf_freq");
	c.addAndMakeVisible(filterCurve_);

	configureKnob(lpfFreqKnob_, "lpf_freq", c);
	configureKnob(lpfResKnob_, "lpf_res", c);
	configureKnob(lpfMorphKnob_, "lpf_morph", c);
	configureKnob(hpfFreqKnob_, "hpf_freq", c);
	configureKnob(hpfResKnob_, "hpf_res", c);
	configureKnob(hpfMorphKnob_, "hpf_morph", c);

	// VOICE OUT + EXPRESSION MOD SOURCES
	voiceOutHeaderLabel_.setText("VOICE OUT", juce::dontSendNotification);
	voiceOutHeaderLabel_.setFont(Theme::makeFont(10.0f, true));
	voiceOutHeaderLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	c.addAndMakeVisible(voiceOutHeaderLabel_);

	configureKnob(volumeKnob_, "volume", c);
	configureKnob(panKnob_, "pan", c);
	configureKnob(pitchKnob_, "pitch", c);
	configureKnob(portamentoKnob_, "portamento", c, false);

	exprModTitleLabel_.setText("EXPRESSION MOD SOURCES (Drag -> Knob)", juce::dontSendNotification);
	exprModTitleLabel_.setFont(Theme::makeFont(8.5f, true));
	exprModTitleLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	c.addAndMakeVisible(exprModTitleLabel_);
	for (auto& pill : exprModPills_) {
		pill.onClicked = [this](PatchSource s) { setSelectedModSource(s); };
		c.addAndMakeVisible(pill);
	}

	// MOD DOCK: ENV 1-4
	for (int i = 0; i < 4; ++i) {
		auto& btn = envSubTabBtns_[static_cast<std::size_t>(i)];
		btn.setClickingTogglesState(false);
		btn.onClick = [this, i]() { syncDynamicEnvTab(i); };
		c.addAndMakeVisible(btn);

		auto& pill = envHeaderPills_[static_cast<std::size_t>(i)];
		pill.onClicked = [this](PatchSource s) { setSelectedModSource(s); };
		c.addAndMakeVisible(pill);
	}
	c.addAndMakeVisible(envGraph_);
	c.addAndMakeVisible(envAttackKnob_);
	c.addAndMakeVisible(envDecayKnob_);
	c.addAndMakeVisible(envSustainKnob_);
	c.addAndMakeVisible(envReleaseKnob_);
	for (auto* ek : {&envAttackKnob_, &envDecayKnob_, &envSustainKnob_, &envReleaseKnob_}) {
		ek->slider().onValueChange = [this, ek]() { updateHoverReadout(*ek); };
		allKnobs_.push_back(ek);
	}
	for (int e = 1; e <= 4; ++e) {
		allBoundParamIds_.push_back("env" + std::to_string(e) + "_attack");
		allBoundParamIds_.push_back("env" + std::to_string(e) + "_decay");
		allBoundParamIds_.push_back("env" + std::to_string(e) + "_sustain");
		allBoundParamIds_.push_back("env" + std::to_string(e) + "_release");
	}

	// MOD DOCK: LFO 1-4
	for (int i = 0; i < 4; ++i) {
		auto& btn = lfoSubTabBtns_[static_cast<std::size_t>(i)];
		btn.setClickingTogglesState(false);
		btn.onClick = [this, i]() { syncDynamicLfoTab(i); };
		c.addAndMakeVisible(btn);

		auto& pill = lfoHeaderPills_[static_cast<std::size_t>(i)];
		pill.onClicked = [this](PatchSource s) { setSelectedModSource(s); };
		c.addAndMakeVisible(pill);
	}
	c.addAndMakeVisible(lfoGraph_);
	if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(processor_.getApvts().getParameter("lfo1_type"))) {
		lfoTypeCombo_.addItemList(choice->choices, 1);
	}
	c.addAndMakeVisible(lfoTypeCombo_);
	bindCombo(lfo1Sync_, "lfo1_sync", c);
	bindCombo(lfo1SyncType_, "lfo1_sync_type", c);
	lfoLocalHintLabel_.setText("LOCAL VOICE LFO", juce::dontSendNotification);
	lfoLocalHintLabel_.setFont(Theme::makeFont(9.0f, true, true));
	lfoLocalHintLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	lfoLocalHintLabel_.setJustificationType(juce::Justification::centred);
	c.addChildComponent(lfoLocalHintLabel_);
	c.addAndMakeVisible(lfoRateKnob_);
	lfoRateKnob_.slider().onValueChange = [this]() { updateHoverReadout(lfoRateKnob_); };
	allKnobs_.push_back(&lfoRateKnob_);
	for (int l = 1; l <= 4; ++l) {
		allBoundParamIds_.push_back("lfo" + std::to_string(l) + "_type");
		allBoundParamIds_.push_back("lfo" + std::to_string(l) + "_rate");
	}

	syncDynamicEnvTab(0);
	syncDynamicLfoTab(0);

	synthPage_->setPaintCallback([this](juce::Graphics& g, juce::Rectangle<int> bounds) {
		auto bannerRect = bounds.reduced(6, 4).withHeight(22).toFloat();
		g.setColour(Theme::colour(0xff10141Bu));
		g.fillRoundedRectangle(bannerRect, 4.0f);
		g.setColour(Theme::colour(Theme::kPadCyan).withAlpha(0.32f));
		g.drawRoundedRectangle(bannerRect, 4.0f, 1.0f);
		for (const auto& box : synthBoxes_) {
			Theme::drawSilkscreenModuleBox(g, box);
		}
	});

	synthPage_->setLayoutCallback([this](juce::Rectangle<int> bounds) {
		auto area = bounds.reduced(6, 4);
		auto banner = area.removeFromTop(22);
		modeBannerHintLabel_.setBounds(banner.removeFromRight(std::min(430, banner.getWidth() / 2)));
		modeBannerLabel_.setBounds(banner.reduced(6, 0));

		area.removeFromTop(5);
		const int lowerH = std::clamp(static_cast<int>(static_cast<float>(area.getHeight()) * 0.41f), 192, 240);
		auto lowerRow = area.removeFromBottom(lowerH);
		area.removeFromBottom(6);
		auto upperRow = area;

		// 4 columns in upperRow: OSC1 (25%), OSC2 (26%), FILTER (27.5%), VOICE OUT (21.5%)
		const int uw = upperRow.getWidth();
		const int gap = 6;
		const int w1 = static_cast<int>(static_cast<float>(uw - gap * 3) * 0.250f);
		const int w2 = static_cast<int>(static_cast<float>(uw - gap * 3) * 0.260f);
		const int w3 = static_cast<int>(static_cast<float>(uw - gap * 3) * 0.275f);
		auto c1 = upperRow.removeFromLeft(w1);
		upperRow.removeFromLeft(gap);
		auto c2 = upperRow.removeFromLeft(w2);
		upperRow.removeFromLeft(gap);
		auto c3 = upperRow.removeFromLeft(w3);
		upperRow.removeFromLeft(gap);
		auto c4 = upperRow;

		synthBoxes_[0] = c1.toFloat();
		synthBoxes_[1] = c2.toFloat();
		synthBoxes_[2] = c3.toFloat();
		synthBoxes_[3] = c4.toFloat();

		// OSC 1 layout
		{
			auto r = c1.reduced(6, 5);
			auto hdr = r.removeFromTop(20);
			osc1Type_.combo.setBounds(hdr.removeFromRight(std::min(126, hdr.getWidth() / 2)));
			osc1HeaderLabel_.setBounds(hdr);
			r.removeFromTop(4);

			const int scopeH = osc1Dx7Scope_.isVisible()
			                       ? std::clamp(r.getHeight() * 34 / 100, 74, 114)
			                       : std::clamp(r.getHeight() / 4, 52, 86);
			auto scopeRect = r.removeFromTop(scopeH);
			osc1WaveDisplay_.setBounds(scopeRect);
			osc1Dx7Scope_.setBounds(scopeRect);
			r.removeFromTop(3);
			if (osc1Dx7FmNote_.isVisible()) {
				osc1Dx7FmNote_.setBounds(r.removeFromTop(16));
				r.removeFromTop(2);
			}
			if (fmModeActive_) {
				auto fmArea = r.removeFromBottom(std::clamp(r.getHeight() / 2, 58, 76));
				r.removeFromBottom(3);
				ui::layoutKnobRow({&mod1VolKnob_, &mod1FbKnob_, &car1FbKnob_}, fmArea);
			}
			ui::layoutKnobRow({&osc1VolKnob_, &osc1PwKnob_, &osc1WaveKnob_, &osc1SemiKnob_, &osc1CentsKnob_}, r);
		}

		// OSC 2 & MIX layout
		{
			auto r = c2.reduced(6, 5);
			auto hdr = r.removeFromTop(20);
			osc2Type_.combo.setBounds(hdr.removeFromRight(std::min(110, hdr.getWidth() / 2)));
			hdr.removeFromRight(3);
			oscSync_.pad.setBounds(hdr.removeFromRight(46));
			osc2HeaderLabel_.setBounds(hdr);
			r.removeFromTop(4);

			const int scopeH = osc2Dx7Scope_.isVisible()
			                       ? std::clamp(r.getHeight() * 34 / 100, 74, 114)
			                       : std::clamp(r.getHeight() / 4, 52, 86);
			auto scopeRect = r.removeFromTop(scopeH);
			osc2WaveDisplay_.setBounds(scopeRect);
			osc2Dx7Scope_.setBounds(scopeRect);
			r.removeFromTop(3);
			if (osc2Dx7FmNote_.isVisible()) {
				osc2Dx7FmNote_.setBounds(r.removeFromTop(16));
				r.removeFromTop(2);
			}
			if (fmModeActive_) {
				auto fmArea = r.removeFromBottom(std::clamp(r.getHeight() / 2, 58, 76));
				r.removeFromBottom(3);
				auto m2PadArea = fmArea.removeFromRight(50).reduced(0, 10);
				fmArea.removeFromRight(3);
				mod2ToMod1_.pad.setBounds(m2PadArea);
				ui::layoutKnobRow({&mod2VolKnob_, &mod2FbKnob_, &car2FbKnob_}, fmArea);
			}
			ui::layoutKnobRow({&osc2VolKnob_, &osc2PwKnob_, &osc2WaveKnob_, &osc2SemiKnob_, &osc2CentsKnob_, &noiseVolKnob_}, r);
		}

		// DUAL FILTER layout
		{
			auto r = c3.reduced(6, 5);
			auto hdr = r.removeFromTop(20);
			filterHeaderLabel_.setBounds(hdr.removeFromLeft(74));
			const int gapC = 3;
			const int availC = std::max(150, hdr.getWidth() - gapC * 2);
			const int routeW = std::clamp(availC * 38 / 100, 62, 86);
			const int lpfW = std::max(44, (availC - routeW) * 48 / 100);
			lpfMode_.combo.setBounds(hdr.removeFromLeft(lpfW));
			hdr.removeFromLeft(gapC);
			filterRoute_.combo.setBounds(hdr.removeFromLeft(routeW));
			hdr.removeFromLeft(gapC);
			hpfMode_.combo.setBounds(hdr);
			r.removeFromTop(4);

			const int curveH = std::clamp(r.getHeight() * 38 / 100, 62, 108);
			filterCurve_.setBounds(r.removeFromTop(curveH));
			r.removeFromTop(4);
			ui::layoutKnobRow({&lpfFreqKnob_, &lpfResKnob_, &lpfMorphKnob_, &hpfFreqKnob_, &hpfResKnob_, &hpfMorphKnob_}, r);
		}

		// VOICE OUT layout
		{
			auto r = c4.reduced(6, 5);
			voiceOutHeaderLabel_.setBounds(r.removeFromTop(20));
			r.removeFromTop(4);
			auto exprStrip = r.removeFromBottom(68);
			r.removeFromBottom(4);
			ui::layoutKnobGrid({&volumeKnob_, &panKnob_, &pitchKnob_, &portamentoKnob_}, r, 2);

			exprModTitleLabel_.setBounds(exprStrip.removeFromTop(14));
			exprStrip.removeFromTop(3);
			const int pillGap = 3;
			const int ph = std::max(20, (exprStrip.getHeight() - pillGap) / 2);
			auto row1 = exprStrip.removeFromTop(ph);
			exprStrip.removeFromTop(pillGap);
			auto row2 = exprStrip.withHeight(ph);

			auto layoutWeightedPillRow = [pillGap](juce::Rectangle<int> rowRect,
			                                       std::initializer_list<std::pair<ui::ModSourcePill*, int>> items) {
				int totalWeight = 0;
				for (const auto& [pill, w] : items) {
					(void)pill;
					totalWeight += w;
				}
				const int count = static_cast<int>(items.size());
				const int availW = std::max(1, rowRect.getWidth() - pillGap * std::max(0, count - 1));
				int x = rowRect.getX();
				int idx = 0;
				for (const auto& [pill, w] : items) {
					const int pw = (idx == count - 1)
					                   ? std::max(20, rowRect.getRight() - x)
					                   : std::max(20, (availW * w) / std::max(1, totalWeight));
					pill->setBounds(x, rowRect.getY(), pw, rowRect.getHeight());
					x += pw + pillGap;
					++idx;
				}
			};

			// Row 1: VEL, NOTE, AT, X; Row 2: Y, RND, SC (natural widths so zero "..." truncation)
			layoutWeightedPillRow(row1, {
			                                {&exprModPills_[0], 54},
			                                {&exprModPills_[1], 62},
			                                {&exprModPills_[2], 48},
			                                {&exprModPills_[3], 40},
			                            });
			layoutWeightedPillRow(row2, {
			                                {&exprModPills_[4], 42},
			                                {&exprModPills_[5], 54},
			                                {&exprModPills_[6], 48},
			                            });
		}

		// Lower MOD DOCK (ENV 1-4 | LFO 1-4)
		const int lw = (lowerRow.getWidth() - gap) / 2;
		auto envBox = lowerRow.removeFromLeft(lw);
		lowerRow.removeFromLeft(gap);
		auto lfoBox = lowerRow;
		synthBoxes_[4] = envBox.toFloat();
		synthBoxes_[5] = lfoBox.toFloat();

		// ENV 1-4
		{
			auto r = envBox.reduced(7, 6);
			auto hdr = r.removeFromTop(22);
			auto tabsRect = hdr.removeFromLeft(std::min(196, std::max(160, hdr.getWidth() * 44 / 100)));
			const int tw = std::max(38, (tabsRect.getWidth() - 9) / 4);
			for (int i = 0; i < 4; ++i) {
				envSubTabBtns_[static_cast<std::size_t>(i)].setBounds(
				    tabsRect.getX() + i * (tw + 3), tabsRect.getY(), tw, tabsRect.getHeight());
			}
			const int pw = std::max(52, std::min(68, (hdr.getWidth() - 12) / 4));
			for (int i = 3; i >= 0; --i) {
				envHeaderPills_[static_cast<std::size_t>(i)].setBounds(hdr.removeFromRight(pw));
				hdr.removeFromRight(3);
			}
			r.removeFromTop(4);
			const int graphH = std::clamp(r.getHeight() * 44 / 100, 62, 96);
			envGraph_.setBounds(r.removeFromTop(graphH));
			r.removeFromTop(4);
			ui::layoutKnobRow({&envAttackKnob_, &envDecayKnob_, &envSustainKnob_, &envReleaseKnob_}, r);
		}

		// LFO 1-4
		{
			auto r = lfoBox.reduced(7, 6);
			auto hdr = r.removeFromTop(22);
			auto tabsRect = hdr.removeFromLeft(std::min(196, std::max(160, hdr.getWidth() * 44 / 100)));
			const int tw = std::max(38, (tabsRect.getWidth() - 9) / 4);
			for (int i = 0; i < 4; ++i) {
				lfoSubTabBtns_[static_cast<std::size_t>(i)].setBounds(
				    tabsRect.getX() + i * (tw + 3), tabsRect.getY(), tw, tabsRect.getHeight());
			}
			const int pw = std::max(52, std::min(68, (hdr.getWidth() - 12) / 4));
			for (int i = 3; i >= 0; --i) {
				lfoHeaderPills_[static_cast<std::size_t>(i)].setBounds(hdr.removeFromRight(pw));
				hdr.removeFromRight(3);
			}
			r.removeFromTop(4);
			const int graphH = std::clamp(r.getHeight() * 44 / 100, 62, 96);
			lfoGraph_.setBounds(r.removeFromTop(graphH));
			r.removeFromTop(4);
			auto rateArea = r.removeFromRight(std::clamp(r.getWidth() / 4, 68, 96));
			lfoRateKnob_.setBounds(rateArea);
			r.removeFromRight(6);
			auto leftCtrl = r.reduced(0, std::max(0, (r.getHeight() - 26) / 2));
			const int shapeW = std::clamp(leftCtrl.getWidth() * 42 / 100, 84, 140);
			lfoTypeCombo_.setBounds(leftCtrl.removeFromLeft(shapeW));
			leftCtrl.removeFromLeft(6);
			if (activeLfo_ == 0) {
				const int sw = std::max(52, (leftCtrl.getWidth() - 4) / 2);
				lfo1Sync_.combo.setBounds(leftCtrl.removeFromLeft(sw));
				leftCtrl.removeFromLeft(4);
				lfo1SyncType_.combo.setBounds(leftCtrl);
			}
			else {
				lfoLocalHintLabel_.setBounds(leftCtrl);
			}
		}
	});
}

void SynthMainView::syncDynamicEnvTab(int envIdx0To3) {
	activeEnv_ = std::clamp(envIdx0To3, 0, 3);
	const int n = activeEnv_ + 1;
	const std::string prefix = "env" + std::to_string(n) + "_";
	const juce::String atk = prefix + "attack";
	const juce::String dec = prefix + "decay";
	const juce::String sus = prefix + "sustain";
	const juce::String rel = prefix + "release";

	auto& apvts = processor_.getApvts();
	envAttackKnob_.rebindParameter(apvts, atk, "ATTACK", false);
	envDecayKnob_.rebindParameter(apvts, dec, "DECAY", false);
	envSustainKnob_.rebindParameter(apvts, sus, "SUSTAIN", false);
	envReleaseKnob_.rebindParameter(apvts, rel, "RELEASE", false);
	wireKnobModCallbacks(envAttackKnob_, atk.toStdString());
	wireKnobModCallbacks(envDecayKnob_, dec.toStdString());
	wireKnobModCallbacks(envSustainKnob_, sus.toStdString());
	wireKnobModCallbacks(envReleaseKnob_, rel.toStdString());
	envGraph_.bindParams(apvts, atk, dec, sus, rel);
	envGraph_.setLineColour(Theme::colourForPatchSource(
	    static_cast<PatchSource>(util::to_underlying(PatchSource::ENVELOPE_0) + activeEnv_)));

	for (int i = 0; i < 4; ++i) {
		const bool active = (i == activeEnv_);
		auto& btn = envSubTabBtns_[static_cast<std::size_t>(i)];
		btn.setColour(juce::TextButton::buttonColourId,
		              active ? Theme::colour(Theme::kModEnvOdd).withAlpha(0.22f) : Theme::colour(Theme::kBgScope));
		btn.setColour(juce::TextButton::textColourOffId,
		              active ? Theme::colour(Theme::kModEnvEven) : Theme::colour(Theme::kTextMuted));
	}
	refreshFromProcessor();
}

void SynthMainView::syncDynamicLfoTab(int lfoIdx0To3) {
	activeLfo_ = std::clamp(lfoIdx0To3, 0, 3);
	const int n = activeLfo_ + 1;
	const std::string typeId = "lfo" + std::to_string(n) + "_type";
	const std::string rateId = "lfo" + std::to_string(n) + "_rate";

	auto& apvts = processor_.getApvts();
	lfoTypeAtt_.reset();
	if (apvts.getParameter(typeId) != nullptr) {
		lfoTypeAtt_ =
		    std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, typeId, lfoTypeCombo_);
	}
	lfoRateKnob_.rebindParameter(apvts, rateId, "RATE", false);
	wireKnobModCallbacks(lfoRateKnob_, rateId);

	const bool isLfo1 = (activeLfo_ == 0);
	lfo1Sync_.combo.setVisible(isLfo1);
	lfo1SyncType_.combo.setVisible(isLfo1);
	lfoLocalHintLabel_.setVisible(!isLfo1);

	constexpr std::array<PatchSource, 4> kLfoSources{
	    PatchSource::LFO_GLOBAL_1,
	    PatchSource::LFO_LOCAL_1,
	    PatchSource::LFO_GLOBAL_2,
	    PatchSource::LFO_LOCAL_2,
	};
	lfoGraph_.setWaveColour(Theme::colourForPatchSource(kLfoSources[static_cast<std::size_t>(activeLfo_)]));

	for (int i = 0; i < 4; ++i) {
		const bool active = (i == activeLfo_);
		auto& btn = lfoSubTabBtns_[static_cast<std::size_t>(i)];
		btn.setColour(juce::TextButton::buttonColourId,
		              active ? Theme::colour(Theme::kModLfoGlobal).withAlpha(0.22f) : Theme::colour(Theme::kBgScope));
		btn.setColour(juce::TextButton::textColourOffId,
		              active ? Theme::colour(Theme::kModLfoLocal) : Theme::colour(Theme::kTextMuted));
	}
	if (synthPage_) {
		synthPage_->content().resized();
	}
	refreshFromProcessor();
}

// ============================================================================
// TAB 2: MATRIX
// ============================================================================

void SynthMainView::buildMatrixTab() {
	matrixPanel_.onSourceSelected = [this](PatchSource s) {
		selectedModSource_ = s;
		for (auto& pill : exprModPills_) {
			pill.setSelected(pill.getSource() == s);
		}
		for (auto& pill : envHeaderPills_) {
			pill.setSelected(pill.getSource() == s);
		}
		for (auto& pill : lfoHeaderPills_) {
			pill.setSelected(pill.getSource() == s);
		}
		scHeaderPill_.setSelected(scHeaderPill_.getSource() == s);
	};
	matrixPanel_.onMatrixMutated = [this]() {
		refreshFromProcessor();
		if (onCableSummaryChanged) {
			onCableSummaryChanged();
		}
	};
}

// ============================================================================
// TAB 3: FX (2x5 10-Stage Rack)
// ============================================================================

void SynthMainView::buildFxTab() {
	fxPage_ = std::make_unique<ScrollableTabPage>(980, 520);
	auto& c = fxPage_->content();

	fxSubBarLabel_.setText("DELUGE SYNTH FX SIGNAL CHAIN -- 2x5 HARDWARE-FAITHFUL STAGES (100% PARITY WITH DELUGE FX)",
	                       juce::dontSendNotification);
	fxSubBarLabel_.setFont(Theme::makeFont(9.5f, true, true));
	fxSubBarLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kPadCyan));
	c.addAndMakeVisible(fxSubBarLabel_);

	// Stage 1: Dual Filter (summary linked to SYNTH)
	fxFilterSummary_.setInterceptsMouseClicks(false, false);
	c.addAndMakeVisible(fxFilterSummary_);
	fxFilterSummaryText_.setFont(Theme::makeFont(8.5f, false, true));
	fxFilterSummaryText_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextSecondary));
	c.addAndMakeVisible(fxFilterSummaryText_);
	fxJumpToSynthBtn_.onClick = [this]() { selectTab(TabSynth); };
	c.addAndMakeVisible(fxJumpToSynthBtn_);

	// Stage 2: Drive & Fold
	c.addAndMakeVisible(fxDriveCurve_);
	configureKnob(wavefoldKnob_, "wavefold", c);
	configureKnob(clippingKnob_, "clipping", c, false);

	// Stage 3: Lo-Fi Crush
	c.addAndMakeVisible(fxLofiCurve_);
	configureKnob(srrKnob_, "srr", c, false);
	configureKnob(bitcrushKnob_, "bitcrush", c, false);

	// Stage 4: Mod FX / Grain
	bindCombo(modfxType_, "modfx_type", c);
	c.addAndMakeVisible(fxModCurve_);
	configureKnob(modfxRateKnob_, "modfx_rate", c);
	configureKnob(modfxDepthKnob_, "modfx_depth", c);
	configureKnob(modfxFeedbackKnob_, "modfx_feedback", c, false);
	configureKnob(modfxOffsetKnob_, "modfx_offset", c, false);

	// Stage 5: 2-Band EQ
	eqCurve_.bindParams(processor_.getApvts(), "bass", "bass_freq", "treble", "treble_freq");
	c.addAndMakeVisible(eqCurve_);
	configureKnob(bassKnob_, "bass", c, false);
	configureKnob(bassFreqKnob_, "bass_freq", c, false);
	configureKnob(trebleKnob_, "treble", c, false);
	configureKnob(trebleFreqKnob_, "treble_freq", c, false);

	// Stage 6: Delay
	bindPadToggle(delayPingPong_, "delay_pingpong", c);
	bindPadToggle(delayAnalog_, "delay_analog", c);
	bindCombo(delaySync_, "delay_sync", c);
	bindCombo(delaySyncType_, "delay_sync_type", c);
	c.addAndMakeVisible(fxDelayCurve_);
	configureKnob(delayRateKnob_, "delay_rate", c);
	configureKnob(delayFeedbackKnob_, "delay_feedback", c);

	// Stage 7: Stutter (momentary HOLD with mouseDown/mouseUp gesture safety via ParameterAttachment)
	allBoundParamIds_.emplace_back("stutter_trig");
	c.addAndMakeVisible(stutterHoldPad_);
	if (auto* stutParam = processor_.getApvts().getParameter("stutter_trig")) {
		stutterHoldPad_.onStateChange = [this](bool active, float) {
			if (stutterHoldAtt_ != nullptr) {
				stutterHoldAtt_->setValueAsCompleteGesture(active ? 1.0f : 0.0f);
			}
			else if (auto* p = processor_.getApvts().getParameter("stutter_trig")) {
				p->setValueNotifyingHost(active ? 1.0f : 0.0f);
			}
			refreshFromProcessor();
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
	bindPadToggle(stutterQuantized_, "stutter_quantized", c);
	bindPadToggle(stutterReverse_, "stutter_reverse", c);
	bindPadToggle(stutterPingPong_, "stutter_pingpong", c);
	c.addAndMakeVisible(fxStutterCurve_);
	configureKnob(stutterRateKnob_, "stutter_rate", c, false);

	// Stage 8: Reverb
	bindCombo(reverbModel_, "reverb_model", c);
	c.addAndMakeVisible(fxReverbCurve_);
	configureKnob(reverbAmountKnob_, "reverb_amount", c);
	configureKnob(reverbRoomKnob_, "reverb_room", c, false);
	configureKnob(reverbDampKnob_, "reverb_damp", c, false);
	configureKnob(reverbWidthKnob_, "reverb_width", c, false);
	configureKnob(reverbHpfKnob_, "reverb_hpf", c, false);
	configureKnob(reverbLpfKnob_, "reverb_lpf", c, false);

	// Stage 9: Compressor (separated card)
	c.addAndMakeVisible(compMeter_);
	configureKnob(compThreshKnob_, "comp_thresh", c, false);
	configureKnob(compRatioKnob_, "comp_ratio", c, false);
	configureKnob(compAttackKnob_, "comp_attack", c, false);
	configureKnob(compReleaseKnob_, "comp_release", c, false);
	configureKnob(compHpfKnob_, "comp_hpf", c, false);
	configureKnob(compBlendKnob_, "comp_blend", c, false);

	// Stage 10: Sidechain Duck (separated card with SC ModSourcePill)
	scHeaderPill_.onClicked = [this](PatchSource s) { setSelectedModSource(s); };
	c.addAndMakeVisible(scHeaderPill_);
	bindCombo(sidechainSync_, "sidechain_sync", c);
	bindCombo(sidechainSyncType_, "sidechain_sync_type", c);
	c.addAndMakeVisible(scMeter_);
	configureKnob(sidechainDuckKnob_, "sidechain_duck", c, false);
	configureKnob(sidechainShapeKnob_, "sidechain_shape", c, false);

	fxPage_->setPaintCallback([this](juce::Graphics& g, juce::Rectangle<int> bounds) {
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
			const auto& box = fxStageBoxes_[static_cast<std::size_t>(i)];
			Theme::drawSilkscreenModuleBox(g, box);
			const bool active = (lastStageActiveMask_ & (1u << i)) != 0u;
			ui::drawStageLed(g, {box.getX() + 10.0f, box.getY() + 10.0f}, active);
			g.setColour(Theme::colour(Theme::kTextPrimary));
			g.setFont(Theme::makeFont(9.5f, true));
			const float rightPad = (i == 6) ? 58.0f : (i == 9) ? 58.0f : 12.0f;
			g.drawText(kStageTitles[static_cast<std::size_t>(i)],
			           juce::Rectangle<float>(box.getX() + 18.0f, box.getY() + 3.0f,
			                                  std::max(24.0f, box.getWidth() - 18.0f - rightPad), 14.0f),
			           juce::Justification::centredLeft, true);
		}
		for (int r = 0; r < 2; ++r) {
			for (int col = 0; col < 4; ++col) {
				const auto& a = fxStageBoxes_[static_cast<std::size_t>(r * 5 + col)];
				const auto& b = fxStageBoxes_[static_cast<std::size_t>(r * 5 + col + 1)];
				Theme::drawSignalFlowArrow(g, {a.getRight() + 1.0f, a.getCentreY()},
				                           {b.getX() - 1.0f, b.getCentreY()});
			}
		}
		if (fxStageBoxes_[4].getWidth() > 0.0f && fxStageBoxes_[5].getWidth() > 0.0f) {
			g.setColour(Theme::colour(Theme::kTextMuted));
			g.setFont(Theme::makeFont(8.5f, false, true));
			const float midY = 0.5f * (fxStageBoxes_[0].getBottom() + fxStageBoxes_[5].getY()) - 6.0f;
			g.drawText("ROW 1 -> ROW 2: FILTER -> DRIVE -> CRUSH -> MODFX -> EQ -> DELAY -> STUTTER -> REVERB -> COMP -> SIDECHAIN",
			           juce::Rectangle<float>(fxStageBoxes_[0].getX(), midY,
			                                  fxStageBoxes_[4].getRight() - fxStageBoxes_[0].getX(), 12.0f),
			           juce::Justification::centred, true);
		}
	});

	fxPage_->setLayoutCallback([this](juce::Rectangle<int> bounds) {
		auto area = bounds.reduced(6, 4);
		fxSubBarLabel_.setBounds(area.removeFromTop(20).reduced(8, 0));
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
			fxStageBoxes_[static_cast<std::size_t>(i)] = juce::Rectangle<int>(x, row1.getY(), w, row1.getHeight()).toFloat();
			fxStageBoxes_[static_cast<std::size_t>(5 + i)] = juce::Rectangle<int>(x, row2.getY(), w, row2.getHeight()).toFloat();
		}

		auto innerOf = [this](int idx) {
			auto r = fxStageBoxes_[static_cast<std::size_t>(idx)].toNearestInt().reduced(6, 5);
			r.removeFromTop(18);
			return r;
		};

		// 1. DUAL FILTER
		{
			auto r = innerOf(0);
			fxJumpToSynthBtn_.setBounds(r.removeFromBottom(22));
			r.removeFromBottom(4);
			fxFilterSummaryText_.setBounds(r.removeFromBottom(28));
			r.removeFromBottom(4);
			fxFilterSummary_.setBounds(r);
		}
		// 2. DRIVE & FOLD
		{
			auto r = innerOf(1);
			const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(4);
			fxDriveCurve_.setBounds(r);
			ui::layoutKnobRow({&wavefoldKnob_, &clippingKnob_}, kr);
		}
		// 3. LO-FI CRUSH
		{
			auto r = innerOf(2);
			const int knobH = std::clamp(r.getHeight() / 2, 74, 92);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(4);
			fxLofiCurve_.setBounds(r);
			ui::layoutKnobRow({&srrKnob_, &bitcrushKnob_}, kr);
		}
		// 4. MOD FX / GRAIN
		{
			auto r = innerOf(3);
			modfxType_.combo.setBounds(r.removeFromTop(20));
			r.removeFromTop(3);
			const int knobH = std::clamp(r.getHeight() * 58 / 100, 96, 130);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(3);
			fxModCurve_.setBounds(r);
			ui::layoutKnobGrid({&modfxRateKnob_, &modfxDepthKnob_, &modfxFeedbackKnob_, &modfxOffsetKnob_}, kr, 2);
		}
		// 5. 2-BAND EQ
		{
			auto r = innerOf(4);
			const int knobH = std::clamp(r.getHeight() * 58 / 100, 96, 130);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(3);
			eqCurve_.setBounds(r);
			ui::layoutKnobGrid({&bassKnob_, &bassFreqKnob_, &trebleKnob_, &trebleFreqKnob_}, kr, 2);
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
			fxDelayCurve_.setBounds(r);
			ui::layoutKnobRow({&delayRateKnob_, &delayFeedbackKnob_}, kr);
		}
		// 7. STUTTER
		{
			const auto& box = fxStageBoxes_[6].toNearestInt();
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
			fxStutterCurve_.setBounds(r);
			stutterRateKnob_.setBounds(kr.reduced(std::max(0, (kr.getWidth() - 78) / 2), 0));
		}
		// 8. REVERB
		{
			auto r = innerOf(7);
			reverbModel_.combo.setBounds(r.removeFromTop(20));
			r.removeFromTop(3);
			const int knobH = std::clamp(r.getHeight() * 64 / 100, 108, 136);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(3);
			fxReverbCurve_.setBounds(r);
			ui::layoutKnobGrid({&reverbAmountKnob_, &reverbRoomKnob_, &reverbDampKnob_,
			                    &reverbWidthKnob_, &reverbHpfKnob_, &reverbLpfKnob_},
			                   kr, 3);
		}
		// 9. COMPRESSOR
		{
			auto r = innerOf(8);
			const int knobH = std::clamp(r.getHeight() * 64 / 100, 108, 136);
			auto kr = r.removeFromBottom(knobH);
			r.removeFromBottom(3);
			compMeter_.setBounds(r);
			ui::layoutKnobGrid({&compThreshKnob_, &compRatioKnob_, &compAttackKnob_,
			                    &compReleaseKnob_, &compHpfKnob_, &compBlendKnob_},
			                   kr, 3);
		}
		// 10. SIDECHAIN DUCK
		{
			auto r = innerOf(9);
			const auto& box = fxStageBoxes_[9].toNearestInt();
			scHeaderPill_.setBounds(box.getRight() - 56, box.getY() + 3, 50, 16);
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
			ui::layoutKnobRow({&sidechainDuckKnob_, &sidechainShapeKnob_}, kr);
		}
	});
}

// ============================================================================
// TAB 4: ARP (25 Params + 16-Step Pattern)
// ============================================================================

void SynthMainView::buildArpTab() {
	arpPage_ = std::make_unique<ScrollableTabPage>(940, 520);
	auto& c = arpPage_->content();

	bindCombo(arpMode_, "arp_mode", c);
	arpPatternDisplay_.onPatternChanged = [this](const std::array<int8_t, PATTERN_MAX_BUFFER_SIZE>& pat) {
		processor_.setArpNotePattern(pat);
	};
	c.addAndMakeVisible(arpPatternDisplay_);
	bindCombo(arpNoteMode_, "arp_note_mode", c);
	bindCombo(arpOctMode_, "arp_oct_mode", c);
	bindCombo(arpSync_, "arp_sync", c);
	bindCombo(arpSyncType_, "arp_sync_type", c);
	configureKnob(arpStepRepeatKnob_, "arp_step_repeat", c, false);
	bindCombo(arpMpeVelocity_, "arp_mpe_velocity", c);

	configureKnob(arpRateKnob_, "arp_rate", c);
	configureKnob(arpGateKnob_, "arp_gate", c, false);
	configureKnob(arpOctavesKnob_, "arp_octaves", c, false);
	configureKnob(arpRhythmKnob_, "arp_rhythm", c, false);
	configureKnob(arpSeqLenKnob_, "arp_sequence_length", c, false);

	bindPadToggle(arpRandLock_, "arp_randomizer_lock", c);
	configureKnob(arpChordPolyKnob_, "arp_chord_polyphony", c, false);
	configureKnob(arpRatchetAmtKnob_, "arp_ratchet_amount", c, false);
	configureKnob(arpNoteProbKnob_, "arp_note_prob", c, false);
	configureKnob(arpBassProbKnob_, "arp_bass_prob", c, false);
	configureKnob(arpSwapProbKnob_, "arp_swap_prob", c, false);
	configureKnob(arpGlideProbKnob_, "arp_glide_prob", c, false);
	configureKnob(arpReverseProbKnob_, "arp_reverse_prob", c, false);
	configureKnob(arpChordProbKnob_, "arp_chord_prob", c, false);
	configureKnob(arpRatchetProbKnob_, "arp_ratchet_prob", c, false);
	configureKnob(arpSpreadVelKnob_, "arp_spread_velocity", c, false);
	configureKnob(arpSpreadGateKnob_, "arp_spread_gate", c, false);
	configureKnob(arpSpreadOctKnob_, "arp_spread_octave", c, false);

	arpPage_->setPaintCallback([this](juce::Graphics& g, juce::Rectangle<int>) {
		Theme::drawSilkscreenModuleBox(g, arpBoxes_[0], "ARPEGGIATOR PATTERN & STEP SEQUENCER");
		Theme::drawSilkscreenModuleBox(g, arpBoxes_[1], "PROBABILITY, RATCHETS & HUMANIZE (25 PARAMS)");
	});

	arpPage_->setLayoutCallback([this](juce::Rectangle<int> bounds) {
		auto area = bounds.reduced(6, 6);
		const int gap = 8;
		const int leftW = static_cast<int>(static_cast<float>(area.getWidth() - gap) * 0.52f);
		auto leftBox = area.removeFromLeft(leftW);
		area.removeFromLeft(gap);
		auto rightBox = area;
		arpBoxes_[0] = leftBox.toFloat();
		arpBoxes_[1] = rightBox.toFloat();

		// Left box
		{
			auto r = leftBox.reduced(8, 6);
			auto hdr = r.removeFromTop(20);
			arpMode_.combo.setBounds(hdr.removeFromRight(92));
			r.removeFromTop(4);

			const int patH = std::clamp(r.getHeight() * 34 / 100, 118, 174);
			arpPatternDisplay_.setBounds(r.removeFromTop(patH));
			r.removeFromTop(6);

			auto comboRow1 = r.removeFromTop(22);
			const int cw1 = std::max(72, (comboRow1.getWidth() - 12) / 4);
			arpNoteMode_.combo.setBounds(comboRow1.removeFromLeft(cw1));
			comboRow1.removeFromLeft(4);
			arpOctMode_.combo.setBounds(comboRow1.removeFromLeft(cw1));
			comboRow1.removeFromLeft(4);
			arpSync_.combo.setBounds(comboRow1.removeFromLeft(cw1));
			comboRow1.removeFromLeft(4);
			arpSyncType_.combo.setBounds(comboRow1);
			r.removeFromTop(6);

			auto comboRow2 = r.removeFromTop(22);
			arpMpeVelocity_.combo.setBounds(comboRow2.removeFromLeft(std::max(100, comboRow2.getWidth() / 3)));
			r.removeFromTop(6);

			ui::layoutKnobRow({&arpRateKnob_, &arpGateKnob_, &arpOctavesKnob_, &arpRhythmKnob_, &arpSeqLenKnob_, &arpStepRepeatKnob_}, r);
		}

		// Right box
		{
			auto r = rightBox.reduced(8, 6);
			auto hdr = r.removeFromTop(20);
			arpRandLock_.pad.setBounds(hdr.removeFromRight(68));
			r.removeFromTop(6);

			const int rowH = std::max(64, (r.getHeight() - 12) / 3);
			auto topKnobs = r.removeFromTop(rowH);
			r.removeFromTop(6);
			auto midKnobs = r.removeFromTop(rowH * 12 / 10);
			r.removeFromTop(6);
			auto botKnobs = r;

			ui::layoutKnobRow({&arpChordPolyKnob_, &arpRatchetAmtKnob_}, topKnobs);
			ui::layoutKnobGrid({&arpNoteProbKnob_, &arpBassProbKnob_, &arpSwapProbKnob_, &arpGlideProbKnob_,
			                    &arpReverseProbKnob_, &arpChordProbKnob_, &arpRatchetProbKnob_},
			                   midKnobs, 4);
			ui::layoutKnobRow({&arpSpreadVelKnob_, &arpSpreadGateKnob_, &arpSpreadOctKnob_}, botKnobs);
		}
	});
}

// ============================================================================
// TAB 5: GLB
// ============================================================================

void SynthMainView::buildGlbTab() {
	glbPage_ = std::make_unique<ScrollableTabPage>(900, 500);
	auto& c = glbPage_->content();

	bindPadToggle(mpeEnabled_, "mpe_enabled", c);
	bindCombo(synthMode_, "synth_mode", c);
	bindCombo(polyphony_, "polyphony", c);
	c.addAndMakeVisible(unisonDisplay_);
	configureKnob(unisonNumKnob_, "unison_num", c, false);
	configureKnob(unisonDetuneKnob_, "unison_detune", c, false);
	configureKnob(unisonSpreadKnob_, "unison_spread", c, false);

	glbDx7EngineCombo_.addItem("0: Auto (MkI for Alg 4 & 6 w/ FB>0)", 1);
	glbDx7EngineCombo_.addItem("1: Modern (24-bit)", 2);
	glbDx7EngineCombo_.addItem("2: MkI (12-bit DAC)", 3);
	glbDx7EngineCombo_.setSelectedId(1, juce::dontSendNotification);
	glbDx7EngineCombo_.onChange = [this]() {
		const uint8_t mode = static_cast<uint8_t>(std::clamp(glbDx7EngineCombo_.getSelectedId() - 1, 0, 2));
		processor_.setDx7EngineMode(0, mode);
		processor_.setDx7EngineMode(1, mode);
		osc1Dx7Scope_.setEngineMode(static_cast<ui::Dx7AlgoScope::EngineMode>(mode));
		osc2Dx7Scope_.setEngineMode(static_cast<ui::Dx7AlgoScope::EngineMode>(mode));
	};
	c.addAndMakeVisible(glbDx7EngineCombo_);

	for (auto* lbl : {&glbPatchMetaLabel_, &glbFwMetaLabel_, &glbDx7MetaLabel_, &glbCablesMetaLabel_}) {
		lbl->setFont(Theme::makeFont(10.5f, false, true));
		lbl->setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
		c.addAndMakeVisible(*lbl);
	}

	glbPage_->setPaintCallback([this](juce::Graphics& g, juce::Rectangle<int>) {
		Theme::drawSilkscreenModuleBox(g, glbBoxes_[0], "ENGINE, POLYPHONY & UNISON");
		Theme::drawSilkscreenModuleBox(g, glbBoxes_[1], "DX7 ENGINE & XML PATCH METADATA");
	});

	glbPage_->setLayoutCallback([this](juce::Rectangle<int> bounds) {
		auto area = bounds.reduced(6, 6);
		const int gap = 10;
		const int leftW = static_cast<int>(static_cast<float>(area.getWidth() - gap) * 0.53f);
		auto leftBox = area.removeFromLeft(leftW);
		area.removeFromLeft(gap);
		auto rightBox = area;
		glbBoxes_[0] = leftBox.toFloat();
		glbBoxes_[1] = rightBox.toFloat();

		// Left: ENGINE, POLYPHONY & UNISON
		{
			auto r = leftBox.reduced(8, 6);
			auto hdr = r.removeFromTop(20);
			mpeEnabled_.pad.setBounds(hdr.removeFromRight(62));
			r.removeFromTop(6);
			auto topRow = r.removeFromTop(24);
			const int cw = std::max(100, (topRow.getWidth() - 8) / 2);
			synthMode_.combo.setBounds(topRow.removeFromLeft(cw));
			topRow.removeFromLeft(8);
			polyphony_.combo.setBounds(topRow);
			r.removeFromTop(8);
			const int scopeH = std::clamp(r.getHeight() * 44 / 100, 108, 170);
			unisonDisplay_.setBounds(r.removeFromTop(scopeH));
			r.removeFromTop(8);
			ui::layoutKnobRow({&unisonNumKnob_, &unisonDetuneKnob_, &unisonSpreadKnob_}, r);
		}

		// Right: DX7 ENGINE & XML METADATA
		{
			auto r = rightBox.reduced(8, 6);
			r.removeFromTop(24);
			glbDx7EngineCombo_.setBounds(r.removeFromTop(24));
			r.removeFromTop(10);
			glbPatchMetaLabel_.setBounds(r.removeFromTop(22));
			r.removeFromTop(4);
			glbFwMetaLabel_.setBounds(r.removeFromTop(22));
			r.removeFromTop(4);
			glbDx7MetaLabel_.setBounds(r.removeFromTop(22));
			r.removeFromTop(4);
			glbCablesMetaLabel_.setBounds(r.removeFromTop(22));
		}
	});
}

// ============================================================================
// Refresh & Dynamic Visibility / Mod Slot Population
// ============================================================================

void SynthMainView::selectTab(int tabIndex) {
	const int clamped = std::clamp(tabIndex, 0, tabs_.getNumTabs() - 1);
	tabs_.setCurrentTabIndex(clamped, true);
	if (auto* cur = tabs_.getCurrentContentComponent()) {
		cur->resized();
	}
}

void SynthMainView::selectEnvTabForTesting(int envIdx0To3) {
	syncDynamicEnvTab(envIdx0To3);
}

void SynthMainView::selectLfoTabForTesting(int lfoIdx0To3) {
	syncDynamicLfoTab(lfoIdx0To3);
}

std::vector<std::string> SynthMainView::collectBoundParameterIds() const {
	std::set<std::string> uniqueIds(allBoundParamIds_.begin(), allBoundParamIds_.end());
	return {uniqueIds.begin(), uniqueIds.end()};
}

bool SynthMainView::isOsc1AmpModRelabeled() const noexcept {
	return osc1PwKnob_.getLabelText() == "AMP MOD";
}

bool SynthMainView::isOsc1WaveDimmed() const noexcept {
	return osc1WaveKnob_.isDimmedUnavailable();
}

bool SynthMainView::isOsc1Dx7ScopeVisible() const noexcept {
	return osc1Dx7Scope_.isVisible();
}

bool SynthMainView::isOsc1Dx7FmOverrideActive() const noexcept {
	return osc1Dx7FmNote_.isVisible();
}

void SynthMainView::refreshFromProcessor() {
	const auto snap = processor_.getPatchCableBridge().readSnapshot();
	matrixPanel_.updateFromSnapshot(snap);
	refreshModSlotsAndPills(snap);
	refreshDynamicVisibilityAndVisualizers(snap);
}

void SynthMainView::refreshModSlotsAndPills(const PatchCableSnapshot& snap) {
	std::array<int, kNumPatchSources> srcCounts{};
	for (uint8_t i = 0; i < snap.numCables; ++i) {
		const int s = util::to_underlying(snap.cables[i].source);
		if (s >= 0 && s < kNumPatchSources) {
			srcCounts[static_cast<std::size_t>(s)]++;
		}
	}

	auto updatePill = [&](ui::ModSourcePill& pill) {
		const int s = util::to_underlying(pill.getSource());
		const int cnt = (s >= 0 && s < kNumPatchSources) ? srcCounts[static_cast<std::size_t>(s)] : 0;
		pill.setCableCount(cnt);
		if (s >= util::to_underlying(PatchSource::ENVELOPE_0) && s <= util::to_underlying(PatchSource::ENVELOPE_3)) {
			pill.setActivityLevel(processor_.getEnvLevel(s - util::to_underlying(PatchSource::ENVELOPE_0)));
		}
		else if (pill.getSource() == PatchSource::SIDECHAIN) {
			pill.setActivityLevel(std::clamp(1.0f - processor_.getSidechainDuckGain(), 0.0f, 1.0f));
		}
	};

	for (auto& pill : exprModPills_) {
		updatePill(pill);
	}
	for (auto& pill : envHeaderPills_) {
		updatePill(pill);
	}
	for (auto& pill : lfoHeaderPills_) {
		updatePill(pill);
	}
	updatePill(scHeaderPill_);

	for (auto* knob : allKnobs_) {
		if (knob == nullptr || knob->getBoundParamId().isEmpty()) {
			continue;
		}
		const std::string paramId = knob->getBoundParamId().toStdString();
		const int32_t engineId = SynthParamBridge::patchedEngineParamIdForApvtsId(paramId);
		if (engineId < 0) {
			continue;
		}
		std::vector<ui::ModSlotInfo> slots;
		for (uint8_t i = 0; i < snap.numCables; ++i) {
			const auto& e = snap.cables[i];
			const ParamDescriptor desc(static_cast<int32_t>(e.destinationDescriptor));
			if (!desc.isJustAParam()) {
				continue;
			}
			const int32_t p = desc.getJustTheParam();
			const bool matches = (paramId == "volume") ? SynthParamBridge::isVolumeModDestination(p) : (p == engineId);
			if (matches) {
				slots.push_back(ui::ModSlotInfo{e.source, cableQ31ToSignedNorm(e.amountQ31),
				                                e.polarity == Polarity::BIPOLAR, e.usable});
			}
		}
		knob->setModSlots(slots);
	}
}

void SynthMainView::refreshDynamicVisibilityAndVisualizers(const PatchCableSnapshot& snap) {
	auto& apvts = processor_.getApvts();
	const int synthModeIdx = readChoiceParam(apvts, "synth_mode", 2, 0);
	const auto synthMode = static_cast<SynthMode>(synthModeIdx);
	const bool fmMode = (synthMode == SynthMode::FM);
	const bool fmModeChanged = (fmMode != fmModeActive_);
	fmModeActive_ = fmMode;

	if (synthMode == SynthMode::FM) {
		modeBannerLabel_.setText(
		    "FM MODE -- Modulator 1 & 2 -> Carrier 1 & 2 (mod1_*/mod2_*, car1/2_fb, M2->M1)",
		    juce::dontSendNotification);
		osc1HeaderLabel_.setText("CARRIER 1 / FM1", juce::dontSendNotification);
		osc2HeaderLabel_.setText("CARRIER 2 / FM2", juce::dontSendNotification);
	}
	else if (synthMode == SynthMode::RINGMOD) {
		modeBannerLabel_.setText("RINGMOD MODE -- Osc 1 x Osc 2 Ring-Modulation -> Dual Filter -> Voice Out -> FX",
		                         juce::dontSendNotification);
		osc1HeaderLabel_.setText("OSC 1", juce::dontSendNotification);
		osc2HeaderLabel_.setText("OSC 2 (RING x)", juce::dontSendNotification);
	}
	else {
		modeBannerLabel_.setText("SUBTRACTIVE MODE -- Osc 1 & 2 -> Dual Filter -> Voice Out -> FX Rack",
		                         juce::dontSendNotification);
		osc1HeaderLabel_.setText("OSC 1", juce::dontSendNotification);
		osc2HeaderLabel_.setText("OSC 2 & MIX", juce::dontSendNotification);
	}

	for (auto* fmCtrl : {static_cast<juce::Component*>(&mod1VolKnob_), static_cast<juce::Component*>(&mod1FbKnob_),
	                     static_cast<juce::Component*>(&car1FbKnob_), static_cast<juce::Component*>(&mod2VolKnob_),
	                     static_cast<juce::Component*>(&mod2FbKnob_), static_cast<juce::Component*>(&car2FbKnob_),
	                     static_cast<juce::Component*>(&mod2ToMod1_.pad)}) {
		fmCtrl->setVisible(fmMode);
	}

	const int osc1TypeIdx = readChoiceParam(apvts, "osc1_type", 8, 4);
	const int osc2TypeIdx = readChoiceParam(apvts, "osc2_type", 8, 2);
	const auto osc1Type = static_cast<OscType>(osc1TypeIdx);
	const auto osc2Type = static_cast<OscType>(osc2TypeIdx);
	const bool osc1IsDx7Raw = (osc1Type == OscType::DX7);
	const bool osc2IsDx7Raw = (osc2Type == OscType::DX7);
	const bool osc1Dx7Active = osc1IsDx7Raw && !fmMode;
	const bool osc2Dx7Active = osc2IsDx7Raw && !fmMode;

	const bool wantNote1 = osc1IsDx7Raw && fmMode;
	const bool wantNote2 = osc2IsDx7Raw && fmMode;
	const bool dx7VisChanged = (osc1Dx7Active != osc1Dx7Scope_.isVisible()) || (osc2Dx7Active != osc2Dx7Scope_.isVisible());
	const bool noteVisChanged = (wantNote1 != osc1Dx7FmNote_.isVisible()) || (wantNote2 != osc2Dx7FmNote_.isVisible());

	osc1WaveDisplay_.setVisible(!osc1Dx7Active);
	osc1Dx7Scope_.setVisible(osc1Dx7Active);
	osc1Dx7FmNote_.setVisible(wantNote1);
	osc1PwKnob_.setLabelText(osc1Dx7Active ? "AMP MOD" : "PW");
	osc1WaveKnob_.setDimmedUnavailable(osc1Dx7Active, "N/A DX7");
	osc1WaveKnob_.setLabelText(osc1Dx7Active ? "N/A DX7" : "WAVE");

	osc2WaveDisplay_.setVisible(!osc2Dx7Active);
	osc2Dx7Scope_.setVisible(osc2Dx7Active);
	osc2Dx7FmNote_.setVisible(wantNote2);
	osc2PwKnob_.setLabelText(osc2Dx7Active ? "AMP MOD" : "PW");
	osc2WaveKnob_.setDimmedUnavailable(osc2Dx7Active, "N/A DX7");
	osc2WaveKnob_.setLabelText(osc2Dx7Active ? "N/A DX7" : "WAVE");

	// Osc waveforms & DX7 telemetry
	{
		ui::OscWaveDisplay::Params op1;
		op1.oscType = osc1Type;
		op1.synthMode = synthMode;
		op1.pulseWidth01 = readRawParam(apvts, "osc1_pw", 0.5f);
		op1.waveIndex01 = readRawParam(apvts, "osc1_wave", 0.5f);
		op1.modAmount01 = readRawParam(apvts, "mod1_vol", 0.0f);
		op1.modFeedback01 = readRawParam(apvts, "mod1_fb", 0.0f);
		op1.carrierFeedback01 = readRawParam(apvts, "car1_fb", 0.0f);
		op1.ringPartnerType = osc2Type;
		op1.ringPartnerPw01 = readRawParam(apvts, "osc2_pw", 0.5f);
		op1.oscSync = readBoolParam(apvts, "osc_sync", false);
		osc1WaveDisplay_.setParams(op1);

		ui::OscWaveDisplay::Params op2;
		op2.oscType = osc2Type;
		op2.synthMode = synthMode;
		op2.pulseWidth01 = readRawParam(apvts, "osc2_pw", 0.5f);
		op2.waveIndex01 = readRawParam(apvts, "osc2_wave", 0.5f);
		op2.modAmount01 = readRawParam(apvts, "mod2_vol", 0.0f);
		op2.modFeedback01 = readRawParam(apvts, "mod2_fb", 0.0f);
		op2.carrierFeedback01 = readRawParam(apvts, "car2_fb", 0.0f);
		op2.ringPartnerType = osc1Type;
		op2.ringPartnerPw01 = readRawParam(apvts, "osc1_pw", 0.5f);
		op2.oscSync = readBoolParam(apvts, "osc_sync", false);
		osc2WaveDisplay_.setParams(op2);

		const auto dx1 = processor_.getDx7Telemetry(0);
		osc1Dx7Scope_.setAlgorithm(dx1.algorithm);
		osc1Dx7Scope_.setFeedback(dx1.feedback);
		osc1Dx7Scope_.setOpMask(dx1.opMask);
		osc1Dx7Scope_.setEngineMode(static_cast<ui::Dx7AlgoScope::EngineMode>(std::min<int>(dx1.engineMode, 2)));
		osc1Dx7Scope_.setFmModeOverride(fmMode && osc1IsDx7Raw);

		const auto dx2 = processor_.getDx7Telemetry(1);
		osc2Dx7Scope_.setAlgorithm(dx2.algorithm);
		osc2Dx7Scope_.setFeedback(dx2.feedback);
		osc2Dx7Scope_.setOpMask(dx2.opMask);
		osc2Dx7Scope_.setEngineMode(static_cast<ui::Dx7AlgoScope::EngineMode>(std::min<int>(dx2.engineMode, 2)));
		osc2Dx7Scope_.setFmModeOverride(fmMode && osc2IsDx7Raw);

		const int activeSrcDx7 = osc1IsDx7Raw ? 0 : (osc2IsDx7Raw ? 1 : 0);
		const auto dxActive = (activeSrcDx7 == 0) ? dx1 : dx2;
		glbDx7EngineCombo_.setSelectedId(static_cast<int>(std::min<int>(dxActive.engineMode, 2)) + 1,
		                                 juce::dontSendNotification);
		if (osc1IsDx7Raw || osc2IsDx7Raw) {
			glbDx7MetaLabel_.setText(
			    "DX7 SYSEX: Active (Alg #" + juce::String(dxActive.algorithm) + " | FB "
			        + juce::String(dxActive.feedback) + ")",
			    juce::dontSendNotification);
		}
		else {
			glbDx7MetaLabel_.setText("DX7 SYSEX: Inactive (Select DX7 in Osc 1/2 to inspect 6-Op graph)",
			                         juce::dontSendNotification);
		}
	}

	// Filter visualizers (SYNTH + FX stage 1 summary)
	{
		const int lpfIdx = readChoiceParam(apvts, "lpf_mode", 5, 1);
		const int hpfIdx = readChoiceParam(apvts, "hpf_mode", 3, 2);
		const int routeIdx = readChoiceParam(apvts, "filter_route", 2, 0);

		ui::FilterCurveDisplay::Params fp;
		fp.lpfMode = ui::choiceIdxToLpfMode(lpfIdx);
		fp.lpfFreq01 = readRawParam(apvts, "lpf_freq", 0.65f);
		fp.lpfRes01 = readRawParam(apvts, "lpf_res", 0.1f);
		fp.lpfMorph01 = readRawParam(apvts, "lpf_morph", 0.0f);
		fp.hpfMode = ui::choiceIdxToHpfMode(hpfIdx);
		fp.hpfFreq01 = readRawParam(apvts, "hpf_freq", 0.0f);
		fp.hpfRes01 = readRawParam(apvts, "hpf_res", 0.0f);
		fp.hpfMorph01 = readRawParam(apvts, "hpf_morph", 0.0f);
		fp.route = static_cast<FilterRoute>(routeIdx);
		filterCurve_.setParams(fp);
		fxFilterSummary_.setParams(fp);

		const int lpfPct = static_cast<int>(std::lround(fp.lpfFreq01 * 100.0f));
		const int hpfPct = static_cast<int>(std::lround(fp.hpfFreq01 * 100.0f));
		fxFilterSummaryText_.setText(juce::String(routeShortName(routeIdx)) + " | LPF " + lpfShortName(lpfIdx) + " ("
		                                 + juce::String(lpfPct) + "%)\nHPF " + hpfShortName(hpfIdx) + " ("
		                                 + juce::String(hpfPct) + "%)",
		                             juce::dontSendNotification);
	}

	// Active Env & LFO live telemetry
	{
		const int nEnv = activeEnv_ + 1;
		const std::string pfx = "env" + std::to_string(nEnv) + "_";
		ui::EnvelopeGraph::Params ep;
		ep.attack01 = readRawParam(apvts, (pfx + "attack").c_str(), 0.0f);
		ep.decay01 = readRawParam(apvts, (pfx + "decay").c_str(), 0.5f);
		ep.sustain01 = readRawParam(apvts, (pfx + "sustain").c_str(), 1.0f);
		ep.release01 = readRawParam(apvts, (pfx + "release").c_str(), 0.04f);
		ep.liveLevel01 = (processor_.getActiveVoiceCount() > 0) ? processor_.getEnvLevel(activeEnv_) : -1.0f;
		envGraph_.setParams(ep);

		const int nLfo = activeLfo_ + 1;
		const int lfoTypeIdx = readChoiceParam(apvts, ("lfo" + std::to_string(nLfo) + "_type").c_str(), 6, 1);
		lfoGraph_.setLfoType(static_cast<LFOType>(lfoTypeIdx));
		constexpr std::array<PatchSource, 4> kLfoSources{
		    PatchSource::LFO_GLOBAL_1,
		    PatchSource::LFO_LOCAL_1,
		    PatchSource::LFO_GLOBAL_2,
		    PatchSource::LFO_LOCAL_2,
		};
		const PatchSource lfoSrc = kLfoSources[static_cast<std::size_t>(activeLfo_)];
		bool lfoPatched = false;
		for (uint8_t i = 0; i < snap.numCables; ++i) {
			if (snap.cables[i].source == lfoSrc && snap.cables[i].usable) {
				lfoPatched = true;
				break;
			}
		}
		lfoGraph_.setLivePhase(lfoPatched ? processor_.getLfoPhase(activeLfo_) : -1.0f);
	}

	// FX Rack visualizers & stage-active LEDs
	{
		fxDriveCurve_.setAmounts(readRawParam(apvts, "wavefold", 0.0f),
		                         readRawParam(apvts, "clipping", 0.0f) / 15.0f);
		fxLofiCurve_.setAmounts(readRawParam(apvts, "srr", 0.0f), readRawParam(apvts, "bitcrush", 0.0f));
		fxModCurve_.setAmounts(readRawParam(apvts, "modfx_depth", 0.5f),
		                       readRawParam(apvts, "modfx_offset", 0.5f));
		fxDelayCurve_.setAmounts(readRawParam(apvts, "delay_feedback", 0.0f),
		                         readRawParam(apvts, "delay_rate", 0.5f));
		fxStutterCurve_.setAmounts(readBoolParam(apvts, "stutter_trig", false) ? 1.0f : 0.0f,
		                           readRawParam(apvts, "stutter_rate", 0.5f));
		fxReverbCurve_.setAmounts(readRawParam(apvts, "reverb_room", 0.6f),
		                          readRawParam(apvts, "reverb_amount", 0.0f));

		ui::EqCurveDisplay::Params eqp;
		eqp.bassSigned = readRawParam(apvts, "bass", 0.0f);
		eqp.bassFreq01 = readRawParam(apvts, "bass_freq", 0.5f);
		eqp.trebleSigned = readRawParam(apvts, "treble", 0.0f);
		eqp.trebleFreq01 = readRawParam(apvts, "treble_freq", 0.5f);
		eqCurve_.setParams(eqp);

		ui::CompScMeter::Params cp;
		cp.compThresh01 = readRawParam(apvts, "comp_thresh", 0.0f);
		cp.compRatio01 = readRawParam(apvts, "comp_ratio", 0.5f);
		cp.compBlend01 = readRawParam(apvts, "comp_blend", 1.0f);
		cp.compGrDb = processor_.getCompressorGrDb();
		cp.sidechainDuck01 = readRawParam(apvts, "sidechain_duck", 0.0f);
		cp.sidechainShape01 = readRawParam(apvts, "sidechain_shape", 0.36f);
		cp.sidechainDuckGain = processor_.getSidechainDuckGain();
		compMeter_.setParams(cp);
		scMeter_.setParams(cp);

		const uint16_t mask = processor_.getStageActiveMask();
		if (mask != lastStageActiveMask_) {
			lastStageActiveMask_ = mask;
			if (fxPage_) {
				fxPage_->content().repaint();
			}
		}
	}

	// ARP Pattern & GLB Unison/Metadata
	{
		ui::ArpPatternDisplay::Params ap;
		ap.notePattern = processor_.getArpNotePattern();
		const int32_t seqLenQ31 = normalizedToQ31(readRawParam(apvts, "arp_sequence_length", 0.0f));
		const uint32_t seqLenU32 = static_cast<uint32_t>(seqLenQ31) + 2147483648u;
		ap.sequenceLength = static_cast<int>(computeCurrentValueForUnsignedMenuItem(seqLenU32));
		ap.octaves = std::clamp(static_cast<int>(std::lround(readRawParam(apvts, "arp_octaves", 2.0f))), 1, 8);
		ap.gate01 = readRawParam(apvts, "arp_gate", 0.5f);
		ap.noteMode = static_cast<ArpNoteMode>(readChoiceParam(apvts, "arp_note_mode", 8, 0));
		ap.activeStepIndex = processor_.getArpStepIndex();
		arpPatternDisplay_.setParams(ap);

		unisonDisplay_.setValues(
		    static_cast<int>(std::lround(readRawParam(apvts, "unison_num", 1.0f))),
		    static_cast<int>(std::lround(readRawParam(apvts, "unison_detune", 8.0f))),
		    static_cast<int>(std::lround(readRawParam(apvts, "unison_spread", 0.0f))));

		glbPatchMetaLabel_.setText("PATCH: " + juce::String(processor_.getPatchName()), juce::dontSendNotification);
		glbFwMetaLabel_.setText("FIRMWARE: " + juce::String(processor_.getFirmwareBadge()),
		                        juce::dontSendNotification);
		glbCablesMetaLabel_.setText("CABLES: " + juce::String(static_cast<int>(snap.numCables))
		                                + " / 32 active (<patchCables>)",
		                            juce::dontSendNotification);
	}

	if ((fmModeChanged || noteVisChanged || dx7VisChanged) && synthPage_) {
		synthPage_->content().resized();
	}
}

void SynthMainView::resized() {
	const auto bounds = getLocalBounds();
	if (bounds.getWidth() > 0 && bounds.getHeight() > 0) {
		tabs_.setBounds(bounds);
	}
}

} // namespace deluge::vst
