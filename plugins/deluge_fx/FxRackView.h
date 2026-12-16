#pragma once

#include "common/ui/deluge_knob.h"
#include "common/ui/deluge_theme.h"
#include "common/ui/filter_curve_display.h"
#include "common/ui/fx_visualizers.h"
#include "common/ui/rgb_pad_button.h"
#include "plugins/deluge_fx/FxProcessor.h"
#include <array>
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <string>
#include <vector>

namespace deluge::vst {

/// Pure-2D hardware-faithful 2x5 10-stage DelugeFX Signal-Chain Rack.
/// Matches FxProcessor::processInternalChunk() stage order and DelugeSynth FX tab verbatim,
/// wrapping in a juce::Viewport below 960x560 so child bounds remain strictly > 0.
class FxRackView final : public juce::Component {
public:
	explicit FxRackView(FxProcessor& processor);
	~FxRackView() override;

	/// Updates stage-active LEDs, compressor GR, sidechain duck gain, and filter/EQ/mini curve displays.
	void updateTelemetry(uint16_t stageActiveMask, float compGrDb, float sidechainDuckGain);

	/// Clears all APVTS parameter attachments prior to editor teardown.
	void clearAllAttachments();

	/// Returns all APVTS parameter IDs bound inside FxRackView (expected: 50, duplicates preserved for coverage verification).
	[[nodiscard]] std::vector<std::string> collectUiBoundParamIds() const;

	/// Optional hover/value readout callback for the top hardware 7-segment display.
	std::function<void(const juce::String&)> onParamReadout;

	// Programmatic test accessors
	[[nodiscard]] uint16_t getLastStageActiveMask() const noexcept { return lastStageActiveMask_; }
	[[nodiscard]] ui::FilterCurveDisplay& getFilterCurveDisplay() noexcept { return filterCurve_; }
	[[nodiscard]] ui::EqCurveDisplay& getEqCurveDisplay() noexcept { return eqCurve_; }
	[[nodiscard]] ui::CompScMeter& getCompMeter() noexcept { return compMeter_; }
	[[nodiscard]] ui::CompScMeter& getSidechainMeter() noexcept { return scMeter_; }
	[[nodiscard]] ui::RgbPadButton& getStutterHoldPad() noexcept { return stutterHoldPad_; }
	[[nodiscard]] ui::DelugeKnob& getLpfFreqKnob() noexcept { return lpfFreqKnob_; }

	void resized() override;

private:
	class RackCanvas final : public juce::Component {
	public:
		std::function<void(juce::Graphics&, juce::Rectangle<int>)> onPaint;
		std::function<void(juce::Rectangle<int>)> onLayout;
		void paint(juce::Graphics& g) override;
		void resized() override;
	};

	struct ComboControl {
		juce::ComboBox combo;
		std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
		std::string paramId;
	};

	struct PadToggleControl {
		ui::RgbPadButton pad;
		std::unique_ptr<juce::ParameterAttachment> attachment;
		std::string paramId;

		PadToggleControl(juce::String label, juce::Colour col,
		                 ui::RgbPadButton::InteractionMode mode = ui::RgbPadButton::InteractionMode::Toggle)
		    : pad(std::move(label), col, mode) {}
	};

	void bindCombo(ComboControl& ctrl, const char* paramId);
	void bindPadToggle(PadToggleControl& ctrl, const char* paramId);
	void configureKnob(ui::DelugeKnob& knob, const char* paramId);
	void emitKnobReadout(ui::DelugeKnob& knob);
	void refreshVisualizers();
	void layoutRack(juce::Rectangle<int> bounds);
	void paintRack(juce::Graphics& g, juce::Rectangle<int> bounds);

	FxProcessor& processor_;
	juce::Viewport viewport_;
	RackCanvas canvas_;

	juce::Label subBarTitle_;
	juce::Label subBarHint_;

	// Stage 1: Dual Filter
	ComboControl filterRoute_;
	ComboControl lpfMode_;
	ComboControl hpfMode_;
	ui::FilterCurveDisplay filterCurve_;
	ui::DelugeKnob lpfFreqKnob_{"LPF FRQ"};
	ui::DelugeKnob lpfResKnob_{"LPF RES"};
	ui::DelugeKnob lpfMorphKnob_{"LPF MRP"};
	ui::DelugeKnob hpfFreqKnob_{"HPF FRQ"};
	ui::DelugeKnob hpfResKnob_{"HPF RES"};
	ui::DelugeKnob hpfMorphKnob_{"HPF MRP"};

	// Stage 2: Drive & Fold
	ui::MiniFxCurveDisplay driveCurve_{ui::MiniFxCurveDisplay::Kind::DriveFold};
	ui::DelugeKnob wavefoldKnob_{"WAVEFOLD"};
	ui::DelugeKnob clippingKnob_{"SATURATION"};

	// Stage 3: Lo-Fi Crush
	ui::MiniFxCurveDisplay lofiCurve_{ui::MiniFxCurveDisplay::Kind::LofiCrush};
	ui::DelugeKnob srrKnob_{"SAMPLE RATE"};
	ui::DelugeKnob bitcrushKnob_{"BITCRUSH"};

	// Stage 4: Mod FX / Grain
	ComboControl modfxType_;
	ui::MiniFxCurveDisplay modCurve_{ui::MiniFxCurveDisplay::Kind::ModFx};
	ui::DelugeKnob modfxRateKnob_{"RATE"};
	ui::DelugeKnob modfxDepthKnob_{"DEPTH"};
	ui::DelugeKnob modfxFeedbackKnob_{"FEEDBACK"};
	ui::DelugeKnob modfxOffsetKnob_{"OFFSET"};

	// Stage 5: 2-Band EQ
	ui::EqCurveDisplay eqCurve_;
	ui::DelugeKnob bassKnob_{"BASS", true};
	ui::DelugeKnob bassFreqKnob_{"BASS FREQ"};
	ui::DelugeKnob trebleKnob_{"TREBLE", true};
	ui::DelugeKnob trebleFreqKnob_{"TREBLE FREQ"};

	// Stage 6: Delay
	PadToggleControl delayPingPong_{"PING-PONG", ui::Theme::colour(ui::Theme::kPadCyan)};
	PadToggleControl delayAnalog_{"ANALOG", ui::Theme::colour(ui::Theme::kPadAmber)};
	ComboControl delaySync_;
	ComboControl delaySyncType_;
	ui::MiniFxCurveDisplay delayCurve_{ui::MiniFxCurveDisplay::Kind::Delay};
	ui::DelugeKnob delayRateKnob_{"RATE"};
	ui::DelugeKnob delayAmountKnob_{"FEEDBACK"};

	// Stage 7: Stutter
	ui::RgbPadButton stutterHoldPad_{"HOLD", ui::Theme::colour(ui::Theme::kPadAmber),
	                                 ui::RgbPadButton::InteractionMode::Momentary};
	std::unique_ptr<juce::ParameterAttachment> stutterHoldAtt_;
	PadToggleControl stutterQuantized_{"QUANTIZED", ui::Theme::colour(ui::Theme::kPadCyan)};
	PadToggleControl stutterReverse_{"REVERSE", ui::Theme::colour(ui::Theme::kPadMagenta)};
	PadToggleControl stutterPingPong_{"PING-PONG", ui::Theme::colour(ui::Theme::kPadCyan)};
	ui::MiniFxCurveDisplay stutterCurve_{ui::MiniFxCurveDisplay::Kind::Stutter};
	ui::DelugeKnob stutterRateKnob_{"RATE"};

	// Stage 8: Reverb
	ComboControl reverbModel_;
	ui::MiniFxCurveDisplay reverbCurve_{ui::MiniFxCurveDisplay::Kind::Reverb};
	ui::DelugeKnob reverbAmountKnob_{"SEND"};
	ui::DelugeKnob reverbRoomKnob_{"ROOM"};
	ui::DelugeKnob reverbDampKnob_{"DAMP"};
	ui::DelugeKnob reverbWidthKnob_{"WIDTH"};
	ui::DelugeKnob reverbHpfKnob_{"HPF"};
	ui::DelugeKnob reverbLpfKnob_{"LPF"};

	// Stage 9: Compressor (separated card)
	ui::CompScMeter compMeter_{ui::CompScMeter::Mode::Compressor};
	ui::DelugeKnob compThreshKnob_{"THRESHOLD"};
	ui::DelugeKnob compRatioKnob_{"RATIO"};
	ui::DelugeKnob compAttackKnob_{"ATTACK"};
	ui::DelugeKnob compReleaseKnob_{"RELEASE"};
	ui::DelugeKnob compHpfKnob_{"COMP HPF"};
	ui::DelugeKnob compBlendKnob_{"BLEND"};

	// Stage 10: Sidechain Duck (separated card)
	ComboControl sidechainSync_;
	ComboControl sidechainSyncType_;
	ui::CompScMeter scMeter_{ui::CompScMeter::Mode::Sidechain};
	ui::DelugeKnob sidechainDuckKnob_{"DUCK"};
	ui::DelugeKnob sidechainShapeKnob_{"SHAPE"};

	std::array<juce::Rectangle<float>, 10> stageBoxes_{};
	std::vector<ui::DelugeKnob*> allKnobs_;
	std::vector<std::string> boundParamIds_;

	uint16_t lastStageActiveMask_{0};
	float lastCompGrDb_{0.0f};
	float lastSidechainDuckGain_{1.0f};
};

} // namespace deluge::vst
