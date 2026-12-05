#include "plugins/deluge_fx/FxEditor.h"
#include <cstring>
#include <vector>

namespace deluge::vst {

namespace {

std::vector<ParamDescriptorMeta> filterFxDescriptors(const char* groupName) {
	std::vector<ParamDescriptorMeta> out;
	for (const auto& d : FxParamBridge::getParamDescriptors()) {
		if (groupName == nullptr || std::strcmp(d.group, groupName) == 0) {
			out.push_back(d);
		}
	}
	return out;
}

} // namespace

FxEditor::FxEditor(FxProcessor& proc) : AudioProcessorEditor(proc), processor_(proc) {
	setLookAndFeel(&lookAndFeel_);
	setResizable(true, true);
	setResizeLimits(660, 400, 1600, 1100);
	setSize(760, 480);

	addAndMakeVisible(inMeter_);
	addAndMakeVisible(outMeter_);

	auto setupTopKnob = [&](juce::Slider& s, juce::Label& l, const char* text) {
		s.setSliderStyle(juce::Slider::RotaryVerticalDrag);
		s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 48, 12);
		s.setNumDecimalPlacesToDisplay(2);
		addAndMakeVisible(s);
		l.setText(text, juce::dontSendNotification);
		l.setJustificationType(juce::Justification::centred);
		l.setFont(juce::Font(juce::FontOptions(10.5f)));
		addAndMakeVisible(l);
	};

	setupTopKnob(inputTrimSlider_, inputTrimLabel_, "In dB");
	setupTopKnob(outputTrimSlider_, outputTrimLabel_, "Out dB");
	setupTopKnob(dryWetSlider_, dryWetLabel_, "Dry/Wet");

	auto& apvts = processor_.getApvts();
	inTrimAtt_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "input_trim",
	                                                                                   inputTrimSlider_);
	outTrimAtt_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "output_trim",
	                                                                                    outputTrimSlider_);
	dryWetAtt_ =
	    std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "dry_wet", dryWetSlider_);
	bypassAtt_ =
	    std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "master_bypass", bypassButton_);

	addAndMakeVisible(bypassButton_);

	bpmLabel_.setJustificationType(juce::Justification::centred);
	bpmLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
	bpmLabel_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff252d3a));
	bpmLabel_.setColour(juce::Label::textColourId, juce::Colours::white);
	addAndMakeVisible(bpmLabel_);

	grLabel_.setJustificationType(juce::Justification::centred);
	grLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
	grLabel_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff2a2433));
	grLabel_.setColour(juce::Label::textColourId, juce::Colour(0xffe0c4ff));
	addAndMakeVisible(grLabel_);

	loadButton_.onClick = [this]() { openFileChooser(); };
	saveButton_.onClick = [this]() { saveXmlFile(); };
	resetButton_.onClick = [this]() { processor_.resetToNeutral(); };
	addAndMakeVisible(loadButton_);
	addAndMakeVisible(saveButton_);
	addAndMakeVisible(resetButton_);

	const juce::Colour tabBg(0xff181c24);
	tabs_.addTab("Filters & Dirt", tabBg, new ParamGroupPanel(apvts, filterFxDescriptors("Filters & Dirt")), true);
	tabs_.addTab("ModFX & Grain", tabBg, new ParamGroupPanel(apvts, filterFxDescriptors("ModFX & Grain")), true);
	tabs_.addTab("EQ & Delay", tabBg, new ParamGroupPanel(apvts, filterFxDescriptors("EQ & Delay")), true);
	tabs_.addTab("Stutter, Reverb & Comp", tabBg,
	             new ParamGroupPanel(apvts, filterFxDescriptors("Stutter, Reverb & Comp")), true);
	tabs_.addTab("All Params", tabBg, new ParamGroupPanel(apvts, filterFxDescriptors(nullptr)), true);
	addAndMakeVisible(tabs_);

	lastObservedPresetGen_ = processor_.getParamBridge().presetGeneration();
	if (processor_.getParamBridge().isSyncingFromPreset()) {
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	timerCallback();
	startTimerHz(20);
}

FxEditor::~FxEditor() {
	stopTimer();
	inTrimAtt_.reset();
	outTrimAtt_.reset();
	dryWetAtt_.reset();
	bypassAtt_.reset();
	setLookAndFeel(nullptr);
}

void FxEditor::paint(juce::Graphics& g) {
	g.fillAll(juce::Colour(0xff161a22));
	g.setColour(juce::Colour(0xff222834));
	g.fillRect(0, 0, getWidth(), 78);
	g.setColour(juce::Colour(0xff303848));
	g.drawLine(0.0f, 78.0f, static_cast<float>(getWidth()), 78.0f, 1.0f);
}

void FxEditor::resized() {
	auto r = getLocalBounds();
	auto header = r.removeFromTop(78).reduced(8, 6);

	auto metersArea = header.removeFromLeft(116);
	inMeter_.setBounds(metersArea.removeFromTop(30));
	metersArea.removeFromTop(4);
	outMeter_.setBounds(metersArea.removeFromTop(30));

	header.removeFromLeft(8);
	auto placeKnob = [&](juce::Slider& s, juce::Label& l) {
		auto col = header.removeFromLeft(66);
		l.setBounds(col.removeFromBottom(14));
		s.setBounds(col);
		header.removeFromLeft(4);
	};
	placeKnob(inputTrimSlider_, inputTrimLabel_);
	placeKnob(outputTrimSlider_, outputTrimLabel_);
	placeKnob(dryWetSlider_, dryWetLabel_);

	header.removeFromLeft(6);
	auto rightCol = header;
	auto topRow = rightCol.removeFromTop(28);
	bypassButton_.setBounds(topRow.removeFromLeft(116));
	topRow.removeFromLeft(6);
	bpmLabel_.setBounds(topRow.removeFromLeft(94));
	topRow.removeFromLeft(6);
	grLabel_.setBounds(topRow.removeFromLeft(86));

	rightCol.removeFromTop(6);
	auto btnRow = rightCol;
	loadButton_.setBounds(btnRow.removeFromLeft(96));
	btnRow.removeFromLeft(6);
	saveButton_.setBounds(btnRow.removeFromLeft(96));
	btnRow.removeFromLeft(6);
	resetButton_.setBounds(btnRow.removeFromLeft(96));

	tabs_.setBounds(r.reduced(4));
}

bool FxEditor::isInterestedInFileDrag(const juce::StringArray& files) {
	for (const auto& f : files) {
		if (f.endsWithIgnoreCase(".xml")) {
			return true;
		}
	}
	return false;
}

void FxEditor::filesDropped(const juce::StringArray& files, int, int) {
	for (const auto& path : files) {
		if (path.endsWithIgnoreCase(".xml")) {
			juce::File file(path);
			if (file.existsAsFile()) {
				(void)processor_.loadDelugeFxXmlPreset(file.loadFileAsString().toStdString());
			}
			break;
		}
	}
}

void FxEditor::timerCallback() {
	processor_.drainRetiredSnapshotsForUi();
	const uint64_t gen = processor_.getParamBridge().presetGeneration();
	if (gen != lastObservedPresetGen_ || processor_.getParamBridge().isSyncingFromPreset()) {
		lastObservedPresetGen_ = gen;
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	inMeter_.setLevels(processor_.getInputLevelL(), processor_.getInputLevelR());
	outMeter_.setLevels(processor_.getOutputLevelL(), processor_.getOutputLevelR());
	bpmLabel_.setText(juce::String(processor_.getHostBpm(), 1) + " BPM", juce::dontSendNotification);
	grLabel_.setText("GR: -" + juce::String(processor_.getCompressorGrDb(), 1) + " dB",
	                 juce::dontSendNotification);
}

void FxEditor::openFileChooser() {
	fileChooser_ = std::make_unique<juce::FileChooser>("Load Deluge FX XML", juce::File(), "*.xml;*.XML");
	juce::Component::SafePointer<FxEditor> safeThis(this);
	fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
	                          [safeThis](const juce::FileChooser& chooser) {
		                          if (safeThis == nullptr) {
			                          return;
		                          }
		                          const auto file = chooser.getResult();
		                          if (file.existsAsFile()) {
			                          (void)safeThis->processor_.loadDelugeFxXmlPreset(
			                              file.loadFileAsString().toStdString());
		                          }
	                          });
}

void FxEditor::saveXmlFile() {
	fileChooser_ = std::make_unique<juce::FileChooser>("Save Deluge FX XML", juce::File(), "*.xml;*.XML");
	juce::Component::SafePointer<FxEditor> safeThis(this);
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
			                              juce::String(safeThis->processor_.exportDelugeFxXmlPreset()));
		                          }
	                          });
}

} // namespace deluge::vst
