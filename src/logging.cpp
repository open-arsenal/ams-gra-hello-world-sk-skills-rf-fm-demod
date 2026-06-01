#include "logging.h"

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace rf_fm_demod::logging {
namespace {

constexpr const char *kLogLevelEnv = "RF_FM_SKILL_LOG_LEVEL";

[[nodiscard]] spdlog::level::level_enum
parse_log_level(std::string_view value) {
  if (value == "info") {
    return spdlog::level::info;
  }
  if (value == "debug") {
    return spdlog::level::debug;
  }
  if (value == "trace") {
    return spdlog::level::trace;
  }
  throw std::invalid_argument(
      "RF_FM_SKILL_LOG_LEVEL must be one of: info, debug, trace");
}

} // namespace

void configure_logging_from_environment() {
  auto logger = spdlog::get("rf-fm-demod");
  if (!logger) {
    logger = spdlog::stderr_color_mt("rf-fm-demod");
  }
  spdlog::set_default_logger(std::move(logger));
  spdlog::set_pattern("%Y-%m-%dT%H:%M:%S.%e [%^%l%$] %v");
  spdlog::flush_on(spdlog::level::warn);

  spdlog::level::level_enum level = spdlog::level::info;
  if (const char *value = std::getenv(kLogLevelEnv); value != nullptr) {
    if (std::string_view{value}.empty()) {
      throw std::invalid_argument("RF_FM_SKILL_LOG_LEVEL must not be empty");
    }
    level = parse_log_level(value);
  }
  spdlog::set_level(level);
}

bool debug_logging_enabled() {
  return spdlog::default_logger_raw()->should_log(spdlog::level::debug);
}

bool trace_logging_enabled() {
  return spdlog::default_logger_raw()->should_log(spdlog::level::trace);
}

} // namespace rf_fm_demod::logging
