#include "plugins/deluge_synth/SynthEditor.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <cmath>

namespace deluge::vst {

namespace Theme = ui::Theme;

namespace {

constexpr int kHeaderHeight = 68;
constexpr int kWarningBannerHeight = 24;

} // namespace

SynthEditor::SynthEditor(SynthProcessor& proc) : AudioProcessorEditor(proc), processor_(proc) {
	setLookAndFeel(&lookAndFeel_);
	setResizable(true, true);
	setResizeLimits(680, 440, 1920, 1200);
	setSize(1160, 740);

	patchNameLabel_.setFont(Theme::makeFont(13.0f, true));
	patchNameLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	patchNameLabel_.setMinimumHorizontalScale(0.7f);
	addAndMakeVisible(patchNameLabel_);

	firmwareBadgeLabel_.setJustificationType(juce::Justification::centred);
	firmwareBadgeLabel_.setFont(Theme::makeFont(9.5f, true, true));
	firmwareBadgeLabel_.setColour(juce::Label::backgroundColourId, Theme::colour(Theme::kBgScope));
	firmwareBadgeLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kGoldLight));
	addAndMakeVisible(firmwareBadgeLabel_);

	synthModeCombo_.addItemList({"SUBTRACTIVE", "FM", "RINGMOD"}, 1);
	synthModeCombo_.setJustificationType(juce::Justification::centred);
	synthModeCombo_.setColour(juce::ComboBox::textColourId, Theme::colour(Theme::kPadCyan));
	addAndMakeVisible(synthModeCombo_);
	if (auto* modeParam = processor_.getApvts().getParameter("synth_mode")) {
		synthModeCombo_.onChange = [this]() {
			const int idx = synthModeCombo_.getSelectedId() - 1;
			if (idx >= 0 && idx <= 2 && headerSynthModeAtt_ != nullptr) {
				headerSynthModeAtt_->setValueAsCompleteGesture(static_cast<float>(idx));
			}
			if (mainView_) {
				mainView_->refreshFromProcessor();
			}
		};
		headerSynthModeAtt_ = std::make_unique<juce::ParameterAttachment>(
		    *modeParam,
		    [this](float v) {
			    const int id = std::clamp(static_cast<int>(std::lround(v)), 0, 2) + 1;
			    if (synthModeCombo_.getSelectedId() != id) {
				    synthModeCombo_.setSelectedId(id, juce::dontSendNotification);
			    }
		    },
		    nullptr);
		headerSynthModeAtt_->sendInitialUpdate();
	}

	modCountBadgeLabel_.setJustificationType(juce::Justification::centred);
	modCountBadgeLabel_.setFont(Theme::makeFont(9.5f, true, true));
	modCountBadgeLabel_.setColour(juce::Label::backgroundColourId, Theme::colour(Theme::kBgScope));
	modCountBadgeLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextMuted));
	addAndMakeVisible(modCountBadgeLabel_);

	sevenSegDisplay_.setText("P000");
	addAndMakeVisible(sevenSegDisplay_);

	loadButton_.onClick = [this]() { openFileChooser(); };
	pasteButton_.onClick = [this]() { openPasteXmlDialog(); };
	copyButton_.onClick = [this]() { copyXmlToClipboard(); };
	saveButton_.onClick = [this]() { saveXmlFile(); };
	resetButton_.onClick = [this]() {
		processor_.resetToInitPatch();
		warningDismissed_ = false;
		lastDismissedWarning_.clear();
		refreshHeaderAndBanner();
		if (mainView_) {
			mainView_->refreshFromProcessor();
		}
		sevenSegDisplay_.setText("INIT");
	};

	addAndMakeVisible(loadButton_);
	addAndMakeVisible(pasteButton_);
	addAndMakeVisible(copyButton_);
	addAndMakeVisible(saveButton_);
	addAndMakeVisible(resetButton_);

	outLevelBadge_.setJustificationType(juce::Justification::centred);
	outLevelBadge_.setFont(Theme::makeFont(9.5f, true, true));
	outLevelBadge_.setColour(juce::Label::backgroundColourId, Theme::colour(Theme::kBgScope));
	outLevelBadge_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextSecondary));
	outLevelBadge_.setTooltip("Synced with VOICE OUT master volume");
	addAndMakeVisible(outLevelBadge_);
	addAndMakeVisible(levelMeter_);

	warningBanner_.setJustificationType(juce::Justification::centredLeft);
	warningBanner_.setFont(Theme::makeFont(10.5f, true));
	warningBanner_.setColour(juce::Label::backgroundColourId, Theme::colour(0xff261808u));
	warningBanner_.setColour(juce::Label::textColourId, Theme::colour(0xffFFD06Bu));
	addChildComponent(warningBanner_);

	dismissWarningButton_.setColour(juce::TextButton::textColourOffId, Theme::colour(0xffFFD06Bu));
	dismissWarningButton_.onClick = [this]() {
		warningDismissed_ = true;
		lastDismissedWarning_ = warningBanner_.getText();
		warningBanner_.setVisible(false);
		dismissWarningButton_.setVisible(false);
		resized();
	};
	addChildComponent(dismissWarningButton_);

	mainView_ = std::make_unique<SynthMainView>(processor_);
	mainView_->onHoveredParamText = [this](const juce::String& segText) {
		hoverSevenSegText_ = segText;
		hoverCountdownTicks_ = 16;
		sevenSegDisplay_.setText(segText);
	};
	mainView_->onCableSummaryChanged = [this]() { refreshHeaderAndBanner(); };
	addAndMakeVisible(*mainView_);

	lastObservedPresetGen_ = processor_.getParamBridge().presetGeneration();
	if (processor_.getParamBridge().isSyncingFromPreset()) {
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	refreshHeaderAndBanner();
	resized();
	startTimerHz(20);
}

SynthEditor::~SynthEditor() {
	stopTimer();
	if (mainView_) {
		mainView_->clearAllAttachments();
		mainView_.reset();
	}
	headerSynthModeAtt_.reset();
	setLookAndFeel(nullptr);
}

void SynthEditor::drawDelugeLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const {
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(bounds, 5.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(bounds, 5.0f, 1.0f);

	// Pure-2D Deluge dot-matrix diagonal icon matching mockup SVG
	struct DotSpec {
		float cx;
		float cy;
		juce::uint32 col;
	};
	constexpr std::array<DotSpec, 12> kDots = {{
	    {0.23f, 0.45f, Theme::kTextPrimary},
	    {0.35f, 0.33f, Theme::kTextPrimary},
	    {0.47f, 0.21f, Theme::kTextPrimary},
	    {0.35f, 0.57f, Theme::kTextPrimary},
	    {0.47f, 0.45f, Theme::kTextPrimary},
	    {0.59f, 0.33f, Theme::kTextPrimary},
	    {0.47f, 0.69f, Theme::kTextPrimary},
	    {0.59f, 0.57f, Theme::kTextPrimary},
	    {0.71f, 0.45f, Theme::kTextPrimary},
	    {0.59f, 0.81f, Theme::kPadCyan},
	    {0.71f, 0.69f, Theme::kPadMagenta},
	    {0.81f, 0.57f, Theme::kPadAmber},
	}};

	const float s = std::min(bounds.getWidth(), bounds.getHeight());
	const float ox = bounds.getCentreX() - s * 0.5f;
	const float oy = bounds.getCentreY() - s * 0.5f;
	const float dotSize = std::max(2.6f, s * 0.11f);
	for (const auto& d : kDots) {
		const float x = ox + d.cx * s;
		const float y = oy + d.cy * s;
		juce::Path diamond;
		diamond.startNewSubPath(x, y - dotSize * 0.7f);
		diamond.lineTo(x + dotSize * 0.7f, y);
		diamond.lineTo(x, y + dotSize * 0.7f);
		diamond.lineTo(x - dotSize * 0.7f, y);
		diamond.closeSubPath();
		g.setColour(Theme::colour(d.col));
		g.fillPath(diamond);
	}
}

void SynthEditor::paint(juce::Graphics& g) {
	const auto full = getLocalBounds().toFloat();
	g.fillAll(Theme::colour(Theme::kBgChassis));

	// Permanent walnut side cheeks (always ON)
	Theme::drawWalnutSideRails(g, full, Theme::kWalnutRailWidth);

	const float rail = Theme::kWalnutRailWidth;
	const auto inner = full.withTrimmedLeft(rail).withTrimmedRight(rail);

	// Top Hardware Header (68 px)
	const auto hdr = inner.withHeight(static_cast<float>(kHeaderHeight));
	g.setColour(Theme::colour(Theme::kBgHeader));
	g.fillRect(hdr);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawLine(hdr.getX(), hdr.getBottom() - 0.5f, hdr.getRight(), hdr.getBottom() - 0.5f, 1.0f);

	drawDelugeLogo(g, juce::Rectangle<float>(hdr.getX() + 10.0f, hdr.getY() + 14.0f, 40.0f, 40.0f));
}

void SynthEditor::resized() {
	auto r = getLocalBounds();
	const int rail = static_cast<int>(Theme::kWalnutRailWidth);
	if (r.getWidth() > rail * 2 + 64) {
		r.removeFromLeft(rail);
		r.removeFromRight(rail);
	}

	auto hdr = r.removeFromTop(kHeaderHeight).reduced(8, 10);
	hdr.removeFromLeft(46); // Deluge logo slot

	// Right cluster: OUT % badge + StereoLevelMeter
	auto rightCluster = hdr.removeFromRight(std::min(168, std::max(96, hdr.getWidth() / 4)));
	levelMeter_.setBounds(rightCluster.removeFromRight(std::min(92, rightCluster.getWidth() / 2 + 10)).reduced(0, 2));
	rightCluster.removeFromRight(4);
	outLevelBadge_.setBounds(rightCluster.reduced(0, 12));
	hdr.removeFromRight(6);

	// 7-segment display + XML buttons
	const int segW = std::clamp(hdr.getWidth() / 6, 76, 120);
	const int btnsW = std::clamp(hdr.getWidth() / 3, 180, 260);
	if (hdr.getWidth() > segW + btnsW + 150) {
		auto btnArea = hdr.removeFromRight(btnsW).reduced(0, 10);
		const int gap = 3;
		const int bw = std::max(32, (btnArea.getWidth() - gap * 4) / 5);
		loadButton_.setBounds(btnArea.removeFromLeft(bw));
		btnArea.removeFromLeft(gap);
		pasteButton_.setBounds(btnArea.removeFromLeft(bw));
		btnArea.removeFromLeft(gap);
		copyButton_.setBounds(btnArea.removeFromLeft(bw));
		btnArea.removeFromLeft(gap);
		saveButton_.setBounds(btnArea.removeFromLeft(bw));
		btnArea.removeFromLeft(gap);
		resetButton_.setBounds(btnArea);
		hdr.removeFromRight(6);

		sevenSegDisplay_.setBounds(hdr.removeFromRight(segW).reduced(0, 3));
		hdr.removeFromRight(8);
	}
	else {
		// Compact layout at 680 px width: split header into two tidy rows
		auto topRow = hdr.removeFromTop(24);
		sevenSegDisplay_.setBounds(topRow.removeFromRight(76));
		topRow.removeFromRight(4);
		synthModeCombo_.setBounds(topRow.removeFromRight(88));
		topRow.removeFromRight(4);
		patchNameLabel_.setBounds(topRow);
		hdr.removeFromTop(2);
		auto botRow = hdr;
		firmwareBadgeLabel_.setBounds(botRow.removeFromLeft(54));
		botRow.removeFromLeft(3);
		modCountBadgeLabel_.setBounds(botRow.removeFromLeft(62));
		botRow.removeFromLeft(4);
		const int bw = std::max(28, (botRow.getWidth() - 12) / 5);
		loadButton_.setBounds(botRow.removeFromLeft(bw));
		botRow.removeFromLeft(3);
		pasteButton_.setBounds(botRow.removeFromLeft(bw));
		botRow.removeFromLeft(3);
		copyButton_.setBounds(botRow.removeFromLeft(bw));
		botRow.removeFromLeft(3);
		saveButton_.setBounds(botRow.removeFromLeft(bw));
		botRow.removeFromLeft(3);
		resetButton_.setBounds(botRow);
		if (warningBanner_.isVisible()) {
			auto wb = r.removeFromTop(kWarningBannerHeight).reduced(8, 2);
			dismissWarningButton_.setBounds(wb.removeFromRight(66));
			wb.removeFromRight(6);
			warningBanner_.setBounds(wb);
		}
		if (mainView_) {
			mainView_->setBounds(r);
		}
		return;
	}

	// Left patch metadata cluster: Patch Name + [FW | synth_mode | N/32 MOD]
	auto nameRow = hdr.removeFromTop(22);
	patchNameLabel_.setBounds(nameRow);
	hdr.removeFromTop(4);
	auto badgeRow = hdr;
	firmwareBadgeLabel_.setBounds(badgeRow.removeFromLeft(std::min(68, badgeRow.getWidth() / 3)));
	badgeRow.removeFromLeft(4);
	synthModeCombo_.setBounds(badgeRow.removeFromLeft(std::min(96, std::max(64, badgeRow.getWidth() / 2))));
	badgeRow.removeFromLeft(4);
	modCountBadgeLabel_.setBounds(badgeRow.removeFromLeft(std::min(76, badgeRow.getWidth())));

	if (warningBanner_.isVisible()) {
		auto wb = r.removeFromTop(kWarningBannerHeight).reduced(8, 2);
		dismissWarningButton_.setBounds(wb.removeFromRight(66));
		wb.removeFromRight(6);
		warningBanner_.setBounds(wb);
	}
	if (mainView_) {
		mainView_->setBounds(r);
	}
}

bool SynthEditor::isInterestedInFileDrag(const juce::StringArray& files) {
	for (const auto& f : files) {
		if (f.endsWithIgnoreCase(".xml")) {
			return true;
		}
	}
	return false;
}

void SynthEditor::filesDropped(const juce::StringArray& files, int, int) {
	for (const auto& path : files) {
		if (path.endsWithIgnoreCase(".xml")) {
			juce::File file(path);
			if (file.existsAsFile()) {
				loadXmlString(file.loadFileAsString(), file.getFileNameWithoutExtension());
			}
			break;
		}
	}
}

void SynthEditor::loadXmlString(const juce::String& xml, const juce::String& patchName) {
	const auto utf8 = xml.toStdString();
	const auto nameUtf8 = patchName.toStdString();
	(void)processor_.loadDelugeXmlPreset(utf8, nameUtf8);
	warningDismissed_ = false;
	lastDismissedWarning_.clear();
	refreshHeaderAndBanner();
	if (mainView_) {
		mainView_->refreshFromProcessor();
	}
}

void SynthEditor::timerCallback() {
	processor_.drainRetiredSnapshotsForUi();
	const uint64_t gen = processor_.getParamBridge().presetGeneration();
	if (gen != lastObservedPresetGen_ || processor_.getParamBridge().isSyncingFromPreset()) {
		lastObservedPresetGen_ = gen;
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	else if (processor_.getParamBridge().hasPendingModeSync()) {
		processor_.getParamBridge().syncModeFiltersToApvtsOnMessageThread(processor_.getApvts());
	}

	levelMeter_.setLevels(processor_.getOutputLevelL(), processor_.getOutputLevelR());
	if (hoverCountdownTicks_ > 0) {
		--hoverCountdownTicks_;
	}
	refreshHeaderAndBanner();
	if (mainView_) {
		mainView_->refreshFromProcessor();
	}
}

void SynthEditor::refreshHeaderAndBanner() {
	patchNameLabel_.setText("DELUGE SYNTH  |  " + juce::String(processor_.getPatchName()),
	                        juce::dontSendNotification);
	firmwareBadgeLabel_.setText("FW " + juce::String(processor_.getFirmwareBadge()), juce::dontSendNotification);

	const auto cableSnap = processor_.getPatchCableBridge().readSnapshot();
	modCountBadgeLabel_.setText(juce::String(static_cast<int>(cableSnap.numCables)) + " / "
	                                + juce::String(static_cast<int>(kMaxNumPatchCables)) + " MOD",
	                            juce::dontSendNotification);

	if (auto* volRaw = processor_.getApvts().getRawParameterValue("volume")) {
		const int pct = static_cast<int>(std::lround(std::clamp(volRaw->load(std::memory_order_relaxed), 0.0f, 1.0f)
		                                             * 100.0f));
		outLevelBadge_.setText("OUT " + juce::String(pct) + "%", juce::dontSendNotification);
	}

	if (hoverCountdownTicks_ <= 0) {
		const int voices = std::clamp(processor_.getActiveVoiceCount(), 0, 999);
		sevenSegDisplay_.setText("P" + juce::String(voices).paddedLeft('0', 3));
	}

	const auto warnings = processor_.getWarnings();
	const auto errText = processor_.getLastErrorText();
	juce::String banner;
	if (!errText.empty()) {
		banner = "XML Error: " + juce::String(errText);
	}
	else if (!warnings.empty()) {
		banner = "WARNING: " + juce::String(warnings[0]);
		if (warnings.size() > 1) {
			banner += " (+" + juce::String(static_cast<int>(warnings.size() - 1)) + " more)";
		}
	}

	if (banner != lastDismissedWarning_) {
		warningDismissed_ = false;
	}
	const bool shouldShow = banner.isNotEmpty() && !warningDismissed_;
	const bool changed = (shouldShow != warningBanner_.isVisible()) || (warningBanner_.getText() != banner);
	if (changed) {
		warningBanner_.setText(banner, juce::dontSendNotification);
		warningBanner_.setColour(juce::Label::textColourId,
		                         errText.empty() ? Theme::colour(0xffFFD06Bu) : Theme::colour(Theme::kPadRed));
		warningBanner_.setVisible(shouldShow);
		dismissWarningButton_.setVisible(shouldShow);
		resized();
	}
}

void SynthEditor::openFileChooser() {
	fileChooser_ = std::make_unique<juce::FileChooser>("Load Deluge Synth XML", juce::File(), "*.xml;*.XML");
	juce::Component::SafePointer<SynthEditor> safeThis(this);
	fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
	                          [safeThis](const juce::FileChooser& chooser) {
		                          if (safeThis == nullptr) {
			                          return;
		                          }
		                          const auto file = chooser.getResult();
		                          if (file.existsAsFile()) {
			                          safeThis->loadXmlString(file.loadFileAsString(),
			                                                  file.getFileNameWithoutExtension());
		                          }
	                          });
}

void SynthEditor::openPasteXmlDialog() {
	juce::Component::SafePointer<SynthEditor> safeThis(this);
	auto content = std::make_unique<XmlPasteModalContent>(
	    juce::String(processor_.exportDelugeXmlPreset()), [safeThis](const juce::String& text) {
		    if (safeThis == nullptr) {
			    return;
		    }
		    safeThis->loadXmlString(text, "Pasted XML");
	    });
	juce::DialogWindow::LaunchOptions opts;
	opts.content.setOwned(content.release());
	opts.dialogTitle = "Paste / Edit Deluge Synth XML";
	opts.dialogBackgroundColour = Theme::colour(Theme::kBgWell);
	opts.escapeKeyTriggersCloseButton = true;
	opts.useNativeTitleBar = false;
	opts.resizable = true;
	opts.launchAsync();
}

void SynthEditor::copyXmlToClipboard() {
	juce::SystemClipboard::copyTextToClipboard(juce::String(processor_.exportDelugeXmlPreset()));
}

void SynthEditor::saveXmlFile() {
	fileChooser_ = std::make_unique<juce::FileChooser>("Save Deluge Synth XML", juce::File(), "*.xml;*.XML");
	juce::Component::SafePointer<SynthEditor> safeThis(this);
	fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
	                          [safeThis](const juce::FileChooser& chooser) {
		                          if (safeThis == nullptr) {
			                          return;
		                          }
		                          auto file = chooser.getResult();
		                          if (file != juce::File{}) {
			                          if (!file.hasFileExtension(".xml")) {
				                          file = file.withFileExtension(".xml");
			                          }
			                          file.replaceWithText(
			                              juce::String(safeThis->processor_.exportDelugeXmlPreset()));
		                          }
	                          });
}

} // namespace deluge::vst
