#pragma once

#include "definitions_cxx.hpp"
#include "host_shim/rt_pool.h"
#include "util/fixedpoint.h"
#include <cstdint>
#include <memory>

class Sound;
class Voice;
class VoiceSample;
class TimeStretcher;
class LiveInputBuffer;
class SampleRecorder;
class StereoSample;
class String;
struct FilePointer;

namespace AudioEngine {

using VoicePool = deluge::vst::FixedObjectPool<Voice>;
using VoicePtr = VoicePool::pointer_type;

inline constexpr bool headphonesPluggedIn = false;
inline constexpr bool micPluggedIn = false;
inline constexpr bool lineInPluggedIn = false;
inline constexpr int32_t* i2sRXBufferPos = nullptr;
inline constexpr bool audioRoutineLocked = false;
inline constexpr bool renderInStereo = true;

bool getRenderInStereo() noexcept;
bool getBypassCulling() noexcept;
void setBypassCulling(bool v) noexcept;
int32_t getCpuDireness() noexcept;
uint32_t getAudioSampleTimer() noexcept;
uint32_t getNextVoiceState() noexcept;
void setMustUpdateReverbParamsBeforeNextRender(bool v) noexcept;
void registerSideChainHit(int32_t strength) noexcept;
uint32_t getTimeLastSideChainHit() noexcept;
int32_t getSizeLastSideChainHit() noexcept;
void feedReverbBackdoorForGrain(int index, q31_t value) noexcept;

void registerSound(Sound* sound);
void unregisterSound(Sound* sound) noexcept;
VoicePtr acquireVoice(Sound& sound);

inline void logAction(char const*) noexcept {}

inline bool allowedToStartVoice() noexcept { return true; }
inline void routineWithClusterLoading(bool = false) noexcept {}
inline void logAudioAction(char const*, const char*, int) noexcept {}
inline VoiceSample* solicitVoiceSample() noexcept { return nullptr; }
inline void voiceSampleUnassigned(VoiceSample*) noexcept {}
inline TimeStretcher* solicitTimeStretcher() noexcept { return nullptr; }
inline void timeStretcherUnassigned(TimeStretcher*) noexcept {}
inline LiveInputBuffer* getOrCreateLiveInputBuffer(OscType, bool) noexcept { return nullptr; }
inline q31_t getInputMonitoringGain(uint32_t) noexcept { return 0; }

} // namespace AudioEngine
