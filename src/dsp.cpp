#include "dsp.h"

#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace rf_fm_demod::dsp {

std::vector<float>
Demodulator::demodulate(std::span<const std::complex<float>> samples) {
  return quadrature_demodulate(samples, previous_sample_);
}

void Demodulator::reset() noexcept { previous_sample_.reset(); }

bool Demodulator::has_previous_sample() const noexcept {
  return previous_sample_.has_value();
}

AverageDecimator::AverageDecimator(std::size_t factor) : factor_(factor) {
  if (factor_ == 0U) {
    throw std::invalid_argument("decimation factor must be greater than zero");
  }
}

std::vector<float> AverageDecimator::process(std::span<const float> samples) {
  if (factor_ == 1U) {
    return {samples.begin(), samples.end()};
  }

  const std::size_t total_samples = pending_.size() + samples.size();
  if (total_samples < factor_) {
    pending_.insert(pending_.end(), samples.begin(), samples.end());
    return {};
  }

  std::vector<float> output;
  output.reserve(total_samples / factor_);

  std::size_t offset = 0;
  if (!pending_.empty()) {
    const std::size_t needed = factor_ - pending_.size();
    const float pending_sum =
        std::accumulate(pending_.begin(), pending_.end(), 0.0F);
    const auto head_window = samples.subspan(0, needed);
    const float sum =
        std::accumulate(head_window.begin(), head_window.end(), pending_sum);
    output.push_back(sum / static_cast<float>(factor_));
    pending_.clear();
    offset = needed;
  }

  for (; offset + factor_ <= samples.size(); offset += factor_) {
    const auto window = samples.subspan(offset, factor_);
    const auto sum = std::accumulate(window.begin(), window.end(), 0.0F);
    output.push_back(sum / static_cast<float>(factor_));
  }

  pending_.clear();
  for (std::size_t idx = offset; idx < samples.size(); ++idx) {
    pending_.push_back(samples[idx]);
  }
  return output;
}

void AverageDecimator::reset() noexcept { pending_.clear(); }

std::size_t AverageDecimator::factor() const noexcept { return factor_; }

std::size_t AverageDecimator::pending_sample_count() const noexcept {
  return pending_.size();
}

std::vector<float>
quadrature_demodulate(std::span<const std::complex<float>> samples,
                      std::optional<std::complex<float>> &previous_sample) {
  std::vector<float> output;
  output.reserve(samples.size());

  for (std::size_t idx = 0; idx < samples.size(); ++idx) {
    const auto current = samples[idx];
    float demod_value = 0.0F;

    if (idx == 0) {
      if (previous_sample.has_value()) {
        const auto result = current * std::conj(*previous_sample);
        demod_value = std::atan2(result.imag(), result.real()) /
                      std::numbers::pi_v<float>;
      }
    } else {
      const auto previous = samples[idx - 1];
      const auto result = current * std::conj(previous);
      demod_value =
          std::atan2(result.imag(), result.real()) / std::numbers::pi_v<float>;
    }

    output.push_back(demod_value);
  }

  if (!samples.empty()) {
    previous_sample = samples.back();
  }

  return output;
}

std::vector<float> decimate_average(std::span<const float> samples,
                                    std::size_t factor) {
  if (factor <= 1) {
    return {samples.begin(), samples.end()};
  }

  std::vector<float> output;
  output.reserve(samples.size() / factor);

  for (std::size_t offset = 0; offset + factor <= samples.size();
       offset += factor) {
    const auto window = samples.subspan(offset, factor);
    const auto sum = std::accumulate(window.begin(), window.end(), 0.0F);
    output.push_back(sum / static_cast<float>(factor));
  }

  return output;
}

float mean_square_power(std::span<const float> samples) {
  if (samples.empty()) {
    return 0.0F;
  }

  const auto sum_squares = std::accumulate(
      samples.begin(), samples.end(), 0.0F,
      [](float acc, float sample) { return acc + (sample * sample); });
  return sum_squares / static_cast<float>(samples.size());
}

double mean_square_power(std::span<const std::complex<float>> samples) {
  if (samples.empty()) {
    return 0.0;
  }

  double sum_squares = 0.0;
  for (const auto sample : samples) {
    sum_squares += static_cast<double>(std::norm(sample));
  }
  return sum_squares / static_cast<double>(samples.size());
}

bool energy_exceeds_threshold(std::span<const float> samples, float threshold) {
  return mean_square_power(samples) > threshold;
}

} // namespace rf_fm_demod::dsp
