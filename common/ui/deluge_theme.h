#pragma once

#include "definitions_cxx.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_gui_basics/juce_gui_basics.h>

namespace deluge::vst::ui::Theme {

static_assert(kNumPatchSources == 15, "DelugeTheme expects exactly 15 PatchSources");

// ============================================================================
// Surfaces, Hardware Faceplate & Silkscreen Tokens
// ============================================================================
inline constexpr juce::uint32 kBgChassis = 0xff121417u;     // Anodized Matte Black
inline constexpr juce::uint32 kBgWell = 0xff191C21u;        // Recessed Module Well
inline constexpr juce::uint32 kBgScope = 0xff0C0F14u;       // Scope Glass
inline constexpr juce::uint32 kBgHeader = 0xff15181Du;      // Header Bezel
inline constexpr juce::uint32 kBgControl = 0xff1E232Bu;     // Knob / Control housing
inline constexpr juce::uint32 kBgControlCap = 0xff252B35u;  // Knob inner cap
inline constexpr juce::uint32 kBgTrack = 0xff2D3542u;       // Unfilled arc / track
inline constexpr juce::uint32 kBgPadOff = 0xff272B33u;      // Unlit silicone pad

inline constexpr juce::uint32 kTextPrimary = 0xffE4EAF3u;
inline constexpr juce::uint32 kTextSecondary = 0xffCBD5E4u;
inline constexpr juce::uint32 kTextMuted = 0xff8E9BAEu;
inline constexpr juce::uint32 kTextBright = 0xffF2F6FCu;

inline constexpr juce::uint32 kSilkLine = 0x47E4EAF3u;      // rgba(228, 234, 243, 0.28)
inline constexpr juce::uint32 kSilkBracket = 0xA6E4EAF3u;   // rgba(228, 234, 243, 0.65)
inline constexpr juce::uint32 kSilkSubtle = 0x24E4EAF3u;    // rgba(228, 234, 243, 0.14)

// Permanent Walnut Side Cheeks (always ON)
inline constexpr juce::uint32 kWalnutDark = 0xff3A2212u;
inline constexpr juce::uint32 kWalnutMid = 0xff4E311Bu;
inline constexpr juce::uint32 kWalnutLight = 0xff6B4425u;
inline constexpr juce::uint32 kWalnutGrain = 0x40261409u;

// Hardware Signature Accents
inline constexpr juce::uint32 kSevenSegLit = 0xffFF3B30u;
inline constexpr juce::uint32 kSevenSegDim = 0xff2A1212u;
inline constexpr juce::uint32 kSevenSegGlass = 0xff120708u;

inline constexpr juce::uint32 kGoldHighlight = 0xffF5DF9Du;
inline constexpr juce::uint32 kGoldLight = 0xffE8CE82u;
inline constexpr juce::uint32 kGoldMid = 0xffC8A85Au;
inline constexpr juce::uint32 kGoldDark = 0xff8A6D2Fu;
inline constexpr juce::uint32 kGoldShadow = 0xff765B23u;
inline constexpr juce::uint32 kGoldLedAmber = 0xffFFB020u;
inline constexpr juce::uint32 kGoldLedOrange = 0xffFF7A18u;
inline constexpr juce::uint32 kGoldLedOff = 0xff2A1A0Bu;
inline constexpr juce::uint32 kGoldLedOffStroke = 0xff4B3219u;

// RGB Silicone Pads & Status LEDs
inline constexpr juce::uint32 kPadCyan = 0xff38D9FFu;
inline constexpr juce::uint32 kPadMagenta = 0xffE84CFFu;
inline constexpr juce::uint32 kPadRed = 0xffFF4554u;
inline constexpr juce::uint32 kPadAmber = 0xffFFB020u;
inline constexpr juce::uint32 kPadMint = 0xff3EE089u;
inline constexpr juce::uint32 kPadWhite = 0xffF2F6FCu;

// NI Massive Modulation Source Colors
inline constexpr juce::uint32 kModEnvOdd = 0xff3BA4FFu;     // ENV1, ENV3
inline constexpr juce::uint32 kModEnvEven = 0xff5AC8FAu;    // ENV2, ENV4
inline constexpr juce::uint32 kModLfoGlobal = 0xff4CD964u;  // LFO1, LFO3
inline constexpr juce::uint32 kModLfoLocal = 0xffA4F042u;   // LFO2, LFO4
inline constexpr juce::uint32 kModPerfAmber = 0xffFFB830u;  // VEL, NOTE, AT, X, Y
inline constexpr juce::uint32 kModUtilMag = 0xffE84CFFu;    // SIDECHAIN, RANDOM

// Geometry & Stroke Tokens
inline constexpr float kStrokeThin = 1.0f;
inline constexpr float kStrokeBracket = 1.5f;
inline constexpr float kStrokeArc = 2.8f;
inline constexpr float kCornerRadiusBox = 5.0f;
inline constexpr float kCornerRadiusControl = 4.0f;
inline constexpr float kCornerRadiusPad = 5.0f;
inline constexpr float kWalnutRailWidth = 18.0f;

inline juce::Colour colour(juce::uint32 argb) noexcept {
	return juce::Colour(argb);
}

[[nodiscard]] inline juce::Colour colourForPatchSource(PatchSource source) noexcept {
	switch (source) {
	case PatchSource::ENVELOPE_0:
	case PatchSource::ENVELOPE_2:
		return colour(kModEnvOdd);
	case PatchSource::ENVELOPE_1:
	case PatchSource::ENVELOPE_3:
		return colour(kModEnvEven);
	case PatchSource::LFO_GLOBAL_1:
	case PatchSource::LFO_GLOBAL_2:
		return colour(kModLfoGlobal);
	case PatchSource::LFO_LOCAL_1:
	case PatchSource::LFO_LOCAL_2:
		return colour(kModLfoLocal);
	case PatchSource::VELOCITY:
	case PatchSource::NOTE:
	case PatchSource::AFTERTOUCH:
	case PatchSource::X:
	case PatchSource::Y:
		return colour(kModPerfAmber);
	case PatchSource::SIDECHAIN:
	case PatchSource::RANDOM:
		return colour(kModUtilMag);
	case PatchSource::NONE:
	case PatchSource::SOON:
	case PatchSource::NOT_AVAILABLE:
		return colour(kTextMuted);
	}
	return colour(kTextMuted);
}

[[nodiscard]] inline const char* shortLabelForPatchSource(PatchSource source) noexcept {
	switch (source) {
	case PatchSource::LFO_GLOBAL_1:
		return "L1";
	case PatchSource::LFO_GLOBAL_2:
		return "L3";
	case PatchSource::SIDECHAIN:
		return "SC";
	case PatchSource::ENVELOPE_0:
		return "E1";
	case PatchSource::ENVELOPE_1:
		return "E2";
	case PatchSource::ENVELOPE_2:
		return "E3";
	case PatchSource::ENVELOPE_3:
		return "E4";
	case PatchSource::LFO_LOCAL_1:
		return "L2";
	case PatchSource::LFO_LOCAL_2:
		return "L4";
	case PatchSource::X:
		return "X";
	case PatchSource::Y:
		return "Y";
	case PatchSource::AFTERTOUCH:
		return "AT";
	case PatchSource::VELOCITY:
		return "VL";
	case PatchSource::NOTE:
		return "NT";
	case PatchSource::RANDOM:
		return "RN";
	case PatchSource::NONE:
	case PatchSource::SOON:
	case PatchSource::NOT_AVAILABLE:
		return "--";
	}
	return "--";
}

[[nodiscard]] inline const char* pillNameForPatchSource(PatchSource source) noexcept {
	switch (source) {
	case PatchSource::LFO_GLOBAL_1:
		return "LFO1";
	case PatchSource::LFO_GLOBAL_2:
		return "LFO3";
	case PatchSource::SIDECHAIN:
		return "SC";
	case PatchSource::ENVELOPE_0:
		return "ENV1";
	case PatchSource::ENVELOPE_1:
		return "ENV2";
	case PatchSource::ENVELOPE_2:
		return "ENV3";
	case PatchSource::ENVELOPE_3:
		return "ENV4";
	case PatchSource::LFO_LOCAL_1:
		return "LFO2";
	case PatchSource::LFO_LOCAL_2:
		return "LFO4";
	case PatchSource::X:
		return "X";
	case PatchSource::Y:
		return "Y";
	case PatchSource::AFTERTOUCH:
		return "AT";
	case PatchSource::VELOCITY:
		return "VEL";
	case PatchSource::NOTE:
		return "NOTE";
	case PatchSource::RANDOM:
		return "RND";
	case PatchSource::NONE:
	case PatchSource::SOON:
	case PatchSource::NOT_AVAILABLE:
		return "NONE";
	}
	return "NONE";
}

[[nodiscard]] inline juce::Font makeFont(float heightPx, bool bold = false, bool mono = false) {
	auto opts = juce::FontOptions(heightPx, bold ? juce::Font::bold : juce::Font::plain);
	if (mono) {
		opts = opts.withName(juce::Font::getDefaultMonospacedFontName());
	}
	return juce::Font(opts);
}

inline void drawSilkscreenModuleBox(juce::Graphics& g, juce::Rectangle<float> bounds,
                                    const juce::String& title = {},
                                    juce::Colour accentColour = colour(kSilkBracket)) {
	if (bounds.getWidth() < 4.0f || bounds.getHeight() < 4.0f) {
		return;
	}
	const auto r = bounds.reduced(0.5f);
	g.setColour(colour(kBgWell));
	g.fillRoundedRectangle(r, kCornerRadiusBox);

	g.setColour(colour(kSilkLine));
	g.drawRoundedRectangle(r, kCornerRadiusBox, kStrokeThin);

	// Crisp Deluge hardware corner brackets (top-left and bottom-right)
	constexpr float kArm = 7.0f;
	g.setColour(accentColour);
	g.drawLine(r.getX(), r.getY(), r.getX() + kArm, r.getY(), kStrokeBracket);
	g.drawLine(r.getX(), r.getY(), r.getX(), r.getY() + kArm, kStrokeBracket);
	g.drawLine(r.getRight() - kArm, r.getBottom(), r.getRight(), r.getBottom(), kStrokeBracket);
	g.drawLine(r.getRight(), r.getBottom() - kArm, r.getRight(), r.getBottom(), kStrokeBracket);

	if (title.isNotEmpty()) {
		auto titleRect = r.withHeight(16.0f).reduced(8.0f, 1.0f);
		g.setColour(colour(kTextSecondary));
		g.setFont(makeFont(10.0f, true));
		g.drawText(title.toUpperCase(), titleRect, juce::Justification::centredLeft, true);
		g.setColour(colour(kSilkSubtle));
		g.drawLine(r.getX() + 6.0f, r.getY() + 17.0f, r.getRight() - 6.0f, r.getY() + 17.0f, kStrokeThin);
	}
}

inline void drawSignalFlowArrow(juce::Graphics& g, juce::Point<float> from, juce::Point<float> to,
                                juce::Colour col = colour(kSilkBracket)) {
	g.setColour(col);
	g.drawLine(from.x, from.y, to.x, to.y, 1.4f);
	const float dx = to.x - from.x;
	const float dy = to.y - from.y;
	const float len = std::hypot(dx, dy);
	if (len < 1.0f) {
		return;
	}
	const float ux = dx / len;
	const float uy = dy / len;
	const float px = -uy;
	const float py = ux;
	constexpr float kHead = 5.0f;
	constexpr float kHalfW = 3.2f;
	juce::Path head;
	head.startNewSubPath(to.x, to.y);
	head.lineTo(to.x - ux * kHead + px * kHalfW, to.y - uy * kHead + py * kHalfW);
	head.lineTo(to.x - ux * kHead - px * kHalfW, to.y - uy * kHead - py * kHalfW);
	head.closeSubPath();
	g.fillPath(head);
}

inline void drawWalnutSideRails(juce::Graphics& g, juce::Rectangle<float> bounds,
                                float railWidth = kWalnutRailWidth) {
	if (bounds.getWidth() <= railWidth * 2.0f + 8.0f || bounds.getHeight() < 8.0f) {
		return;
	}
	auto drawOneRail = [&](juce::Rectangle<float> rail, bool isLeft) {
		juce::ColourGradient grad(colour(kWalnutMid), rail.getX(), rail.getY(),
		                          colour(kWalnutDark), rail.getRight(), rail.getBottom(), false);
		grad.addColour(0.45, colour(kWalnutLight));
		g.setGradientFill(grad);
		g.fillRect(rail);

		// Procedural vertical woodgrain striations (stack-only, zero heap allocations)
		g.setColour(colour(kWalnutGrain));
		constexpr std::array<float, 5> kOffsets{0.18f, 0.34f, 0.53f, 0.71f, 0.86f};
		for (std::size_t idx = 0; idx < kOffsets.size(); ++idx) {
			const float gx = rail.getX() + rail.getWidth() * kOffsets[idx];
			const float phase = static_cast<float>(idx) * 19.0f;
			const float y0 = rail.getY() + std::fmod(phase, 17.0f);
			const float y1 = rail.getBottom() - std::fmod(phase * 1.3f, 13.0f);
			if (y1 > y0) {
				g.drawLine(gx, y0, gx + ((idx % 2 == 0) ? 0.6f : -0.6f), y1, 1.0f);
			}
		}

		// Inner bevel seam against anodized chassis
		g.setColour(colour(0xff23140Au));
		const float seamX = isLeft ? rail.getRight() - 1.0f : rail.getX();
		g.drawLine(seamX, rail.getY(), seamX, rail.getBottom(), 1.5f);
		g.setColour(colour(0x28F5DF9Du));
		const float hlX = isLeft ? rail.getRight() - 2.0f : rail.getX() + 1.5f;
		g.drawLine(hlX, rail.getY(), hlX, rail.getBottom(), 0.8f);
	};

	drawOneRail(bounds.withWidth(railWidth), true);
	drawOneRail(bounds.withLeft(bounds.getRight() - railWidth), false);
}

} // namespace deluge::vst::ui::Theme
