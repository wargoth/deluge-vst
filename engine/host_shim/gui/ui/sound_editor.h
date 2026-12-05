#pragma once
#include <cstdint>
class MultiRange;
struct SoundEditor {
	int32_t currentMultiRangeIndex{0};
	MultiRange* currentMultiRange{nullptr};
};
inline SoundEditor soundEditor{};
