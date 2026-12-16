#pragma once

#include "common/param_bridge.h"
#include "common/patch_cable_bridge.h"
#include "common/ui/arp_pattern_display.h"
#include "common/ui/deluge_knob.h"
#include "common/ui/dx7_algo_scope.h"
#include "common/ui/envelope_graph.h"
#include "common/ui/filter_curve_display.h"
#include "common/ui/fx_visualizers.h"
#include "common/ui/lfo_graph.h"
#include "common/ui/mod_source_pill.h"
#include "common/ui/osc_wave_display.h"
#include "common/ui/rgb_pad_button.h"
#include "plugins/deluge_synth/ModMatrixPanel.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <array>
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <string>
#include <vector>

namespace deluge::vst {

/// Main 5-tab DelugeSynth workspace (`SYNTH | MATRIX | FX | ARP | GLB`).
/// Binds all 132 UI-exposed APVTS parameters exactly once across its 5 tabs
/// (keeping `arp_bypass` and `output_trim` hidden in APVTS for backward compatibility).
class SynthMainView final : public juce::Component {
public:
	enum TabIndex : int {
		TabSynth = 0,
		TabMatrix = 1,
		TabFx = 2,
		TabArp = 3,
		TabGlb = 4,
	};

	explicit SynthMainView(SynthProcessor& processor);
	~SynthMainView() override;

	void selectTab(int tabIndex);
	[[nodiscard]] int getCurrentTabIndex() const noexcept { return tabs_.getCurrentTabIndex(); }

	/// Periodic refresh called by SynthEditor::timerCallback() (~20 Hz) and tests.
	void refreshFromProcessor();

	/// Returns all unique APVTS parameter IDs bound to UI controls inside the 5 tabs
	/// (including dynamic env1..4 and lfo1..4 families). Expected size: 132.
	[[nodiscard]] std::vector<std::string> collectBoundParameterIds() const;

	/// Clears all APVTS parameter attachments prior to editor teardown.
	void clearAllAttachments();

	// Callbacks to SynthEditor header (hover readout & active source sync)
	std::function<void(const juce::String&)> onHoveredParamText;
	std::function<void()> onCableSummaryChanged;

	ModMatrixPanel& getModMatrixPanel() noexcept { return matrixPanel_; }
	const ModMatrixPanel& getModMatrixPanel() const noexcept { return matrixPanel_; }

	// Programmatic test accessors
	void selectEnvTabForTesting(int envIdx0To3);
	void selectLfoTabForTesting(int lfoIdx0To3);
	[[nodiscard]] int getActiveEnvIndex() const noexcept { return activeEnv_; }
	[[nodiscard]] int getActiveLfoIndex() const noexcept { return activeLfo_; }
	[[nodiscard]] bool isOsc1AmpModRelabeled() const noexcept;
	[[nodiscard]] bool isOsc1WaveDimmed() const noexcept;
	[[nodiscard]] bool isOsc1Dx7ScopeVisible() const noexcept;
	[[nodiscard]] bool isOsc1Dx7FmOverrideActive() const noexcept;
	[[nodiscard]] bool isFmStripVisible() const noexcept { return fmModeActive_; }
	[[nodiscard]] uint16_t getLastStageActiveMask() const noexcept { return lastStageActiveMask_; }
	[[nodiscard]] ui::ArpPatternDisplay& getArpPatternDisplay() noexcept { return arpPatternDisplay_; }
	[[nodiscard]] ui::RgbPadButton& getStutterHoldPad() noexcept { return stutterHoldPad_; }
	[[nodiscard]] ui::DelugeKnob& getOsc1PwKnob() noexcept { return osc1PwKnob_; }
	[[nodiscard]] ui::DelugeKnob& getOsc1WaveKnob() noexcept { return osc1WaveKnob_; }
	[[nodiscard]] ui::DelugeKnob& getLpfFreqKnob() noexcept { return lpfFreqKnob_; }
	[[nodiscard]] juce::Label& getOsc1Dx7FmNoteForTesting() noexcept { return osc1Dx7FmNote_; }
	[[nodiscard]] juce::TabbedComponent& getTabbedComponent() noexcept { return tabs_; }

	void resized() override;

private:
	// Viewport-wrapped scrollable tab host so 680x440 never clips or shrinks children <= 0.
	class ScrollableTabPage final : public juce::Component {
	public:
		ScrollableTabPage(int minContentW, int minContentH);
		~ScrollableTabPage() override = default;

		void setPaintCallback(std::function<void(juce::Graphics&, juce::Rectangle<int>)> paintFn);
		void setLayoutCallback(std::function<void(juce::Rectangle<int>)> layoutFn);
		juce::Component& content() noexcept { return content_; }

		void resized() override;

	private:
		class ContentCanvas final : public juce::Component {
		public:
			std::function<void(juce::Graphics&, juce::Rectangle<int>)> onPaint;
			std::function<void(juce::Rectangle<int>)> onLayout;
			void paint(juce::Graphics& g) override;
			void resized() override;
		};

		int minW_{920};
		int minH_{520};
		juce::Viewport viewport_;
		ContentCanvas content_;
	};

	class UnisonStackDisplay final : public juce::Component {
	public:
		void setValues(int numVoices, int detune, int spread);
		void paint(juce::Graphics& g) override;

	private:
		int numVoices_{1};
		int detune_{8};
		int spread_{0};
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

	void buildSynthTab();
	void buildMatrixTab();
	void buildFxTab();
	void buildArpTab();
	void buildGlbTab();

	void bindCombo(ComboControl& ctrl, const char* paramId, juce::Component& parent);
	void bindPadToggle(PadToggleControl& ctrl, const char* paramId, juce::Component& parent);
	void configureKnob(ui::DelugeKnob& knob, const char* paramId, juce::Component& parent, bool supportsMod = true);
	void wireKnobModCallbacks(ui::DelugeKnob& knob, std::string paramId);
	void setSelectedModSource(PatchSource src);

	void syncDynamicEnvTab(int envIdx0To3);
	void syncDynamicLfoTab(int lfoIdx0To3);
	void refreshModSlotsAndPills(const PatchCableSnapshot& snap);
	void refreshDynamicVisibilityAndVisualizers(const PatchCableSnapshot& snap);
	void updateHoverReadout(ui::DelugeKnob& knob);

	SynthProcessor& processor_;
	juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};

	// 5 tab pages
	std::unique_ptr<ScrollableTabPage> synthPage_;
	ModMatrixPanel matrixPanel_;
	std::unique_ptr<ScrollableTabPage> fxPage_;
	std::unique_ptr<ScrollableTabPage> arpPage_;
	std::unique_ptr<ScrollableTabPage> glbPage_;

	// ------------------------------------------------------------------------
	// TAB 1: SYNTH
	// ------------------------------------------------------------------------
	juce::Label modeBannerLabel_;
	juce::Label modeBannerHintLabel_;

	// OSC 1
	juce::Label osc1HeaderLabel_;
	ComboControl osc1Type_;
	ui::OscWaveDisplay osc1WaveDisplay_{ui::Theme::colour(ui::Theme::kPadCyan)};
	ui::Dx7AlgoScope osc1Dx7Scope_;
	juce::Label osc1Dx7FmNote_;
	ui::DelugeKnob osc1VolKnob_{"VOL"};
	ui::DelugeKnob osc1PwKnob_{"PW"};
	ui::DelugeKnob osc1WaveKnob_{"WAVE"};
	ui::DelugeKnob osc1SemiKnob_{"SEMI", true};
	ui::DelugeKnob osc1CentsKnob_{"CENTS", true};
	ui::DelugeKnob mod1VolKnob_{"MOD1"};
	ui::DelugeKnob mod1FbKnob_{"M1 FB"};
	ui::DelugeKnob car1FbKnob_{"C1 FB"};

	// OSC 2 & MIX
	juce::Label osc2HeaderLabel_;
	PadToggleControl oscSync_{"SYNC", ui::Theme::colour(ui::Theme::kPadCyan)};
	ComboControl osc2Type_;
	ui::OscWaveDisplay osc2WaveDisplay_{ui::Theme::colour(ui::Theme::kPadMagenta)};
	ui::Dx7AlgoScope osc2Dx7Scope_;
	juce::Label osc2Dx7FmNote_;
	ui::DelugeKnob osc2VolKnob_{"VOL"};
	ui::DelugeKnob osc2PwKnob_{"PW"};
	ui::DelugeKnob osc2WaveKnob_{"WAVE"};
	ui::DelugeKnob osc2SemiKnob_{"SEMI", true};
	ui::DelugeKnob osc2CentsKnob_{"CENTS", true};
	ui::DelugeKnob noiseVolKnob_{"NOISE"};
	ui::DelugeKnob mod2VolKnob_{"MOD2"};
	ui::DelugeKnob mod2FbKnob_{"M2 FB"};
	ui::DelugeKnob car2FbKnob_{"C2 FB"};
	PadToggleControl mod2ToMod1_{"M2->M1", ui::Theme::colour(ui::Theme::kPadAmber)};

	// DUAL FILTER
	juce::Label filterHeaderLabel_;
	ComboControl lpfMode_;
	ComboControl filterRoute_;
	ComboControl hpfMode_;
	ui::FilterCurveDisplay filterCurve_;
	ui::DelugeKnob lpfFreqKnob_{"LPF FRQ"};
	ui::DelugeKnob lpfResKnob_{"LPF RES"};
	ui::DelugeKnob lpfMorphKnob_{"LPF MRP"};
	ui::DelugeKnob hpfFreqKnob_{"HPF FRQ"};
	ui::DelugeKnob hpfResKnob_{"HPF RES"};
	ui::DelugeKnob hpfMorphKnob_{"HPF MRP"};

	// VOICE OUT + EXPRESSION PILLS
	juce::Label voiceOutHeaderLabel_;
	ui::DelugeKnob volumeKnob_{"VOLUME"};
	ui::DelugeKnob panKnob_{"PAN", true};
	ui::DelugeKnob pitchKnob_{"PITCH", true};
	ui::DelugeKnob portamentoKnob_{"GLIDE"};
	juce::Label exprModTitleLabel_;
	std::array<ui::ModSourcePill, 7> exprModPills_{
	    ui::ModSourcePill(PatchSource::VELOCITY),   ui::ModSourcePill(PatchSource::NOTE),
	    ui::ModSourcePill(PatchSource::AFTERTOUCH), ui::ModSourcePill(PatchSource::X),
	    ui::ModSourcePill(PatchSource::Y),          ui::ModSourcePill(PatchSource::RANDOM),
	    ui::ModSourcePill(PatchSource::SIDECHAIN),
	};

	// MOD DOCK: ENV 1-4 & LFO 1-4
	std::array<juce::TextButton, 4> envSubTabBtns_{
	    juce::TextButton("ENV 1"), juce::TextButton("ENV 2"),
	    juce::TextButton("ENV 3"), juce::TextButton("ENV 4"),
	};
	std::array<ui::ModSourcePill, 4> envHeaderPills_{
	    ui::ModSourcePill(PatchSource::ENVELOPE_0), ui::ModSourcePill(PatchSource::ENVELOPE_1),
	    ui::ModSourcePill(PatchSource::ENVELOPE_2), ui::ModSourcePill(PatchSource::ENVELOPE_3),
	};
	ui::EnvelopeGraph envGraph_;
	ui::DelugeKnob envAttackKnob_{"ATTACK"};
	ui::DelugeKnob envDecayKnob_{"DECAY"};
	ui::DelugeKnob envSustainKnob_{"SUSTAIN"};
	ui::DelugeKnob envReleaseKnob_{"RELEASE"};
	int activeEnv_{0};

	std::array<juce::TextButton, 4> lfoSubTabBtns_{
	    juce::TextButton("LFO 1"), juce::TextButton("LFO 2"),
	    juce::TextButton("LFO 3"), juce::TextButton("LFO 4"),
	};
	std::array<ui::ModSourcePill, 4> lfoHeaderPills_{
	    ui::ModSourcePill(PatchSource::LFO_GLOBAL_1), ui::ModSourcePill(PatchSource::LFO_LOCAL_1),
	    ui::ModSourcePill(PatchSource::LFO_GLOBAL_2), ui::ModSourcePill(PatchSource::LFO_LOCAL_2),
	};
	ui::LfoGraph lfoGraph_;
	juce::ComboBox lfoTypeCombo_;
	std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> lfoTypeAtt_;
	ComboControl lfo1Sync_;
	ComboControl lfo1SyncType_;
	juce::Label lfoLocalHintLabel_;
	ui::DelugeKnob lfoRateKnob_{"RATE"};
	int activeLfo_{0};

	// ------------------------------------------------------------------------
	// TAB 3: FX (2x5 10-Stage Rack)
	// ------------------------------------------------------------------------
	juce::Label fxSubBarLabel_;
	ui::FilterCurveDisplay fxFilterSummary_;
	juce::Label fxFilterSummaryText_;
	juce::TextButton fxJumpToSynthBtn_{"Edit Dual Filter in SYNTH ->"};

	ui::MiniFxCurveDisplay fxDriveCurve_{ui::MiniFxCurveDisplay::Kind::DriveFold};
	ui::DelugeKnob wavefoldKnob_{"WAVEFOLD"};
	ui::DelugeKnob clippingKnob_{"SATURATION"};

	ui::MiniFxCurveDisplay fxLofiCurve_{ui::MiniFxCurveDisplay::Kind::LofiCrush};
	ui::DelugeKnob srrKnob_{"SAMPLE RATE"};
	ui::DelugeKnob bitcrushKnob_{"BITCRUSH"};

	ComboControl modfxType_;
	ui::MiniFxCurveDisplay fxModCurve_{ui::MiniFxCurveDisplay::Kind::ModFx};
	ui::DelugeKnob modfxRateKnob_{"RATE"};
	ui::DelugeKnob modfxDepthKnob_{"DEPTH"};
	ui::DelugeKnob modfxFeedbackKnob_{"FEEDBACK"};
	ui::DelugeKnob modfxOffsetKnob_{"OFFSET"};

	ui::EqCurveDisplay eqCurve_;
	ui::DelugeKnob bassKnob_{"BASS", true};
	ui::DelugeKnob bassFreqKnob_{"BASS FREQ"};
	ui::DelugeKnob trebleKnob_{"TREBLE", true};
	ui::DelugeKnob trebleFreqKnob_{"TREBLE FREQ"};

	PadToggleControl delayPingPong_{"PING-PONG", ui::Theme::colour(ui::Theme::kPadCyan)};
	PadToggleControl delayAnalog_{"ANALOG", ui::Theme::colour(ui::Theme::kPadAmber)};
	ComboControl delaySync_;
	ComboControl delaySyncType_;
	ui::MiniFxCurveDisplay fxDelayCurve_{ui::MiniFxCurveDisplay::Kind::Delay};
	ui::DelugeKnob delayRateKnob_{"RATE"};
	ui::DelugeKnob delayFeedbackKnob_{"FEEDBACK"};

	ui::RgbPadButton stutterHoldPad_{"HOLD", ui::Theme::colour(ui::Theme::kPadAmber),
	                                 ui::RgbPadButton::InteractionMode::Momentary};
	std::unique_ptr<juce::ParameterAttachment> stutterHoldAtt_;
	PadToggleControl stutterQuantized_{"QUANTIZED", ui::Theme::colour(ui::Theme::kPadCyan)};
	PadToggleControl stutterReverse_{"REVERSE", ui::Theme::colour(ui::Theme::kPadMagenta)};
	PadToggleControl stutterPingPong_{"PING-PONG", ui::Theme::colour(ui::Theme::kPadCyan)};
	ui::MiniFxCurveDisplay fxStutterCurve_{ui::MiniFxCurveDisplay::Kind::Stutter};
	ui::DelugeKnob stutterRateKnob_{"RATE"};

	ComboControl reverbModel_;
	ui::MiniFxCurveDisplay fxReverbCurve_{ui::MiniFxCurveDisplay::Kind::Reverb};
	ui::DelugeKnob reverbAmountKnob_{"SEND"};
	ui::DelugeKnob reverbRoomKnob_{"ROOM"};
	ui::DelugeKnob reverbDampKnob_{"DAMP"};
	ui::DelugeKnob reverbWidthKnob_{"WIDTH"};
	ui::DelugeKnob reverbHpfKnob_{"HPF"};
	ui::DelugeKnob reverbLpfKnob_{"LPF"};

	ui::CompScMeter compMeter_{ui::CompScMeter::Mode::Compressor};
	ui::DelugeKnob compThreshKnob_{"THRESHOLD"};
	ui::DelugeKnob compRatioKnob_{"RATIO"};
	ui::DelugeKnob compAttackKnob_{"ATTACK"};
	ui::DelugeKnob compReleaseKnob_{"RELEASE"};
	ui::DelugeKnob compHpfKnob_{"COMP HPF"};
	ui::DelugeKnob compBlendKnob_{"BLEND"};

	ui::ModSourcePill scHeaderPill_{PatchSource::SIDECHAIN};
	ComboControl sidechainSync_;
	ComboControl sidechainSyncType_;
	ui::CompScMeter scMeter_{ui::CompScMeter::Mode::Sidechain};
	ui::DelugeKnob sidechainDuckKnob_{"DUCK"};
	ui::DelugeKnob sidechainShapeKnob_{"SHAPE"};

	// ------------------------------------------------------------------------
	// TAB 4: ARP (25 Params + 16-Step Pattern)
	// ------------------------------------------------------------------------
	ComboControl arpMode_;
	ui::ArpPatternDisplay arpPatternDisplay_;
	ComboControl arpNoteMode_;
	ComboControl arpOctMode_;
	ComboControl arpSync_;
	ComboControl arpSyncType_;
	ui::DelugeKnob arpStepRepeatKnob_{"STEP REPEAT"};
	ComboControl arpMpeVelocity_;
	ui::DelugeKnob arpRateKnob_{"RATE"};
	ui::DelugeKnob arpGateKnob_{"GATE"};
	ui::DelugeKnob arpOctavesKnob_{"OCTAVES"};
	ui::DelugeKnob arpRhythmKnob_{"RHYTHM"};
	ui::DelugeKnob arpSeqLenKnob_{"SEQ LEN"};

	PadToggleControl arpRandLock_{"LOCK", ui::Theme::colour(ui::Theme::kPadAmber)};
	ui::DelugeKnob arpChordPolyKnob_{"CHORD POLY"};
	ui::DelugeKnob arpRatchetAmtKnob_{"RATCHET AMT"};
	ui::DelugeKnob arpNoteProbKnob_{"NOTE PROB"};
	ui::DelugeKnob arpBassProbKnob_{"BASS PROB"};
	ui::DelugeKnob arpSwapProbKnob_{"SWAP PROB"};
	ui::DelugeKnob arpGlideProbKnob_{"GLIDE PROB"};
	ui::DelugeKnob arpReverseProbKnob_{"REV PROB"};
	ui::DelugeKnob arpChordProbKnob_{"CHORD PROB"};
	ui::DelugeKnob arpRatchetProbKnob_{"RATCH PROB"};
	ui::DelugeKnob arpSpreadVelKnob_{"SPREAD VEL"};
	ui::DelugeKnob arpSpreadGateKnob_{"SPREAD GATE"};
	ui::DelugeKnob arpSpreadOctKnob_{"SPREAD OCT"};

	// ------------------------------------------------------------------------
	// TAB 5: GLB
	// ------------------------------------------------------------------------
	PadToggleControl mpeEnabled_{"MPE", ui::Theme::colour(ui::Theme::kPadMint)};
	ComboControl synthMode_;
	ComboControl polyphony_;
	UnisonStackDisplay unisonDisplay_;
	ui::DelugeKnob unisonNumKnob_{"VOICES"};
	ui::DelugeKnob unisonDetuneKnob_{"DETUNE"};
	ui::DelugeKnob unisonSpreadKnob_{"SPREAD"};

	juce::ComboBox glbDx7EngineCombo_;
	juce::Label glbPatchMetaLabel_;
	juce::Label glbFwMetaLabel_;
	juce::Label glbDx7MetaLabel_;
	juce::Label glbCablesMetaLabel_;

	// Layout box geometry caches for paint callbacks
	std::array<juce::Rectangle<float>, 6> synthBoxes_{};
	std::array<juce::Rectangle<float>, 10> fxStageBoxes_{};
	std::array<juce::Rectangle<float>, 2> arpBoxes_{};
	std::array<juce::Rectangle<float>, 2> glbBoxes_{};

	std::vector<ui::DelugeKnob*> allKnobs_;
	std::vector<std::string> allBoundParamIds_;
	PatchSource selectedModSource_{PatchSource::NONE};
	bool fmModeActive_{false};
	uint16_t lastStageActiveMask_{0};
};

} // namespace deluge::vst
