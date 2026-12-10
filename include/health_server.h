#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace rf_fm_demod::health {

/// Default operational HTTP health port for rf-fm-demod.
inline constexpr std::uint16_t kDefaultHealthPort = 21327;

/// Resolve the configured health listener port from RF_FM_SKILL_HEALTH_PORT or
/// default.
[[nodiscard]] std::uint16_t resolve_health_port() noexcept;

/// Resolve the configured health listener IPv4 bind address from
/// RF_FM_SKILL_HEALTH_ADDRESS or 127.0.0.1.
[[nodiscard]] std::string resolve_health_bind_address();

/// Execute a synchronous HTTP GET /health self-probe against 127.0.0.1:port.
[[nodiscard]] bool run_self_health_check(std::uint16_t port) noexcept;

/// Minimal operational HTTP server exposing /health, /ready, and /status.
class HealthServer {
public:
  /// Creates an HTTP health server bound to `bind_address` and `port` reporting
  /// `service_name` in status payloads.
  HealthServer(std::string bind_address, std::uint16_t port,
               std::string service_name = "rf-fm-demod-skill");
  /// Stops the health server and closes its listening socket.
  ~HealthServer();

  HealthServer(const HealthServer &) = delete;
  HealthServer &operator=(const HealthServer &) = delete;

  /// Binds the listening socket and starts the background HTTP accept loop.
  void start();
  /// Signals the accept loop to terminate and joins the background thread.
  void stop() noexcept;
  /// Updates whether `/ready` reports HTTP 200 (ready) or HTTP 503.
  void set_ready(bool ready) noexcept;
  /// Returns the bound TCP port (useful when port 0 was requested).
  [[nodiscard]] std::uint16_t bound_port() const noexcept {
    return bound_port_;
  }

private:
  void serve_loop() noexcept;
  void handle_client(int client_fd) const noexcept;

  std::string bind_address_;
  std::uint16_t requested_port_;
  std::uint16_t bound_port_{0};
  std::string service_name_;
  std::chrono::steady_clock::time_point started_at_;
  int listen_fd_{-1};
  std::atomic<bool> ready_{false};
  std::atomic<bool> stop_requested_{false};
  std::thread worker_;
};

} // namespace rf_fm_demod::health
