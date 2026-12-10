#include "runtime.h"

#include "c2.h"
#include "dsp.h"

#include <boost/uuid/name_generator_sha1.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <nlohmann/json.hpp>
#include <rfmel/admin/AdminMEL.h>
#include <rfmel/admin/StatusControl.h>
#include <rfmel/admin/UCI_Control.h>
#include <rfmel/c2/C2MEL.h>
#include <rfmel/c2/ElementGroupCommand.h>
#include <rfmel/c2/JobDetail.h>
#include <rfmel/c2/JobRequest.h>
#include <rfmel/c2/VirtualAperture.h>
#include <rfmel/data/DataMEL.h>
#include <rfmel/data/ProductRxEndpoint.h>
#include <rfmel/factory/RFCreateFunctions.h>
#include <rfmel/jobs/JobEvent.h>
#include <rfmel/jobs/JobInterval.h>
#include <spdlog/spdlog.h>

#include <dlfcn.h>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <ios>
#include <limits>
#include <netinet/in.h>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>

namespace rf_fm_demod::runtime {
namespace {

constexpr float kInt16Scale = 32'768.0F;
constexpr std::array<std::size_t, 4U> kUuidHyphenPositions{8U, 13U, 18U, 23U};

extern "C" void handle_shutdown_signal(int /*signum*/) noexcept {
  g_shutdown_requested = 1;
}

void require_object(const nlohmann::json &document) {
  if (!document.is_object()) {
    throw std::invalid_argument("config file must contain a JSON object");
  }
}

[[nodiscard]] bool is_hex_digit(const char value) noexcept {
  return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f') ||
         (value >= 'A' && value <= 'F');
}

[[nodiscard]] bool is_valid_uci_uuid(const std::string &value) noexcept {
  if (value.size() != 36U) {
    return false;
  }
  for (const auto pos : kUuidHyphenPositions) {
    if (value[pos] != '-') {
      return false;
    }
  }
  for (std::size_t idx = 0; idx < value.size(); ++idx) {
    if (std::ranges::find(kUuidHyphenPositions, idx) !=
        kUuidHyphenPositions.end()) {
      continue;
    }
    if (!is_hex_digit(value[idx])) {
      return false;
    }
  }

  if (value == "00000000-0000-0000-0000-000000000000") {
    return true;
  }

  const auto version = value[14U];
  const auto variant = value[19U];
  return version >= '1' && version <= '5' &&
         (variant == '8' || variant == '9' || variant == 'a' ||
          variant == 'A' || variant == 'b' || variant == 'B');
}

[[nodiscard]] std::string required_string(const nlohmann::json &document,
                                          const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_string()) {
    throw std::invalid_argument(std::string(field_name) + " must be a string");
  }
  const auto value = document.at(field_name).get<std::string>();
  if (value.empty()) {
    throw std::invalid_argument(std::string(field_name) + " must not be empty");
  }
  return value;
}

[[nodiscard]] int required_int(const nlohmann::json &document,
                               const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_number_integer()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be an integer");
  }
  return document.at(field_name).get<int>();
}

[[nodiscard]] int optional_tcp_port(const nlohmann::json &document,
                                    const char *field_name) {
  if (!document.contains(field_name)) {
    return 0;
  }
  if (!document.at(field_name).is_number_integer()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be an integer TCP port");
  }
  const auto value = document.at(field_name).get<long long>();
  if (value < 0 || value > 65535) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be between 0 and 65535");
  }
  return static_cast<int>(value);
}

[[nodiscard]] std::uint32_t required_uint32(const nlohmann::json &document,
                                            const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_number_unsigned()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be an unsigned 32-bit integer");
  }
  const auto value = document.at(field_name).get<std::uint64_t>();
  if (value > std::numeric_limits<std::uint32_t>::max()) {
    throw std::invalid_argument(std::string(field_name) +
                                " exceeds 32-bit unsigned maximum");
  }
  return static_cast<std::uint32_t>(value);
}

[[nodiscard]] std::uint32_t required_sample_rate(const nlohmann::json &document,
                                                 const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_number_integer()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be an integer sample rate");
  }

  const auto value = document.at(field_name).get<long long>();
  if (value <= 0 || value > static_cast<long long>(
                                std::numeric_limits<std::uint32_t>::max())) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a positive 32-bit sample rate");
  }
  return static_cast<std::uint32_t>(value);
}

[[nodiscard]] double required_positive_double(const nlohmann::json &document,
                                              const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_number()) {
    throw std::invalid_argument(std::string(field_name) + " must be a number");
  }

  const auto value = document.at(field_name).get<double>();
  if (!std::isfinite(value) || value <= 0.0) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a positive finite number");
  }
  return value;
}

[[nodiscard]] std::vector<std::string>
required_string_array(const nlohmann::json &document, const char *field_name) {
  if (!document.contains(field_name)) {
    throw std::invalid_argument(std::string("missing required config field: ") +
                                field_name);
  }
  if (!document.at(field_name).is_array() || document.at(field_name).empty()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a non-empty string array");
  }

  std::vector<std::string> values;
  values.reserve(document.at(field_name).size());
  for (const auto &item : document.at(field_name)) {
    if (!item.is_string() || item.get<std::string>().empty()) {
      throw std::invalid_argument(std::string(field_name) +
                                  " must contain only non-empty strings");
    }
    values.push_back(item.get<std::string>());
  }
  return values;
}

[[nodiscard]] std::vector<std::string>
optional_string_array(const nlohmann::json &document, const char *field_name) {
  if (!document.contains(field_name)) {
    return {};
  }
  if (!document.at(field_name).is_array()) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a string array");
  }

  std::vector<std::string> values;
  values.reserve(document.at(field_name).size());
  for (const auto &item : document.at(field_name)) {
    if (!item.is_string() || item.get<std::string>().empty()) {
      throw std::invalid_argument(std::string(field_name) +
                                  " must contain only non-empty strings");
    }
    values.push_back(item.get<std::string>());
  }
  return values;
}

void validate_sample_rates(std::uint32_t iq_sample_rate_hz,
                           std::uint32_t audio_sample_rate_hz) {
  if (iq_sample_rate_hz % audio_sample_rate_hz != 0U) {
    throw std::invalid_argument("iq_sample_rate_hz must be an integer multiple "
                                "of audio_sample_rate_hz");
  }
}

void validate_owp_identifier(const std::string &value, const char *field_name) {
  if (!c2::is_owp_identifier(value)) {
    throw std::invalid_argument(std::string(field_name) +
                                " is not a valid OWP identifier");
  }
}

void apply_string_env_override(std::string &value, const char *env_name,
                               const char *field_name) {
  const char *const env_value = std::getenv(env_name);
  if (env_value == nullptr) {
    return;
  }
  if (std::string_view{env_value}.empty()) {
    throw std::invalid_argument(std::string(env_name) +
                                " must not be empty when set");
  }
  value = env_value;
  static_cast<void>(field_name);
}

int parse_port_text(std::string_view value, const char *field_name) {
  if (value.empty()) {
    throw std::invalid_argument(std::string(field_name) + " must not be empty");
  }

  unsigned int parsed = 0;
  const auto *const begin = value.data();
  const auto *const end = value.data() + value.size();
  const auto [parsed_end, error] = std::from_chars(begin, end, parsed);
  if (error != std::errc{} || parsed_end != end || parsed == 0U ||
      parsed > 65535U) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a TCP port in 1..65535");
  }
  return static_cast<int>(parsed);
}

[[nodiscard]] bool is_valid_ipv4_literal(std::string_view value) noexcept {
  int octets = 0;
  std::size_t start = 0;
  while (start < value.size()) {
    const auto end = value.find('.', start);
    const auto part =
        value.substr(start, end == std::string_view::npos ? value.size() - start
                                                          : end - start);
    if (part.empty() || part.size() > 3U) {
      return false;
    }
    int octet = 0;
    for (const char digit : part) {
      if (digit < '0' || digit > '9') {
        return false;
      }
      octet = (octet * 10) + (digit - '0');
    }
    if (octet > 255) {
      return false;
    }
    ++octets;
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return octets == 4;
}

[[nodiscard]] std::size_t uri_port_colon(const std::string &uri,
                                         const char *field_name) {
  constexpr std::string_view scheme = "ws://";
  if (!uri.starts_with(scheme)) {
    throw std::invalid_argument(std::string(field_name) +
                                " must use ws://<ipv4>:<port>[/path]");
  }
  const auto authority_begin = scheme.size();
  const auto path_begin = uri.find('/', authority_begin);
  const auto authority_end =
      path_begin == std::string::npos ? uri.size() : path_begin;
  const auto colon = uri.rfind(':', authority_end);
  if (colon == std::string::npos || colon < authority_begin ||
      colon + 1U >= authority_end) {
    throw std::invalid_argument(std::string(field_name) +
                                " must use ws://<ipv4>:<port>[/path]");
  }
  const auto host =
      std::string_view{uri}.substr(authority_begin, colon - authority_begin);
  if (!is_valid_ipv4_literal(host)) {
    throw std::invalid_argument(std::string(field_name) +
                                " must use an IPv4 literal host");
  }
  parse_port_text(
      std::string_view{uri}.substr(colon + 1U, authority_end - colon - 1U),
      field_name);
  return colon;
}

void apply_int_env_override(int &value, const char *env_name) {
  const char *const env_value = std::getenv(env_name);
  if (env_value == nullptr) {
    return;
  }
  if (env_value[0] == 0) {
    throw std::invalid_argument(std::string(env_name) + " must not be empty");
  }

  std::string_view env_str{env_value};
  unsigned int parsed = 0;
  const auto *const begin = env_str.data();
  const auto *const end = env_str.data() + env_str.size();
  const auto [parsed_end, error] = std::from_chars(begin, end, parsed);
  if (error != std::errc{} || parsed_end != end || parsed > 65535U) {
    throw std::invalid_argument(std::string(env_name) +
                                " must be an integer between 0 and 65535");
  }

  value = static_cast<int>(parsed);
}

void validate_owp_uri(const std::string &uri, const char *field_name) {
  static_cast<void>(uri_port_colon(uri, field_name));
}

void apply_port_env_override_to_owp_uri(std::string &uri,
                                        const char *env_name) {
  const char *const env_value = std::getenv(env_name);
  if (env_value == nullptr) {
    return;
  }
  const auto port = parse_port_text(env_value, env_name);
  const auto colon = uri_port_colon(uri, "owp_uri");
  const auto path_begin = uri.find('/', colon + 1U);
  const auto authority_end =
      path_begin == std::string::npos ? uri.size() : path_begin;
  uri.replace(colon + 1U, authority_end - colon - 1U, std::to_string(port));
}

void validate_uuid(const std::string &value, const char *field_name) {
  if (!is_valid_uci_uuid(value)) {
    throw std::invalid_argument(std::string(field_name) +
                                " must be a UCI UUID string");
  }
}

[[nodiscard]] std::int16_t float_to_s16(const float sample) {
  const auto clamped = std::clamp(sample, -1.0F, 1.0F);
  return static_cast<std::int16_t>(std::lrint(clamped * 32767.0F));
}

[[nodiscard]] std::string dynamic_loader_error() {
  const char *const error = dlerror();
  if (error == nullptr) {
    return "unknown dynamic loader error";
  }
  return error;
}

[[nodiscard]] std::string
required_registry_string(const nlohmann::json &entry, const char *field_name,
                         const int rf_mel_id,
                         const std::filesystem::path &registry_path) {
  if (!entry.contains(field_name)) {
    throw RfMelFatalStartupError("RF MEL registry entry id " +
                                 std::to_string(rf_mel_id) + " is missing " +
                                 field_name + " in " + registry_path.string());
  }
  if (!entry.at(field_name).is_string()) {
    throw RfMelFatalStartupError(
        "RF MEL registry entry id " + std::to_string(rf_mel_id) + " field " +
        field_name + " is not a string in " + registry_path.string());
  }
  const auto value = entry.at(field_name).get<std::string>();
  if (value.empty()) {
    throw RfMelFatalStartupError(
        "RF MEL registry entry id " + std::to_string(rf_mel_id) + " field " +
        field_name + " must not be empty in " + registry_path.string());
  }
  return value;
}

} // namespace

std::size_t AppConfig::decimation_factor() const {
  return static_cast<std::size_t>(iq_sample_rate_hz / audio_sample_rate_hz);
}

std::string next_runtime_run_nonce() noexcept {
  static std::atomic<std::uint64_t> run_seq{1U};
  const std::uint64_t seq = run_seq.fetch_add(1U, std::memory_order_relaxed);
  const auto sys_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
  const auto steady_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
  std::uint64_t z = seq * 0x9E3779B97F4A7C15ULL + (sys_ns ^ steady_ns);
  z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
  const std::uint64_t mixed = (z ^ (z >> 31U)) ^ (seq << 32U);

  std::ostringstream out;
  out << std::hex << std::setw(16) << std::setfill('0') << mixed << '-'
      << std::dec << seq;
  return out.str();
}

std::filesystem::path parse_config_path(int argc, const char *const argv[]) {
  if (argc != 3 || std::string(argv[1]) != "--config" ||
      std::string(argv[2]).empty()) {
    throw std::invalid_argument("usage: rf-fm-demod --config <path>");
  }
  return std::filesystem::path(argv[2]);
}

void configure_runtime_signal_handling() {
  if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
    throw std::runtime_error("failed to ignore SIGPIPE");
  }
  struct sigaction action{};
  action.sa_handler = handle_shutdown_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  if (sigaction(SIGTERM, &action, nullptr) != 0) {
    throw std::runtime_error("failed to install SIGTERM handler");
  }
  if (sigaction(SIGINT, &action, nullptr) != 0) {
    throw std::runtime_error("failed to install SIGINT handler");
  }
}

bool wait_for_runtime_retry(const std::chrono::milliseconds delay) noexcept {
  const auto deadline = std::chrono::steady_clock::now() + delay;
  while (!shutdown_requested()) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return true;
    }
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    std::this_thread::sleep_for(
        std::min(remaining, std::chrono::milliseconds{50}));
  }
  return false;
}

AppConfig load_config(const std::filesystem::path &path) {
  std::ifstream input(path);
  if (!input) {
    throw std::runtime_error("failed to open config file: " + path.string());
  }

  try {
    const auto document = nlohmann::json::parse(input);
    require_object(document);

    AppConfig config{
        .rf_mel_registry_path =
            required_string(document, "rf_mel_registry_path"),
        .rf_mel_id = required_int(document, "rf_mel_id"),
        .iq_sample_rate_hz =
            required_sample_rate(document, "iq_sample_rate_hz"),
        .audio_sample_rate_hz =
            required_sample_rate(document, "audio_sample_rate_hz"),
        .audio_output_tcp_port =
            optional_tcp_port(document, "audio_output_tcp_port"),
        .owp_uri = required_string(document, "owp_uri"),
        .owp_service_id = required_string(document, "owp_service_id"),
        .owp_schema_version = required_string(document, "owp_schema_version"),
        .owp_versions = required_string_array(document, "owp_versions"),
        .virtual_aperture_definition_id =
            required_uint32(document, "virtual_aperture_definition_id"),
        .capability_ids = optional_string_array(document, "capability_ids"),
        .position_subscription_id =
            required_string(document, "position_subscription_id"),
        .position_topic = required_string(document, "position_topic"),
        .signal_topic = required_string(document, "signal_topic"),
        .service_status_topic =
            required_string(document, "service_status_topic"),
        .energy_threshold =
            required_positive_double(document, "energy_threshold"),
        .report_rate_limit_hz =
            required_positive_double(document, "report_rate_limit_hz"),
        .service_status_rate_hz =
            required_positive_double(document, "service_status_rate_hz"),
        .center_frequency_hz =
            required_positive_double(document, "center_frequency_hz"),
        .system_name = required_string(document, "system_name"),
        .service_name = required_string(document, "service_name"),
        .namespace_uuid = required_string(document, "namespace_uuid"),
        .mission_name = required_string(document, "mission_name"),
        .mission_uuid = "",
        .system_uuid = "",
        .service_uuid = "",
        .run_nonce = "",
    };
    apply_string_env_override(config.owp_uri, "RF_FM_SKILL_OWP_URI", "owp_uri");
    apply_port_env_override_to_owp_uri(config.owp_uri, "RF_FM_SKILL_OWP_PORT");
    validate_owp_uri(config.owp_uri, "owp_uri");

    apply_int_env_override(config.audio_output_tcp_port,
                           "RF_FM_SKILL_AUDIO_TCP_PORT");
    apply_string_env_override(config.audio_output_tcp_address,
                              "RF_FM_SKILL_AUDIO_TCP_ADDRESS",
                              "audio_output_tcp_address");
    in_addr parsed_audio_addr{};
    if (::inet_pton(AF_INET, config.audio_output_tcp_address.c_str(),
                    &parsed_audio_addr) != 1) {
      throw std::invalid_argument(
          "RF_FM_SKILL_AUDIO_TCP_ADDRESS must be a valid IPv4 address");
    }

    validate_sample_rates(config.iq_sample_rate_hz,
                          config.audio_sample_rate_hz);
    validate_owp_identifier(config.owp_service_id, "owp_service_id");
    validate_owp_identifier(config.position_subscription_id,
                            "position_subscription_id");
    validate_owp_identifier(config.position_topic, "position_topic");
    validate_owp_identifier(config.signal_topic, "signal_topic");
    validate_owp_identifier(config.service_status_topic,
                            "service_status_topic");

    if (const char *env_namespace = std::getenv("NAMESPACE_UUID")) {
      config.namespace_uuid = env_namespace;
    }
    if (const char *env_mission = std::getenv("RF_FM_SKILL_MISSION_NAME")) {
      if (std::string_view{env_mission}.empty()) {
        throw std::invalid_argument(
            "RF_FM_SKILL_MISSION_NAME must not be empty when set");
      }
      config.mission_name = env_mission;
    }

    validate_uuid(config.namespace_uuid, "namespace_uuid");
    for (const auto &cap : config.capability_ids) {
      validate_uuid(cap, "capability_ids element");
    }

    boost::uuids::string_generator string_gen;
    const auto ns_uuid = string_gen(config.namespace_uuid);
    boost::uuids::name_generator_sha1 name_gen(ns_uuid);

    config.mission_uuid =
        boost::uuids::to_string(name_gen(config.mission_name));
    config.system_uuid = boost::uuids::to_string(name_gen(config.system_name));
    config.service_uuid = boost::uuids::to_string(
        name_gen(config.system_name + ".service." + config.service_name));
    config.run_nonce = next_runtime_run_nonce();

    return config;
  } catch (const nlohmann::json::exception &error) {
    throw std::runtime_error("failed to parse config file: " +
                             std::string(error.what()));
  }
}

RateLimiter::RateLimiter(const double max_rate_hz)
    : min_interval_(1.0 / max_rate_hz) {
  if (!std::isfinite(max_rate_hz) || max_rate_hz <= 0.0) {
    throw std::invalid_argument("max_rate_hz must be a positive finite number");
  }
}

bool RateLimiter::allow(std::chrono::steady_clock::time_point now) noexcept {
  if (!last_allowed_.has_value() || now - *last_allowed_ >= min_interval_) {
    last_allowed_ = now;
    return true;
  }
  return false;
}

std::chrono::duration<double> RateLimiter::min_interval() const noexcept {
  return min_interval_;
}

bool should_publish_detection(std::span<const float> audio,
                              const float energy_threshold,
                              RateLimiter &limiter,
                              std::chrono::steady_clock::time_point now) {
  return dsp::energy_exceeds_threshold(audio, energy_threshold) &&
         limiter.allow(now);
}

bool squelch_audio_if_below_threshold(std::span<float> audio,
                                      const double iq_power,
                                      const double energy_threshold) noexcept {
  if (std::isfinite(iq_power) && iq_power > energy_threshold) {
    return true;
  }
  std::fill(audio.begin(), audio.end(), 0.0F);
  return false;
}

bool publish_detection_if_allowed(std::span<const float> audio,
                                  const AppConfig &config, RateLimiter &limiter,
                                  std::chrono::steady_clock::time_point now,
                                  std::string_view timestamp,
                                  c2::DataC2Client &c2_client,
                                  std::uint64_t &report_count,
                                  const std::optional<double> iq_power) {
  const bool allowed =
      iq_power.has_value()
          ? (std::isfinite(*iq_power) && *iq_power > config.energy_threshold &&
             limiter.allow(now))
          : should_publish_detection(
                audio, static_cast<float>(config.energy_threshold), limiter,
                now);
  if (!allowed) {
    return false;
  }

  const std::string resolved_timestamp =
      timestamp.empty() ? current_utc_timestamp() : std::string{timestamp};

  report_count++;

  boost::uuids::string_generator string_gen;
  const auto svc_uuid = string_gen(config.service_uuid);
  boost::uuids::name_generator_sha1 name_gen(svc_uuid);

  const std::string suffix =
      (config.run_nonce.empty() ? std::string{} : config.run_nonce + ".") +
      resolved_timestamp + "." + std::to_string(report_count);
  const auto signal_report_uuid =
      boost::uuids::to_string(name_gen("SignalReport." + suffix));
  const auto signal_uuid =
      boost::uuids::to_string(name_gen("Signal." + suffix));

  const auto signal_report = c2::make_signal_report(
      config.mission_uuid, config.mission_name, config.system_uuid,
      config.service_uuid, signal_report_uuid, signal_uuid, resolved_timestamp,
      config.owp_schema_version, config.center_frequency_hz,
      c2_client.latest_position_report());
  c2_client.publish_signal_report(signal_report);
  return true;
}

std::string_view service_status_state(const bool ready,
                                      const bool has_error) noexcept {
  if (has_error) {
    return "DEGRADED";
  }
  return ready ? "NORMAL" : "INITIALIZING";
}

void publish_service_status(
    const std::shared_ptr<c2::DataC2Client> &c2_client, const AppConfig &config,
    const std::chrono::steady_clock::time_point start_time,
    const std::string_view state) {
  const auto now = std::chrono::steady_clock::now();
  const auto uptime =
      std::chrono::duration_cast<std::chrono::seconds>(now - start_time);
  const auto status = c2::make_service_status(
      config.mission_uuid, config.mission_name, config.system_uuid,
      config.service_uuid, config.service_name, current_utc_timestamp(),
      config.owp_schema_version, state,
      static_cast<std::uint64_t>(uptime.count()));
  c2_client->publish_service_status(status);
  spdlog::debug("Published ServiceStatus state={} uptime_seconds={}", state,
                uptime.count());
}

void publish_periodic_service_status(
    std::stop_token stop_token, std::shared_ptr<c2::DataC2Client> c2_client,
    AppConfig config, std::shared_ptr<std::atomic_bool> runtime_ready,
    const std::chrono::steady_clock::time_point start_time,
    RuntimeFailure &failure) {
  try {
    const auto period =
        std::chrono::duration<double>(1.0 / config.service_status_rate_hz);
    while (!stop_token.stop_requested()) {
      if (!wait_for_stop(stop_token, period)) {
        break;
      }
      if (failure.has_error()) {
        break;
      }
      const auto state =
          service_status_state(runtime_ready->load(), failure.has_error());
      publish_service_status(c2_client, config, start_time, state);
    }
  } catch (...) {
    failure.record(std::current_exception());
  }
}

std::string current_utc_timestamp() {
  const auto now = std::chrono::system_clock::now();
  const auto time = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
  gmtime_r(&time, &utc);

  std::ostringstream output;
  output << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
  return output.str();
}

RfMelRegistryEntry
load_rf_mel_registry_entry(const std::filesystem::path &registry_path,
                           const int rf_mel_id) {
  std::ifstream input(registry_path);
  if (!input) {
    throw RfMelFatalStartupError("failed to open RF MEL registry: " +
                                 registry_path.string());
  }

  nlohmann::json registry;
  try {
    input >> registry;
  } catch (const nlohmann::json::exception &error) {
    throw RfMelFatalStartupError("failed to parse RF MEL registry: " +
                                 std::string(error.what()));
  }

  if (!registry.is_object()) {
    throw RfMelFatalStartupError(
        "RF MEL registry must contain a JSON object: " +
        registry_path.string());
  }

  const auto id_key = std::to_string(rf_mel_id);
  if (!registry.contains(id_key)) {
    throw RfMelFatalStartupError("RF MEL registry entry id " + id_key +
                                 " not found in " + registry_path.string());
  }

  const auto &entry = registry.at(id_key);
  if (!entry.is_object()) {
    throw RfMelFatalStartupError("RF MEL registry entry id " + id_key +
                                 " must be an object in " +
                                 registry_path.string());
  }

  return RfMelRegistryEntry{.id = rf_mel_id,
                            .config = required_registry_string(
                                entry, "config", rf_mel_id, registry_path),
                            .library = required_registry_string(
                                entry, "library", rf_mel_id, registry_path)};
}

RfMelLibrary::RfMelLibrary(RfMelRegistryEntry entry)
    : entry_(std::move(entry)),
      handle_(dlopen(entry_.library.c_str(), RTLD_NOW | RTLD_LOCAL)) {
  if (handle_ == nullptr) {
    throw RfMelFatalStartupError("failed to load RF MEL library '" +
                                 entry_.library +
                                 "': " + dynamic_loader_error());
  }
}

RfMelLibrary::~RfMelLibrary() {
  if (handle_ != nullptr) {
    static_cast<void>(dlclose(handle_));
  }
}

RfMelLibrary::RfMelLibrary(RfMelLibrary &&other) noexcept
    : entry_(std::move(other.entry_)),
      handle_(std::exchange(other.handle_, nullptr)) {}

RfMelLibrary &RfMelLibrary::operator=(RfMelLibrary &&other) noexcept {
  if (this != &other) {
    if (handle_ != nullptr) {
      static_cast<void>(dlclose(handle_));
    }
    entry_ = std::move(other.entry_);
    handle_ = std::exchange(other.handle_, nullptr);
  }
  return *this;
}

void *RfMelLibrary::resolve_symbol(const std::string_view symbol_name) const {
  dlerror();
  void *const symbol = dlsym(handle_, std::string{symbol_name}.c_str());
  const char *const symbol_error = dlerror();
  if (symbol_error != nullptr) {
    throw RfMelFatalStartupError("failed to resolve RF MEL symbol " +
                                 std::string{symbol_name} + " in '" +
                                 entry_.library + "': " + symbol_error);
  }
  if (symbol == nullptr) {
    throw RfMelFatalStartupError("RF MEL symbol " + std::string{symbol_name} +
                                 " resolved to null in '" + entry_.library +
                                 "'");
  }
  return symbol;
}

std::shared_ptr<ams::iface::rfmel::AdminMEL>
RfMelLibrary::create_admin_mel() const {
  void *const symbol = resolve_symbol("createAdminMEL");
  ams::iface::rfmel::fnAdminMEL factory = nullptr;
  static_assert(sizeof(factory) == sizeof(symbol));
  std::memcpy(&factory, &symbol, sizeof(factory));
  auto admin_mel = factory(entry_.config);
  if (!admin_mel) {
    throw std::runtime_error(
        "RF MEL createAdminMEL returned null for config '" + entry_.config +
        "'");
  }
  return admin_mel;
}

std::shared_ptr<ams::iface::rfmel::DataMEL>
RfMelLibrary::create_data_mel() const {
  void *const symbol = resolve_symbol("createDataMEL");
  ams::iface::rfmel::fnDataMEL factory = nullptr;
  static_assert(sizeof(factory) == sizeof(symbol));
  std::memcpy(&factory, &symbol, sizeof(factory));
  auto data_mel = factory(entry_.config);
  if (!data_mel) {
    throw std::runtime_error("RF MEL createDataMEL returned null for config '" +
                             entry_.config + "'");
  }
  return data_mel;
}

std::shared_ptr<ams::iface::rfmel::C2MEL> RfMelLibrary::create_c2_mel() const {
  void *const symbol = resolve_symbol("createC2MEL");
  ams::iface::rfmel::fnC2MEL factory = nullptr;
  static_assert(sizeof(factory) == sizeof(symbol));
  std::memcpy(&factory, &symbol, sizeof(factory));
  auto c2_mel = factory(entry_.config);
  if (!c2_mel) {
    throw std::runtime_error("RF MEL createC2MEL returned null for config '" +
                             entry_.config + "'");
  }
  return c2_mel;
}

const RfMelRegistryEntry &RfMelLibrary::entry() const noexcept {
  return entry_;
}

struct LoadedRfMelOwner {
  explicit LoadedRfMelOwner(RfMelRegistryEntry entry_in)
      : library(std::move(entry_in)), admin_mel(library.create_admin_mel()),
        data_mel(library.create_data_mel()), c2_mel(library.create_c2_mel()) {}

  RfMelLibrary library;
  std::shared_ptr<ams::iface::rfmel::AdminMEL> admin_mel;
  std::shared_ptr<ams::iface::rfmel::DataMEL> data_mel;
  std::shared_ptr<ams::iface::rfmel::C2MEL> c2_mel;
};

RfMelHandles load_rf_mel_handles(RfMelRegistryEntry entry) {
  auto owner = std::make_shared<LoadedRfMelOwner>(std::move(entry));
  auto *const admin_mel = owner->admin_mel.get();
  auto *const data_mel = owner->data_mel.get();
  auto *const c2_mel = owner->c2_mel.get();
  return RfMelHandles{
      .admin_mel =
          std::shared_ptr<ams::iface::rfmel::AdminMEL>(owner, admin_mel),
      .data_mel = std::shared_ptr<ams::iface::rfmel::DataMEL>(owner, data_mel),
      .c2_mel =
          std::shared_ptr<ams::iface::rfmel::C2MEL>(std::move(owner), c2_mel)};
}

std::shared_ptr<ams::iface::rfmel::DataMEL>
load_rf_mel_data_mel(RfMelRegistryEntry entry) {
  struct LoadedDataMelOwner {
    explicit LoadedDataMelOwner(RfMelRegistryEntry entry_in)
        : library(std::move(entry_in)), data_mel(library.create_data_mel()) {}

    RfMelLibrary library;
    std::shared_ptr<ams::iface::rfmel::DataMEL> data_mel;
  };

  auto owner = std::make_shared<LoadedDataMelOwner>(std::move(entry));
  auto *const data_mel = owner->data_mel.get();
  return {std::move(owner), data_mel};
}

std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint>
create_product_rx_endpoint_with_retry(
    const std::shared_ptr<ams::iface::rfmel::DataMEL> &data_mel,
    const std::uint64_t max_attempts,
    const std::chrono::steady_clock::duration retry_delay) {
  if (!data_mel) {
    throw std::runtime_error("RF MEL DataMEL is unavailable");
  }
  if (max_attempts == 0U) {
    throw std::invalid_argument("max_attempts must be greater than zero");
  }

  std::string last_error;
  for (std::uint64_t attempt = 1; attempt <= max_attempts; ++attempt) {
    try {
      constexpr auto max_frame_bytes =
          kMaxIqFrameSamples * sizeof(ams::iface::rfmel::MELComplex<int16_t>);
      auto rx_endpoint_result =
          data_mel
              ->createProductRxEndpoint(
                  ams::iface::rfmel::JobDataFormat::ComplexINT16,
                  max_frame_bytes, nullptr)
              .get();

      if (rx_endpoint_result) {
        if (attempt > 1U) {
          spdlog::info("created ProductRxEndpoint after {} attempts", attempt);
        }
        return rx_endpoint_result.get();
      }

      last_error = rx_endpoint_result.getError().getDescription();
    } catch (const std::exception &error) {
      last_error = error.what();
    } catch (...) {
      last_error = "unknown error";
    }

    if (last_error.empty()) {
      last_error = "no error description provided";
    }

    if (attempt < max_attempts) {
      spdlog::warn("failed to create ProductRxEndpoint (attempt {} of {}): {}; "
                   "retrying",
                   attempt, max_attempts, last_error);
      if (!wait_for_runtime_retry(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  retry_delay))) {
        throw std::runtime_error("shutdown requested during endpoint retry");
      }
    }
  }

  throw std::runtime_error("failed to create ProductRxEndpoint after " +
                           std::to_string(max_attempts) +
                           " attempts: " + last_error);
}

std::shared_ptr<ams::iface::rfmel::JobDetail> request_idd_receive_flow(
    const std::shared_ptr<ams::iface::rfmel::C2MEL> &c2_mel,
    const AppConfig &config, std::uint32_t rx_endpoint_id) {
  if (!c2_mel) {
    throw RfMelControlPathError("RF MEL C2MEL is unavailable");
  }

  std::vector<ams::iface::mel::UCI_ID> capabilities;
  boost::uuids::string_generator gen;
  for (const auto &cap : config.capability_ids) {
    auto buuid = gen(cap);
    std::array<std::uint8_t, 16> id_bytes;
    std::copy(buuid.begin(), buuid.end(), id_bytes.begin());
    capabilities.emplace_back(id_bytes, "Capability");
  }

  auto va_future = c2_mel->requestVirtualAperture(
      config.virtual_aperture_definition_id, 1, {}, "", capabilities);
  auto va_res = va_future.get();
  if (!va_res) {
    throw RfMelControlPathError("RF MEL rejected VirtualAperture request: " +
                                va_res.getError().getDescription());
  }
  auto va = va_res.get();

  ams::iface::rfmel::JobRequest job_req;
  job_req.setPriority(1);

  const auto labels = va->getElementGroupLabels();
  for (const auto &label : labels) {
    auto cmd = va->createElementGroupCommand(label);
    if (cmd->getMode() == ams::iface::rfmel::Mode::RX) {
      cmd->addEndpointIDs({rx_endpoint_id});
      job_req.addElementGroup(cmd);
    }
  }

  if (job_req.getElementGroups().empty()) {
    throw RfMelControlPathError("VirtualAperture has no RX element groups");
  }

  auto job_future = va->requestJob(job_req);
  auto job_res = job_future.get();
  if (!job_res) {
    throw RfMelControlPathError("RF MEL rejected JobRequest: " +
                                job_res.getError().getDescription());
  }
  return job_res.get();
}

bool wait_for_stop(std::stop_token stop_token,
                   std::chrono::duration<double> period) {
  if (stop_token.stop_requested()) {
    return false;
  }
  std::mutex mutex;
  std::condition_variable_any cond;
  std::unique_lock lock{mutex};
  static_cast<void>(
      cond.wait_for(lock, stop_token, period, [] { return false; }));
  return !stop_token.stop_requested();
}

void feed_job_intervals(
    std::stop_token stop_token,
    std::shared_ptr<ams::iface::rfmel::JobDetail> job_detail,
    const AppConfig &config, RuntimeFailure &failure) {
  try {
    job_detail->finalize();

    std::uint32_t interval_id = 1U;
    constexpr auto kIntervalDurationFs =
        10'000'000'000'000'000ULL; // 10 seconds
    const auto feed_period = std::chrono::seconds{5};

    while (!stop_token.stop_requested()) {
      ams::iface::rfmel::ReceiveEvent rx_event;
      rx_event.setCenterFrequency(config.center_frequency_hz);
      rx_event.setSampleFrequency(config.iq_sample_rate_hz);
      rx_event.setDuration(ams::util::math::Femtoseconds(kIntervalDurationFs));

      ams::iface::rfmel::JobInterval interval;
      interval.setIntervalID(interval_id++);
      interval.getSequence().getRxEvents().push_back(rx_event);
      interval.getSequence().setDuration(
          ams::util::math::Femtoseconds(kIntervalDurationFs));

      job_detail->addJobIntervals({interval});

      if (!wait_for_stop(stop_token, feed_period)) {
        break;
      }
    }
  } catch (...) {
    failure.record(std::current_exception());
  }
}

ThreadSafeIqQueue::ThreadSafeIqQueue(const std::size_t max_capacity)
    : max_capacity_(max_capacity) {
  if (max_capacity == 0U) {
    throw std::invalid_argument("queue capacity must be greater than zero");
  }
}

void ThreadSafeIqQueue::push(IqFrame frame) {
  std::unique_lock lock(mutex_);
  if (queue_.size() >= max_capacity_) {
    queue_.pop();
  }
  queue_.push(std::move(frame));
  cond_.notify_one();
}

IqFrame ThreadSafeIqQueue::pop() {
  std::unique_lock lock(mutex_);
  cond_.wait(lock, [this]() { return !queue_.empty(); });
  auto frame = std::move(queue_.front());
  queue_.pop();
  return frame;
}

std::optional<IqFrame> ThreadSafeIqQueue::try_pop() {
  std::unique_lock lock(mutex_);
  if (queue_.empty()) {
    return std::nullopt;
  }
  auto frame = std::move(queue_.front());
  queue_.pop();
  return frame;
}

std::optional<IqFrame>
ThreadSafeIqQueue::pop_for(const std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  std::unique_lock lock(mutex_);
  while (queue_.empty()) {
    if (shutdown_requested()) {
      return std::nullopt;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return std::nullopt;
    }
    const auto slice = std::min(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now),
        std::chrono::milliseconds{100});
    static_cast<void>(
        cond_.wait_for(lock, std::max(slice, std::chrono::milliseconds{1}),
                       [this]() { return !queue_.empty(); }));
  }
  auto frame = std::move(queue_.front());
  queue_.pop();
  return frame;
}

std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                   ams::iface::rfmel::JobDataPointer, std::size_t)>
create_rx_callback(std::weak_ptr<ThreadSafeIqQueue> queue) {
  return [queue = std::move(queue)](
             std::shared_ptr<ams::iface::rfmel::ProductRxMetadata> metadata,
             const ams::iface::rfmel::JobDataPointer data_ptr,
             const std::size_t count) {
    auto locked_queue = queue.lock();
    if (!locked_queue) {
      return;
    }
    if (std::holds_alternative<ams::iface::rfmel::MELComplex<int16_t> *>(
            data_ptr)) {
      const auto *const ptr =
          std::get<ams::iface::rfmel::MELComplex<int16_t> *>(data_ptr);
      if (ptr == nullptr) {
        spdlog::warn("received null data pointer in RF MEL callback");
        return;
      }
      if (count == 0U) {
        spdlog::warn("received empty RF MEL callback frame");
        return;
      }
      if (count > kMaxIqFrameSamples) {
        spdlog::warn("dropped oversized RF MEL callback frame: samples={} "
                     "max_samples={}",
                     count, kMaxIqFrameSamples);
        return;
      }
      std::vector<ams::iface::rfmel::MELComplex<int16_t>> frame(ptr,
                                                                ptr + count);
      locked_queue->push(IqFrame{std::move(frame), std::move(metadata)});
    } else {
      spdlog::warn("received unexpected data format in RF MEL callback");
    }
  };
}

std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                   ams::iface::rfmel::JobDataPointer, std::size_t)>
create_rx_callback(ThreadSafeIqQueue &queue) {
  return
      [&queue](std::shared_ptr<ams::iface::rfmel::ProductRxMetadata> metadata,
               const ams::iface::rfmel::JobDataPointer data_ptr,
               const std::size_t count) {
        if (std::holds_alternative<ams::iface::rfmel::MELComplex<int16_t> *>(
                data_ptr)) {
          const auto *const ptr =
              std::get<ams::iface::rfmel::MELComplex<int16_t> *>(data_ptr);
          if (ptr == nullptr) {
            spdlog::warn("received null data pointer in RF MEL callback");
            return;
          }
          if (count == 0U) {
            spdlog::warn("received empty RF MEL callback frame");
            return;
          }
          if (count > kMaxIqFrameSamples) {
            spdlog::warn("dropped oversized RF MEL callback frame: samples={} "
                         "max_samples={}",
                         count, kMaxIqFrameSamples);
            return;
          }
          std::vector<ams::iface::rfmel::MELComplex<int16_t>> frame(
              ptr, ptr + count);
          queue.push(IqFrame{std::move(frame), std::move(metadata)});
        } else {
          spdlog::warn("received unexpected data format in RF MEL callback");
        }
      };
}

RxEndpointQueueBinding::RxEndpointQueueBinding(
    std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint> endpoint,
    const std::size_t queue_capacity)
    : queue_(std::make_shared<ThreadSafeIqQueue>(queue_capacity)),
      callback_(create_rx_callback(std::weak_ptr<ThreadSafeIqQueue>(queue_))),
      endpoint_(std::move(endpoint)) {
  if (!endpoint_) {
    throw std::runtime_error("RF MEL ProductRxEndpoint is unavailable");
  }
  endpoint_->setDataReadyCallback(callback_);
}

RxEndpointQueueBinding::~RxEndpointQueueBinding() {
  if (endpoint_ && endpoint_.use_count() > 1) {
    std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                       ams::iface::rfmel::JobDataPointer, std::size_t)>
        cleared = nullptr;
    endpoint_->setDataReadyCallback(cleared);
  }
}

ThreadSafeIqQueue &RxEndpointQueueBinding::queue() noexcept { return *queue_; }

std::vector<std::complex<float>> mel_complex_to_float(
    std::span<const ams::iface::rfmel::MELComplex<int16_t>> samples) {
  std::vector<std::complex<float>> output;
  output.reserve(samples.size());
  for (const auto &sample : samples) {
    const auto i = static_cast<float>(sample.real()) / kInt16Scale;
    const auto q = static_cast<float>(sample.imag()) / kInt16Scale;
    output.emplace_back(i, q);
  }
  return output;
}

std::vector<std::uint8_t> float_audio_to_s16le(std::span<const float> samples) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(samples.size() * 2U);
  for (const auto sample : samples) {
    const auto value = static_cast<std::uint16_t>(float_to_s16(sample));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
  }
  return bytes;
}

TcpAudioSink::TcpAudioSink(int port, std::string bind_address) noexcept
    : port_(port), bind_address_(std::move(bind_address)) {
  open_listener();
}

TcpAudioSink::~TcpAudioSink() {
  close_client();
  close_listener();
}

void TcpAudioSink::write(std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.empty() || listen_fd_ < 0) {
    return;
  }

  accept_client_if_needed();
  if (client_fd_ < 0) {
    return;
  }

  const auto *data = reinterpret_cast<const char *>(bytes.data());
  auto remaining = bytes.size();
  while (remaining > 0U) {
    const auto sent = ::send(client_fd_, data, remaining, MSG_NOSIGNAL);
    if (sent > 0) {
      const auto count = static_cast<std::size_t>(sent);
      data += count;
      remaining -= count;
      continue;
    }

    if (sent < 0 && errno == EINTR) {
      continue;
    }

    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      spdlog::debug("audio TCP client would block; dropping {} PCM bytes",
                    remaining);
      return;
    }

    const auto error_number = errno;
    close_client();
    spdlog::warn("audio TCP client disconnected: {}; dropping audio until a "
                 "client connects",
                 sent < 0 ? std::strerror(error_number) : "socket closed");
    return;
  }
}

void TcpAudioSink::open_listener() noexcept {
  if (port_ <= 0) {
    return;
  }

  listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (listen_fd_ < 0) {
    spdlog::warn("failed to create audio TCP listener on port {}: {}", port_,
                 std::strerror(errno));
    return;
  }

  int reuse = 1;
  static_cast<void>(::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse,
                                 sizeof(reuse)));

  const char *bind_addr =
      bind_address_.empty() ? "127.0.0.1" : bind_address_.c_str();

  sockaddr_in address{};
  address.sin_family = AF_INET;
  if (::inet_pton(AF_INET, bind_addr, &address.sin_addr) != 1) {
    close_listener();
    spdlog::warn("invalid audio TCP bind address '{}'", bind_addr);
    return;
  }
  address.sin_port = htons(static_cast<std::uint16_t>(port_));

  if (::bind(listen_fd_, reinterpret_cast<const sockaddr *>(&address),
             sizeof(address)) < 0) {
    const auto error_number = errno;
    close_listener();
    spdlog::warn("failed to bind audio TCP listener on {}:{}: {}", bind_addr,
                 port_, std::strerror(error_number));
    return;
  }

  if (::listen(listen_fd_, 1) < 0) {
    const auto error_number = errno;
    close_listener();
    spdlog::warn("failed to listen on audio TCP port {}: {}", port_,
                 std::strerror(error_number));
    return;
  }

  spdlog::info("audio TCP stream listening on {}:{}", bind_addr, port_);
}

void TcpAudioSink::accept_client_if_needed() noexcept {
  if (client_fd_ >= 0 || listen_fd_ < 0) {
    return;
  }

  sockaddr_in address{};
  socklen_t address_len = sizeof(address);
  const auto fd = ::accept4(listen_fd_, reinterpret_cast<sockaddr *>(&address),
                            &address_len, SOCK_NONBLOCK);
  if (fd >= 0) {
    client_fd_ = fd;
    spdlog::info("audio TCP client connected; streaming PCM on port {}", port_);
    return;
  }

  if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
    spdlog::warn("failed to accept audio TCP client on port {}: {}", port_,
                 std::strerror(errno));
  }
}

void TcpAudioSink::close_client() noexcept {
  if (client_fd_ >= 0) {
    static_cast<void>(::close(client_fd_));
    client_fd_ = -1;
  }
}

void TcpAudioSink::close_listener() noexcept {
  if (listen_fd_ >= 0) {
    static_cast<void>(::close(listen_fd_));
    listen_fd_ = -1;
  }
}
} // namespace rf_fm_demod::runtime
