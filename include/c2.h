#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rf_fm_demod::c2 {

/// Configuration required to establish a UCI/OWP WebSocket connection.
struct UciOwpClientConfig {
  /// WebSocket URI such as `ws://127.0.0.1:<port>` or
  /// `ws://127.0.0.1:<port>/path`.
  std::string uri;
  /// OWP service identifier used during OWP initialization.
  std::string service_id;
  /// UCI schema version requested during `INIT`.
  std::string schema_version;
  /// OWP protocol versions accepted by this client.
  std::vector<std::string> owp_versions;
  /// Subscription identifier used for the `PositionReport` subscription.
  std::string position_subscription_id;
  /// Topic from which `PositionReport` messages are consumed.
  std::string position_topic;
  /// Topic to which `SignalReport` messages are published.
  std::string signal_topic;
  /// Topic to which `ServiceStatus` messages are published.
  std::string service_status_topic;
  /// Timeout applied to each blocking OWP transport operation.
  std::chrono::steady_clock::duration operation_timeout{
      std::chrono::seconds{30}};
};

/// Abstract Data/C2 interface used by the demodulator runtime.
class DataC2Client {
public:
  virtual ~DataC2Client() = default;

  /// Connects to the OWP server, performs OWP initialization, and subscribes to
  /// `PositionReport` messages.
  virtual void connect_and_subscribe() = 0;

  /// Receives one server operation and returns true when it updates the latest
  /// `PositionReport` cache.
  [[nodiscard]] virtual bool receive_once() = 0;

  /// Publishes a UCI `SignalReport` JSON message to the OWP server.
  virtual void publish_signal_report(const nlohmann::json &signal_report) = 0;

  /// Publishes a UCI `ServiceStatus` JSON message to the OWP server.
  virtual void publish_service_status(const nlohmann::json &service_status) = 0;

  /// Returns the most recently received `PositionReport`, if any.
  [[nodiscard]] virtual std::optional<nlohmann::json>
  latest_position_report() const = 0;

  /// Closes the WebSocket connection when it is open.
  virtual void close() = 0;
};

/// Parsed representation of an OWP server operation frame (`+OK`, `-ERR`,
/// `INFO`, or `MSG`).
struct ServerFrame {
  /// Operation token (`+OK`, `-ERR`, `INFO`, or `MSG`).
  std::string op;
  /// First frame argument (error code, INFO JSON payload, or MSG topic).
  std::string first;
  /// Second frame argument (optional error details or MSG payload).
  std::string second;
};

/// Parses and validates an OWP server frame string.
///
/// Throws `std::runtime_error` or `nlohmann::json::exception` when the frame
/// is empty, malformed, or uses an unsupported operation token.
[[nodiscard]] ServerFrame parse_server_frame(std::string_view frame);

/// Returns true when a string matches the OWP identifier grammar.
[[nodiscard]] bool is_owp_identifier(std::string_view value) noexcept;

/// Returns true when a string matches the UCI ISO-8601 UTC Zulu timestamp
/// grammar (YYYY-MM-DDTHH:MM:SS[.s+]Z).
[[nodiscard]] bool is_valid_uci_timestamp(std::string_view timestamp) noexcept;

/// Returns true when a string matches a supported UCI AltitudeReferenceEnum
/// value.
[[nodiscard]] bool is_valid_altitude_reference(std::string_view value) noexcept;

/// Returns true when latitude and longitude are within UCI geodetic radian
/// bounds
/// ([-pi/2, pi/2] for latitude and [-pi, pi] for longitude).
[[nodiscard]] bool is_valid_geodetic_coordinate(double latitude,
                                                double longitude) noexcept;
/// Builds the minimal UCI `SignalReport` structure accepted by the UCI v2.5
/// schema subset.
[[nodiscard]] nlohmann::json make_minimal_signal_report(
    std::string_view mission_uuid, std::string_view mission_label,
    std::string_view system_uuid, std::string_view service_uuid,
    std::string_view signal_report_uuid, std::string_view signal_uuid,
    std::string_view timestamp, std::string_view schema_version);

/// Builds a UCI `SignalReport` for an RF detection.
///
/// The report includes the detected frequency in
/// `SignalReport.MessageData.Signal[0].Parametrics.Frequency.FrequencyAverage`.
/// When `position_report` is present, the latest `PositionReport` coordinates
/// are copied into `CollectorKinematics`; otherwise that optional field is
/// omitted.
[[nodiscard]] nlohmann::json
make_signal_report(std::string_view mission_uuid,
                   std::string_view mission_label, std::string_view system_uuid,
                   std::string_view service_uuid,
                   std::string_view signal_report_uuid,
                   std::string_view signal_uuid, std::string_view timestamp,
                   std::string_view schema_version, double center_frequency_hz,
                   const std::optional<nlohmann::json> &position_report);

/// Builds a UCI `ServiceStatus` payload indicating the operational health
/// and uptime of this service.
///
/// `time_up_seconds` is formatted as a W3C duration (e.g., "PT5S").
[[nodiscard]] nlohmann::json make_service_status(
    std::string_view mission_uuid, std::string_view mission_label,
    std::string_view system_uuid, std::string_view service_uuid,
    std::string_view service_label, std::string_view timestamp,
    std::string_view schema_version, std::string_view service_state,
    std::uint64_t time_up_seconds);

/// Synchronous Boost.Beast implementation of the UCI/OWP Data/C2 interface.
class UciOwpClient final : public DataC2Client {
public:
  /// Constructs a UCI/OWP client from the required connection settings.
  explicit UciOwpClient(UciOwpClientConfig config);
  ~UciOwpClient() override;

  UciOwpClient(const UciOwpClient &) = delete;
  UciOwpClient &operator=(const UciOwpClient &) = delete;
  UciOwpClient(UciOwpClient &&) = delete;
  UciOwpClient &operator=(UciOwpClient &&) = delete;

  void connect_and_subscribe() override;
  [[nodiscard]] bool receive_once() override;
  void publish_signal_report(const nlohmann::json &signal_report) override;
  void publish_service_status(const nlohmann::json &service_status) override;
  [[nodiscard]] std::optional<nlohmann::json>
  latest_position_report() const override;
  void close() override;

private:
  struct Impl;

  UciOwpClientConfig config_;
  mutable std::mutex position_mutex_;
  mutable std::mutex receive_mutex_;
  mutable std::mutex publish_mutex_;
  std::optional<nlohmann::json> latest_position_report_;
  std::unique_ptr<Impl> impl_;
};

} // namespace rf_fm_demod::c2
