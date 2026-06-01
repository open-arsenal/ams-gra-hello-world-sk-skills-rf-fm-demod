#include "logging.h"

#include <gtest/gtest.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

class ScopedEnvVar {
public:
  explicit ScopedEnvVar(std::string name) : name_(std::move(name)) {
    if (const char *const value = std::getenv(name_.c_str())) {
      original_value_ = std::string{value};
    }
  }

  ~ScopedEnvVar() {
    if (original_value_.has_value()) {
      setenv(name_.c_str(), original_value_->c_str(), 1);
    } else {
      unsetenv(name_.c_str());
    }
  }

  ScopedEnvVar(const ScopedEnvVar &) = delete;
  ScopedEnvVar &operator=(const ScopedEnvVar &) = delete;

private:
  std::string name_;
  std::optional<std::string> original_value_;
};

} // namespace

TEST(LoggingTest, DefaultsToInfoLevel) {
  const ScopedEnvVar env{"RF_FM_SKILL_LOG_LEVEL"};
  unsetenv("RF_FM_SKILL_LOG_LEVEL");

  rf_fm_demod::logging::configure_logging_from_environment();

  EXPECT_FALSE(rf_fm_demod::logging::debug_logging_enabled());
  EXPECT_FALSE(rf_fm_demod::logging::trace_logging_enabled());
}

TEST(LoggingTest, AcceptsDebugAndTraceLevels) {
  const ScopedEnvVar env{"RF_FM_SKILL_LOG_LEVEL"};

  setenv("RF_FM_SKILL_LOG_LEVEL", "debug", 1);
  rf_fm_demod::logging::configure_logging_from_environment();
  EXPECT_TRUE(rf_fm_demod::logging::debug_logging_enabled());
  EXPECT_FALSE(rf_fm_demod::logging::trace_logging_enabled());

  setenv("RF_FM_SKILL_LOG_LEVEL", "trace", 1);
  rf_fm_demod::logging::configure_logging_from_environment();
  EXPECT_TRUE(rf_fm_demod::logging::debug_logging_enabled());
  EXPECT_TRUE(rf_fm_demod::logging::trace_logging_enabled());
}

TEST(LoggingTest, RejectsEmptyAndUnsupportedLevels) {
  const ScopedEnvVar env{"RF_FM_SKILL_LOG_LEVEL"};

  setenv("RF_FM_SKILL_LOG_LEVEL", "", 1);
  EXPECT_THROW(rf_fm_demod::logging::configure_logging_from_environment(),
               std::invalid_argument);

  setenv("RF_FM_SKILL_LOG_LEVEL", "verbose", 1);
  EXPECT_THROW(rf_fm_demod::logging::configure_logging_from_environment(),
               std::invalid_argument);
}
