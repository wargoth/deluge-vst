#include "processing/engines/audio_engine.h"
#include "host_shim/engine_context.h"
#include "model/voice/voice.h"
#include "model/voice/voice_sample.h"
#include "processing/sound/sound.h"
#include "util/exceptions.h"

namespace AudioEngine {

bool getRenderInStereo() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->renderInStereo;
	}
	return true;
}

bool getBypassCulling() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->bypassCulling;
	}
	return true;
}

void setBypassCulling(bool v) noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		ctx->bypassCulling = v;
	}
}

int32_t getCpuDireness() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->cpuDireness;
	}
	return 0;
}

uint32_t getAudioSampleTimer() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->audioSampleTimer;
	}
	return 0;
}

uint32_t getNextVoiceState() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->nextVoiceState++;
	}
	return 1;
}

void setMustUpdateReverbParamsBeforeNextRender(bool v) noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		ctx->mustUpdateReverbParamsBeforeNextRender = v;
	}
}

void registerSideChainHit(int32_t strength) noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		ctx->sizeLastSideChainHit = strength;
		ctx->timeLastSideChainHit = ctx->audioSampleTimer;
	}
}

uint32_t getTimeLastSideChainHit() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->timeLastSideChainHit;
	}
	return 0;
}

int32_t getSizeLastSideChainHit() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->sizeLastSideChainHit;
	}
	return 0;
}

void feedReverbBackdoorForGrain(int index, q31_t value) noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		if (index >= 0 && static_cast<size_t>(index) < ctx->reverbMemory.size()) {
			ctx->reverbMemory[static_cast<size_t>(index)] += value;
		}
	}
}

void registerSound(Sound* sound) {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		ctx->sounds.push_back(sound);
	}
}

void unregisterSound(Sound* sound) noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		std::erase(ctx->sounds, sound);
	}
}

VoicePtr acquireVoice(Sound& sound) {
	auto& ctx = deluge::vst::getActiveContext();
	return ctx.voicePool.acquire(sound);
}

VoiceSample* solicitVoiceSample() noexcept {
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		return ctx->voiceSamplePool.acquireRaw();
	}
	return nullptr;
}

void voiceSampleUnassigned(VoiceSample* voiceSample) noexcept {
	if (voiceSample == nullptr) {
		return;
	}
	if (auto* ctx = deluge::vst::tryGetActiveContext()) {
		ctx->voiceSamplePool.recycle(voiceSample);
	}
}

} // namespace AudioEngine
