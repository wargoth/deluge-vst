#include "common/ui/seven_seg_display.h"
#include "common/ui/deluge_theme.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>

namespace deluge::vst::ui {

namespace {

// Segment bitmask: bit 0=a, 1=b, 2=c, 3=d, 4=e, 5=f, 6=g
constexpr uint8_t segMaskForChar(char raw) noexcept {
	const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
	switch (ch) {
	case '0':
	case 'O':
		return 0b0111111u;
	case '1':
	case 'I':
		return 0b0000110u;
	case '2':
		return 0b1011011u;
	case '3':
		return 0b1001111u;
	case '4':
		return 0b1100110u;
	case '5':
	case 'S':
		return 0b1101101u;
	case '6':
		return 0b1111101u;
	case '7':
		return 0b0000111u;
	case '8':
		return 0b1111111u;
	case '9':
		return 0b1101111u;
	case 'A':
		return 0b1110111u;
	case 'B':
		return 0b1111100u;
	case 'C':
		return 0b0111001u;
	case 'D':
		return 0b1011110u;
	case 'E':
		return 0b1111001u;
	case 'F':
		return 0b1110001u;
	case 'G':
		return 0b0111101u;
	case 'H':
		return 0b1110110u;
	case 'J':
		return 0b0011110u;
	case 'L':
		return 0b0111000u;
	case 'N':
		return 0b1010100u;
	case 'P':
		return 0b1110011u;
	case 'R':
		return 0b1010000u;
	case 'T':
		return 0b1111000u;
	case 'U':
		return 0b0111110u;
	case 'V':
		return 0b0111110u;
	case 'Y':
		return 0b1101110u;
	case '-':
		return 0b1000000u;
	case '_':
		return 0b0001000u;
	default:
		return 0u;
	}
}

void drawChamferedHSeg(juce::Graphics& g, float x0, float x1, float y, float thick, juce::Colour col) {
	const float ht = thick * 0.5f;
	juce::Path p;
	p.startNewSubPath(x0, y);
	p.lineTo(x0 + ht, y - ht);
	p.lineTo(x1 - ht, y - ht);
	p.lineTo(x1, y);
	p.lineTo(x1 - ht, y + ht);
	p.lineTo(x0 + ht, y + ht);
	p.closeSubPath();
	g.setColour(col);
	g.fillPath(p);
}

void drawChamferedVSeg(juce::Graphics& g, float x, float y0, float y1, float thick, juce::Colour col) {
	const float ht = thick * 0.5f;
	juce::Path p;
	p.startNewSubPath(x, y0);
	p.lineTo(x + ht, y0 + ht);
	p.lineTo(x + ht, y1 - ht);
	p.lineTo(x, y1);
	p.lineTo(x - ht, y1 - ht);
	p.lineTo(x - ht, y0 + ht);
	p.closeSubPath();
	g.setColour(col);
	g.fillPath(p);
}

} // namespace

SevenSegDisplay::SevenSegDisplay(int numDigits) : numDigits_(std::clamp(numDigits, 1, 8)) {}

void SevenSegDisplay::setText(const juce::String& text) {
	if (text_ != text) {
		text_ = text;
		repaint();
	}
}

void SevenSegDisplay::setNumDigits(int numDigits) {
	const int clamped = std::clamp(numDigits, 1, 8);
	if (numDigits_ != clamped) {
		numDigits_ = clamped;
		repaint();
	}
}

void SevenSegDisplay::paint(juce::Graphics& g) {
	const auto outer = getLocalBounds().toFloat().reduced(0.5f);
	g.setColour(Theme::colour(0xff090B0Eu));
	g.fillRoundedRectangle(outer, 4.0f);
	g.setColour(Theme::colour(Theme::kSilkLine));
	g.drawRoundedRectangle(outer, 4.0f, 1.0f);

	const auto glass = outer.reduced(3.0f);
	g.setColour(Theme::colour(Theme::kSevenSegGlass));
	g.fillRoundedRectangle(glass, 3.0f);

	struct Token {
		char ch{' '};
		bool dp{false};
	};
	std::array<Token, 8> tokens{};
	int tokCount = 0;

	const auto utf8 = text_.toRawUTF8();
	for (int i = 0; utf8[i] != '\0'; ++i) {
		const char ch = utf8[i];
		if (ch == '.' && tokCount > 0) {
			tokens[static_cast<std::size_t>(tokCount - 1)].dp = true;
		}
		else if (tokCount < 8) {
			tokens[static_cast<std::size_t>(tokCount++)] = Token{ch, false};
		}
		else {
			for (int k = 0; k < 7; ++k) {
				tokens[static_cast<std::size_t>(k)] = tokens[static_cast<std::size_t>(k + 1)];
			}
			tokens[7] = Token{ch, false};
		}
	}

	std::array<Token, 8> display{};
	const int startOffset = std::max(0, numDigits_ - tokCount);
	const int srcOffset = std::max(0, tokCount - numDigits_);
	const int copyCount = std::min(numDigits_, tokCount);
	for (int i = 0; i < copyCount; ++i) {
		display[static_cast<std::size_t>(startOffset + i)] = tokens[static_cast<std::size_t>(srcOffset + i)];
	}

	const auto inner = glass.reduced(4.0f, 3.5f);
	const float cellW = inner.getWidth() / static_cast<float>(numDigits_);
	const float segThick = std::clamp(std::min(cellW * 0.14f, inner.getHeight() * 0.12f), 2.0f, 5.0f);
	const juce::Colour litCol = Theme::colour(Theme::kSevenSegLit);
	const juce::Colour dimCol = Theme::colour(Theme::kSevenSegDim);

	for (int idx = 0; idx < numDigits_; ++idx) {
		const auto& tok = display[static_cast<std::size_t>(idx)];
		const uint8_t mask = segMaskForChar(tok.ch);
		const float cx0 = inner.getX() + static_cast<float>(idx) * cellW;
		const float dx0 = cx0 + segThick * 0.8f;
		const float dx1 = cx0 + cellW - segThick * 1.45f;
		const float dy0 = inner.getY() + segThick * 0.6f;
		const float dy1 = inner.getBottom() - segThick * 0.6f;
		const float dym = 0.5f * (dy0 + dy1);
		if (dx1 <= dx0 + 2.0f || dy1 <= dy0 + 4.0f) {
			continue;
		}

		const float inset = segThick * 0.45f;
		drawChamferedHSeg(g, dx0 + inset, dx1 - inset, dy0, segThick, (mask & 0x01u) ? litCol : dimCol);      // a
		drawChamferedVSeg(g, dx1, dy0 + inset, dym - inset, segThick, (mask & 0x02u) ? litCol : dimCol);      // b
		drawChamferedVSeg(g, dx1, dym + inset, dy1 - inset, segThick, (mask & 0x04u) ? litCol : dimCol);      // c
		drawChamferedHSeg(g, dx0 + inset, dx1 - inset, dy1, segThick, (mask & 0x08u) ? litCol : dimCol);      // d
		drawChamferedVSeg(g, dx0, dym + inset, dy1 - inset, segThick, (mask & 0x10u) ? litCol : dimCol);      // e
		drawChamferedVSeg(g, dx0, dy0 + inset, dym - inset, segThick, (mask & 0x20u) ? litCol : dimCol);      // f
		drawChamferedHSeg(g, dx0 + inset, dx1 - inset, dym, segThick, (mask & 0x40u) ? litCol : dimCol);      // g

		const float dpR = std::max(1.3f, segThick * 0.55f);
		const float dpX = std::min(cx0 + cellW - dpR - 1.0f, dx1 + segThick * 0.9f);
		const float dpY = dy1 - dpR * 0.3f;
		g.setColour(tok.dp ? litCol : dimCol);
		g.fillEllipse(dpX - dpR, dpY - dpR, dpR * 2.0f, dpR * 2.0f);
	}
}

} // namespace deluge::vst::ui
