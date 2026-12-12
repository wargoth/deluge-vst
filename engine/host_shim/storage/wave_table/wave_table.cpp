#include "host_shim/storage/wave_table/wave_table.h"

#include "deluge/dsp/interpolate/interpolate.h"
#include "deluge/processing/render_wave.h"
#include "host_shim/storage/audio/audio_memory_decoder.h"
#include "host_shim/storage/wave_table/fft_portable.h"
#include "util/fixedpoint.h"
#include "util/functions.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace {

constexpr int32_t kNumBitsInWaveIndexScaledInput = 30;
constexpr int32_t kNumBitsInWindowedSincTableSize = 8;
constexpr int32_t kWindowedSincRshiftAmount =
    (32 + kInterpolationMaxNumSamplesMagnitude) - 16 - kNumBitsInWindowedSincTableSize + 1; // 13

[[nodiscard]] int32_t getKernelIndex(uint32_t phaseIncrement, uint32_t bandMaxPhaseIncrement) noexcept {
	int32_t whichKernel = 0;
	uint32_t phaseIncrementHere = phaseIncrement;
	while (phaseIncrementHere >= bandMaxPhaseIncrement && whichKernel < 6) {
		whichKernel += 2;
		phaseIncrementHere >>= 1;
	}
	if (whichKernel < 6 && static_cast<double>(phaseIncrementHere) >= static_cast<double>(bandMaxPhaseIncrement) * 0.707) {
		whichKernel++;
	}
	return whichKernel;
}

[[nodiscard]] int32_t evalSincTap16(const int16_t* __restrict__ table, uint32_t phase, int32_t bandCycleSizeMagnitude,
                                    int32_t whichKernel) noexcept {
	const uint32_t negPhase = 0u - phase;
	const int32_t shiftR = kWindowedSincRshiftAmount - bandCycleSizeMagnitude;
	const uint32_t rshifted = (shiftR >= 0) ? (negPhase >> shiftR) : (negPhase << (-shiftR));
	const int32_t strength2 = static_cast<int32_t>(rshifted & 32767u);

	const int32_t rowShift = 32 + kInterpolationMaxNumSamplesMagnitude - kNumBitsInWindowedSincTableSize - 5
	                         - bandCycleSizeMagnitude;
	const uint32_t rowByteBits = (rowShift >= 0) ? (negPhase >> rowShift) : (negPhase << (-rowShift));
	const uint32_t rowIdx = (rowByteBits & 0b111100000u) >> 5;

	const int16_t* __restrict__ row0 = windowedSincKernel[whichKernel][rowIdx];
	const int16_t* __restrict__ row1 = windowedSincKernel[whichKernel][rowIdx + 1];

	const int32_t whichValueCentral = static_cast<int32_t>(phase >> (32 - bandCycleSizeMagnitude));
	const uint32_t cycleMask = (1u << bandCycleSizeMagnitude) - 1u;
	// With 7 duplicate guard samples at the end of each cycle, reading 16 contiguous samples starting at
	// either of two 8-sample halves stays within [0, cycleSize + 7) because the half start index is in [0, cycleSize - 1].
	// However, for cycleSize == 8, half0 and half1 wrap across [0..7], so index per 8-sample half with & cycleMask,
	// matching DelugeFirmware wave_table.cpp:832-842.
	const uint32_t start0 = static_cast<uint32_t>(whichValueCentral - (kInterpolationMaxNumSamples >> 1)) & cycleMask;
	const uint32_t start1 = (start0 + 8u) & cycleMask;

	int32_t acc = 0;
	for (int32_t tap = 0; tap < 8; ++tap) {
		const int32_t diff = static_cast<int32_t>(row1[tap]) - static_cast<int32_t>(row0[tap]);
		const int32_t kVal =
		    static_cast<int32_t>(row0[tap]) + static_cast<int32_t>((static_cast<int64_t>(diff) * strength2) >> 15);
		acc += kVal * static_cast<int32_t>(table[start0 + static_cast<uint32_t>(tap)]);
	}
	for (int32_t tap = 0; tap < 8; ++tap) {
		const int32_t diff = static_cast<int32_t>(row1[8 + tap]) - static_cast<int32_t>(row0[8 + tap]);
		const int32_t kVal = static_cast<int32_t>(row0[8 + tap])
		                     + static_cast<int32_t>((static_cast<int64_t>(diff) * strength2) >> 15);
		acc += kVal * static_cast<int32_t>(table[start1 + static_cast<uint32_t>(tap)]);
	}
	return acc;
}

void doRenderingLoopSingleCycle(int32_t* __restrict__ thisSample, int32_t const* bufferEnd,
                                const WaveTableBand* __restrict__ bandHere, uint32_t phase, uint32_t phaseIncrement,
                                int32_t whichKernel) noexcept {
	const int32_t bandCycleSizeMagnitude = bandHere->cycleSizeMagnitude;
	const int16_t* __restrict__ table = bandHere->samples.data();
	do {
		phase += phaseIncrement;
		*thisSample = evalSincTap16(table, phase, bandCycleSizeMagnitude, whichKernel);
	} while (++thisSample != bufferEnd);
}

void doRenderingLoop(int32_t* __restrict__ thisSample, int32_t const* bufferEnd, int32_t firstCycleNumber,
                     const WaveTableBand* __restrict__ bandHere, uint32_t phase, uint32_t phaseIncrement,
                     uint32_t crossCycleStrength2, int32_t crossCycleStrength2Increment, int32_t whichKernel) noexcept {
	const int32_t bandCycleSizeMagnitude = bandHere->cycleSizeMagnitude;
	const std::size_t stride = static_cast<std::size_t>(bandHere->cycleSizeNoDuplicates)
	                           + static_cast<std::size_t>(kWavetableNumDuplicateSamplesAtEndOfCycle);
	const int16_t* __restrict__ table1 = bandHere->samples.data() + static_cast<std::size_t>(firstCycleNumber) * stride;
	const int16_t* __restrict__ table2 = table1 + stride;

	do {
		phase += phaseIncrement;
		const int32_t value1 = evalSincTap16(table1, phase, bandCycleSizeMagnitude, whichKernel);
		const int32_t value2 = evalSincTap16(table2, phase, bandCycleSizeMagnitude, whichKernel);
		const int64_t difference = static_cast<int64_t>(value2) - static_cast<int64_t>(value1);
		const int32_t waveTableFinalValue = static_cast<int32_t>(
		    (value1 >> 1) + ((difference * static_cast<int64_t>(crossCycleStrength2 >> 1) + 0x80000000LL) >> 32));
		*thisSample = waveTableFinalValue;
		crossCycleStrength2 += static_cast<uint32_t>(crossCycleStrength2Increment);
	} while (++thisSample != bufferEnd);
}

} // namespace

void WaveTable::clear() noexcept {
	numCycles = 0;
	numCyclesMagnitude = 0;
	numCycleTransitionsNextPowerOf2 = 0;
	numCycleTransitionsNextPowerOf2Magnitude = 0;
	waveIndexMultiplier = 0;
	bands_.clear();
}

Error WaveTable::buildFromDecodedAudio(const deluge::vst::DecodedAudioBuffer& audio, std::string* warningOut) {
	clear();
	if (warningOut != nullptr) {
		warningOut->clear();
	}

	if (audio.numFrames < static_cast<uint32_t>(kWavetableMinCycleSize)
	    || (audio.numChannels != 1 && audio.numChannels != 2)
	    || audio.pcmInterleaved.size() < static_cast<std::size_t>(audio.numFrames) * static_cast<std::size_t>(audio.numChannels)) {
		return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
	}

	numChannels = 1;
	sampleRate = audio.sampleRate;

	// Downmix stereo to mono if needed (preserving non-fatal warning).
	std::vector<int32_t> monoQ31(audio.numFrames);
	if (audio.numChannels == 2) {
		if (warningOut != nullptr) {
			*warningOut = "Stereo wavetable downmixed to mono";
		}
		for (uint32_t i = 0; i < audio.numFrames; ++i) {
			const int32_t l = audio.pcmInterleaved[static_cast<std::size_t>(i) * 2u];
			const int32_t r = audio.pcmInterleaved[static_cast<std::size_t>(i) * 2u + 1u];
			monoQ31[i] = (l >> 1) + (r >> 1);
		}
	} else {
		std::copy_n(audio.pcmInterleaved.data(), audio.numFrames, monoQ31.data());
	}

	const uint32_t numFrames = audio.numFrames;
	uint32_t rawFileCycleSize = 0;
	if (audio.explicitWaveTableCycleSize >= static_cast<uint32_t>(kWavetableMinCycleSize)
	    && audio.explicitWaveTableCycleSize <= static_cast<uint32_t>(kWavetableMaxCycleSize)) {
		rawFileCycleSize = std::min(audio.explicitWaveTableCycleSize, numFrames);
	} else if (numFrames >= 2048u) {
		rawFileCycleSize = 2048u;
	} else {
		rawFileCycleSize = numFrames;
	}

	if (rawFileCycleSize < static_cast<uint32_t>(kWavetableMinCycleSize)) {
		return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
	}

	const bool rawIsPow2 = std::has_single_bit(rawFileCycleSize);
	int32_t resolvedCycles = 0;
	int32_t initialBandCycleMagnitude = 0;

	if (!rawIsPow2) {
		// Non-power-of-2 cycle size is only allowed for single-cycle wavetables.
		if (numFrames >= rawFileCycleSize && numFrames < (rawFileCycleSize << 1)) {
			resolvedCycles = 1;
			initialBandCycleMagnitude = getMagnitude(rawFileCycleSize) + 1;
		} else {
			return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
		}
	} else {
		const int32_t rawMag = getMagnitude(rawFileCycleSize);
		resolvedCycles = static_cast<int32_t>(numFrames >> rawMag);
		if (resolvedCycles < 1 || resolvedCycles > kWavetableMaxNumCycles) {
			return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
		}
		initialBandCycleMagnitude = rawMag;
	}

	// Cap band magnitude at 13 (8192 samples/cycle) so sinc lookup shift (13 - bandCycleSizeMagnitude) is >= 0.
	const bool cappedToMaxMag = (initialBandCycleMagnitude > kWavetableMaxBandMagnitude);
	if (cappedToMaxMag) {
		// Single-cycle inputs >8192 (or >8192 power-of-2 cycle wavetables) truncate harmonics above 4096.
		initialBandCycleMagnitude = kWavetableMaxBandMagnitude;
	}
	if (initialBandCycleMagnitude < kWavetableMinBandMagnitude) {
		return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
	}

	numCycles = resolvedCycles;
	numCyclesMagnitude = getMagnitude(static_cast<uint32_t>(numCycles));
	if (numCycles > 1) {
		const int32_t numCycleTransitions = numCycles - 1;
		numCycleTransitionsNextPowerOf2Magnitude = getMagnitudeOld(static_cast<uint32_t>(numCycleTransitions));
		numCycleTransitionsNextPowerOf2 = 1 << numCycleTransitionsNextPowerOf2Magnitude;
		waveIndexMultiplier = numCycleTransitions << (31 - numCycleTransitionsNextPowerOf2Magnitude);
	}

	const int32_t numBands = initialBandCycleMagnitude - kWavetableMinBandMagnitude + 1;
	bands_.resize(static_cast<std::size_t>(numBands));

	const uint32_t initialBandCycleSize = 1u << initialBandCycleMagnitude;
	for (int32_t b = 0; b < numBands; ++b) {
		const uint8_t mag = static_cast<uint8_t>(initialBandCycleMagnitude - b);
		const uint16_t cycleSize = static_cast<uint16_t>(1u << mag);
		auto& band = bands_[static_cast<std::size_t>(b)];
		band.cycleSizeMagnitude = mag;
		band.cycleSizeNoDuplicates = cycleSize;
		band.maxPhaseIncrement = static_cast<uint32_t>(static_cast<double>(0xFFFFFFFFu >> mag) * 1.25);
		const std::size_t stride =
		    static_cast<std::size_t>(cycleSize) + static_cast<std::size_t>(kWavetableNumDuplicateSamplesAtEndOfCycle);
		band.samples.resize(static_cast<std::size_t>(numCycles) * stride);
	}

	// Normalized float/double processing buffers (off-thread only).
	// Input q31 values in [-1.0, 1.0) map back to int16_t via * 32768.0 (saturated to [-32768, 32767]).
	constexpr double kInvQ31 = 1.0 / 2147483648.0;
	std::vector<double> timeBuf(std::max(rawFileCycleSize, initialBandCycleSize));
	std::vector<std::complex<double>> freqBuf((std::max(rawFileCycleSize, initialBandCycleSize) >> 1) + 1u);
	std::vector<std::complex<double>> fftScratch;
	std::vector<std::complex<double>> bandFreq((initialBandCycleSize >> 1) + 1u);
	std::vector<double> bandTimeBuf(initialBandCycleSize);

	const bool needsIfftForBand0 = (!rawIsPow2 || cappedToMaxMag);

	for (int32_t cycleIdx = 0; cycleIdx < numCycles; ++cycleIdx) {
		const std::size_t srcOffset = static_cast<std::size_t>(cycleIdx) * static_cast<std::size_t>(rawFileCycleSize);
		for (uint32_t i = 0; i < rawFileCycleSize; ++i) {
			timeBuf[i] = static_cast<double>(monoQ31[srcOffset + i]) * kInvQ31;
		}

		if (!needsIfftForBand0) {
			// Band 0 matches raw cycle size directly (power-of-2 <= 8192).
			auto& band0 = bands_[0];
			const std::size_t stride0 = static_cast<std::size_t>(band0.cycleSizeNoDuplicates)
			                            + static_cast<std::size_t>(kWavetableNumDuplicateSamplesAtEndOfCycle);
			int16_t* dst0 = band0.samples.data() + static_cast<std::size_t>(cycleIdx) * stride0;
			for (uint32_t i = 0; i < initialBandCycleSize; ++i) {
				dst0[i] = static_cast<int16_t>(monoQ31[srcOffset + i] >> 16);
			}
			for (int32_t d = 0; d < kWavetableNumDuplicateSamplesAtEndOfCycle; ++d) {
				dst0[initialBandCycleSize + static_cast<uint32_t>(d)] = dst0[static_cast<uint32_t>(d)];
			}
		}

		if (numBands <= 1 && !needsIfftForBand0) {
			continue;
		}

		if (rawIsPow2) {
			if (!deluge::vst::fft::r2c(std::span<const double>(timeBuf.data(), rawFileCycleSize),
			                           std::span<std::complex<double>>(freqBuf.data(), (rawFileCycleSize >> 1) + 1u),
			                           fftScratch)) {
				clear();
				return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
			}
		} else {
			const std::size_t rawBins = (rawFileCycleSize >> 1) + 1u;
			const std::size_t targetBins = (initialBandCycleSize >> 1) + 1u;
			const std::size_t usedBins = std::min(rawBins, targetBins);
			// For large non-power-of-2 single cycles (> 16384), resample linearly onto initialBandCycleSize (8192)
			// and use O(N log N) FFT so DAW UI loading stays responsive instead of running O(N * targetBins) DFT.
			constexpr uint32_t kMaxDftNonPow2Samples = 16384u;
			if (rawFileCycleSize > kMaxDftNonPow2Samples) {
				for (uint32_t i = 0; i < initialBandCycleSize; ++i) {
					const double srcPos = (static_cast<double>(i) * static_cast<double>(rawFileCycleSize))
					                      / static_cast<double>(initialBandCycleSize);
					const uint32_t idx0 = static_cast<uint32_t>(srcPos);
					const uint32_t idx1 = (idx0 + 1u < rawFileCycleSize) ? (idx0 + 1u) : 0u;
					const double frac = srcPos - static_cast<double>(idx0);
					bandTimeBuf[i] = timeBuf[idx0] + (timeBuf[idx1] - timeBuf[idx0]) * frac;
				}
				if (!deluge::vst::fft::r2c(std::span<const double>(bandTimeBuf.data(), initialBandCycleSize),
				                           std::span<std::complex<double>>(freqBuf.data(), targetBins), fftScratch)) {
					clear();
					return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
				}
			} else {
				if (!deluge::vst::fft::dftR2C(std::span<const double>(timeBuf.data(), rawFileCycleSize),
				                              std::span<std::complex<double>>(freqBuf.data(), usedBins), usedBins)) {
					clear();
					return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
				}
				// Scale DFT spectrum so c2r at initialBandCycleSize preserves sample amplitude:
				// DFT(N_raw) has gain N_raw, whereas c2r(N_band) divides by N_band.
				// Scaling by (N_band / N_raw) keeps time-domain amplitude invariant.
				const double scale = static_cast<double>(initialBandCycleSize) / static_cast<double>(rawFileCycleSize);
				for (std::size_t k = 0; k < usedBins; ++k) {
					freqBuf[k] *= scale;
				}
				for (std::size_t k = usedBins; k < targetBins; ++k) {
					freqBuf[k] = std::complex<double>(0.0, 0.0);
				}
			}
		}

		// When capped from >8192 down to 8192 (e.g., rawFileCycleSize == 16384 or 32768),
		// scale spectrum by (8192 / rawFileCycleSize) if rawIsPow2 (because r2c(16384) has gain 16384 and c2r(8192) divides by 8192).
		if (rawIsPow2 && rawFileCycleSize > initialBandCycleSize) {
			const double scale = static_cast<double>(initialBandCycleSize) / static_cast<double>(rawFileCycleSize);
			const std::size_t targetBins = (initialBandCycleSize >> 1) + 1u;
			for (std::size_t k = 0; k < targetBins; ++k) {
				freqBuf[k] *= scale;
			}
		}

		const int32_t startBand = needsIfftForBand0 ? 0 : 1;
		for (int32_t b = startBand; b < numBands; ++b) {
			auto& band = bands_[static_cast<std::size_t>(b)];
			const uint32_t bandN = band.cycleSizeNoDuplicates;
			const uint32_t halfN = bandN >> 1;

			// Fold Nyquist imaginary component into real part while preserving real sign (wave_table.cpp:681-687).
			// Also normalize bin amplitudes by (bandN / initialBandCycleSize) so c2r(bandN) preserves time-domain gain.
			const double binScale = static_cast<double>(bandN) / static_cast<double>(initialBandCycleSize);
			const std::span<std::complex<double>> bandFreqSpan(bandFreq.data(), halfN + 1u);
			for (uint32_t k = 0; k < halfN; ++k) {
				bandFreqSpan[k] = freqBuf[k] * binScale;
			}
			const std::complex<double> nyq = freqBuf[halfN] * binScale;
			double nyqMag = std::hypot(nyq.real(), nyq.imag());
			if (nyq.real() < 0.0) {
				nyqMag = -nyqMag;
			}
			bandFreqSpan[halfN] = std::complex<double>(nyqMag, 0.0);

			if (!deluge::vst::fft::c2r(bandFreqSpan, std::span<double>(bandTimeBuf.data(), bandN), fftScratch)) {
				clear();
				return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
			}

			const std::size_t stride =
			    static_cast<std::size_t>(bandN) + static_cast<std::size_t>(kWavetableNumDuplicateSamplesAtEndOfCycle);
			int16_t* dst = band.samples.data() + static_cast<std::size_t>(cycleIdx) * stride;
			for (uint32_t i = 0; i < bandN; ++i) {
				const long long scaled = std::clamp(std::llround(bandTimeBuf[i] * 32768.0), -32768LL, 32767LL);
				dst[i] = static_cast<int16_t>(scaled);
			}
			for (int32_t d = 0; d < kWavetableNumDuplicateSamplesAtEndOfCycle; ++d) {
				dst[bandN + static_cast<uint32_t>(d)] = dst[static_cast<uint32_t>(d)];
			}
		}
	}

	return Error::NONE;
}

uint32_t WaveTable::render(int32_t* __restrict__ outputBuffer, int32_t numSamples, uint32_t phaseIncrement,
                           uint32_t phase, bool doOscSync, uint32_t resetterPhaseThisCycle,
                           uint32_t resetterPhaseIncrement, int32_t resetterDivideByPhaseIncrement,
                           uint32_t retriggerPhase, int32_t waveIndex, int32_t waveIndexIncrement) const {
	if (!isPlayable() || numSamples <= 0) {
		std::memset(outputBuffer, 0, static_cast<std::size_t>(std::max<int32_t>(numSamples, 0)) * sizeof(int32_t));
		return phase + phaseIncrement * static_cast<uint32_t>(std::max<int32_t>(numSamples, 0));
	}

	const bool safeOscSync = (doOscSync && resetterPhaseIncrement != 0u);

	// Select first band whose maxPhaseIncrement >= phaseIncrement, else clamp to last (smallest) band.
	const WaveTableBand* bandHere = &bands_.back();
	for (const auto& band : bands_) {
		if (phaseIncrement <= band.maxPhaseIncrement) {
			bandHere = &band;
			break;
		}
	}

	if (numCycles > 1) {
		int32_t numSamplesLeftToDo = numSamples;
		int64_t waveIndexScaled64 = multiply_32x32_rshift32_rounded(waveIndexMultiplier, waveIndex);
		const int32_t waveIndexIncrementScaled = multiply_32x32_rshift32_rounded(waveIndexMultiplier, waveIndexIncrement);

		const int32_t lshiftAmountToGetCrossCycleStrength =
		    32 + numCycleTransitionsNextPowerOf2Magnitude - kNumBitsInWaveIndexScaledInput;
		const int32_t shiftToCycle = kNumBitsInWaveIndexScaledInput - numCycleTransitionsNextPowerOf2Magnitude;
		const int64_t maxWaveIndexScaled = static_cast<int64_t>(numCycles - 1) << shiftToCycle;
		const int32_t crossCycleStrength2Increment = static_cast<int32_t>(
		    static_cast<uint32_t>(waveIndexIncrementScaled) << lshiftAmountToGetCrossCycleStrength);

		const int32_t whichKernel = getKernelIndex(phaseIncrement, bandHere->maxPhaseIncrement);

		while (numSamplesLeftToDo > 0) {
			const int64_t clampedStart = std::clamp<int64_t>(waveIndexScaled64, 0LL, maxWaveIndexScaled);
			int32_t firstCycleNumber = static_cast<int32_t>(clampedStart >> shiftToCycle);
			uint32_t crossCycleStrength2 =
			    static_cast<uint32_t>(static_cast<uint64_t>(clampedStart) << lshiftAmountToGetCrossCycleStrength);
			int32_t localStrengthInc = crossCycleStrength2Increment;

			int32_t numSamplesThisCycle = numSamplesLeftToDo;
			if (firstCycleNumber >= numCycles - 1) {
				firstCycleNumber = numCycles - 2;
				crossCycleStrength2 = 0xFFFFFFFFu;
				localStrengthInc = 0;
				if (waveIndexScaled64 == maxWaveIndexScaled && waveIndexIncrementScaled < 0) {
					// Step 1 sample off the exact top boundary so the next iteration enters [0, maxWaveIndexScaled)
					numSamplesThisCycle = 1;
				} else if (waveIndexScaled64 > maxWaveIndexScaled && waveIndexIncrementScaled < 0) {
					const uint64_t absInc = static_cast<uint64_t>(-static_cast<int64_t>(waveIndexIncrementScaled));
					const uint64_t distDown =
					    static_cast<uint64_t>(waveIndexScaled64 - maxWaveIndexScaled + static_cast<int64_t>(absInc) - 1)
					    / absInc;
					if (distDown > 0 && distDown < static_cast<uint64_t>(numSamplesThisCycle)) {
						numSamplesThisCycle = static_cast<int32_t>(distDown);
					}
				}
			} else if (waveIndexScaled64 >= 0 && waveIndexScaled64 < maxWaveIndexScaled && waveIndexIncrementScaled != 0) {
				const int64_t cycleSizeInWaveIndex = 1LL << shiftToCycle;
				const int64_t cycleStart = static_cast<int64_t>(firstCycleNumber) << shiftToCycle;
				const int64_t cycleEnd = cycleStart + cycleSizeInWaveIndex;
				const int64_t nextScaled =
				    waveIndexScaled64 + static_cast<int64_t>(waveIndexIncrementScaled) * (numSamplesLeftToDo - 1);
				if (nextScaled < cycleStart || nextScaled >= cycleEnd) {
					const int64_t placeInCycle = clampedStart & (cycleSizeInWaveIndex - 1);
					const int64_t dist = (waveIndexIncrementScaled >= 0) ? (cycleSizeInWaveIndex - 1 - placeInCycle)
					                                                     : placeInCycle;
					const uint64_t absInc = static_cast<uint64_t>(
					    waveIndexIncrementScaled >= 0 ? waveIndexIncrementScaled : -static_cast<int64_t>(waveIndexIncrementScaled));
					const int32_t steps = static_cast<int32_t>(static_cast<uint64_t>(dist) / absInc) + 1;
					if (steps < numSamplesThisCycle) {
						numSamplesThisCycle = steps;
					}
				}
			} else if (waveIndexScaled64 < 0 && waveIndexIncrementScaled > 0) {
				// Find how many samples until waveIndexScaled64 crosses >= 0.
				const uint64_t distToZero = static_cast<uint64_t>(-waveIndexScaled64 + waveIndexIncrementScaled - 1)
				                            / static_cast<uint64_t>(waveIndexIncrementScaled);
				if (distToZero > 0 && distToZero < static_cast<uint64_t>(numSamplesThisCycle)) {
					numSamplesThisCycle = static_cast<int32_t>(distToZero);
				}
				localStrengthInc = 0;
			} else if (waveIndexScaled64 < 0) {
				localStrengthInc = 0;
			}

			if (safeOscSync) {
				int32_t* bufferStartThisSync = outputBuffer;
				uint32_t resetterPhase = resetterPhaseThisCycle;
				int32_t numSamplesThisOscSyncSession = numSamplesThisCycle;
				renderOscSync(
				    [&](int32_t const* const bufferEndThisSyncRender, uint32_t phaseInner,
				        int32_t* __restrict__ writePos) {
					    doRenderingLoop(writePos, bufferEndThisSyncRender, firstCycleNumber, bandHere, phaseInner,
					                    phaseIncrement, crossCycleStrength2, localStrengthInc, whichKernel);
				    },
				    [&](uint32_t samplesIncludingNextCrossoverSample) {
					    crossCycleStrength2 +=
					        static_cast<uint32_t>(localStrengthInc) * (samplesIncludingNextCrossoverSample - 1u);
				    },
				    phase, phaseIncrement, resetterPhase, resetterPhaseIncrement, resetterDivideByPhaseIncrement,
				    retriggerPhase, numSamplesThisOscSyncSession, bufferStartThisSync);
			} else {
				int32_t const* bufferEnd = outputBuffer + numSamplesThisCycle;
				doRenderingLoop(outputBuffer, bufferEnd, firstCycleNumber, bandHere, phase, phaseIncrement,
				                crossCycleStrength2, localStrengthInc, whichKernel);
				phase += phaseIncrement * static_cast<uint32_t>(numSamplesThisCycle);
			}

			numSamplesLeftToDo -= numSamplesThisCycle;
			outputBuffer += numSamplesThisCycle;
			waveIndexScaled64 += static_cast<int64_t>(waveIndexIncrementScaled) * numSamplesThisCycle;
			resetterPhaseThisCycle += resetterPhaseIncrement * static_cast<uint32_t>(numSamplesThisCycle);
		}
	} else {
		const int32_t whichKernel = getKernelIndex(phaseIncrement, bandHere->maxPhaseIncrement);
		if (safeOscSync) {
			int32_t* bufferStartThisSync = outputBuffer;
			uint32_t resetterPhase = resetterPhaseThisCycle;
			int32_t numSamplesThisOscSyncSession = numSamples;
			renderOscSync(
			    [&](int32_t const* const bufferEndThisSyncRender, uint32_t phaseInner,
			        int32_t* __restrict__ writePos) {
				    doRenderingLoopSingleCycle(writePos, bufferEndThisSyncRender, bandHere, phaseInner, phaseIncrement,
				                               whichKernel);
			    },
			    [](uint32_t) {}, phase, phaseIncrement, resetterPhase, resetterPhaseIncrement,
			    resetterDivideByPhaseIncrement, retriggerPhase, numSamplesThisOscSyncSession, bufferStartThisSync);
		} else {
			int32_t const* bufferEnd = outputBuffer + numSamples;
			doRenderingLoopSingleCycle(outputBuffer, bufferEnd, bandHere, phase, phaseIncrement, whichKernel);
			phase += phaseIncrement * static_cast<uint32_t>(numSamples);
		}
	}

	return phase;
}
