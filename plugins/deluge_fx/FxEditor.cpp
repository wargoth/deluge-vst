#include "plugins/deluge_fx/FxEditor.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::vst {

namespace Theme = ui::Theme;

namespace {

constexpr int kHeaderHeight = 68;

} // namespace

FxEditor::FxEditor(FxProcessor& proc) : AudioProcessorEditor(proc), processor_(proc) {
	setLookAndFeel(&lookAndFeel_);
	setResizable(true, true);
	setResizeLimits(660, 400, 1920, 1200);
	setSize(1080, 640);

	titleLabel_.setText("DELUGE FX", juce::dontSendNotification);
	titleLabel_.setFont(Theme::makeFont(13.0f, true));
	titleLabel_.setColour(juce::Label::textColourId, Theme::colour(Theme::kTextPrimary));
	titleLabel_.setMinimumHorizontalScale(0.75f);
	addAndMakeVisible(titleLabel_);

	subtitleBadge_.setText("GLOBAL EFFECTABLE  |  FW c1.3.0", juce::dontSendNotification);
	subtitleBadge_.setJustificationType(juce::Justification::centredLeft);
	subtitleBadge_.setFont(Theme::makeFont(9.0f, true, true));
	subtitleBadge_.setColour(juce::Label::textColourId, Theme::colour(Theme::kGoldLight));
	subtitleBadge_.setMinimumHorizontalScale(0.7f);
	addAndMakeVisible(subtitleBadge_);

	auto& apvts = processor_.getApvts();
	postLevelEncoder_.bindParameter(apvts, "fx_volume");
	postLevelEncoder_.setValueFormatter([](double val) {
		return juce::String(static_cast<int>(std::lround(std::clamp(val, 0.0, 1.0) * 100.0))) + "%";
	});
	postLevelEncoder_.slider().onValueChange = [this]() {
		const int pct = static_cast<int>(std::lround(std::clamp(postLevelEncoder_.slider().getValue(), 0.0, 1.0) * 100.0));
		transientSevenSegText_ = juce::String(pct).paddedLeft('0', 3);
		transientCountdownTicks_ = 16;
		bpmSevenSeg_.setText(transientSevenSegText_);
	};
	addAndMakeVisible(postLevelEncoder_);

	panEncoder_.bindParameter(apvts, "fx_pan");
	panEncoder_.setValueFormatter([](double val) {
		const int pct = static_cast<int>(std::lround(std::clamp(val, -1.0, 1.0) * 100.0));
		return (pct == 0) ? juce::String("C") : ((pct < 0 ? juce::String("L") : juce::String("R")) + juce::String(std::abs(pct)));
	});
	panEncoder_.slider().onValueChange = [this]() {
		const int pct = static_cast<int>(std::lround(std::clamp(panEncoder_.slider().getValue(), -1.0, 1.0) * 100.0));
		transientSevenSegText_ = (pct == 0) ? " C  " : ((pct < 0 ? "L" : "R") + juce::String(std::abs(pct)).paddedLeft('0', 3));
		transientCountdownTicks_ = 16;
		bpmSevenSeg_.setText(transientSevenSegText_);
	};
	addAndMakeVisible(panEncoder_);

	bpmSevenSeg_.setText("120.0");
	addAndMakeVisible(bpmSevenSeg_);

	grSevenSeg_.setText("-0.0");
	addAndMakeVisible(grSevenSeg_);

	addAndMakeVisible(outMeter_);

	loadButton_.onClick = [this]() { openFileChooser(); };
	saveButton_.onClick = [this]() { saveXmlFile(); };
	addAndMakeVisible(loadButton_);
	addAndMakeVisible(saveButton_);

	rackView_ = std::make_unique<FxRackView>(processor_);
	rackView_->onParamReadout = [this](const juce::String& segText) {
		transientSevenSegText_ = segText;
		transientCountdownTicks_ = 16;
		bpmSevenSeg_.setText(segText);
	};
	addAndMakeVisible(*rackView_);

	lastObservedPresetGen_ = processor_.getParamBridge().presetGeneration();
	if (processor_.getParamBridge().isSyncingFromPreset()) {
		processor_.getParamBridge().syncSnapshotToApvtsOnMessageThread(processor_.getApvts());
	}
	timerCallback();
	resized();
	startTimerHz(20);
}

FxEditor::~FxEditor() {
	// Strict teardown order: stop timer -> reset rackView_ (child attachments) -> reset top-bar attachments -> clear LookAndFeel
	stopTimer();
	if (rackView_) {
		rackView_->clearAllAttachments();
		rackView_.reset();
	}
	postLevelEncoder_.clearBinding();
	panEncoder_.clearBinding();
	setLookAndFeel(nullptr);
}

std::vector<std::string> FxEditor::collectUiBoundParamIds() const {
	std::vector<std::string> ids;
	ids.reserve(52);
	ids.emplace_back("fx_volume");
	ids.emplace_back("fx_pan");
	if (rackView_) {
		const auto rackIds = rackView_->collectUiBoundParamIds();
		ids.insert(ids.end(), rackIds.begin(), rackIds.end());
	}
	return ids;
}

void FxEditor::drawDelugeFxLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const {
	g.setColour(Theme::colour(Theme::kBgScope));
	g.fillRoundedRectangle(bounds, 5.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(bounds, 5.0f, 1.0f);

	struct DotSpec {
		float cx;
		float cy;
		juce::uint32 col;
	};
	constexpr std::array<DotSpec, 9> kDots = {{
	    {0.24f, 0.45f, Theme::kTextPrimary},
	    {0.36f, 0.33f, Theme::kTextPrimary},
	    {0.48f, 0.21f, Theme::kTextPrimary},
	    {0.36f, 0.57f, Theme::kPadAmber},
	    {0.48f, 0.45f, Theme::kPadCyan},
	    {0.60f, 0.33f, Theme::kTextPrimary},
	    {0.48f, 0.69f, Theme::kTextPrimary},
	    {0.60f, 0.57f, Theme::kPadMagenta},
	    {0.72f, 0.45f, Theme::kTextPrimary},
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

void FxEditor::paint(juce::Graphics& g) {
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

	drawDelugeFxLogo(g, juce::Rectangle<float>(hdr.getX() + 10.0f, hdr.getY() + 14.0f, 40.0f, 40.0f));

	// Silkscreen micro-labels under the 7-seg displays in full header layout
	if (bpmSevenSeg_.getWidth() > 0 && grSevenSeg_.getWidth() > 0) {
		g.setColour(Theme::colour(Theme::kTextMuted));
		g.setFont(Theme::makeFont(8.0f, true));
		const auto bpmLblRect = juce::Rectangle<float>(
		    static_cast<float>(bpmSevenSeg_.getX()), static_cast<float>(bpmSevenSeg_.getBottom() + 1),
		    static_cast<float>(bpmSevenSeg_.getWidth()), 10.0f);
		const auto grLblRect = juce::Rectangle<float>(
		    static_cast<float>(grSevenSeg_.getX()), static_cast<float>(grSevenSeg_.getBottom() + 1),
		    static_cast<float>(grSevenSeg_.getWidth()), 10.0f);
		if (bpmLblRect.getBottom() <= hdr.getBottom()) {
			g.drawText("HOST BPM", bpmLblRect, juce::Justification::centred, false);
			g.drawText("COMP GR", grLblRect, juce::Justification::centred, false);
		}
	}
}

void FxEditor::resized() {
	auto r = getLocalBounds();
	const int rail = static_cast<int>(Theme::kWalnutRailWidth);
	if (r.getWidth() > rail * 2 + 64) {
		r.removeFromLeft(rail);
		r.removeFromRight(rail);
	}

	auto hdr = r.removeFromTop(kHeaderHeight).reduced(8, 6);
	hdr.removeFromLeft(46); // DelugeFX logo slot

	if (hdr.getWidth() >= 860) {
		// Full desktop hardware header layout (1080x640+)
		auto brandCol = hdr.removeFromLeft(std::clamp(hdr.getWidth() / 4, 150, 210));
		titleLabel_.setBounds(brandCol.removeFromTop(26));
		subtitleBadge_.setBounds(brandCol);
		hdr.removeFromLeft(8);

		auto rightCluster = hdr.removeFromRight(176);
		auto btnArea = rightCluster.reduced(0, 12);
		const int bw = (btnArea.getWidth() - 6) / 2;
		loadButton_.setBounds(btnArea.removeFromLeft(bw));
		btnArea.removeFromLeft(6);
		saveButton_.setBounds(btnArea);
		hdr.removeFromRight(8);

		auto meterArea = hdr.removeFromRight(104).reduced(0, 6);
		outMeter_.setBounds(meterArea);
		hdr.removeFromRight(8);

		auto segCluster = hdr.removeFromRight(208).withTrimmedTop(2).withTrimmedBottom(12);
		bpmSevenSeg_.setBounds(segCluster.removeFromLeft(100));
		segCluster.removeFromLeft(8);
		grSevenSeg_.setBounds(segCluster);
		hdr.removeFromRight(10);

		const int encW = std::clamp((hdr.getWidth() - 8) / 2, 64, 108);
		postLevelEncoder_.setBounds(hdr.removeFromLeft(encW));
		hdr.removeFromLeft(8);
		panEncoder_.setBounds(hdr.withWidth(std::min(encW, std::max(32, hdr.getWidth()))));
	}
	else {
		// Compact layout for 660x400 / 700x440 / 900x560
		auto rightCluster = hdr.removeFromRight(std::clamp(hdr.getWidth() / 4, 120, 160));
		auto btnRow = rightCluster.removeFromTop(24);
		const int bw = std::max(44, (btnRow.getWidth() - 4) / 2);
		loadButton_.setBounds(btnRow.removeFromLeft(bw));
		btnRow.removeFromLeft(4);
		saveButton_.setBounds(btnRow);
		rightCluster.removeFromTop(4);
		outMeter_.setBounds(rightCluster);
		hdr.removeFromRight(6);

		auto brandCol = hdr.removeFromLeft(std::clamp(hdr.getWidth() / 4, 90, 138));
		titleLabel_.setBounds(brandCol.removeFromTop(26));
		subtitleBadge_.setBounds(brandCol);
		hdr.removeFromLeft(4);

		const int segW = std::clamp(hdr.getWidth() / 5, 58, 86);
		grSevenSeg_.setBounds(hdr.removeFromRight(segW).withTrimmedTop(2).withTrimmedBottom(12));
		hdr.removeFromRight(4);
		bpmSevenSeg_.setBounds(hdr.removeFromRight(segW).withTrimmedTop(2).withTrimmedBottom(12));
		hdr.removeFromRight(6);

		const int encW = std::max(54, (hdr.getWidth() - 4) / 2);
		postLevelEncoder_.setBounds(hdr.removeFromLeft(encW));
		hdr.removeFromLeft(4);
		panEncoder_.setBounds(hdr);
	}

	if (rackView_) {
		rackView_->setBounds(r);
	}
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
				transientSevenSegText_ = "LOAD";
				transientCountdownTicks_ = 16;
				bpmSevenSeg_.setText(transientSevenSegText_);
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

	outMeter_.setLevels(processor_.getOutputLevelL(), processor_.getOutputLevelR());

	if (transientCountdownTicks_ > 0) {
		--transientCountdownTicks_;
	}
	if (transientCountdownTicks_ <= 0) {
		const double bpm = std::clamp(processor_.getHostBpm(), 1.0, 999.9);
		bpmSevenSeg_.setText(juce::String(bpm, 1));
	}

	const float grAbs = std::clamp(std::abs(processor_.getCompressorGrDb()), 0.0f, 99.9f);
	grSevenSeg_.setText("-" + juce::String(grAbs, 1));

	if (rackView_) {
		rackView_->updateTelemetry(processor_.getStageActiveMask(), processor_.getCompressorGrDb(),
		                           processor_.getSidechainDuckGain());
	}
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
			                          safeThis->transientSevenSegText_ = "LOAD";
			                          safeThis->transientCountdownTicks_ = 16;
			                          safeThis->bpmSevenSeg_.setText(safeThis->transientSevenSegText_);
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
			                          safeThis->transientSevenSegText_ = "SAVE";
			                          safeThis->transientCountdownTicks_ = 16;
			                          safeThis->bpmSevenSeg_.setText(safeThis->transientSevenSegText_);
		                          }
	                          });
}

} // namespace deluge::vst
