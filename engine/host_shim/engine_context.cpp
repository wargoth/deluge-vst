#include "host_shim/engine_context.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/EngineMkI.h"
#include "dsp/dx/dx7note.h"
#include "dsp/dx/env.h"
#include "dsp/dx/math_lut.h"
#include "dsp/dx/pitchenv.h"
#include "gui/l10n/l10n.h"
#include "model/voice/voice.h"
#include "model/voice/voice_sample.h"
#include "modulation/params/param_manager.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound.h"
#include "util/functions.h"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>

namespace deluge::vst {

template <typename T>
void FixedObjectPool<T>::AlignedDeleter::operator()(std::byte* p) const noexcept {
	if (p) {
		::operator delete[](p, std::align_val_t{alignof(T)});
	}
}

template <typename T>
void FixedObjectPool<T>::reserve(std::size_t capacity) {
	clear();
	capacity_ = capacity;
	if (capacity_ == 0) {
		return;
	}
	slots_.reset(new (std::align_val_t{alignof(T)}) std::byte[capacity_ * sizeof(T)]);
	freeStack_.reserve(capacity_);
	for (std::size_t i = capacity_; i > 0; --i) {
		freeStack_.push_back(i - 1);
	}
}

template <typename T>
template <typename... Args>
typename FixedObjectPool<T>::pointer_type FixedObjectPool<T>::acquire(Args&&... args) noexcept(false) {
	if (freeStack_.empty()) {
		return {nullptr, Deleter{this}};
	}
	const std::size_t idx = freeStack_.back();
	freeStack_.pop_back();
	T* obj = new (slots_.get() + idx * sizeof(T)) T(std::forward<Args>(args)...);
	return {obj, Deleter{this}};
}

template <typename T>
template <typename... Args>
gsl::owner<T*> FixedObjectPool<T>::acquireRaw(Args&&... args) noexcept {
	if (freeStack_.empty()) {
		return nullptr;
	}
	const std::size_t idx = freeStack_.back();
	freeStack_.pop_back();
	return new (slots_.get() + idx * sizeof(T)) T(std::forward<Args>(args)...);
}

template <typename T>
void FixedObjectPool<T>::recycle(T* obj) noexcept {
	if (!obj) {
		return;
	}
	obj->~T();
	auto* bytePtr = reinterpret_cast<std::byte*>(obj);
	auto* basePtr = slots_.get();
	if (!basePtr || bytePtr < basePtr) {
		return;
	}
	const std::size_t offset = static_cast<std::size_t>(bytePtr - basePtr);
	const std::size_t idx = offset / sizeof(T);
	if (idx < capacity_ && (offset % sizeof(T)) == 0) {
		freeStack_.push_back(idx);
	}
}

template <typename T>
void FixedObjectPool<T>::clear() noexcept {
	freeStack_.clear();
	if (slots_) {
		::operator delete[](slots_.release(), std::align_val_t{alignof(T)});
	}
	capacity_ = 0;
}

namespace {
thread_local EngineContext* g_activeContext = nullptr;
std::once_flag g_immutableTablesOnce;
} // namespace

void TransportState::setBpm(double newBpm) noexcept {
	bpm = std::clamp(newBpm, 20.0, 999.0);
	const double samplesPerBeat = (sampleRate * 60.0) / bpm;
	// With insideWorldTickMagnitude = 2 (96 internal ticks/beat), matches DelugeFirmware Song::setBPMInner:
	// timePerTimerTick = 110250 / (bpm * 4) = samplesPerBeat / 96.
	// divideByTimePerTimerTick = 2^31 / (1.5 * timePerTimerTick).
	const double ticksPerBeat = 96.0;
	const double samplesPerTick = samplesPerBeat / ticksPerBeat;
	const uint32_t tpit = static_cast<uint32_t>(std::max(1.0, samplesPerTick));
	timePerInternalTick = tpit;
	timePerInternalTickInverse = static_cast<uint32_t>(static_cast<double>(0x80000000ULL) / (1.5 * samplesPerTick));
}

void initImmutableTablesOnce() noexcept {
	std::call_once(g_immutableTablesOnce, []() {
		functionsInit();
		dx_init_lut_data();
		PitchEnv::init(44100.0);
		Env::init_sr(44100.0);
		EngineMkI::initTables();
	});
}

template class FixedObjectPool<Voice>;
template class FixedObjectPool<DxVoice>;
template class FixedObjectPool<VoiceSample>;
template FixedObjectPool<Voice>::pointer_type FixedObjectPool<Voice>::acquire<Sound&>(Sound&);
template gsl::owner<DxVoice*> FixedObjectPool<DxVoice>::acquireRaw<>();
template gsl::owner<VoiceSample*> FixedObjectPool<VoiceSample>::acquireRaw<>();

EngineContext::EngineContext() {
	initImmutableTablesOnce();
	engineModern.neon = false;
	sounds.reserve(16);
	voicePool.reserve(kMaxVoicesPerInstance);
	dxVoicePool.reserve(kMaxDxVoicesPerInstance);
	voiceSamplePool.reserve(kMaxVoiceSamplesPerInstance);
	stutterer.prepare();
	transport.setBpm(120.0);
	zeroGuardLanes();
}

EngineContext::~EngineContext() {
	sounds.clear();
	voicePool.clear();
	dxVoicePool.clear();
	voiceSamplePool.clear();
}

void EngineContext::zeroGuardLanes() noexcept {
	for (auto& row : spareRenderingBuffer) {
		std::memset(&row[SSI_TX_BUFFER_NUM_SAMPLES], 0, 4 * sizeof(int32_t));
	}
	std::memset(&stereoSampleTempBuffer[2 * SSI_TX_BUFFER_NUM_SAMPLES], 0, 8 * sizeof(int32_t));
	std::memset(&oscSyncRenderingBuffer[SSI_TX_BUFFER_NUM_SAMPLES], 0, 4 * sizeof(int32_t));
	std::memset(&soundMemory[SSI_TX_BUFFER_NUM_SAMPLES * 2], 0, 8 * sizeof(q31_t));
}

void pushActiveContext(EngineContext* ctx) noexcept {
	g_activeContext = ctx;
}

void popActiveContext(EngineContext* prev) noexcept {
	g_activeContext = prev;
}

EngineContext* tryGetActiveContext() noexcept {
	return g_activeContext;
}

EngineContext& getActiveContext() {
	if (!g_activeContext) {
		throw std::logic_error("No active deluge::vst::EngineContext on current thread");
	}
	return *g_activeContext;
}

int32_t nextActiveCong() noexcept {
	return getActiveContext().nextCong();
}

ScopedEngineContext::ScopedEngineContext(EngineContext& ctx) noexcept : prev_(g_activeContext) {
	g_activeContext = &ctx;
}

ScopedEngineContext::~ScopedEngineContext() noexcept {
	g_activeContext = prev_;
}

void SongContext::backUpParamManager(void* /*modControllable*/, void* /*clip*/, void* paramManager,
                                     bool shouldStealExpressionParams) noexcept {
	if (backupTarget_ && paramManager) {
		backupTarget_->stealParamCollectionsFrom(static_cast<::ParamManager*>(paramManager),
		                                         shouldStealExpressionParams);
	}
}

void recordNonFatalEngineError(char const* /*code*/) noexcept {
	if (auto* ctx = tryGetActiveContext()) {
		ctx->recordError();
	}
}

} // namespace deluge::vst

bool sdRoutineLock = false;
int16_t zeroMPEValues[kNumExpressionDimensions] = {0, 0, 0};
bool allowSomeUserActionsEvenWhenInCardRoutine = false;
uint32_t picFirmwareVersion = 0;

bool PlaybackHandlerShim::isEitherClockActive() const noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->transport.isPlaying;
	}
	return false;
}

uint32_t PlaybackHandlerShim::getTimePerInternalTick() const noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->transport.timePerInternalTick;
	}
	return 918;
}

uint32_t PlaybackHandlerShim::getTimePerInternalTickInverse(bool /*allowZero*/) const noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->transport.timePerInternalTickInverse;
	}
	return 0x80000000u / 918u;
}

uint64_t PlaybackHandlerShim::getTimePerInternalTickBig() const noexcept {
	return static_cast<uint64_t>(getTimePerInternalTick()) << 32;
}

int64_t PlaybackHandlerShim::getCurrentInternalTickCount(uint32_t* timeSinceLastTick) const noexcept {
	if (timeSinceLastTick) {
		*timeSinceLastTick = 0;
	}
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return static_cast<int64_t>(ctx->transport.ppqPosition * 96.0);
	}
	return 0;
}

namespace deluge::l10n {
Language const* chosenLanguage = nullptr;
std::string_view getView(const Language&, String) {
	return "";
}
std::string_view getView(String) {
	return "";
}
const char* get(const Language&, String) {
	return "";
}
const char* get(String) {
	return "";
}
} // namespace deluge::l10n
