#include "host_shim/model/voice/voice_sample.h"

#include "deluge/processing/engines/audio_engine.h"
#include "host_shim/model/sample/sample.h"
#include "host_shim/model/voice/voice_sample_playback_guide.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace {

inline int64_t positiveModulo(int64_t value, int64_t period) noexcept {
	const int64_t r = value % period;
	return (r < 0) ? (r + period) : r;
}

inline void getActiveBounds(const VoiceSamplePlaybackGuide& guide, LoopType loopingType, bool playingLoopEndActive,
                            int64_t& outLoopStart, int64_t& outActiveEnd) noexcept {
	const bool obeyLoopEnd = playingLoopEndActive && guide.hasLoopEndPoint;
	outActiveEnd = obeyLoopEnd ? guide.loopEndFrame : guide.endFrame;
	outLoopStart = (loopingType != LoopType::NONE) ? guide.loopStartFrame : guide.startFrame;
}

inline bool isPastBoundary(int64_t frame, int64_t boundary, int32_t dir) noexcept {
	return (frame - boundary) * static_cast<int64_t>(dir) >= 0;
}

inline int64_t wrapOrClampFrameForLookaround(int64_t frame, int64_t wrapStart, int64_t wrapEnd, int32_t dir,
                                             bool looping, bool wrapLookbehind, bool& outValid) noexcept {
	if (!looping) {
		// Unlooped: outside [start, end) in playback direction pads with 0.
		if ((frame - wrapStart) * static_cast<int64_t>(dir) < 0 || isPastBoundary(frame, wrapEnd, dir)) {
			outValid = false;
			return 0;
		}
		outValid = true;
		return frame;
	}

	const int64_t loopLen = (wrapEnd - wrapStart) * static_cast<int64_t>(dir);
	if (loopLen <= 0) {
		outValid = false;
		return 0;
	}
	const int64_t offsetFromWrapStart = (frame - wrapStart) * static_cast<int64_t>(dir);
	if (offsetFromWrapStart < 0 && !wrapLookbehind) {
		outValid = false;
		return 0;
	}
	outValid = true;
	return wrapStart + positiveModulo(offsetFromWrapStart, loopLen) * static_cast<int64_t>(dir);
}

inline void readPcm16Tap(const Sample& sample, int64_t frame, int32_t numChannels, int16_t& outL,
                         int16_t& outR) noexcept {
	if (frame < 0 || static_cast<uint64_t>(frame) >= static_cast<uint64_t>(sample.lengthInSamples)) {
		outL = 0;
		outR = 0;
		return;
	}
	const int32_t stride = (sample.numChannels == 2) ? 2 : 1;
	const std::size_t idx = static_cast<std::size_t>(frame) * static_cast<std::size_t>(stride);
	outL = static_cast<int16_t>(sample.interleavedPcm[idx] >> 16);
	outR = (numChannels == 2 && stride == 2) ? static_cast<int16_t>(sample.interleavedPcm[idx + 1] >> 16) : 0;
}

inline void primeInterpolator(deluge::dsp::Interpolator& interp, const Sample& sample,
                              const VoiceSamplePlaybackGuide& guide, int64_t frameK, bool looping,
                              bool playingLoopEndActive, bool wrapLookbehind = false) noexcept {
	interp.buffer_l.fill(0);
	interp.buffer_r.fill(0);

	const int32_t numChannels = (sample.numChannels == 2) ? 2 : 1;
	const int32_t dir = guide.playDirection;

	int64_t wrapStart = guide.startFrame;
	int64_t wrapEnd = guide.endFrame;
	if (looping) {
		getActiveBounds(guide, LoopType::LOW_LEVEL, playingLoopEndActive, wrapStart, wrapEnd);
		// Before reaching loopStartFrame on initial play, wrap within [startFrame, wrapEnd).
		if ((frameK - wrapStart) * static_cast<int64_t>(dir) < 0) {
			wrapStart = guide.startFrame;
			wrapLookbehind = false;
		}
	}

	const auto sampleAt = [&](int64_t f, int16_t& l, int16_t& r) noexcept {
		bool valid = false;
		const int64_t resolved =
		    wrapOrClampFrameForLookaround(f, wrapStart, wrapEnd, dir, looping, wrapLookbehind, valid);
		if (!valid) {
			l = 0;
			r = 0;
			return;
		}
		readPcm16Tap(sample, resolved, numChannels, l, r);
	};

	sampleAt(frameK, interp.buffer_l[8], interp.buffer_r[8]);
	for (int32_t j = 1; j <= 8; ++j) {
		sampleAt(frameK + static_cast<int64_t>(j) * dir, interp.buffer_l[8 - j], interp.buffer_r[8 - j]);
	}
	for (int32_t j = 1; j <= 7; ++j) {
		sampleAt(frameK - static_cast<int64_t>(j) * dir, interp.buffer_l[8 + j], interp.buffer_r[8 + j]);
	}
}

inline void primeInterpolatorLinear(deluge::dsp::Interpolator& interp, const Sample& sample,
                                    const VoiceSamplePlaybackGuide& guide, int64_t frameK, bool looping,
                                    bool playingLoopEndActive, bool wrapLookbehind = false) noexcept {
	const int32_t numChannels = (sample.numChannels == 2) ? 2 : 1;
	const int32_t dir = guide.playDirection;
	int64_t wrapStart = guide.startFrame;
	int64_t wrapEnd = guide.endFrame;
	if (looping) {
		getActiveBounds(guide, LoopType::LOW_LEVEL, playingLoopEndActive, wrapStart, wrapEnd);
		if ((frameK - wrapStart) * static_cast<int64_t>(dir) < 0) {
			wrapStart = guide.startFrame;
			wrapLookbehind = false;
		}
	}

	const auto sampleAt = [&](int64_t f, int16_t& l, int16_t& r) noexcept {
		bool valid = false;
		const int64_t resolved =
		    wrapOrClampFrameForLookaround(f, wrapStart, wrapEnd, dir, looping, wrapLookbehind, valid);
		if (!valid) {
			l = 0;
			r = 0;
			return;
		}
		readPcm16Tap(sample, resolved, numChannels, l, r);
	};

	sampleAt(frameK, interp.buffer_l[1], interp.buffer_r[1]);
	sampleAt(frameK + dir, interp.buffer_l[0], interp.buffer_r[0]);
}

inline int64_t advanceFrameWrapped(int64_t frame, int64_t steps, int64_t loopStart, int64_t activeEnd,
                                   int32_t dir, bool looping, bool& outStopped) noexcept {
	outStopped = false;
	const int64_t next = frame + steps * static_cast<int64_t>(dir);
	if (!isPastBoundary(next, activeEnd, dir)) {
		return next;
	}
	if (!looping) {
		outStopped = true;
		return activeEnd;
	}
	const int64_t loopLen = (activeEnd - loopStart) * static_cast<int64_t>(dir);
	if (loopLen <= 0) {
		outStopped = true;
		return activeEnd;
	}
	const int64_t overshoot = (next - activeEnd) * static_cast<int64_t>(dir);
	return loopStart + positiveModulo(overshoot, loopLen) * static_cast<int64_t>(dir);
}

} // namespace

void VoiceSample::noteOn(VoiceSamplePlaybackGuide* guide, uint32_t samplesLate, uint32_t /*priorityRating*/) {
	doneFirstRenderYet = false;
	pendingSamplesLate = samplesLate;
	currentFramePos = (guide != nullptr) ? guide->startFrame : 0;
	oscPos = 0;
	playingLoopEndActive = (guide != nullptr && guide->hasLoopEndPoint && !guide->noteOffReceived);
	lastRenderUsedLinear = false;
	lastRenderWasResampled = false;
	lastRenderLooping = false;
	interpolatorNeedsReprime = false;
	interpolator_ = {};
}

bool VoiceSample::setupClusersForInitialPlay(VoiceSamplePlaybackGuide* guide, Sample* sample, int32_t byteOvershoot,
                                              bool justLooped, int32_t /*priorityRating*/) {
	if (guide == nullptr || sample == nullptr || sample->unplayable || sample->lengthInSamples == 0
	    || sample->interleavedPcm.empty()) {
		return false;
	}

	const int32_t dir = guide->playDirection;
	const int32_t bytesPerSample = std::max<int32_t>(1, sample->numChannels * sample->byteDepth);
	const int64_t frameOvershoot = static_cast<int64_t>(byteOvershoot) / bytesPerSample;

	currentFramePos = (justLooped ? guide->loopStartFrame : guide->startFrame) + frameOvershoot * dir;
	oscPos = 0;
	playingLoopEndActive = (guide->hasLoopEndPoint && !guide->noteOffReceived);

	if (isPastBoundary(currentFramePos, guide->endFrame, dir)
	    || (currentFramePos - guide->startFrame) * static_cast<int64_t>(dir) < 0) {
		return false;
	}

	const bool looping = playingLoopEndActive;
	primeInterpolator(interpolator_, *sample, *guide, currentFramePos, looping, playingLoopEndActive);
	return true;
}

void VoiceSample::beenUnassigned(bool /*wontBeUsedAgain*/) {
	pendingSamplesLate = 0;
	doneFirstRenderYet = false;
	currentFramePos = 0;
	oscPos = 0;
	playingLoopEndActive = false;
	lastRenderUsedLinear = false;
	lastRenderWasResampled = false;
	lastRenderLooping = false;
	interpolatorNeedsReprime = false;
	for (auto*& c : clusters) {
		c = nullptr;
	}
}

bool VoiceSample::noteOffWhenLoopEndPointExists(Voice* /*voice*/, VoiceSamplePlaybackGuide* guide) {
	playingLoopEndActive = false;
	interpolatorNeedsReprime = true;
	if (guide == nullptr) {
		return false;
	}
	return !isPastBoundary(currentFramePos, guide->endFrame, guide->playDirection);
}

bool VoiceSample::sampleZoneChanged(VoiceSamplePlaybackGuide* guide, Sample* sample, bool /*reversed*/,
                                    MarkerType /*markerType*/, LoopType loopingType, uint32_t /*priorityRating*/) {
	if (guide == nullptr || sample == nullptr || sample->unplayable) {
		return false;
	}
	playingLoopEndActive = (guide->hasLoopEndPoint && !guide->noteOffReceived);
	const int64_t activeEnd = playingLoopEndActive ? guide->loopEndFrame : guide->endFrame;
	if (isPastBoundary(currentFramePos, activeEnd, guide->playDirection)) {
		if (loopingType == LoopType::NONE) {
			return false;
		}
		bool stopped = false;
		currentFramePos = advanceFrameWrapped(currentFramePos, 0, guide->loopStartFrame, activeEnd,
		                                      guide->playDirection, true, stopped);
		if (stopped) {
			return false;
		}
	}
	primeInterpolator(interpolator_, *sample, *guide, currentFramePos, loopingType != LoopType::NONE,
	                  playingLoopEndActive);
	return true;
}

LateStartAttemptStatus VoiceSample::attemptLateSampleStart(VoiceSamplePlaybackGuide* guide, Sample* sample,
                                                           int32_t rawSamplesSinceStart, int32_t /*numSamples*/,
                                                           LoopType loopingType) {
	if (guide == nullptr || sample == nullptr || sample->unplayable || sample->lengthInSamples == 0
	    || sample->interleavedPcm.empty()) {
		return LateStartAttemptStatus::FAILURE;
	}

	const int32_t dir = guide->playDirection;
	const bool hasLoopEnd = (guide->hasLoopEndPoint && !guide->noteOffReceived);
	playingLoopEndActive = hasLoopEnd;
	const bool looping = (hasLoopEnd || loopingType != LoopType::NONE);
	const int64_t loopStart = looping ? guide->loopStartFrame : guide->startFrame;
	const int64_t activeEnd = hasLoopEnd ? guide->loopEndFrame : guide->endFrame;

	int64_t nextFrame = guide->startFrame + static_cast<int64_t>(rawSamplesSinceStart) * dir;
	if (isPastBoundary(nextFrame, activeEnd, dir)) {
		if (!looping) {
			return LateStartAttemptStatus::FAILURE;
		}
		const int64_t loopLen = (activeEnd - loopStart) * static_cast<int64_t>(dir);
		if (loopLen <= 0) {
			return LateStartAttemptStatus::FAILURE;
		}
		const int64_t overshoot = (nextFrame - activeEnd) * static_cast<int64_t>(dir);
		nextFrame = loopStart + positiveModulo(overshoot, loopLen) * static_cast<int64_t>(dir);
	}

	currentFramePos = nextFrame;
	oscPos = 0;
	pendingSamplesLate = 0;
	primeInterpolator(interpolator_, *sample, *guide, currentFramePos, looping, playingLoopEndActive);
	return LateStartAttemptStatus::SUCCESS;
}

bool VoiceSample::possiblySetUpCache(SampleControls* /*sampleControls*/, VoiceSamplePlaybackGuide* /*guide*/,
                                     int32_t /*phaseIncrement*/, uint32_t /*timeStretchRatio*/,
                                     uint32_t /*priorityRating*/, LoopType /*loopingType*/) {
	// In-memory Sample buffers are already contiguous in RAM; proceed directly with uncached rendering.
	return true;
}

void VoiceSample::stopUsingCache(VoiceSamplePlaybackGuide* guide, Sample* sample, uint32_t /*priorityRating*/,
                                 bool loopingAtLowLevel) {
	if (guide != nullptr && sample != nullptr && !sample->unplayable) {
		playingLoopEndActive = (guide->hasLoopEndPoint && !guide->noteOffReceived);
		if (lastRenderUsedLinear) {
			primeInterpolatorLinear(interpolator_, *sample, *guide, currentFramePos, loopingAtLowLevel,
			                        playingLoopEndActive, loopingAtLowLevel);
		}
		else {
			primeInterpolator(interpolator_, *sample, *guide, currentFramePos, loopingAtLowLevel,
			                  playingLoopEndActive, loopingAtLowLevel);
		}
	}
	interpolatorNeedsReprime = true;
}

int32_t VoiceSample::getPlayByteLowLevel(Sample* sample, VoiceSamplePlaybackGuide* /*guide*/) const {
	if (sample == nullptr) {
		return 0;
	}
	const int64_t bytesPerSample =
	    static_cast<int64_t>(sample->numChannels) * static_cast<int64_t>(sample->byteDepth);
	const int64_t bytePos = static_cast<int64_t>(sample->audioDataStartPosBytes)
	                        + std::max<int64_t>(0, currentFramePos) * bytesPerSample;
	return static_cast<int32_t>(bytePos);
}

bool VoiceSample::render(VoiceSamplePlaybackGuide* guide, int32_t* __restrict__ outputBuffer, int32_t numSamples,
                         Sample* sample, int32_t sampleSourceNumChannels, LoopType loopingType,
                         uint32_t phaseIncrement, uint32_t /*timeStretchRatio*/, int32_t amplitude,
                         int32_t amplitudeIncrement, int32_t interpolationBufferSize,
                         InterpolationMode /*desiredInterpolationMode*/, uint32_t /*priorityRating*/) {
	if (guide == nullptr || outputBuffer == nullptr || sample == nullptr || sample->unplayable
	    || sample->lengthInSamples == 0 || sample->interleavedPcm.empty() || numSamples <= 0) {
		return false;
	}

	const bool isFirstRender = !doneFirstRenderYet;
	doneFirstRenderYet = true;

	const int32_t numChannels = (sampleSourceNumChannels == 2 && sample->numChannels == 2) ? 2 : 1;
	const int32_t numChannelsInOutputBuffer = (numChannels == 2 && AudioEngine::getRenderInStereo()) ? 2 : 1;
	const int32_t dir = guide->playDirection;
	const bool looping = (loopingType != LoopType::NONE);

	int64_t loopStart = guide->startFrame;
	int64_t activeEnd = guide->endFrame;
	getActiveBounds(*guide, loopingType, playingLoopEndActive, loopStart, activeEnd);

	// Exact DelugeFirmware amplitude shifts (voice_sample.cpp:602-611).
	amplitude <<= 3;
	amplitudeIncrement <<= 3;

	int32_t* __restrict__ outPos = outputBuffer;

	// Native path (1:1 sample rate, zero pitch shift).
	if (phaseIncrement == static_cast<uint32_t>(kMaxSampleValue)) {
		if (!isFirstRender && lastRenderWasResampled) {
			currentFramePos += dir;
			oscPos = 0;
		}
		lastRenderWasResampled = false;

		const int32_t* __restrict__ pcm = sample->interleavedPcm.data();
		const int64_t totalFrames = static_cast<int64_t>(sample->lengthInSamples);
		const int32_t sampleStride = (sample->numChannels == 2) ? 2 : 1;

		for (int32_t i = 0; i < numSamples; ++i) {
			if (isPastBoundary(currentFramePos, activeEnd, dir)) {
				if (!looping) {
					return false;
				}
				bool stopped = false;
				currentFramePos = advanceFrameWrapped(currentFramePos, 0, loopStart, activeEnd, dir, true, stopped);
				if (stopped) {
					return false;
				}
			}

			int32_t sampleL = 0;
			int32_t sampleR = 0;
			if (currentFramePos >= 0 && currentFramePos < totalFrames) {
				const std::size_t idx =
				    static_cast<std::size_t>(currentFramePos) * static_cast<std::size_t>(sampleStride);
				sampleL = pcm[idx];
				if (numChannels == 2 && sampleStride == 2) {
					sampleR = pcm[idx + 1];
					if (numChannelsInOutputBuffer == 1) {
						sampleL = (sampleL >> 1) + (sampleR >> 1);
					}
				}
			}

			amplitude += amplitudeIncrement;
			*outPos = multiply_accumulate_32x32_rshift32_rounded(*outPos, sampleL, amplitude);
			++outPos;
			if (numChannelsInOutputBuffer == 2) {
				*outPos = multiply_accumulate_32x32_rshift32_rounded(*outPos, sampleR, amplitude);
				++outPos;
			}

			currentFramePos += dir;
		}
		if (!looping && isPastBoundary(currentFramePos, activeEnd, dir)) {
			return false;
		}
		if (looping && isPastBoundary(currentFramePos, activeEnd, dir)) {
			bool stopped = false;
			currentFramePos = advanceFrameWrapped(currentFramePos, 0, loopStart, activeEnd, dir, true, stopped);
			if (stopped) {
				return false;
			}
		}
		return true;
	}

	// Resampled path (Q30 interpolator output -> additional << 1 shift, matching DelugeFirmware voice_sample.cpp:607-608).
	amplitude <<= 1;
	amplitudeIncrement <<= 1;

	const bool useLinear = (interpolationBufferSize <= 2);
	const int32_t whichKernel = useLinear ? 0 : getWhichKernel(phaseIncrement);

	if (isPastBoundary(currentFramePos, activeEnd, dir)) {
		if (!looping) {
			return false;
		}
		bool stopped = false;
		currentFramePos = advanceFrameWrapped(currentFramePos, 0, loopStart, activeEnd, dir, true, stopped);
		if (stopped) {
			return false;
		}
	}

	const bool enteringResampledMode = (isFirstRender || !lastRenderWasResampled);
	if (enteringResampledMode) {
		oscPos = 0;
	}
	if (enteringResampledMode || interpolatorNeedsReprime || lastRenderUsedLinear != useLinear
	    || lastRenderLooping != looping) {
		if (useLinear) {
			primeInterpolatorLinear(interpolator_, *sample, *guide, currentFramePos, looping, playingLoopEndActive);
		}
		else {
			primeInterpolator(interpolator_, *sample, *guide, currentFramePos, looping, playingLoopEndActive);
		}
	}
	lastRenderUsedLinear = useLinear;
	lastRenderWasResampled = true;
	lastRenderLooping = looping;
	interpolatorNeedsReprime = false;

	const auto pushLookaheadFrame = [&](int64_t targetFrame) noexcept {
		int16_t tapL = 0;
		int16_t tapR = 0;
		bool valid = false;
		int64_t wrapStart = guide->startFrame;
		if (looping && (targetFrame - loopStart) * static_cast<int64_t>(dir) >= 0) {
			wrapStart = loopStart;
		}
		const int64_t resolved =
		    wrapOrClampFrameForLookaround(targetFrame, wrapStart, activeEnd, dir, looping, false, valid);
		if (valid) {
			readPcm16Tap(*sample, resolved, numChannels, tapL, tapR);
		}
		if (useLinear) {
			interpolator_.buffer_l[1] = interpolator_.buffer_l[0];
			interpolator_.buffer_l[0] = tapL;
			if (numChannels == 2) {
				interpolator_.buffer_r[1] = interpolator_.buffer_r[0];
				interpolator_.buffer_r[0] = tapR;
			}
		}
		else {
			interpolator_.pushL(tapL);
			if (numChannels == 2) {
				interpolator_.pushR(tapR);
			}
		}
	};

	const auto stepPhaseAndAdvance = [&]() noexcept -> bool {
		const uint64_t accumPos = static_cast<uint64_t>(oscPos) + static_cast<uint64_t>(phaseIncrement);
		const uint32_t steps = static_cast<uint32_t>(accumPos >> 24);
		oscPos = static_cast<uint32_t>(accumPos & 0x00FFFFFFu);
		if (steps == 0) {
			return true;
		}
		bool stopped = false;
		const int64_t nextFrame =
		    advanceFrameWrapped(currentFramePos, static_cast<int64_t>(steps), loopStart, activeEnd, dir, looping, stopped);
		if (stopped) {
			return false;
		}
		// Detect whether advancing `steps` crossed the loop boundary so lookahead wraps seamlessly at loopStart.
		const bool crossedBoundary =
		    looping && isPastBoundary(currentFramePos + static_cast<int64_t>(steps) * dir, activeEnd, dir);
		if (!crossedBoundary && !useLinear && steps <= static_cast<uint32_t>(kInterpolationMaxNumSamples)) {
			for (uint32_t s = 1; s <= steps; ++s) {
				const int64_t fCenter = currentFramePos + static_cast<int64_t>(s) * dir;
				pushLookaheadFrame(fCenter + 8LL * dir);
			}
			currentFramePos = nextFrame;
		}
		else if (!crossedBoundary && useLinear && steps <= 2u) {
			for (uint32_t s = 1; s <= steps; ++s) {
				const int64_t fCenter = currentFramePos + static_cast<int64_t>(s) * dir;
				pushLookaheadFrame(fCenter + dir);
			}
			currentFramePos = nextFrame;
		}
		else {
			currentFramePos = nextFrame;
			if (useLinear) {
				primeInterpolatorLinear(interpolator_, *sample, *guide, currentFramePos, looping,
				                        playingLoopEndActive, crossedBoundary);
			}
			else {
				primeInterpolator(interpolator_, *sample, *guide, currentFramePos, looping, playingLoopEndActive,
				                  crossedBoundary);
			}
		}
		return true;
	};

	for (int32_t i = 0; i < numSamples; ++i) {
		if ((!enteringResampledMode || i > 0) && !stepPhaseAndAdvance()) {
			return false;
		}

		const StereoSample sampleRead = useLinear
		                                    ? interpolator_.interpolateLinear(static_cast<std::size_t>(numChannels), oscPos)
		                                    : interpolator_.interpolate(static_cast<std::size_t>(numChannels), whichKernel, oscPos);

		int32_t outL = sampleRead.l;
		const int32_t outR = sampleRead.r;
		if (numChannels == 2 && numChannelsInOutputBuffer == 1) {
			outL = (outL >> 1) + (outR >> 1);
		}

		amplitude += amplitudeIncrement;
		*outPos = multiply_accumulate_32x32_rshift32_rounded(*outPos, outL, amplitude);
		++outPos;
		if (numChannelsInOutputBuffer == 2) {
			*outPos = multiply_accumulate_32x32_rshift32_rounded(*outPos, outR, amplitude);
			++outPos;
		}
	}

	return true;
}
