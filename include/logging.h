#pragma once

namespace rf_fm_demod::logging {

/// Configures process logging from RF FM Demod environment variables.
///
/// `RF_FM_SKILL_LOG_LEVEL` accepts `info`, `debug`, or `trace` and defaults to
/// `info` when unset. Throws `std::invalid_argument` when the variable is empty
/// or unsupported.
void configure_logging_from_environment();

/// Returns true when debug-level logging is enabled.
[[nodiscard]] bool debug_logging_enabled();

/// Returns true when trace-level logging is enabled.
[[nodiscard]] bool trace_logging_enabled();

} // namespace rf_fm_demod::logging
