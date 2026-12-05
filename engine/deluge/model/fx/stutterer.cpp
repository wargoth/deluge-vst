/*
 * Copyright © 2016-2024 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/fx/stutterer.h"
#include "dsp/stereo_sample.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"

namespace params = deluge::modulation::params;

// Global stutterer eliminated; each EngineContext owns its own Stutterer instance.

void Stutterer::initParams(ParamManager* paramManager) {
	paramManager->getUnpatchedParamSet()->params[params::UNPATCHED_STUTTER_RATE].setCurrentValueBasicForSetup(0);
}

int32_t Stutterer::getStutterRate(ParamManager* paramManager, int32_t magnitude, uint32_t timePerTickInverse) {
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	int32_t paramValue = unpatchedParams->getValue(params::UNPATCHED_STUTTER_RATE);

	// Quantized Stutter diff
	// Convert to knobPos (range -64 to 64) for easy operation.
	// Note: quantizedReferenceKnobPos_ tracks the pre-stutter knob position internally so
	// ParamManager / APVTS stutter_rate is never clobbered while stuttering.
	int32_t knobPos = unpatchedParams->paramValueToKnobPos(paramValue, nullptr);
	knobPos = (knobPos - quantizedReferenceKnobPos_) + lastQuantizedKnobDiff;
	// Avoid the param to go beyond limits
	if (knobPos < -64) {
		knobPos = -64;
	}
	else if (knobPos > 64) {
		knobPos = 64;
	}
	// Convert back to value range
	paramValue = unpatchedParams->knobPosToParamValue(knobPos, nullptr);

	int32_t rate =
	    getFinalParameterValueExp(paramNeutralValues[params::GLOBAL_DELAY_RATE], cableToExpParamShortcut(paramValue));

	if (sync != 0) {
		rate = multiply_32x32_rshift32(rate, timePerTickInverse);

		// Limit to the biggest number we can store...
		int32_t lShiftAmount = sync + 6 - magnitude;
		int32_t limit = 2147483647 >> lShiftAmount;
		rate = std::min(rate, limit);
		rate <<= lShiftAmount;
	}
	return rate;
}

Error Stutterer::beginStutter(void* source, ParamManagerForTimeline* paramManager, StutterConfig sc, int32_t magnitude,
                              uint32_t timePerTickInverse) {
	stutterConfig = sc;
	currentReverse = stutterConfig.reversed;
	if (stutterConfig.quantized) {
		UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
		int32_t paramValue = unpatchedParams->getValue(params::UNPATCHED_STUTTER_RATE);
		int32_t knobPos = unpatchedParams->paramValueToKnobPos(paramValue, nullptr);
		quantizedReferenceKnobPos_ = knobPos;
		if (knobPos < -39) {
			knobPos = -16; // 4ths
		}
		else if (knobPos < -14) {
			knobPos = -8; // 8ths
		}
		else if (knobPos < 14) {
			knobPos = 0; // 16ths
		}
		else if (knobPos < 39) {
			knobPos = 8; // 32nds
		}
		else {
			knobPos = 16; // 64ths
		}
		lastQuantizedKnobDiff = knobPos;
	}
	else {
		quantizedReferenceKnobPos_ = 0;
		lastQuantizedKnobDiff = 0;
	}

	// You'd think I should apply "false" here, to make it not add extra space to the buffer, but somehow this seems to
	// sound as good if not better (in terms of ticking / crackling)...
	Error error = buffer.init(getStutterRate(paramManager, magnitude, timePerTickInverse), 0, true);
	if (error == Error::NONE) {
		status = Status::RECORDING;
		sizeLeftUntilRecordFinished = buffer.size();
		stutterSource = source;
	}
	return error;
}
void Stutterer::processStutter(std::span<StereoSample> audio, ParamManager* paramManager, int32_t magnitude,
                               uint32_t timePerTickInverse) {
	int32_t rate = getStutterRate(paramManager, magnitude, timePerTickInverse);

	buffer.setupForRender(rate);

	if (status == Status::RECORDING) {
		for (StereoSample sample : audio) {
			int32_t strength1;
			int32_t strength2;

			if (buffer.isNative()) {
				buffer.clearAndMoveOn();
				sizeLeftUntilRecordFinished--;
			}
			else {
				strength2 = buffer.advance([&] {
					buffer.clearAndMoveOn();
					sizeLeftUntilRecordFinished--;
				});
				strength1 = 65536 - strength2;
			}

			buffer.write(sample, strength1, strength2);
		}

		if (sizeLeftUntilRecordFinished < 0) {
			if (currentReverse) {
				buffer.setCurrent(buffer.end() - 1);
			}
			else {
				buffer.setCurrent(buffer.begin());
			}
			status = Status::PLAYING;
		}
	}
	else { // PLAYING
		for (StereoSample& sample : audio) {
			int32_t strength1;
			int32_t strength2;

			if (buffer.isNative()) {
				if (currentReverse) {
					buffer.moveBack(); // move backward in the buffer
				}
				else {
					buffer.moveOn(); // move forward in the buffer
				}
				sample.l = buffer.current().l;
				sample.r = buffer.current().r;
			}
			else {
				if (currentReverse) {
					strength2 = buffer.retreat([&] { buffer.moveBack(); });
				}
				else {
					strength2 = buffer.advance([&] { buffer.moveOn(); });
				}

				strength1 = 65536 - strength2;

				// Both cursor directions return a fraction toward the next sample.
				StereoSample* nextPos = &buffer.current() + 1;
				if (nextPos == buffer.end()) {
					nextPos = buffer.begin();
				}
				StereoSample& fromDelay1 = buffer.current();
				StereoSample& fromDelay2 = *nextPos;
				sample.l = (multiply_32x32_rshift32(fromDelay1.l, strength1 << 14)
				            + multiply_32x32_rshift32(fromDelay2.l, strength2 << 14))
				           << 2;
				sample.r = (multiply_32x32_rshift32(fromDelay1.r, strength1 << 14)
				            + multiply_32x32_rshift32(fromDelay2.r, strength2 << 14))
				           << 2;
			}

			// If ping-pong is active and we're at the start or end of the buffer, reverse the direction
			if (stutterConfig.pingPong
			    && ((currentReverse && &buffer.current() == buffer.begin())
			        || (!currentReverse && &buffer.current() == buffer.end() - 1))) {
				currentReverse = !currentReverse;
			}
		}
	}
}

// paramManager is optional - preserved for API compatibility (stutter_rate is never clobbered)
void Stutterer::endStutter(ParamManagerForTimeline* /*paramManager*/) {
	buffer.discard();
	status = Status::OFF;

	// Reset temporary and diff values for Quantized stutter
	quantizedReferenceKnobPos_ = 0;
	lastQuantizedKnobDiff = 0;
	stutterSource = nullptr;
}
