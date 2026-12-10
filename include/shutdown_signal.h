#pragma once

#include <csignal>

namespace rf_fm_demod::runtime {

/// Async-signal-safe flag set when SIGTERM or SIGINT is received.
inline volatile std::sig_atomic_t g_shutdown_requested = 0;

/// Returns true when SIGTERM or SIGINT has requested process shutdown.
[[nodiscard]] inline bool shutdown_requested() noexcept {
  return g_shutdown_requested != 0;
}

/// Resets the shutdown flag (intended for isolated unit tests).
inline void reset_shutdown_for_test() noexcept { g_shutdown_requested = 0; }

} // namespace rf_fm_demod::runtime
