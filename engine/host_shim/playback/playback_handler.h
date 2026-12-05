#pragma once
#include <cstdint>

enum class RecordingMode {
	OFF,
	NORMAL,
	ARRANGEMENT,
};

class PlaybackHandlerShim {
public:
	uint32_t lastSwungTickActioned{0};
	uint32_t ticksLeftInCountIn{0};
	RecordingMode recording{RecordingMode::OFF};

	bool isCurrentlyRecording() const noexcept { return false; }
	bool isEitherClockActive() const noexcept;
	uint32_t getTimePerInternalTick() const noexcept;
	uint32_t getTimePerInternalTickInverse(bool allowZero = false) const noexcept;
	uint64_t getTimePerInternalTickBig() const noexcept;
	int64_t getCurrentInternalTickCount(uint32_t* timeSinceLastTick = nullptr) const noexcept;
};

inline PlaybackHandlerShim playbackHandler{};
