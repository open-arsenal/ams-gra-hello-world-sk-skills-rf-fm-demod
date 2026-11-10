#include "dsp.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using rf_fm_demod::dsp::decimate_average;
using rf_fm_demod::dsp::Demodulator;
using rf_fm_demod::dsp::energy_exceeds_threshold;
using rf_fm_demod::dsp::mean_square_power;

constexpr float kTolerance = 1.0e-6F;
constexpr float kInt16Scale = 32768.0F;
constexpr double kIqSampleRate = 1'152'000.0;
constexpr double kAudioSampleRate = 48'000.0;
constexpr double kAudioCutoffHz = 16'000.0;
constexpr int kLowpassTaps = 241;
constexpr std::size_t kExpectedAudioSamples = 236'000U;
constexpr std::uint64_t kExpectedAudioFnv1a = 0xd8be5c43ee093b26ULL;

std::filesystem::path source_dir() {
  return std::filesystem::path{RF_FM_DEMOD_SOURCE_DIR};
}

std::int16_t read_i16_le(const unsigned char low, const unsigned char high) {
  const auto value = static_cast<std::uint16_t>(low) |
                     (static_cast<std::uint16_t>(high) << 8U);
  return static_cast<std::int16_t>(value);
}

std::vector<std::complex<float>>
read_sc16_prefix(const std::filesystem::path &path,
                 const std::size_t complex_samples) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("failed to open IQ fixture: " + path.string());
  }

  std::vector<unsigned char> bytes(complex_samples * 4U);
  input.read(reinterpret_cast<char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  const auto bytes_read = static_cast<std::size_t>(input.gcount());
  if (bytes_read % 4U != 0U) {
    throw std::runtime_error(
        "IQ fixture prefix ended on a partial complex sample");
  }

  std::vector<std::complex<float>> samples;
  samples.reserve(bytes_read / 4U);
  for (std::size_t offset = 0; offset < bytes_read; offset += 4U) {
    const auto i =
        static_cast<float>(read_i16_le(bytes[offset], bytes[offset + 1U])) /
        kInt16Scale;
    const auto q = static_cast<float>(
                       read_i16_le(bytes[offset + 2U], bytes[offset + 3U])) /
                   kInt16Scale;
    samples.emplace_back(i, q);
  }

  return samples;
}

std::vector<std::complex<float>>
read_sc16_file(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("failed to open IQ fixture: " + path.string());
  }

  input.seekg(0, std::ios::end);
  const auto file_size = input.tellg();
  if (file_size < 0 || static_cast<std::uintmax_t>(file_size) % 4U != 0U) {
    throw std::runtime_error(
        "IQ fixture must contain complete complex samples");
  }
  input.seekg(0, std::ios::beg);

  std::vector<unsigned char> bytes(static_cast<std::size_t>(file_size));
  input.read(reinterpret_cast<char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));

  std::vector<std::complex<float>> samples;
  samples.reserve(bytes.size() / 4U);
  for (std::size_t offset = 0; offset < bytes.size(); offset += 4U) {
    const auto i =
        static_cast<float>(read_i16_le(bytes[offset], bytes[offset + 1U])) /
        kInt16Scale;
    const auto q = static_cast<float>(
                       read_i16_le(bytes[offset + 2U], bytes[offset + 3U])) /
                   kInt16Scale;
    samples.emplace_back(i, q);
  }

  return samples;
}

std::vector<std::int16_t> read_s16le_file(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("failed to open golden audio fixture: " +
                             path.string());
  }

  input.seekg(0, std::ios::end);
  const auto file_size = input.tellg();
  if (file_size < 0 || static_cast<std::uintmax_t>(file_size) % 2U != 0U) {
    throw std::runtime_error(
        "golden audio fixture must contain S16_LE samples");
  }
  input.seekg(0, std::ios::beg);

  std::vector<unsigned char> bytes(static_cast<std::size_t>(file_size));
  input.read(reinterpret_cast<char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));

  std::vector<std::int16_t> samples;
  samples.reserve(bytes.size() / 2U);
  for (std::size_t offset = 0; offset < bytes.size(); offset += 2U) {
    samples.push_back(read_i16_le(bytes[offset], bytes[offset + 1U]));
  }
  return samples;
}

std::vector<float> lowpass_fir(const double sample_rate, const double cutoff_hz,
                               int taps) {
  if (taps % 2 == 0) {
    ++taps;
  }

  std::vector<float> coefficients;
  coefficients.reserve(static_cast<std::size_t>(taps));
  const auto center = static_cast<double>(taps - 1) / 2.0;
  for (int idx = 0; idx < taps; ++idx) {
    const auto n = static_cast<double>(idx) - center;
    const auto x = 2.0 * cutoff_hz / sample_rate * n;
    const auto sinc =
        (std::abs(x) < std::numeric_limits<double>::epsilon())
            ? 1.0
            : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
    const auto window = 0.54 - 0.46 * std::cos(2.0 * std::numbers::pi *
                                               static_cast<double>(idx) /
                                               static_cast<double>(taps - 1));
    coefficients.push_back(
        static_cast<float>(2.0 * cutoff_hz / sample_rate * sinc * window));
  }

  const auto sum =
      std::accumulate(coefficients.begin(), coefficients.end(), 0.0F);
  for (auto &coefficient : coefficients) {
    coefficient /= sum;
  }
  return coefficients;
}

std::vector<float> decimating_convolve_same(const std::vector<float> &samples,
                                            const std::vector<float> &kernel,
                                            const std::size_t factor) {
  std::vector<float> output;
  output.reserve(samples.size() / factor + 1U);
  const auto half = kernel.size() / 2U;

  for (std::size_t out_idx = 0; out_idx < samples.size(); out_idx += factor) {
    double acc = 0.0;
    for (std::size_t tap_idx = 0; tap_idx < kernel.size(); ++tap_idx) {
      const auto sample_idx = static_cast<long long>(out_idx) +
                              static_cast<long long>(tap_idx) -
                              static_cast<long long>(half);
      if (sample_idx >= 0 &&
          sample_idx < static_cast<long long>(samples.size())) {
        acc +=
            static_cast<double>(samples[static_cast<std::size_t>(sample_idx)]) *
            static_cast<double>(kernel[tap_idx]);
      }
    }
    output.push_back(static_cast<float>(acc));
  }
  return output;
}

void deemphasis_75us(std::vector<float> &audio, const double audio_rate) {
  const auto tau = 75.0e-6;
  const auto dt = 1.0 / audio_rate;
  const auto alpha = static_cast<float>(dt / (tau + dt));
  float previous = 0.0F;
  for (auto &sample : audio) {
    previous = previous + alpha * (sample - previous);
    sample = previous;
  }
}

void trim_transient(std::vector<float> &audio) {
  const auto trim =
      std::min(audio.size() / 20U, static_cast<std::size_t>(2000U));
  if (trim > 0U && audio.size() > 2U * trim) {
    audio = {audio.begin() + static_cast<std::ptrdiff_t>(trim),
             audio.end() - static_cast<std::ptrdiff_t>(trim)};
  }
}

float percentile_abs(std::vector<float> audio, const double percentile) {
  if (audio.empty()) {
    return 0.0F;
  }
  for (auto &sample : audio) {
    sample = std::abs(sample);
  }
  std::sort(audio.begin(), audio.end());
  const auto pos =
      std::clamp(static_cast<std::size_t>(std::llround(
                     percentile * static_cast<double>(audio.size() - 1U))),
                 static_cast<std::size_t>(0U), audio.size() - 1U);
  return audio[pos];
}

std::vector<std::int16_t> quantize_s16le(std::vector<float> audio) {
  const auto peak = percentile_abs(audio, 0.999);
  if (peak > 0.0F) {
    for (auto &sample : audio) {
      sample = std::clamp(sample / peak * 0.8F, -1.0F, 1.0F);
    }
  }

  std::vector<std::int16_t> output;
  output.reserve(audio.size());
  for (const auto sample : audio) {
    output.push_back(static_cast<std::int16_t>(
        std::lrint(std::clamp(sample, -1.0F, 1.0F) * 32767.0F)));
  }
  return output;
}

std::vector<std::int16_t>
demodulate_fixture_audio_s16(const std::filesystem::path &fixture) {
  const auto iq = read_sc16_file(fixture);
  Demodulator demodulator;
  auto demodulated =
      demodulator.demodulate(std::span<const std::complex<float>>{iq});
  const auto fir = lowpass_fir(kIqSampleRate, kAudioCutoffHz, kLowpassTaps);
  auto audio = decimating_convolve_same(
      demodulated, fir,
      static_cast<std::size_t>(kIqSampleRate / kAudioSampleRate));
  deemphasis_75us(audio, kAudioSampleRate);
  trim_transient(audio);
  return quantize_s16le(std::move(audio));
}

std::uint64_t fnv1a_64(std::span<const std::int16_t> samples) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const auto sample : samples) {
    const auto value = static_cast<std::uint16_t>(sample);
    const std::array<unsigned char, 2U> bytes{
        static_cast<unsigned char>(value & 0xffU),
        static_cast<unsigned char>((value >> 8U) & 0xffU),
    };
    for (const auto byte : bytes) {
      hash ^= byte;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

int max_abs_difference(std::span<const std::int16_t> left,
                       std::span<const std::int16_t> right) {
  int max_difference = 0;
  for (std::size_t idx = 0; idx < left.size(); ++idx) {
    max_difference =
        std::max(max_difference, std::abs(static_cast<int>(left[idx]) -
                                          static_cast<int>(right[idx])));
  }
  return max_difference;
}

double rms_s16(std::span<const std::int16_t> samples) {
  double sum_squares = 0.0;
  for (const auto sample : samples) {
    const auto normalized = static_cast<double>(sample) / 32767.0;
    sum_squares += normalized * normalized;
  }
  return std::sqrt(sum_squares / static_cast<double>(samples.size()));
}

std::size_t zero_crossings(std::span<const std::int16_t> samples) {
  std::size_t crossings = 0;
  for (std::size_t idx = 1; idx < samples.size(); ++idx) {
    if ((samples[idx - 1U] < 0) != (samples[idx] < 0)) {
      ++crossings;
    }
  }
  return crossings;
}

} // namespace

TEST(DemodulatorTest, ZeroPhaseProducesZerosAndStoresState) {
  Demodulator demodulator;
  const std::vector<std::complex<float>> samples{
      {1.0F, 0.0F},
      {1.0F, 0.0F},
      {1.0F, 0.0F},
  };

  const auto demodulated = demodulator.demodulate(samples);

  ASSERT_EQ(demodulated.size(), samples.size());
  EXPECT_NEAR(demodulated[0], 0.0F, kTolerance);
  EXPECT_NEAR(demodulated[1], 0.0F, kTolerance);
  EXPECT_NEAR(demodulated[2], 0.0F, kTolerance);
  EXPECT_TRUE(demodulator.has_previous_sample());
}

TEST(DemodulatorTest, KnownQuarterTurnProducesHalfPiNormalizedByPi) {
  Demodulator demodulator;
  const std::vector<std::complex<float>> samples{
      {1.0F, 0.0F},
      {0.0F, 1.0F},
      {-1.0F, 0.0F},
  };

  const auto demodulated = demodulator.demodulate(samples);

  ASSERT_EQ(demodulated.size(), samples.size());
  EXPECT_NEAR(demodulated[0], 0.0F, kTolerance);
  EXPECT_NEAR(demodulated[1], 0.5F, kTolerance);
  EXPECT_NEAR(demodulated[2], 0.5F, kTolerance);
}

TEST(DemodulatorTest, CarriesStateAcrossBuffers) {
  Demodulator demodulator;
  const std::vector<std::complex<float>> first_block{{1.0F, 0.0F}};
  const std::vector<std::complex<float>> second_block{{0.0F, 1.0F}};

  const auto first = demodulator.demodulate(first_block);
  const auto second = demodulator.demodulate(second_block);

  ASSERT_EQ(first.size(), 1U);
  ASSERT_EQ(second.size(), 1U);
  EXPECT_NEAR(first[0], 0.0F, kTolerance);
  EXPECT_NEAR(second[0], 0.5F, kTolerance);
}

TEST(DecimationTest, FactorOneReturnsInput) {
  const std::vector<float> samples{1.0F, 2.0F, 3.0F};

  const auto decimated = decimate_average(samples, 1U);

  EXPECT_EQ(decimated, samples);
}

TEST(DecimationTest, AveragesExactWindowsAndDropsTail) {
  const std::vector<float> samples{1.0F, 2.0F, 3.0F, 4.0F, 99.0F};

  const auto decimated = decimate_average(samples, 2U);

  const std::vector<float> expected{1.5F, 3.5F};
  EXPECT_EQ(decimated, expected);
}

TEST(EnergyDetectionTest,
     ComputesMeanSquarePowerAndComparesStrictlyGreaterThanThreshold) {
  const std::vector<float> samples{1.0F, -1.0F, 2.0F, -2.0F};

  EXPECT_NEAR(mean_square_power(samples), 2.5F, kTolerance);
  EXPECT_FALSE(energy_exceeds_threshold(samples, 2.5F));
  EXPECT_TRUE(energy_exceeds_threshold(samples, 2.49F));

  const std::vector<std::complex<float>> complex_samples{
      {0.5F, 0.5F}, {-0.5F, -0.5F}, {1.0F, 0.0F}, {0.0F, -1.0F}};
  EXPECT_NEAR(mean_square_power(complex_samples), 0.75, 1.0e-9);
  EXPECT_DOUBLE_EQ(mean_square_power(std::span<const std::complex<float>>{}),
                   0.0);
}

TEST(RealIqFixtureTest, DemodulatesBoundedPrefixFromSignedInt16Capture) {
  const auto fixture = source_dir() / "tests" / "iq-data" /
                       "run_001_106300000Hz_1152000sps_5s_49.6dB.sc16";
  const auto samples = read_sc16_prefix(fixture, 4096U);
  ASSERT_EQ(samples.size(), 4096U);

  Demodulator demodulator;
  const auto demodulated = demodulator.demodulate(samples);
  const auto decimated =
      decimate_average(std::span<const float>{demodulated}, 24U);

  EXPECT_EQ(demodulated.size(), samples.size());
  EXPECT_EQ(decimated.size(), 170U);
  EXPECT_TRUE(energy_exceeds_threshold(demodulated, 0.0F));
}

TEST(RealIqFixtureTest, ProducesValidatedGoldenFmAudio) {
  const auto fixture = source_dir() / "tests" / "iq-data" /
                       "run_001_106300000Hz_1152000sps_5s_49.6dB.sc16";
  const auto golden =
      source_dir() / "tests" / "iq-data" /
      "run_001_106300000Hz_1152000sps_5s_49.6dB_demod_48k_s16le.golden.s16";

  const auto audio = demodulate_fixture_audio_s16(fixture);
  const auto expected = read_s16le_file(golden);

  ASSERT_EQ(audio.size(), kExpectedAudioSamples);
  ASSERT_EQ(audio.size(), expected.size());
  EXPECT_EQ(fnv1a_64(expected), kExpectedAudioFnv1a);
  EXPECT_LE(max_abs_difference(audio, expected), 2);
  EXPECT_NEAR(rms_s16(audio), 0.36446, 0.0001);
  EXPECT_EQ(zero_crossings(audio), 9113U);
}
