#pragma once

#include "model/mod_controllable/filters/filter_config.h"
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace deluge::vst::ui {

/// Pure-2D vector dual-filter log-frequency magnitude plot (20 Hz .. 20 kHz, -24 dB .. +18 dB)
/// with draggable LPF (Cyan) and HPF (Magenta) handles, strict gesture bracketing,
/// and optional modulation excursion shading.
class FilterCurveDisplay final : public juce::Component {
public:
	struct Params {
		FilterMode lpfMode{FilterMode::TRANSISTOR_24DB};
		float lpfFreq01{0.65f};
		float lpfRes01{0.10f};
		float lpfMorph01{0.0f};
		FilterMode hpfMode{FilterMode::HPLADDER};
		float hpfFreq01{0.0f};
		float hpfRes01{0.0f};
		float hpfMorph01{0.0f};
		FilterRoute route{FilterRoute::HIGH_TO_LOW};
		float lpfModExcursion01{0.0f}; // signed normalized [-1..1] modulation excursion preview
		float hpfModExcursion01{0.0f};
	};

	FilterCurveDisplay();
	~FilterCurveDisplay() override;

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }

	/// Optional APVTS binding for strict parameter gesture bracketing when dragging handles.
	/// Caller must ensure `apvts` outlives this component or call `clearBinding()` before `apvts` is destroyed.
	void bindFrequencyParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& lpfFreqId,
	                         const juce::String& hpfFreqId);
	void clearBinding();

	/// Fired during handle drag with updated normalized [0, 1] frequency values.
	std::function<void(float newLpfFreq01)> onLpfFreqChange;
	std::function<void(float newHpfFreq01)> onHpfFreqChange;
	/// Optional explicit gesture hooks (useful for testing or custom controllers even without APVTS).
	std::function<void(bool isHpf)> onGestureBegin;
	std::function<void(bool isHpf)> onGestureEnd;

	[[nodiscard]] static float freqNormToHz(float norm01) noexcept;
	[[nodiscard]] static float hzToFreqNorm(float hz) noexcept;
	[[nodiscard]] static float computeSingleFilterMagnitudeDb(FilterMode mode, float cutoff01, float res01,
	                                                          float morph01, float freqHz, bool isHpfSlot) noexcept;
	[[nodiscard]] static float computeMagnitudeDb(const Params& params, float freqHz) noexcept;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;
	void focusLost(FocusChangeType cause) override;

private:
	enum class DragHandle : uint8_t {
		None = 0,
		Lpf = 1,
		Hpf = 2,
	};

	[[nodiscard]] juce::Rectangle<float> plotArea() const noexcept;
	[[nodiscard]] float hzToX(float hz, juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] float dbToY(float db, juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] float xToNormFreq(float x, juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] juce::Point<float> computeLpfHandlePos(juce::Rectangle<float> area) const noexcept;
	[[nodiscard]] juce::Point<float> computeHpfHandlePos(juce::Rectangle<float> area) const noexcept;

	void beginDragGesture(DragHandle handle);
	void endDragGesture() noexcept;

	Params params_{};
	DragHandle activeHandle_{DragHandle::None};
	std::unique_ptr<juce::ParameterAttachment> lpfFreqAttach_;
	std::unique_ptr<juce::ParameterAttachment> hpfFreqAttach_;
	bool apvtsGestureActive_{false};
};

} // namespace deluge::vst::ui
