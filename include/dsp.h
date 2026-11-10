#pragma once

#include <complex>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace rf_fm_demod::dsp {

/// Stateful quadrature FM demodulator for complex float IQ samples.
class Demodulator {
public:
  /// Demodulates a block of IQ samples while preserving phase continuity across
  /// calls.
  [[nodiscard]] std::vector<float>
  demodulate(std::span<const std::complex<float>> samples);

  /// Clears the retained previous IQ sample.
  void reset() noexcept;

  /// Returns true when a previous IQ sample is retained for cross-block
  /// continuity.
  [[nodiscard]] bool has_previous_sample() const noexcept;

private:
  std::optional<std::complex<float>> previous_sample_;
};

/// Stateful average decimator for streaming real-valued samples.
class AverageDecimator {
public:
  /// Constructs a decimator that averages exact windows of `factor` samples.
  ///
  /// Throws `std::invalid_argument` when `factor` is zero.
  explicit AverageDecimator(std::size_t factor);

  /// Decimates a block while preserving any incomplete tail for the next call.
  [[nodiscard]] std::vector<float> process(std::span<const float> samples);

  /// Clears buffered tail samples.
  void reset() noexcept;

  /// Returns the averaging window size.
  [[nodiscard]] std::size_t factor() const noexcept;

  /// Returns the number of samples buffered for the next call.
  [[nodiscard]] std::size_t pending_sample_count() const noexcept;

private:
  std::size_t factor_;
  std::vector<float> pending_;
};

/// Demodulates a block of IQ samples using explicit previous-sample state.
[[nodiscard]] std::vector<float>
quadrature_demodulate(std::span<const std::complex<float>> samples,
                      std::optional<std::complex<float>> &previous_sample);

/// Reduces sample rate by averaging exact windows and dropping any incomplete
/// tail window.
[[nodiscard]] std::vector<float>
decimate_average(std::span<const float> samples, std::size_t factor);

/// Computes mean-square power for a real-valued sample window.
[[nodiscard]] float mean_square_power(std::span<const float> samples);

/// Computes mean-square power (`mean(|sample|^2)`) for a complex IQ sample
/// window.
[[nodiscard]] double
mean_square_power(std::span<const std::complex<float>> samples);

/// Returns true when the mean-square power of the sample window is greater than
/// the threshold.
[[nodiscard]] bool energy_exceeds_threshold(std::span<const float> samples,
                                            float threshold);

} // namespace rf_fm_demod::dsp
