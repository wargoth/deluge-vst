#pragma once

#include <cstdint>
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace deluge::vst::ui {

/// Pure-2D ADSR exponential-style envelope curve with 3 draggable vector breakpoints
/// (Attack peak, Decay/Sustain corner, Release end), strict gesture bracketing,
/// and optional live envelope level cursor.
class EnvelopeGraph final : public juce::Component {
public:
	struct Params {
		float attack01{0.0f};
		float decay01{0.9f};
		float sustain01{1.0f};
		float release01{0.04f};
		float liveLevel01{-1.0f}; // < 0 = inactive/untriggered, 0..1 = active level cursor
	};

	struct Breakpoints {
		juce::Point<float> start;
		juce::Point<float> attackPeak;
		juce::Point<float> decaySustain;
		juce::Point<float> sustainEnd;
		juce::Point<float> releaseEnd;
	};

	explicit EnvelopeGraph(juce::Colour lineColour = juce::Colour(0xff3BA4FFu));
	~EnvelopeGraph() override;

	void setParams(const Params& params);
	[[nodiscard]] const Params& getParams() const noexcept { return params_; }
	void setLineColour(juce::Colour col);

	/// Caller must ensure `apvts` outlives this component or call `clearBinding()` before `apvts` is destroyed.
	void bindParams(juce::AudioProcessorValueTreeState& apvts, const juce::String& attackId,
	                const juce::String& decayId, const juce::String& sustainId, const juce::String& releaseId);
	void clearBinding();

	[[nodiscard]] static Breakpoints computeBreakpoints(const Params& params, juce::Rectangle<float> bounds) noexcept;

	std::function<void(float a, float d, float s, float r)> onAdsrChanged;
	std::function<void()> onGestureBegin;
	std::function<void()> onGestureEnd;

	void paint(juce::Graphics& g) override;
	void mouseDown(const juce::MouseEvent& e) override;
	void mouseDrag(const juce::MouseEvent& e) override;
	void mouseUp(const juce::MouseEvent& e) override;
	void focusLost(FocusChangeType cause) override;

private:
	enum class DragHandle : uint8_t {
		None = 0,
		Attack = 1,
		DecaySustain = 2,
		Release = 3,
	};

	[[nodiscard]] juce::Rectangle<float> plotArea() const noexcept;
	void beginHandleGesture(DragHandle handle);
	void endHandleGesture() noexcept;

	Params params_{};
	juce::Colour lineColour_;
	DragHandle activeHandle_{DragHandle::None};
	std::unique_ptr<juce::ParameterAttachment> attackAttach_;
	std::unique_ptr<juce::ParameterAttachment> decayAttach_;
	std::unique_ptr<juce::ParameterAttachment> sustainAttach_;
	std::unique_ptr<juce::ParameterAttachment> releaseAttach_;
	bool gestureA_{false};
	bool gestureD_{false};
	bool gestureS_{false};
	bool gestureR_{false};
};

} // namespace deluge::vst::ui
