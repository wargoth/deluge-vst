#pragma once

#include "common/ui/deluge_knob.h"
#include "model/mod_controllable/filters/filter_config.h"
#include <cstdint>
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace deluge::vst::ui {

/// Compact FX stage curve/envelope preview widget shared across DelugeSynth FX tab and DelugeFX Rack.
class MiniFxCurveDisplay final : public juce::Component {
public:
	enum class Kind : uint8_t { DriveFold, LofiCrush, ModFx, Delay, Stutter, Reverb };
	explicit MiniFxCurveDisplay(Kind kind);
	void setAmounts(float a, float b = 0.0f);
	void paint(juce::Graphics& g) override;

private:
	Kind kind_;
	float amtA_{0.0f};
	float amtB_{0.0f};
};

[[nodiscard]] FilterMode choiceIdxToLpfMode(int idx) noexcept;
[[nodiscard]] FilterMode choiceIdxToHpfMode(int idx) noexcept;
void drawStageLed(juce::Graphics& g, juce::Point<float> center, bool active);
void layoutKnobRow(const std::vector<DelugeKnob*>& knobs, juce::Rectangle<int> bounds, int minCellWFloor = 28,
                   int minCellWCap = 38);
void layoutKnobGrid(const std::vector<DelugeKnob*>& knobs, juce::Rectangle<int> bounds, int cols,
                    int minCellWFloor = 28, int minCellWCap = 38, int minCellHFloor = 36, int minCellHCap = 46);

/// Pure-2D 2-band Bass/Treble shelving EQ frequency response visualizer (`bass`, `bass_freq`,
/// `treble`, `treble_freq`) with draggable Bass & Treble handles and strict gesture bracketing.
class EqCurveDisplay final : public juce::Component {
public:
	struct Params {
		float bassSigned{0.0f};   // [-1, +1] (0 = neutral, <0 = cut, >0 = boost)
		float bassFreq01{0.45f};  // [0, 1]
		float trebleSigned{0.0f}; // [-1, +1]
		float trebleFreq01{0.55f};
	};

	EqCurveDisplay();
	~EqCurveDisplay() override;

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }

	/// Caller must ensure `apvts` outlives this component or call `clearBinding()` before `apvts` is destroyed.
	void bindParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& bassId,
	                const juce::String& bassFreqId, const juce::String& trebleId,
	                const juce::String& trebleFreqId);
	void clearBinding();

	std::function<void(float bassSigned, float bassFreq01)> onBassChanged;
	std::function<void(float trebleSigned, float trebleFreq01)> onTrebleChanged;
	std::function<void(bool isTreble)> onGestureBegin;
	std::function<void(bool isTreble)> onGestureEnd;

	[[nodiscard]] static float bassFreqNormToHz(float norm01) noexcept;
	[[nodiscard]] static float trebleFreqNormToHz(float norm01) noexcept;
	[[nodiscard]] static float computeResponseDb(const Params& params, float freqHz) noexcept;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;
	void focusLost(FocusChangeType cause) override;

private:
	enum class DragHandle : uint8_t {
		None = 0,
		Bass = 1,
		Treble = 2,
	};

	[[nodiscard]] juce::Rectangle<float> plotArea() const noexcept;
	[[nodiscard]] float hzToX(float hz, juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] float dbToY(float db, juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] juce::Point<float> bassHandlePos(juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] juce::Point<float> trebleHandlePos(juce::Rectangle<float> area) const noexcept;
	void beginHandleGesture(DragHandle handle);
	void endHandleGesture() noexcept;

	Params params_{};
	DragHandle activeHandle_{DragHandle::None};
	std::unique_ptr<juce::ParameterAttachment> bassAttach_;
	std::unique_ptr<juce::ParameterAttachment> bassFreqAttach_;
	std::unique_ptr<juce::ParameterAttachment> trebleAttach_;
	std::unique_ptr<juce::ParameterAttachment> trebleFreqAttach_;
	bool gestureGain_{false};
	bool gestureFreq_{false};
};

/// Pure-2D separated Compressor (gain-reduction bar + transfer curve) and Sidechain Ducking
/// envelope shape visualizer, supporting standalone cards and combined preview.
class CompScMeter final : public juce::Component {
public:
	enum class Mode : uint8_t {
		Compressor = 0,
		Sidechain = 1,
		Combined = 2,
	};

	struct Params {
		float compThresh01{0.0f};      // 0 = OFF
		float compRatio01{0.5f};       // 0..1 -> 2:1..256:1 (RMSFeedbackCompressor::setRatio)
		float compBlend01{1.0f};       // 0..1 dry/wet
		float compGrDb{0.0f};          // live gain reduction in dB (>=0 or <=0, abs clamped 0..24 dB)
		float sidechainDuck01{0.0f};   // 0..1 ducking depth
		float sidechainShape01{0.36f}; // 0..1 curve shape
		float sidechainDuckGain{1.0f}; // live duck gain [0..1] (1.0 = no ducking)
	};

	explicit CompScMeter(Mode mode = Mode::Combined);
	~CompScMeter() override = default;

	void setMode(Mode mode);
	[[nodiscard]] Mode getMode() const noexcept { return mode_; }

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }

	/// Computes compressor output dB for an input level in dB [-48, 0] given `thresh01`, `ratio01`, `blend01`.
	[[nodiscard]] static float computeTransferOutDb(float inputDb, float thresh01, float ratio01,
	                                                float blend01) noexcept;
	/// Computes sidechain envelope gain [0..1] across normalized cycle phase [0..1].
	[[nodiscard]] static float computeSidechainDuckCurve(float phase01, float duck01, float shape01) noexcept;

	void paint(juce::Graphics& g) override;

private:
	void paintCompressor(juce::Graphics& g, juce::Rectangle<float> bounds) const;
	void paintSidechain(juce::Graphics& g, juce::Rectangle<float> bounds) const;

	Mode mode_{Mode::Combined};
	Params params_{};
};

} // namespace deluge::vst::ui
