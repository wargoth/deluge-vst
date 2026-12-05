#pragma once

#ifdef __cplusplus
#include <cstdint>
#else
#include <stdbool.h>
#include <stdint.h>
#endif

#define XTAL_SPEED_MHZ 13.333333333333334
#define ALPHA_OR_BETA_VERSION 0
#define ENABLE_SEQUENTIALITY_TESTS 0

#define CACHE_LINE_SIZE 64
#define SSI_TX_BUFFER_NUM_SAMPLES 128
#define SSI_RX_BUFFER_NUM_SAMPLES 2048
#define NUM_STEREO_INPUT_CHANNELS 1
#define NUM_STEREO_OUTPUT_CHANNELS 1
#define NUM_MONO_INPUT_CHANNELS 2
#define NUM_MONO_OUTPUT_CHANNELS 2

#define OLED_MAIN_WIDTH_PIXELS 128
#define OLED_MAIN_HEIGHT_PIXELS 48
#define OLED_MAIN_TOPMOST_PIXEL 5
#define OLED_HEIGHT_CHARS 4
#define OLED_MAIN_VISIBLE_HEIGHT (OLED_MAIN_HEIGHT_PIXELS - OLED_MAIN_TOPMOST_PIXEL)

#define PLACE_INTERNAL_FRUNK
#define PLACE_SDRAM_BSS
#define PLACE_SDRAM_DATA
#define PLACE_SDRAM_RODATA
#define PLACE_SDRAM_TEXT

#define UNUSED_PARAM(param) (void)(param)
#define UNUSED_VARIABLE(param) (void)(param)

#ifdef __cplusplus
namespace deluge::vst {
void recordNonFatalEngineError(char const* code) noexcept;
}

#define FREEZE_WITH_ERROR(error)                                                                                       \
	do {                                                                                                               \
		::deluge::vst::recordNonFatalEngineError(error);                                                               \
	} while (0)
#else
#define FREEZE_WITH_ERROR(error) ((void)(error))
#endif
