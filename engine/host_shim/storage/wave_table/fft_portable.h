#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace deluge::vst::fft {

inline constexpr std::size_t kMinFftSize = 8u;
inline constexpr std::size_t kMaxFftSize = 65536u;

[[nodiscard]] constexpr bool isSupportedFftSize(std::size_t n) noexcept {
	return n >= kMinFftSize && n <= kMaxFftSize && std::has_single_bit(n);
}

inline bool fftInPlace(std::span<std::complex<double>> data, bool inverse) noexcept {
	const std::size_t n = data.size();
	if (!isSupportedFftSize(n)) {
		return false;
	}

	// Bit-reversal permutation.
	std::size_t j = 0;
	for (std::size_t i = 1; i < n; ++i) {
		std::size_t bit = n >> 1;
		while ((j & bit) != 0u) {
			j ^= bit;
			bit >>= 1;
		}
		j ^= bit;
		if (i < j) {
			std::swap(data[i], data[j]);
		}
	}

	const double angleSign = inverse ? 1.0 : -1.0;
	for (std::size_t len = 2; len <= n; len <<= 1) {
		const double theta = angleSign * (2.0 * std::numbers::pi / static_cast<double>(len));
		const std::complex<double> wLen(std::cos(theta), std::sin(theta));
		const std::size_t halfLen = len >> 1;
		for (std::size_t base = 0; base < n; base += len) {
			std::complex<double> w(1.0, 0.0);
			for (std::size_t k = 0; k < halfLen; ++k) {
				const std::complex<double> u = data[base + k];
				const std::complex<double> v = data[base + k + halfLen] * w;
				data[base + k] = u + v;
				data[base + k + halfLen] = u - v;
				w *= wLen;
			}
		}
	}

	if (inverse) {
		const double invN = 1.0 / static_cast<double>(n);
		for (auto& x : data) {
			x *= invN;
		}
	}

	return true;
}

inline bool r2c(std::span<const double> timeIn, std::span<std::complex<double>> freqOut,
                std::vector<std::complex<double>>& scratch) {
	const std::size_t n = timeIn.size();
	if (!isSupportedFftSize(n) || freqOut.size() < (n >> 1) + 1u) {
		return false;
	}
	scratch.resize(n);
	for (std::size_t i = 0; i < n; ++i) {
		scratch[i] = std::complex<double>(timeIn[i], 0.0);
	}
	if (!fftInPlace(std::span<std::complex<double>>(scratch), false)) {
		return false;
	}
	const std::size_t numBins = (n >> 1) + 1u;
	for (std::size_t k = 0; k < numBins; ++k) {
		freqOut[k] = scratch[k];
	}
	return true;
}

inline bool c2r(std::span<const std::complex<double>> freqIn, std::span<double> timeOut,
                std::vector<std::complex<double>>& scratch) {
	const std::size_t n = timeOut.size();
	if (!isSupportedFftSize(n) || freqIn.size() < (n >> 1) + 1u) {
		return false;
	}
	scratch.resize(n);
	const std::size_t half = n >> 1;
	scratch[0] = std::complex<double>(freqIn[0].real(), 0.0);
	scratch[half] = std::complex<double>(freqIn[half].real(), 0.0);
	for (std::size_t k = 1; k < half; ++k) {
		scratch[k] = freqIn[k];
		scratch[n - k] = std::conj(freqIn[k]);
	}
	if (!fftInPlace(std::span<std::complex<double>>(scratch), true)) {
		return false;
	}
	for (std::size_t i = 0; i < n; ++i) {
		timeOut[i] = scratch[i].real();
	}
	return true;
}

inline bool dftR2C(std::span<const double> timeIn, std::span<std::complex<double>> freqOut,
                   std::size_t maxBins = std::numeric_limits<std::size_t>::max()) noexcept {
	const std::size_t n = timeIn.size();
	if (n == 0u) {
		return false;
	}
	const std::size_t fullBins = (n >> 1) + 1u;
	const std::size_t numBins = std::min(fullBins, maxBins);
	if (freqOut.size() < numBins) {
		return false;
	}
	const double twoPiOverN = 2.0 * std::numbers::pi / static_cast<double>(n);
	for (std::size_t k = 0; k < numBins; ++k) {
		const double step = twoPiOverN * static_cast<double>(k);
		const std::complex<double> wStep(std::cos(step), -std::sin(step));
		std::complex<double> w(1.0, 0.0);
		double sumRe = 0.0;
		double sumIm = 0.0;
		for (std::size_t idx = 0; idx < n; ++idx) {
			const double sample = timeIn[idx];
			sumRe += sample * w.real();
			sumIm += sample * w.imag();
			w *= wStep;
			if ((idx & 255u) == 255u) {
				const double angle = step * static_cast<double>(idx + 1u);
				w = std::complex<double>(std::cos(angle), -std::sin(angle));
			}
		}
		freqOut[k] = std::complex<double>(sumRe, sumIm);
	}
	return true;
}

} // namespace deluge::vst::fft
