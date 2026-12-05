#include "plugins/deluge_synth/SynthEditor.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace deluge::vst {

namespace {

std::vector<ParamDescriptorMeta> filterSynthDescriptors(const char* groupName) {
	std::vector<ParamDescriptorMeta> out;
	for (const auto& d : SynthParamBridge::getParamDescriptors()) {
		if (groupName == nullptr || std::strcmp(d.group, groupName) == 0) {
			out.push_back(d);
		}
	}
	return out;
}

const char* synthModeDisplay(SynthMode m) noexcept {
	switch (m) {
	case SynthMode::FM:
		return "FM";
	case SynthMode::RINGMOD:
		return "RINGMOD";
	case SynthMode::SUBTRACTIVE:
	default:
		return "SUBTRACTIVE";
	}
}

} // namespace

SynthEditor::SynthEditor(SynthProcessor& proc) : AudioProcessorEditor(proc), processor_(proc) {
	setLookAndFeel(&lookAndFeel_);
	setResizable(true, true);
	setResizeLimits(680, 440, 1600, 1100);
	setSize(820, 560);

	auto configureBadge = [&](juce::Label& lbl, juce::Colour bg) {
		lbl.setJustificationType(juce::Justification::centred);
		lbl.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
		lbl.setColour(juce::Label::backgroundColourId, bg);
		lbl.setColour(juce::Label::textColourId, juce::Colours::white);
		addAndMakeVisible(lbl);
	};

	patchNameLabel_.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
	patchNameLabel_.setColour(juce::Label::textColourId, juce::Colour(0xfff0f4fa));
	addAndMakeVisible(patchNameLabel_);

	configureBadge(firmwareBadgeLabel_, juce::Colour(0xff2c3f5e));
	configureBadge(synthModeBadgeLabel_, juce::Colour(0xff385748));
	configureBadge(voiceCounterLabel_, juce::Colour(0xff363d4a));
	addAndMakeVisible(levelMeter_);

	loadButton_.onClick = [this]() { openFileChooser(); };
	pasteButton_.onClick = [this]() { openPasteXmlDialog(); };
	copyButton_.onClick = [this]() { copyXmlToClipboard(); };
	saveButton_.onClick = [this]() { saveXmlFile(); };
	resetButton_.onClick = [this]() {
		processor_.resetToInitPatch();
		refreshStatusBanner();
	};

	addAndMakeVisible(loadButton_);
	addAndMakeVisible(pasteButton_);
	addAndMakeVisible(copyButton_);
	addAndMakeVisible(saveButton_);
	addAndMakeVisible(resetButton_);

	warningBanner_.setJustificationType(juce::Justification::centredLeft);
	warningBanner_.setFont(juce::Font(juce::FontOptions(11.5f)));
	warningBanner_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff4a361a));
	warningBanner_.setColour(juce::Label::textColourId, juce::Colour(0xffffdca0));
	addChildComponent(warningBanner_);

	auto& apvts = processor_.getApvts();
	const juce::Colour tabBg(0xff181c24);
	tabs_.addTab("Osc & Mix", tabBg, new ParamGroupPanel(apvts, filterSynthDescriptors("Osc & Mix")), true);
	tabs_.addTab("Filter & Env", tabBg, new ParamGroupPanel(apvts, filterSynthDescriptors("Filter & Env")), true);
	tabs_.addTab("LFO & Arp", tabBg, new ParamGroupPanel(apvts, filterSynthDescriptors("LFO & Arp")), true);
	tabs_.addTab("FX & Reverb", tabBg, new ParamGroupPanel(apvts, filterSynthDescriptors("FX & Reverb")), true);
	tabs_.addTab("All Params", tabBg, new ParamGroupPanel(apvts, filterSynthDescriptors(nullptr)), true);
	addAndMakeVisible(tabs_);

	lastObservedPresetGen_ = processor_.getParamBridge().presetGeneration();
	if (processor_.getParamBridge().isSyncingFromPreset()) {
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	refreshStatusBanner();
	startTimerHz(20);
}

SynthEditor::~SynthEditor() {
	stopTimer();
	setLookAndFeel(nullptr);
}

void SynthEditor::paint(juce::Graphics& g) {
	g.fillAll(juce::Colour(0xff161a22));
	g.setColour(juce::Colour(0xff222834));
	g.fillRect(0, 0, getWidth(), 72);
	g.setColour(juce::Colour(0xff303848));
	g.drawLine(0.0f, 72.0f, static_cast<float>(getWidth()), 72.0f, 1.0f);
}

void SynthEditor::resized() {
	auto r = getLocalBounds();
	auto header = r.removeFromTop(72).reduced(8, 6);

	auto row1 = header.removeFromTop(28);
	levelMeter_.setBounds(row1.removeFromRight(124));
	row1.removeFromRight(6);
	voiceCounterLabel_.setBounds(row1.removeFromRight(76));
	row1.removeFromRight(6);
	synthModeBadgeLabel_.setBounds(row1.removeFromRight(98));
	row1.removeFromRight(6);
	firmwareBadgeLabel_.setBounds(row1.removeFromRight(66));
	row1.removeFromRight(8);
	patchNameLabel_.setBounds(row1);

	header.removeFromTop(6);
	auto row2 = header;
	constexpr int kBtnW = 84;
	loadButton_.setBounds(row2.removeFromLeft(kBtnW));
	row2.removeFromLeft(6);
	pasteButton_.setBounds(row2.removeFromLeft(kBtnW));
	row2.removeFromLeft(6);
	copyButton_.setBounds(row2.removeFromLeft(kBtnW));
	row2.removeFromLeft(6);
	saveButton_.setBounds(row2.removeFromLeft(kBtnW));
	row2.removeFromLeft(6);
	resetButton_.setBounds(row2.removeFromLeft(kBtnW));

	if (warningBanner_.isVisible()) {
		warningBanner_.setBounds(r.removeFromTop(24).reduced(8, 2));
	}
	tabs_.setBounds(r.reduced(4));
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
	refreshStatusBanner();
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
	refreshStatusBanner();
}

void SynthEditor::refreshStatusBanner() {
	patchNameLabel_.setText(processor_.getPatchName(), juce::dontSendNotification);
	firmwareBadgeLabel_.setText("FW " + processor_.getFirmwareBadge(), juce::dontSendNotification);
	synthModeBadgeLabel_.setText(synthModeDisplay(processor_.getCurrentSynthMode()), juce::dontSendNotification);
	voiceCounterLabel_.setText("Voices: " + juce::String(processor_.getActiveVoiceCount()),
	                           juce::dontSendNotification);

	const auto warnings = processor_.getWarnings();
	const auto errText = processor_.getLastErrorText();
	juce::String banner;
	if (!errText.empty()) {
		banner = "XML Error: " + juce::String(errText);
	}
	else if (!warnings.empty()) {
		banner = juce::String(warnings[0]);
		if (warnings.size() > 1) {
			banner += " (+" + juce::String(static_cast<int>(warnings.size() - 1)) + " more)";
		}
	}

	const bool shouldShow = banner.isNotEmpty();
	const bool changed = (shouldShow != warningBanner_.isVisible()) || (warningBanner_.getText() != banner);
	if (changed) {
		warningBanner_.setText(banner, juce::dontSendNotification);
		warningBanner_.setVisible(shouldShow);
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
	opts.dialogBackgroundColour = juce::Colour(0xff1c212b);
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
