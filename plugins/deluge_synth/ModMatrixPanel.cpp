#include "plugins/deluge_synth/ModMatrixPanel.h"
#include "common/param_bridge.h"
#include "common/ui/deluge_theme.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/patch/patch_cable.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace deluge::vst {

namespace Theme = ui::Theme;
namespace params = deluge::modulation::params;

namespace {

struct GridDestSpec {
	const char* apvtsId;
	const char* label;
};

constexpr std::array<GridDestSpec, ModMatrixPanel::kNumPadRows> kGridDests = {{
    {"lpf_freq", "LPF Freq"},
    {"lpf_res", "LPF Res"},
    {"hpf_freq", "HPF Freq"},
    {"pitch", "Pitch"},
    {"osc1_pw", "Osc1 PW"},
    {"osc2_pw", "Osc2 PW"},
    {"volume", "Volume"},
    {"pan", "Pan"},
}};

constexpr std::array<const char*, 49> kMatrixDestApvtsIds = {
    "lpf_freq",     "lpf_res",      "lpf_morph",    "hpf_freq",     "hpf_res",      "hpf_morph",    "volume",
    "pan",          "pitch",        "osc1_vol",     "osc1_pw",      "osc1_wave",    "osc2_vol",     "osc2_pw",
    "osc2_wave",    "noise_vol",    "wavefold",     "mod1_vol",     "mod1_fb",      "mod2_vol",     "mod2_fb",
    "car1_fb",      "car2_fb",      "env1_attack",  "env1_decay",   "env1_sustain", "env1_release", "env2_attack",
    "env2_decay",   "env2_sustain", "env2_release", "env3_attack",  "env3_decay",   "env3_sustain", "env3_release",
    "env4_attack",  "env4_decay",   "env4_sustain", "env4_release", "lfo1_rate",    "lfo2_rate",    "lfo3_rate",
    "lfo4_rate",    "arp_rate",     "modfx_rate",   "modfx_depth",  "delay_rate",   "delay_feedback", "reverb_amount",
};

constexpr int32_t kMaxCableQ31 = 1073741824;

[[nodiscard]] bool snapshotsEqual(const PatchCableSnapshot& a, const PatchCableSnapshot& b) noexcept {
	if (a.numCables != b.numCables || a.numUsable != b.numUsable || a.presetGen != b.presetGen
	    || a.appliedCommandSeq != b.appliedCommandSeq || a.hasLocalEdits != b.hasLocalEdits) {
		return false;
	}
	for (uint8_t i = 0; i < a.numCables; ++i) {
		const auto& ca = a.cables[i];
		const auto& cb = b.cables[i];
		if (ca.source != cb.source || ca.destinationDescriptor != cb.destinationDescriptor
		    || ca.polarity != cb.polarity || ca.amountQ31 != cb.amountQ31 || ca.usable != cb.usable) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] juce::String svToJuce(std::string_view sv) {
	return juce::String::fromUTF8(sv.data(), static_cast<int>(sv.size()));
}

[[nodiscard]] juce::String formatDepth50Text(int32_t depth50) {
	return (depth50 > 0) ? ("+" + juce::String(depth50)) : juce::String(depth50);
}

[[nodiscard]] bool matchesGridDest(const PatchCableEntry& entry, const char* apvtsId) noexcept {
	const ParamDescriptor desc(static_cast<int32_t>(entry.destinationDescriptor));
	if (!desc.isJustAParam()) {
		return false;
	}
	const int32_t p = desc.getJustTheParam();
	return SynthParamBridge::apvtsIdForPatchedEngineParamId(p) == apvtsId;
}

} // namespace

// ============================================================================
// ModMatrixPanel::CableRowComponent
// ============================================================================

ModMatrixPanel::CableRowComponent::CableRowComponent(ModMatrixPanel& ownerRef) : owner(ownerRef) {
	addAndMakeVisible(sourcePill);
	sourcePill.onClicked = [this](PatchSource s) { owner.setSelectedSource(s); };

	destCombo.setJustificationType(juce::Justification::centredLeft);
	destCombo.onChange = [this]() {
		if (updatingControls || entry.source == PatchSource::NONE || secondOrder) {
			return;
		}
		const int selId = destCombo.getSelectedId();
		if (selId <= 0) {
			return;
		}
		auto& panel = owner;
		// Combo itemId encodes (engineParamId + 1)
		const int32_t newEngineParam = selId - 1;
		ParamDescriptor newDesc;
		newDesc.setToHaveParamOnly(newEngineParam);
		if (newDesc.data == entry.destinationDescriptor) {
			return;
		}
		if (!panel.processor_.canSourcePatchToParam(entry.source, newDesc.data)) {
			panel.rebuildRows();
			return;
		}
		const int32_t oldAmt = entry.amountQ31;
		const Polarity oldPol = entry.polarity;
		const uint32_t oldDesc = entry.destinationDescriptor;
		if (panel.processor_.pushModCommand(entry.source, newDesc.data, oldAmt, oldPol, true)) {
			(void)panel.processor_.deleteModCable(entry.source, oldDesc);
			panel.updateFromSnapshot(panel.processor_.getPatchCableBridge().readSnapshot());
			if (panel.onMatrixMutated) {
				panel.onMatrixMutated();
			}
		}
	};
	addAndMakeVisible(destCombo);

	polButton.setClickingTogglesState(false);
	polButton.onClick = [this]() {
		if (entry.source == PatchSource::NONE) {
			return;
		}
		if (!PatchCable::hasPolarity(entry.source)) {
			return;
		}
		auto& panel = owner;
		const Polarity nextPol =
		    (entry.polarity == Polarity::BIPOLAR) ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
		const int32_t amt = (entry.amountQ31 == 0) ? panel.depth50ToQ31(25.0f) : entry.amountQ31;
		if (panel.processor_.pushModCommand(entry.source, entry.destinationDescriptor, amt, nextPol, true)) {
			panel.updateFromSnapshot(panel.processor_.getPatchCableBridge().readSnapshot());
			if (panel.onMatrixMutated) {
				panel.onMatrixMutated();
			}
		}
	};
	addAndMakeVisible(polButton);

	depthSlider.setSliderStyle(juce::Slider::LinearHorizontal);
	depthSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 44, 20);
	depthSlider.setRange(-50.0, 50.0, 1.0);
	depthSlider.setDoubleClickReturnValue(true, 0.0);
	depthSlider.textFromValueFunction = [](double v) {
		const int iv = static_cast<int>(std::lround(v));
		return (iv > 0) ? ("+" + juce::String(iv)) : juce::String(iv);
	};
	depthSlider.valueFromTextFunction = [](const juce::String& t) { return t.getDoubleValue(); };
	depthSlider.onValueChange = [this]() {
		if (updatingControls || entry.source == PatchSource::NONE) {
			return;
		}
		const int depth50 = static_cast<int>(std::lround(depthSlider.getValue()));
		if (depth50 == 0) {
			return; // Avoid deleting mid-drag; delete on drag end if still 0
		}
		auto& panel = owner;
		const int32_t q31 = panel.depth50ToQ31(static_cast<float>(depth50));
		if (panel.processor_.pushModCommand(entry.source, entry.destinationDescriptor, q31, entry.polarity, false)) {
			entry.amountQ31 = q31;
			if (panel.onMatrixMutated) {
				panel.onMatrixMutated();
			}
		}
	};
	depthSlider.onDragEnd = [this]() {
		if (updatingControls || entry.source == PatchSource::NONE) {
			return;
		}
		auto& panel = owner;
		const int depth50 = static_cast<int>(std::lround(depthSlider.getValue()));
		if (depth50 == 0) {
			(void)panel.processor_.deleteModCable(entry.source, entry.destinationDescriptor);
		}
		else {
			const int32_t q31 = panel.depth50ToQ31(static_cast<float>(depth50));
			(void)panel.processor_.pushModCommand(entry.source, entry.destinationDescriptor, q31, entry.polarity, false);
		}
		panel.updateFromSnapshot(panel.processor_.getPatchCableBridge().readSnapshot());
		if (panel.onMatrixMutated) {
			panel.onMatrixMutated();
		}
	};
	addAndMakeVisible(depthSlider);

	depthModLabel.setJustificationType(juce::Justification::centred);
	depthModLabel.setFont(Theme::makeFont(9.5f, true, true));
	depthModLabel.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	addAndMakeVisible(depthModLabel);

	deleteButton.setColour(juce::TextButton::textColourOffId, Theme::colour(Theme::kPadRed));
	deleteButton.onClick = [this]() {
		if (entry.source == PatchSource::NONE) {
			return;
		}
		auto& panel = owner;
		if (panel.processor_.deleteModCable(entry.source, entry.destinationDescriptor)) {
			panel.updateFromSnapshot(panel.processor_.getPatchCableBridge().readSnapshot());
			if (panel.onMatrixMutated) {
				panel.onMatrixMutated();
			}
		}
	};
	addAndMakeVisible(deleteButton);
}

void ModMatrixPanel::CableRowComponent::setRowData(int index, const PatchCableEntry& e, bool isSecondOrder,
                                                   const juce::String& depthModText,
                                                   const std::vector<std::pair<int32_t, juce::String>>& validDests) {
	updatingControls = true;
	rowIndex = index;
	entry = e;
	secondOrder = isSecondOrder;

	sourcePill.setSource(e.source);
	sourcePill.setSelected(owner.selectedSource_ == e.source);

	destCombo.clear(juce::dontSendNotification);
	const ParamDescriptor desc(static_cast<int32_t>(e.destinationDescriptor));
	const int32_t curParamId = desc.getJustTheParam();
	if (isSecondOrder) {
		const juce::String label =
		    svToJuce(SynthParamBridge::patchDestinationDisplayName(curParamId))
		    + " [" + juce::String(Theme::pillNameForPatchSource(desc.getBottomLevelSource())) + " depth]";
		destCombo.addItem(label, curParamId + 1);
		destCombo.setSelectedId(curParamId + 1, juce::dontSendNotification);
		destCombo.setEnabled(false);
	}
	else {
		bool foundCurrent = false;
		for (const auto& [paramId, name] : validDests) {
			destCombo.addItem(name, paramId + 1);
			if (paramId == curParamId) {
				foundCurrent = true;
			}
		}
		if (!foundCurrent && curParamId >= 0) {
			destCombo.addItem(svToJuce(SynthParamBridge::patchDestinationDisplayName(curParamId)), curParamId + 1);
		}
		destCombo.setSelectedId(curParamId + 1, juce::dontSendNotification);
		destCombo.setEnabled(true);
	}

	const bool hasPol = PatchCable::hasPolarity(e.source);
	polButton.setButtonText(e.polarity == Polarity::UNIPOLAR ? "UNI" : "BI");
	polButton.setEnabled(hasPol);
	polButton.setTooltip(hasPol ? "Toggle Polarity (UNIPOLAR / BIPOLAR)"
	                            : "X / Y expression polarity is fixed by hardware");

	const int32_t depth50 = q31ToDepth50(e.amountQ31);
	depthSlider.setValue(static_cast<double>(depth50), juce::dontSendNotification);
	depthSlider.updateText();

	if (depthModText.isNotEmpty()) {
		depthModLabel.setText(depthModText, juce::dontSendNotification);
		depthModLabel.setColour(juce::Label::textColourId, Theme::colour(Theme::kPadAmber));
		depthModLabel.setTooltip("2nd-order depth modulation from XML (read-only)");
	}
	else {
		depthModLabel.setText(isSecondOrder ? "2ND" : "-", juce::dontSendNotification);
		depthModLabel.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
		depthModLabel.setTooltip({});
	}

	const float alpha = e.usable ? 1.0f : 0.48f;
	setAlpha(alpha);
	if (!e.usable) {
		const juce::String tip = "Inactive while destination is at minimum or mode is off (EDITABLE)";
		destCombo.setTooltip(tip);
		depthSlider.setTooltip(tip);
	}
	else {
		destCombo.setTooltip({});
		depthSlider.setTooltip("Drag -50..+50 modulation depth");
	}

	updatingControls = false;
	repaint();
}

void ModMatrixPanel::CableRowComponent::paint(juce::Graphics& g) {
	const auto b = getLocalBounds().toFloat();
	g.setColour((rowIndex % 2 == 0) ? Theme::colour(Theme::kBgScope) : Theme::colour(0xff10141Au));
	g.fillRect(b);
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawLine(b.getX(), b.getBottom() - 0.5f, b.getRight(), b.getBottom() - 0.5f, 1.0f);
	if (!entry.usable) {
		g.setColour(Theme::colour(Theme::kPadAmber).withAlpha(0.35f));
		g.drawRect(b.reduced(1.0f), 1.0f);
	}
}

void ModMatrixPanel::CableRowComponent::resized() {
	auto r = getLocalBounds().reduced(4, 3);
	const int w = r.getWidth();
	const int srcW = std::min(62, std::max(40, w / 6));
	const int delW = 22;
	const int dmW = std::min(46, std::max(24, w / 9));
	const int polW = std::min(34, std::max(26, w / 10));
	sourcePill.setBounds(r.removeFromLeft(srcW));
	r.removeFromLeft(3);
	deleteButton.setBounds(r.removeFromRight(delW));
	r.removeFromRight(3);
	depthModLabel.setBounds(r.removeFromRight(dmW));
	r.removeFromRight(3);
	polButton.setBounds(r.removeFromRight(polW));
	r.removeFromRight(3);
	const int sliderW = std::clamp(r.getWidth() / 2, 54, 154);
	depthSlider.setBounds(r.removeFromRight(sliderW));
	r.removeFromRight(3);
	destCombo.setBounds(r);
}

// ============================================================================
// ModMatrixPanel::RowListContainer
// ============================================================================

void ModMatrixPanel::RowListContainer::resized() {
	constexpr int kRowH = 30;
	const int w = getWidth();
	for (int i = 0; i < activeCount && i < static_cast<int>(rows.size()); ++i) {
		rows[static_cast<std::size_t>(i)]->setBounds(0, i * kRowH, w, kRowH);
	}
}

// ============================================================================
// ModMatrixPanel::PadGridComponent
// ============================================================================

ModMatrixPanel::PadGridComponent::PadGridComponent(ModMatrixPanel& ownerRef) : owner(ownerRef) {}

juce::Rectangle<float> ModMatrixPanel::PadGridComponent::gridBodyRect() const noexcept {
	auto r = getLocalBounds().toFloat().reduced(2.0f);
	r.removeFromTop(18.0f);  // Source column headers
	r.removeFromLeft(56.0f); // Destination row headers
	return r;
}

bool ModMatrixPanel::PadGridComponent::hitTestCell(juce::Point<float> pos, int& outRow, int& outCol) const noexcept {
	const auto body = gridBodyRect();
	if (!body.contains(pos) || body.getWidth() < 16.0f || body.getHeight() < 16.0f) {
		return false;
	}
	const float cellW = body.getWidth() / static_cast<float>(kNumPadCols);
	const float cellH = body.getHeight() / static_cast<float>(kNumPadRows);
	outCol = std::clamp(static_cast<int>((pos.x - body.getX()) / cellW), 0, kNumPadCols - 1);
	outRow = std::clamp(static_cast<int>((pos.y - body.getY()) / cellH), 0, kNumPadRows - 1);
	return true;
}

void ModMatrixPanel::PadGridComponent::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat();
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkSubtle));
	g.drawRoundedRectangle(outer.reduced(0.5f), 4.0f, 1.0f);

	const auto body = gridBodyRect();
	if (body.getWidth() < 32.0f || body.getHeight() < 32.0f) {
		return;
	}

	const float cellW = body.getWidth() / static_cast<float>(kNumPadCols);
	const float cellH = body.getHeight() / static_cast<float>(kNumPadRows);

	// Column headers (15 PatchSources + CLR)
	for (int c = 0; c < kNumPadCols; ++c) {
		const juce::Rectangle<float> hdrRect(body.getX() + static_cast<float>(c) * cellW, 2.0f, cellW, 16.0f);
		if (c < kNumPatchSources) {
			const auto src = static_cast<PatchSource>(c);
			g.setColour(Theme::colourForPatchSource(src));
			g.setFont(Theme::makeFont(8.5f, true, true));
			g.drawText(Theme::shortLabelForPatchSource(src), hdrRect, juce::Justification::centred, false);
		}
		else {
			g.setColour(Theme::colour(Theme::kPadRed));
			g.setFont(Theme::makeFont(8.5f, true, true));
			g.drawText("CLR", hdrRect, juce::Justification::centred, false);
		}
	}

	// Row headers + pads
	for (int r = 0; r < kNumPadRows; ++r) {
		const float ry = body.getY() + static_cast<float>(r) * cellH;
		const juce::Rectangle<float> rowHdr(4.0f, ry, 50.0f, cellH);
		g.setColour(Theme::colour(Theme::kTextSecondary));
		g.setFont(Theme::makeFont(9.0f, true));
		g.drawText(kGridDests[static_cast<std::size_t>(r)].label, rowHdr, juce::Justification::centredRight, true);

		for (int c = 0; c < kNumPadCols; ++c) {
			const juce::Rectangle<float> cell =
			    juce::Rectangle<float>(body.getX() + static_cast<float>(c) * cellW, ry, cellW, cellH).reduced(1.5f);
			if (c == kNumPatchSources) {
				g.setColour(Theme::colour(0xff2D1518u));
				g.fillRoundedRectangle(cell, 3.0f);
				g.setColour(Theme::colour(Theme::kPadRed).withAlpha(0.55f));
				g.drawRoundedRectangle(cell, 3.0f, 1.0f);
				g.setColour(Theme::colour(0xffFF8E97u));
				g.setFont(Theme::makeFont(9.5f, true, true));
				g.drawText("X", cell, juce::Justification::centred, false);
				continue;
			}

			const auto src = static_cast<PatchSource>(c);
			const auto* apvtsId = kGridDests[static_cast<std::size_t>(r)].apvtsId;
			const int32_t destParam = SynthParamBridge::resolveModDestParamId(apvtsId, src);
			ParamDescriptor destDesc;
			destDesc.setToHaveParamOnly(destParam);

			const PatchCableEntry* match = nullptr;
			for (uint8_t idx = 0; idx < owner.snapshot_.numCables; ++idx) {
				const auto& e = owner.snapshot_.cables[idx];
				if (e.source == src && matchesGridDest(e, apvtsId)) {
					match = &e;
					break;
				}
			}

			const bool allowed = owner.processor_.canSourcePatchToParam(src, destDesc.data);
			if (match != nullptr) {
				const int32_t d50 = q31ToDepth50(match->amountQ31);
				const float mag01 = std::clamp(static_cast<float>(std::abs(d50)) / 50.0f, 0.18f, 1.0f);
				const juce::Colour baseCol =
				    (d50 >= 0) ? Theme::colour(Theme::kPadCyan) : Theme::colour(Theme::kPadMagenta);
				const float usableAlpha = match->usable ? 1.0f : 0.45f;

				g.setColour(baseCol.withAlpha(0.22f * usableAlpha));
				g.fillRoundedRectangle(cell.expanded(0.6f), 3.2f);
				g.setColour(baseCol.withAlpha((0.35f + 0.55f * mag01) * usableAlpha));
				g.fillRoundedRectangle(cell, 3.0f);
				g.setColour(baseCol.interpolatedWith(juce::Colours::white, 0.35f).withAlpha(usableAlpha));
				g.drawRoundedRectangle(cell, 3.0f, 1.1f);

				g.setColour(Theme::colour(0xff080D12u));
				g.setFont(Theme::makeFont(7.8f, true, true));
				g.drawText(formatDepth50Text(d50), cell, juce::Justification::centred, false);
			}
			else {
				g.setColour(allowed ? Theme::colour(Theme::kBgPadOff) : Theme::colour(0xff171A20u));
				g.fillRoundedRectangle(cell, 3.0f);
				g.setColour(allowed ? Theme::colour(Theme::kSilkLine) : Theme::colour(Theme::kSilkSubtle));
				g.drawRoundedRectangle(cell, 3.0f, 1.0f);
			}
		}
	}
}

void ModMatrixPanel::PadGridComponent::mouseDown(const juce::MouseEvent& e) {
	int row = -1;
	int col = -1;
	if (!hitTestCell(e.position, row, col)) {
		return;
	}
	if (col == kNumPatchSources) {
		(void)owner.clickGridCellForTesting(row, col, e.mods.isShiftDown(), e.mods.isRightButtonDown());
		return;
	}

	const auto src = static_cast<PatchSource>(col);
	const auto* apvtsId = kGridDests[static_cast<std::size_t>(row)].apvtsId;
	const PatchCableEntry* match = nullptr;
	for (uint8_t idx = 0; idx < owner.snapshot_.numCables; ++idx) {
		const auto& entry = owner.snapshot_.cables[idx];
		if (entry.source == src && matchesGridDest(entry, apvtsId)) {
			match = &entry;
			break;
		}
	}

	if (e.mods.isRightButtonDown() || e.mods.isShiftDown() || match == nullptr) {
		(void)owner.clickGridCellForTesting(row, col, e.mods.isShiftDown(), e.mods.isRightButtonDown());
		return;
	}

	dragRow = row;
	dragCol = col;
	dragStartY = e.position.y;
	dragStartDepth50 = static_cast<float>(q31ToDepth50(match->amountQ31));
	dragWasEdit = false;
}

void ModMatrixPanel::PadGridComponent::mouseDrag(const juce::MouseEvent& e) {
	if (dragRow < 0 || dragCol < 0 || dragCol >= kNumPatchSources) {
		return;
	}
	const float dy = dragStartY - e.position.y;
	if (std::abs(dy) < 4.0f && !dragWasEdit) {
		return;
	}
	dragWasEdit = true;
	int nextDepth50 = static_cast<int>(std::lround(std::clamp(dragStartDepth50 + dy * 0.65f, -50.0f, 50.0f)));
	if (nextDepth50 == 0) {
		nextDepth50 = (dy >= 0.0f) ? 1 : -1;
	}
	const auto src = static_cast<PatchSource>(dragCol);
	const auto* apvtsId = kGridDests[static_cast<std::size_t>(dragRow)].apvtsId;
	const int32_t destParam = SynthParamBridge::resolveModDestParamId(apvtsId, src);
	ParamDescriptor destDesc;
	destDesc.setToHaveParamOnly(destParam);
	if (owner.processor_.pushModCommand(src, destDesc.data, owner.depth50ToQ31(static_cast<float>(nextDepth50)))) {
		owner.updateFromSnapshot(owner.processor_.getPatchCableBridge().readSnapshot());
		if (owner.onMatrixMutated) {
			owner.onMatrixMutated();
		}
	}
}

void ModMatrixPanel::PadGridComponent::mouseUp(const juce::MouseEvent& e) {
	if (dragRow >= 0 && dragCol >= 0 && !dragWasEdit) {
		(void)owner.clickGridCellForTesting(dragRow, dragCol, e.mods.isShiftDown(), false);
	}
	dragRow = -1;
	dragCol = -1;
	dragWasEdit = false;
}

// ============================================================================
// ModMatrixPanel
// ============================================================================

ModMatrixPanel::ModMatrixPanel(SynthProcessor& processor) : processor_(processor), padGrid_(*this) {
	tableTitleLabel_.setText("PATCH CABLE MATRIX (<patchCables>)", juce::dontSendNotification);
	tableTitleLabel_.setFont(Theme::makeFont(10.0f, true));
	tableTitleLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	addAndMakeVisible(tableTitleLabel_);

	countBadgeLabel_.setText("0 / 32 CABLES", juce::dontSendNotification);
	countBadgeLabel_.setJustificationType(juce::Justification::centredRight);
	countBadgeLabel_.setFont(Theme::makeFont(9.5f, true, true));
	countBadgeLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kPadCyan));
	addAndMakeVisible(countBadgeLabel_);

	populateAddSelectors();
	addAndMakeVisible(addSourceCombo_);
	addAndMakeVisible(addDestCombo_);

	addCableButton_.setColour(juce::TextButton::textColourOffId, Theme::colour(Theme::kPadCyan));
	addCableButton_.onClick = [this]() { onAddCableClicked(); };
	addAndMakeVisible(addCableButton_);

	tableViewport_.setViewedComponent(&rowContainer_, false);
	tableViewport_.setScrollBarsShown(true, true);
	addAndMakeVisible(tableViewport_);

	gridTitleLabel_.setText("16x8 DELUGE RGB SILICONE PAD GRID", juce::dontSendNotification);
	gridTitleLabel_.setFont(Theme::makeFont(10.0f, true));
	gridTitleLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	addAndMakeVisible(gridTitleLabel_);

	gridSubLabel_.setText("15 Sources + CLR x 8 Dests", juce::dontSendNotification);
	gridSubLabel_.setJustificationType(juce::Justification::centredRight);
	gridSubLabel_.setFont(Theme::makeFont(9.0f, false, true));
	gridSubLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	addAndMakeVisible(gridSubLabel_);

	gridLegendLabel_.setText("Cyan: +Depth | Magenta: -Depth | Drag: Scale | Shift: Flip | Right-click: Delete",
	                         juce::dontSendNotification);
	gridLegendLabel_.setFont(Theme::makeFont(9.0f, false, true));
	gridLegendLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	addAndMakeVisible(gridLegendLabel_);

	addAndMakeVisible(padGrid_);

	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
}

ModMatrixPanel::~ModMatrixPanel() {
	rows_.clear();
	rowContainer_.rows.clear();
}

int32_t ModMatrixPanel::q31ToDepth50(int32_t amountQ31) noexcept {
	const double scaled = (static_cast<double>(amountQ31) / static_cast<double>(kMaxCableQ31)) * 50.0;
	return static_cast<int32_t>(std::clamp<long long>(std::llround(scaled), -50LL, 50LL));
}

int32_t ModMatrixPanel::depth50ToQ31(float depth50) noexcept {
	const double clamped = std::clamp(static_cast<double>(depth50), -50.0, 50.0);
	const long long scaled = std::llround((clamped / 50.0) * static_cast<double>(kMaxCableQ31));
	return static_cast<int32_t>(std::clamp<long long>(scaled, -kMaxCableQ31, kMaxCableQ31));
}

std::vector<std::pair<int32_t, juce::String>> ModMatrixPanel::getValidDestOptions() const {
	std::vector<std::pair<int32_t, juce::String>> out;
	out.reserve(kMatrixDestApvtsIds.size() + 1);
	for (const char* apvtsId : kMatrixDestApvtsIds) {
		if (std::string_view(apvtsId) == "volume") {
			out.emplace_back(params::LOCAL_VOLUME,
			                 svToJuce(SynthParamBridge::patchDestinationDisplayName(params::LOCAL_VOLUME)));
			out.emplace_back(
			    params::GLOBAL_VOLUME_POST_REVERB_SEND,
			    svToJuce(SynthParamBridge::patchDestinationDisplayName(params::GLOBAL_VOLUME_POST_REVERB_SEND)));
			continue;
		}
		const int32_t engineId = SynthParamBridge::patchedEngineParamIdForApvtsId(apvtsId);
		if (engineId >= 0) {
			out.emplace_back(engineId, svToJuce(SynthParamBridge::patchDestinationDisplayName(engineId)));
		}
	}
	return out;
}

void ModMatrixPanel::populateAddSelectors() {
	addSourceCombo_.clear(juce::dontSendNotification);
	for (int s = 0; s < kNumPatchSources; ++s) {
		const auto src = static_cast<PatchSource>(s);
		addSourceCombo_.addItem(svToJuce(SynthParamBridge::patchSourceShortName(src)) + " ("
		                            + juce::String(Theme::shortLabelForPatchSource(src)) + ")",
		                        s + 1);
	}
	addSourceCombo_.setSelectedId(util::to_underlying(PatchSource::LFO_GLOBAL_1) + 1, juce::dontSendNotification);

	addDestCombo_.clear(juce::dontSendNotification);
	for (const auto& [engineId, name] : getValidDestOptions()) {
		addDestCombo_.addItem(name, engineId + 1);
	}
	addDestCombo_.setSelectedId(params::LOCAL_LPF_FREQ + 1, juce::dontSendNotification);
}

void ModMatrixPanel::onAddCableClicked() {
	const int srcId = addSourceCombo_.getSelectedId();
	const int dstId = addDestCombo_.getSelectedId();
	if (srcId <= 0 || dstId <= 0) {
		return;
	}
	const auto src = static_cast<PatchSource>(srcId - 1);
	int32_t destParam = dstId - 1;
	if (SynthParamBridge::isVolumeModDestination(destParam)) {
		destParam = SynthParamBridge::resolveVolumeModDestination(src);
	}
	ParamDescriptor desc;
	desc.setToHaveParamOnly(destParam);
	if (processor_.pushModCommand(src, desc.data, depth50ToQ31(25.0f))) {
		updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
		if (onMatrixMutated) {
			onMatrixMutated();
		}
	}
}

void ModMatrixPanel::setSelectedSource(PatchSource source) {
	if (selectedSource_ != source) {
		selectedSource_ = source;
		if (source != PatchSource::NONE) {
			addSourceCombo_.setSelectedId(util::to_underlying(source) + 1, juce::dontSendNotification);
		}
		for (auto* row : rows_) {
			row->sourcePill.setSelected(row->entry.source == selectedSource_);
		}
		if (onSourceSelected) {
			onSourceSelected(selectedSource_);
		}
	}
}

void ModMatrixPanel::updateFromSnapshot(const PatchCableSnapshot& snap) {
	if (snapshotsEqual(snapshot_, snap)) {
		return;
	}
	snapshot_ = snap;
	countBadgeLabel_.setText(juce::String(static_cast<int>(snap.numCables)) + " / "
	                             + juce::String(static_cast<int>(kMaxNumPatchCables)) + " CABLES",
	                         juce::dontSendNotification);
	rebuildRows();
	padGrid_.repaint();
}

void ModMatrixPanel::rebuildRows() {
	const auto validDests = getValidDestOptions();
	const int count = static_cast<int>(snapshot_.numCables);

	// Grow non-shrinking pool up to count so active CableRowComponent callbacks never UAF `this`
	while (static_cast<int>(rowContainer_.rows.size()) < count) {
		auto row = std::make_unique<CableRowComponent>(*this);
		rowContainer_.addChildComponent(*row);
		rowContainer_.rows.push_back(std::move(row));
	}

	rows_.clear();
	rows_.reserve(static_cast<std::size_t>(count));
	rowContainer_.activeCount = count;

	for (int i = 0; i < count; ++i) {
		const auto& e = snapshot_.cables[static_cast<std::size_t>(i)];
		const ParamDescriptor desc(static_cast<int32_t>(e.destinationDescriptor));
		const bool isSecondOrder = !desc.isJustAParam();

		juce::String depthModText;
		if (!isSecondOrder) {
			ParamDescriptor depthTarget = desc;
			depthTarget.addSource(e.source);
			for (int j = 0; j < count; ++j) {
				const auto& other = snapshot_.cables[static_cast<std::size_t>(j)];
				if (other.destinationDescriptor == depthTarget.data) {
					if (depthModText.isNotEmpty()) {
						depthModText += ",";
					}
					depthModText += Theme::shortLabelForPatchSource(other.source);
				}
			}
		}

		auto* row = rowContainer_.rows[static_cast<std::size_t>(i)].get();
		row->setRowData(i, e, isSecondOrder, depthModText, validDests);
		row->setVisible(true);
		rows_.push_back(row);
	}
	for (int i = count; i < static_cast<int>(rowContainer_.rows.size()); ++i) {
		auto* row = rowContainer_.rows[static_cast<std::size_t>(i)].get();
		row->updatingControls = true;
		row->entry = PatchCableEntry{};
		row->setVisible(false);
		row->updatingControls = false;
	}

	const int viewW = std::max(340, tableViewport_.getWidth() - tableViewport_.getScrollBarThickness());
	const int contentH = std::max(tableViewport_.getHeight(), count * 30);
	rowContainer_.setSize(viewW, contentH);
	rowContainer_.resized();
}

bool ModMatrixPanel::addCableForTesting(PatchSource src, std::string_view apvtsDestId, float depthMinus50To50) {
	const int32_t destParam = SynthParamBridge::resolveModDestParamId(apvtsDestId, src);
	if (destParam < 0) {
		return false;
	}
	ParamDescriptor desc;
	desc.setToHaveParamOnly(destParam);
	const int32_t q31 = depth50ToQ31(depthMinus50To50);
	const bool ok = processor_.pushModCommand(src, desc.data, q31);
	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
	if (ok && onMatrixMutated) {
		onMatrixMutated();
	}
	return ok;
}

bool ModMatrixPanel::editCableDepthForTesting(int rowIndex, float depthMinus50To50) {
	if (rowIndex < 0 || rowIndex >= static_cast<int>(snapshot_.numCables)) {
		return false;
	}
	const auto& entry = snapshot_.cables[static_cast<std::size_t>(rowIndex)];
	const int32_t q31 = depth50ToQ31(depthMinus50To50);
	const bool ok = processor_.pushModCommand(entry.source, entry.destinationDescriptor, q31, entry.polarity, false);
	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
	if (ok && onMatrixMutated) {
		onMatrixMutated();
	}
	return ok;
}

bool ModMatrixPanel::toggleCablePolarityForTesting(int rowIndex) {
	if (rowIndex < 0 || rowIndex >= static_cast<int>(snapshot_.numCables)) {
		return false;
	}
	const auto& entry = snapshot_.cables[static_cast<std::size_t>(rowIndex)];
	if (!PatchCable::hasPolarity(entry.source)) {
		return false;
	}
	const Polarity nextPol =
	    (entry.polarity == Polarity::BIPOLAR) ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	const bool ok = processor_.pushModCommand(entry.source, entry.destinationDescriptor, entry.amountQ31, nextPol, true);
	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
	if (ok && onMatrixMutated) {
		onMatrixMutated();
	}
	return ok;
}

bool ModMatrixPanel::deleteCableForTesting(int rowIndex) {
	if (rowIndex < 0 || rowIndex >= static_cast<int>(snapshot_.numCables)) {
		return false;
	}
	const auto& entry = snapshot_.cables[static_cast<std::size_t>(rowIndex)];
	const bool ok = processor_.deleteModCable(entry.source, entry.destinationDescriptor);
	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
	if (ok && onMatrixMutated) {
		onMatrixMutated();
	}
	return ok;
}

bool ModMatrixPanel::triggerRowDeleteButtonForTesting(int rowIndex) {
	if (rowIndex < 0 || rowIndex >= static_cast<int>(rows_.size())) {
		return false;
	}
	auto* btn = &rows_[static_cast<std::size_t>(rowIndex)]->deleteButton;
	if (btn->onClick) {
		btn->onClick();
	}
	return true;
}

bool ModMatrixPanel::triggerRowPolButtonForTesting(int rowIndex) {
	if (rowIndex < 0 || rowIndex >= static_cast<int>(rows_.size())) {
		return false;
	}
	auto* btn = &rows_[static_cast<std::size_t>(rowIndex)]->polButton;
	if (btn->onClick) {
		btn->onClick();
	}
	return true;
}

bool ModMatrixPanel::clickGridCellForTesting(int row0To7, int col0To15, bool shiftDown, bool rightClick) {
	if (row0To7 < 0 || row0To7 >= kNumPadRows || col0To15 < 0 || col0To15 >= kNumPadCols) {
		return false;
	}
	const char* apvtsId = kGridDests[static_cast<std::size_t>(row0To7)].apvtsId;
	if (col0To15 == kNumPatchSources) {
		bool anyCleared = false;
		if (std::string_view(apvtsId) == "volume") {
			ParamDescriptor dLocal;
			dLocal.setToHaveParamOnly(params::LOCAL_VOLUME);
			ParamDescriptor dSc;
			dSc.setToHaveParamOnly(params::GLOBAL_VOLUME_POST_REVERB_SEND);
			anyCleared = processor_.clearModForDestination(dLocal.data) || anyCleared;
			anyCleared = processor_.clearModForDestination(dSc.data) || anyCleared;
		}
		else {
			ParamDescriptor d;
			d.setToHaveParamOnly(SynthParamBridge::patchedEngineParamIdForApvtsId(apvtsId));
			anyCleared = processor_.clearModForDestination(d.data);
		}
		updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
		if (anyCleared && onMatrixMutated) {
			onMatrixMutated();
		}
		return anyCleared;
	}

	const auto src = static_cast<PatchSource>(col0To15);
	const int32_t destParam = SynthParamBridge::resolveModDestParamId(apvtsId, src);
	ParamDescriptor destDesc;
	destDesc.setToHaveParamOnly(destParam);

	const PatchCableEntry* match = nullptr;
	for (uint8_t idx = 0; idx < snapshot_.numCables; ++idx) {
		const auto& e = snapshot_.cables[idx];
		if (e.source == src && matchesGridDest(e, apvtsId)) {
			match = &e;
			break;
		}
	}

	bool ok = false;
	if (match != nullptr) {
		if (rightClick || !shiftDown) {
			ok = processor_.deleteModCable(src, match->destinationDescriptor);
		}
		else {
			const int32_t flipped = -match->amountQ31;
			ok = processor_.pushModCommand(src, match->destinationDescriptor, flipped, match->polarity, false);
		}
	}
	else if (!rightClick) {
		ok = processor_.pushModCommand(src, destDesc.data, depth50ToQ31(25.0f));
	}

	updateFromSnapshot(processor_.getPatchCableBridge().readSnapshot());
	if (ok && onMatrixMutated) {
		onMatrixMutated();
	}
	return ok;
}

void ModMatrixPanel::paint(juce::Graphics& g) {
	g.fillAll(Theme::colour(Theme::kBgChassis));
	Theme::drawSilkscreenModuleBox(g, leftCardBounds_);
	Theme::drawSilkscreenModuleBox(g, rightCardBounds_);
}

void ModMatrixPanel::resized() {
	auto area = getLocalBounds().reduced(6);
	const int gap = 8;
	const int rightW = std::clamp(static_cast<int>(static_cast<float>(area.getWidth()) * 0.46f), 280, 500);
	auto rightRect = area.removeFromRight(rightW);
	area.removeFromRight(gap);
	auto leftRect = area;

	leftCardBounds_ = leftRect.toFloat();
	rightCardBounds_ = rightRect.toFloat();

	auto li = leftRect.reduced(8, 6);
	auto lHdr = li.removeFromTop(18);
	countBadgeLabel_.setBounds(lHdr.removeFromRight(92));
	tableTitleLabel_.setBounds(lHdr);

	li.removeFromTop(5);
	auto addBar = li.removeFromTop(24);
	addCableButton_.setBounds(addBar.removeFromRight(88));
	addBar.removeFromRight(4);
	const int srcW = std::max(84, (addBar.getWidth() - 4) / 2);
	addSourceCombo_.setBounds(addBar.removeFromLeft(srcW));
	addBar.removeFromLeft(4);
	addDestCombo_.setBounds(addBar);

	li.removeFromTop(6);
	tableViewport_.setBounds(li);
	const int viewW = std::max(340, tableViewport_.getWidth() - tableViewport_.getScrollBarThickness());
	const int contentH = std::max(tableViewport_.getHeight(), static_cast<int>(rows_.size()) * 30);
	rowContainer_.setSize(viewW, contentH);
	rowContainer_.resized();

	auto ri = rightRect.reduced(8, 6);
	auto rHdr = ri.removeFromTop(18);
	gridSubLabel_.setBounds(rHdr.removeFromRight(146));
	gridTitleLabel_.setBounds(rHdr);

	ri.removeFromTop(5);
	gridLegendLabel_.setBounds(ri.removeFromBottom(16));
	ri.removeFromBottom(4);
	padGrid_.setBounds(ri);
}

} // namespace deluge::vst
