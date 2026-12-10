#pragma once

#include "shutdown_signal.h"

#include <rfmel/rfmeltypes/JobDataFormat.h>
#include <rfmel/rfmeltypes/MELComplex.h>
#include <rfmel/rfmeltypes/ProductRxMetadata.h>

#include <atomic>
#include <chrono>
#include <complex>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ams::iface::rfmel {
class AdminMEL;
class C2MEL;
class DataMEL;
class ProductRxEndpoint;
} // namespace ams::iface::rfmel

namespace rf_fm_demod::c2 {
class DataC2Client;
}

namespace rf_fm_demod::runtime {

/// Maximum ComplexINT16 IQ samples accepted from one RF MEL data-ready
/// callback. This maps to the AMS/VITA maximum packet word count.
inline constexpr std::size_t kMaxIqFrameSamples = 65'536U;

/// Raised when RF MEL registry, dynamic-library, or factory-symbol setup is
/// structurally invalid and cannot be recovered by retrying.
class RfMelFatalStartupError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Raised when the RF MEL provider rejects an otherwise well-formed operating
/// state command.
class RfMelCommandRejected : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Raised when the RF MEL control path is structurally unavailable.
class RfMelControlPathError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Captures the first fatal exception raised by a background runtime worker so
/// the main loop can observe and rethrow it deterministically.
class RuntimeFailure {
public:
  /// Records `error` if no prior failure has been captured.
  void record(std::exception_ptr error) {
    std::lock_guard lock{mutex_};
    if (error_ == nullptr) {
      error_ = error;
    }
  }

  /// Returns true once a worker exception has been recorded.
  [[nodiscard]] bool has_error() const {
    std::lock_guard lock{mutex_};
    return error_ != nullptr;
  }

  /// Rethrows the recorded worker exception if one is present.
  void rethrow_if_set() const {
    std::exception_ptr error;
    {
      std::lock_guard lock{mutex_};
      error = error_;
    }
    if (error != nullptr) {
      std::rethrow_exception(error);
    }
  }

private:
  mutable std::mutex mutex_;
  std::exception_ptr error_;
};

/// Runtime configuration loaded from a JSON configuration file.
struct AppConfig {
  /// Path to the AMS GRA RF MEL registry file.
  std::string rf_mel_registry_path;

  /// Integer ID of the RF MEL stream to acquire from the registry.
  int rf_mel_id = 0;

  /// Incoming IQ sample rate in samples per second.
  std::uint32_t iq_sample_rate_hz = 0;

  /// Output audio sample rate in samples per second.
  std::uint32_t audio_sample_rate_hz = 0;

  /// Optional TCP port for streaming raw S16_LE mono PCM audio to a host
  /// client.
  int audio_output_tcp_port = 0;

  /// UCI/OWP WebSocket URI using an IPv4 literal.
  std::string owp_uri;

  /// OWP service identifier used during `INIT`.
  std::string owp_service_id;

  /// UCI schema version requested during `INIT` and written into reports.
  std::string owp_schema_version;

  /// OWP protocol versions accepted by this client.
  std::vector<std::string> owp_versions;

  /// AMS GRA Virtual Aperture Definition ID requested from the C2 MEL.
  std::uint32_t virtual_aperture_definition_id = 0;

  /// AMS GRA capability IDs requested for the Virtual Aperture.
  std::vector<std::string> capability_ids;

  /// Subscription identifier used for `PositionReport` messages.
  std::string position_subscription_id;

  /// OWP topic used for the `PositionReport` subscription.
  std::string position_topic;

  /// OWP topic used for `SignalReport` publication.
  std::string signal_topic;

  /// OWP topic used for `ServiceStatus` publication.
  std::string service_status_topic;

  /// Mean-square normalized IQ power threshold used by the runtime detector.
  double energy_threshold = 0.0;

  /// Maximum number of `SignalReport` messages published per second.
  double report_rate_limit_hz = 0.0;

  /// Number of `ServiceStatus` messages published per second.
  double service_status_rate_hz = 1.0;

  /// Center RF frequency reported for detections, in hertz.
  double center_frequency_hz = 0.0;

  /// System name used for UUIDv5 generation.
  std::string system_name;

  /// Service name used for UUIDv5 generation.
  std::string service_name;

  /// Namespace UUID used for UUIDv5 generation.
  std::string namespace_uuid;

  /// Mission name used for UUIDv5 generation.
  std::string mission_name;

  /// Resolved UCI mission UUID used during operation.
  std::string mission_uuid;

  /// Resolved UCI system UUID used during operation.
  std::string system_uuid;

  /// Resolved UCI service UUID used during operation.
  std::string service_uuid;

  /// Per-run nonce incorporated into SignalReport and Signal UUIDv5 derivation
  /// so runtime retries and restarts never reuse report identifiers.
  std::string run_nonce;

  /// IPv4 bind address for the optional audio TCP stream listener (defaults to
  /// `127.0.0.1`, overridden by `RF_FM_SKILL_AUDIO_TCP_ADDRESS`).
  std::string audio_output_tcp_address = "127.0.0.1";

  /// Returns the integer decimation factor from IQ samples to audio samples.
  [[nodiscard]] std::size_t decimation_factor() const;
};

/// Generates a unique per-run nonce for SignalReport UUIDv5 derivation.
[[nodiscard]] std::string next_runtime_run_nonce() noexcept;

/// Feeds `JobInterval` segments on a continuous loop until stopped.
void feed_job_intervals(
    std::stop_token stop_token,
    std::shared_ptr<ams::iface::rfmel::JobDetail> job_detail,
    const AppConfig &config, RuntimeFailure &failure);

/// Waits for a specified period, returning early if the stop token is
/// cancelled. Returns false if stopped early, true if the period elapsed.
[[nodiscard]] bool wait_for_stop(std::stop_token stop_token,
                                 std::chrono::duration<double> period);

/// Requests a Virtual Aperture and a Job from the C2 MEL.
///
/// Returns the resulting `JobDetail`. Throws `RfMelControlPathError` if the
/// C2 MEL rejects the request or if no valid RX element groups exist.
[[nodiscard]] std::shared_ptr<ams::iface::rfmel::JobDetail>
request_idd_receive_flow(
    const std::shared_ptr<ams::iface::rfmel::C2MEL> &c2_mel,
    const AppConfig &config, std::uint32_t rx_endpoint_id);

/// Parses command-line arguments and returns the required JSON config path.
///
/// Expected usage is `rf-fm-demod --config <path>`.
/// Throws `std::invalid_argument` when the command-line arguments are invalid.
[[nodiscard]] std::filesystem::path parse_config_path(int argc,
                                                      const char *const argv[]);

/// Configures process-level signal handling required by the runtime.
///
/// Installs SIGTERM and SIGINT handlers for cooperative shutdown (including
/// when running as container PID 1) and ignores SIGPIPE so broken TCP clients
/// surface as write errors.
void configure_runtime_signal_handling();

/// Sleeps up to `delay`, returning false early when shutdown is requested.
[[nodiscard]] bool
wait_for_runtime_retry(std::chrono::milliseconds delay) noexcept;

/// Loads and validates runtime configuration from a JSON file.
///
/// Throws `std::runtime_error` when the file cannot be read or parsed, and
/// `std::invalid_argument` when required fields are missing or invalid.
AppConfig load_config(const std::filesystem::path &path);

/// Rate-limits recurring events using a monotonic clock.
class RateLimiter {
public:
  /// Constructs a limiter that permits at most `max_rate_hz` events per second.
  ///
  /// Throws `std::invalid_argument` when `max_rate_hz` is not positive.
  explicit RateLimiter(double max_rate_hz);

  /// Returns true when an event at `now` is allowed and records that event.
  [[nodiscard]] bool allow(std::chrono::steady_clock::time_point now) noexcept;

  /// Returns the minimum interval between allowed events.
  [[nodiscard]] std::chrono::duration<double> min_interval() const noexcept;

private:
  std::chrono::duration<double> min_interval_;
  std::optional<std::chrono::steady_clock::time_point> last_allowed_;
};

/// Returns true when legacy audio energy exceeds `energy_threshold` and the
/// limiter allows a report at `now`.
[[nodiscard]] bool
should_publish_detection(std::span<const float> audio, float energy_threshold,
                         RateLimiter &limiter,
                         std::chrono::steady_clock::time_point now);

/// Mutes `audio` in place when `iq_power` is non-finite or does not exceed
/// `energy_threshold`, suppressing phase-discriminator hiss during noise-only
/// reception. Returns true when `iq_power` exceeds `energy_threshold`.
bool squelch_audio_if_below_threshold(std::span<float> audio, double iq_power,
                                      double energy_threshold) noexcept;

/// Publishes a detection report when energy and rate limiting permit it.
///
/// Runtime supplies normalized IQ power; omitted power preserves the legacy
/// audio-energy API. When `timestamp` is empty, `current_utc_timestamp()` is
/// evaluated lazily only after the energy and rate-limit checks pass. Returns
/// true when a report is published.
[[nodiscard]] bool publish_detection_if_allowed(
    std::span<const float> audio, const AppConfig &config, RateLimiter &limiter,
    std::chrono::steady_clock::time_point now, std::string_view timestamp,
    c2::DataC2Client &c2_client, std::uint64_t &report_count,
    std::optional<double> iq_power = std::nullopt);

/// Returns the externally reported service state for current runtime readiness
/// and failure state.
[[nodiscard]] std::string_view
service_status_state(bool ready, bool has_error = false) noexcept;

/// Publishes a service status message to C2 over OWP.
void publish_service_status(const std::shared_ptr<c2::DataC2Client> &c2_client,
                            const AppConfig &config,
                            std::chrono::steady_clock::time_point start_time,
                            std::string_view state);

/// Periodically publishes service status heartbeats until stop is requested
/// or a runtime failure is detected.
void publish_periodic_service_status(
    std::stop_token stop_token, std::shared_ptr<c2::DataC2Client> c2_client,
    AppConfig config, std::shared_ptr<std::atomic_bool> runtime_ready,
    std::chrono::steady_clock::time_point start_time, RuntimeFailure &failure);

/// Formats the current UTC time as an ISO-8601 timestamp with whole seconds.
[[nodiscard]] std::string current_utc_timestamp();

/// A selected RF MEL registry entry.
struct RfMelRegistryEntry {
  /// Registry ID for this RF MEL entry.
  int id = 0;

  /// Provider-specific factory configuration string.
  std::string config;

  /// Dynamic library path to load for this RF MEL entry.
  std::string library;
};

/// A basic TCP stream server that streams raw bytes to exactly one connected
/// client at a time. If no client is connected, written bytes are dropped.
class TcpAudioSink {
public:
  /// Open a non-blocking TCP listener on the given port, binding to
  /// `bind_address` (defaults to `127.0.0.1`).
  explicit TcpAudioSink(int port,
                        std::string bind_address = "127.0.0.1") noexcept;

  TcpAudioSink(const TcpAudioSink &) = delete;
  TcpAudioSink &operator=(const TcpAudioSink &) = delete;

  TcpAudioSink(TcpAudioSink &&) = delete;
  TcpAudioSink &operator=(TcpAudioSink &&) = delete;

  ~TcpAudioSink();

  /// Send bytes to the connected client. If no client is connected, drops the
  /// bytes. Accepts a new client connection if one is pending and no active
  /// client exists. If the write would block, drops the remaining bytes and
  /// returns immediately.
  void write(std::span<const std::uint8_t> bytes) noexcept;

  /// Return true if the listener successfully bound to the port.
  [[nodiscard]] bool is_listening() const noexcept { return listen_fd_ >= 0; }

  /// Return true if a client is currently connected.
  [[nodiscard]] bool has_client() const noexcept { return client_fd_ >= 0; }

private:
  /// Starts listening for a TCP client or remains inactive if the port is 0.
  void open_listener() noexcept;

  /// Accepts a pending client connection if one is not already active.
  void accept_client_if_needed() noexcept;

  /// Closes the active client connection.
  void close_client() noexcept;

  /// Closes the listener socket.
  void close_listener() noexcept;

  int port_ = 0;
  std::string bind_address_ = "127.0.0.1";
  int listen_fd_ = -1;
  int client_fd_ = -1;
};

/// Reads a JSON RF MEL registry file and returns the entry matching
/// `rf_mel_id`.
///
/// Throws `std::runtime_error` when the file cannot be read, the registry
/// content is invalid, or no matching entry exists.
[[nodiscard]] RfMelRegistryEntry
load_rf_mel_registry_entry(const std::filesystem::path &registry_path,
                           int rf_mel_id);

/// Owns a dynamically loaded RF MEL library handle.
///
/// The handle must outlive every MEL object created from the library, matching
/// the upstream RF MEL `RFFactory`/`RFRegistry` lifetime model.
class RfMelLibrary {
public:
  /// Loads the shared object configured by `entry`.
  ///
  /// Throws `std::runtime_error` when the dynamic loader cannot open it.
  explicit RfMelLibrary(RfMelRegistryEntry entry);

  /// Closes the dynamic library handle.
  ~RfMelLibrary();

  RfMelLibrary(const RfMelLibrary &) = delete;
  RfMelLibrary &operator=(const RfMelLibrary &) = delete;
  /// Moves ownership of the loaded dynamic library handle from `other`.
  RfMelLibrary(RfMelLibrary &&other) noexcept;
  /// Moves ownership of the loaded dynamic library handle from `other`.
  RfMelLibrary &operator=(RfMelLibrary &&other) noexcept;

  /// Returns the selected registry entry used by this loader.
  [[nodiscard]] const RfMelRegistryEntry &entry() const noexcept;

private:
  friend struct LoadedRfMelOwner;
  friend std::shared_ptr<ams::iface::rfmel::DataMEL>
  load_rf_mel_data_mel(RfMelRegistryEntry entry);

  /// Resolves an RF MEL factory symbol from the loaded shared object.
  ///
  /// Throws `std::runtime_error` when the symbol is missing.
  [[nodiscard]] void *resolve_symbol(std::string_view symbol_name) const;

  /// Creates an AdminMEL by resolving and invoking `createAdminMEL`.
  ///
  /// Throws `std::runtime_error` when the symbol is missing or the factory
  /// returns a null shared pointer.
  [[nodiscard]] std::shared_ptr<ams::iface::rfmel::AdminMEL>
  create_admin_mel() const;

  /// Creates a DataMEL by resolving and invoking `createDataMEL`.
  ///
  /// Throws `std::runtime_error` when the symbol is missing or the factory
  /// returns a null shared pointer.
  [[nodiscard]] std::shared_ptr<ams::iface::rfmel::DataMEL>
  create_data_mel() const;

  /// Creates a C2MEL by resolving and invoking `createC2MEL`.
  ///
  /// Throws `std::runtime_error` when the symbol is missing or the factory
  /// returns a null shared pointer.
  [[nodiscard]] std::shared_ptr<ams::iface::rfmel::C2MEL> create_c2_mel() const;

  RfMelRegistryEntry entry_;
  void *handle_ = nullptr;
};

/// Loaded RF MEL handles required by the runtime.
struct RfMelHandles {
  /// Administrative MEL handle loaded for interface completeness but currently
  /// unused.
  std::shared_ptr<ams::iface::rfmel::AdminMEL> admin_mel;

  /// Data MEL handle used to create the IQ product receive endpoint.
  std::shared_ptr<ams::iface::rfmel::DataMEL> data_mel;

  /// C2 MEL handle used to request Virtual Apertures and manage jobs.
  std::shared_ptr<ams::iface::rfmel::C2MEL> c2_mel;
};

/// Loads an RF MEL library and creates AdminMEL, DataMEL, and C2MEL handles.
///
/// The returned shared pointers keep the dynamic library loaded until all MEL
/// handles are no longer reachable. Throws `std::runtime_error` when the
/// library cannot be loaded, a factory symbol is missing, or any factory
/// returns a null shared pointer.
[[nodiscard]] RfMelHandles load_rf_mel_handles(RfMelRegistryEntry entry);

/// Loads an RF MEL library and creates a DataMEL through `createDataMEL`.
///
/// The returned shared pointer keeps the dynamic library loaded until the
/// DataMEL is no longer reachable. Throws `std::runtime_error` when the library
/// cannot be loaded, the factory symbol is missing, or the factory returns a
/// null shared pointer.
[[nodiscard]] std::shared_ptr<ams::iface::rfmel::DataMEL>
load_rf_mel_data_mel(RfMelRegistryEntry entry);

/// Creates a ComplexINT16 ProductRxEndpoint with bounded retry attempts.
///
/// Throws `std::invalid_argument` when `max_attempts` is zero. Throws
/// `std::runtime_error` when all attempts fail or `data_mel` is null.
[[nodiscard]] std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint>
create_product_rx_endpoint_with_retry(
    const std::shared_ptr<ams::iface::rfmel::DataMEL> &data_mel,
    std::uint64_t max_attempts,
    std::chrono::steady_clock::duration retry_delay);

/// Represents a single frame of IQ data paired with its descriptive metadata.
struct IqFrame {
  /// Interleaved signed 16-bit complex IQ samples for the frame.
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> data;
  /// RF MEL receive metadata associated with this IQ frame.
  std::shared_ptr<ams::iface::rfmel::ProductRxMetadata> metadata;
};

/// A thread-safe queue for buffering incoming IQ data from the RF MEL.
class ThreadSafeIqQueue {
public:
  /// Constructs a queue with a maximum capacity.
  ///
  /// Throws `std::invalid_argument` if max_capacity is 0.
  explicit ThreadSafeIqQueue(std::size_t max_capacity);

  /// Pushes a new frame into the queue.
  ///
  /// If the queue is full, the oldest frame is dropped to make room.
  void push(IqFrame frame);

  /// Pops the next frame from the queue, blocking indefinitely until one is
  /// available.
  [[nodiscard]] IqFrame pop();

  /// Tries to pop the next frame, returning std::nullopt if the queue is empty.
  [[nodiscard]] std::optional<IqFrame> try_pop();

  /// Pops the next frame, blocking for up to `timeout`. Returns std::nullopt if
  /// it times out.
  [[nodiscard]] std::optional<IqFrame>
  pop_for(std::chrono::milliseconds timeout);

private:
  std::size_t max_capacity_;
  std::queue<IqFrame> queue_;
  std::mutex mutex_;
  std::condition_variable cond_;
};

/// Creates a callback suitable for registration with a ProductRxEndpoint.
///
/// The returned std::function must be stored by the caller so it lives
/// as long as the endpoint. When invoked, it extracts ComplexINT16 data,
/// copies it, and pushes it to the provided queue. If the data is an
/// unexpected type, it logs a warning and drops the frame.
[[nodiscard]] std::function<
    void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
         ams::iface::rfmel::JobDataPointer, std::size_t)>
create_rx_callback(ThreadSafeIqQueue &queue);

/// Creates an RF MEL receive callback that holds a weak reference to the queue,
/// safely dropping frames if the queue has been destroyed.
[[nodiscard]] std::function<
    void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
         ams::iface::rfmel::JobDataPointer, std::size_t)>
create_rx_callback(std::weak_ptr<ThreadSafeIqQueue> queue);

/// Owns an RF MEL product receive endpoint, its callback, and the queue used by
/// that callback.
///
/// Member destruction order tears down the endpoint before the callback and
/// queue. This keeps queue state alive while provider-owned endpoint teardown
/// stops or drains callback delivery.
class RxEndpointQueueBinding {
public:
  /// Registers a ComplexINT16 callback on `endpoint` and creates a bounded
  /// queue with `queue_capacity` frames.
  RxEndpointQueueBinding(
      std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint> endpoint,
      std::size_t queue_capacity);
  ~RxEndpointQueueBinding();

  RxEndpointQueueBinding(const RxEndpointQueueBinding &) = delete;
  RxEndpointQueueBinding &operator=(const RxEndpointQueueBinding &) = delete;
  RxEndpointQueueBinding(RxEndpointQueueBinding &&) = delete;
  RxEndpointQueueBinding &operator=(RxEndpointQueueBinding &&) = delete;

  /// Returns the queue populated by the registered callback.
  [[nodiscard]] ThreadSafeIqQueue &queue() noexcept;

private:
  std::shared_ptr<ThreadSafeIqQueue> queue_;
  std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                     ams::iface::rfmel::JobDataPointer, std::size_t)>
      callback_;
  std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint> endpoint_;
};

/// Converts signed 16-bit interleaved MELComplex samples to normalized complex
/// floats.
[[nodiscard]] std::vector<std::complex<float>> mel_complex_to_float(
    std::span<const ams::iface::rfmel::MELComplex<int16_t>> samples);

/// Converts normalized floating-point mono audio samples to raw S16_LE bytes.
[[nodiscard]] std::vector<std::uint8_t>
float_audio_to_s16le(std::span<const float> samples);

/// Writes all bytes to an output stream.
///
/// Throws `std::runtime_error` when the stream reports a write failure.

} // namespace rf_fm_demod::runtime
