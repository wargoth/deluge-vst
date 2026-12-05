#pragma once
struct PlaybackMode {
	bool willClipContinuePlayingAtEnd(void*) const { return true; }
	int32_t launchEventAtSwungTickCount{0};
};
inline PlaybackMode session{};
inline PlaybackMode* currentPlaybackMode = &session;
