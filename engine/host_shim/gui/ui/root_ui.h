#pragma once
class RootUI {};
inline RootUI* getRootUI() { return nullptr; }
inline bool isUIModeWithinRange(const uint32_t*) { return false; }
inline void enterUIMode(uint32_t) {}
inline void exitUIMode(uint32_t) {}
inline constexpr uint32_t UI_MODE_LOADING_BUT_ABORT_IF_SELECT_ENCODER_TURNED = 1;
inline constexpr uint32_t UI_MODE_CLIP_PRESSED_IN_SONG_VIEW = 2;
inline constexpr uint32_t UI_MODE_HOLDING_ARRANGEMENT_ROW = 3;
inline constexpr uint32_t UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION = 4;
inline constexpr uint32_t UI_MODE_AUDITIONING = 5;
inline constexpr uint32_t UI_MODE_STUTTERING = 6;
inline constexpr uint32_t UI_MODE_MACRO_SETTING_UP = 7;
inline constexpr uint32_t currentUIMode = 0;
inline bool isUIModeActive(uint32_t) noexcept { return false; }
