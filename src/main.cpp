#include "c2.h"
#include "dsp.h"
#include "health_server.h"
#include "logging.h"
#include "runtime.h"

#include <mel/library/MFA_Component.h>
#include <rfmel/admin/AdminMEL.h>
#include <rfmel/admin/StatusControl.h>
#include <rfmel/admin/UCI_Control.h>
#include <rfmel/c2/C2MEL.h>
#include <rfmel/c2/ElementGroupCommand.h>
#include <rfmel/c2/ElementGroupCommandList.h>
#include <rfmel/c2/JobDetail.h>
#include <rfmel/c2/JobRequest.h>
#include <rfmel/c2/VirtualAperture.h>
#include <rfmel/data/ProductRxEndpoint.h>
#include <rfmel/jobs/JobEvent.h>
#include <rfmel/jobs/JobInterval.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr auto kRuntimeRetryDelay = std::chrono::seconds{2};
constexpr auto kRuntimeHealthTimeout = std::chrono::seconds{5};
constexpr std::uint64_t kEndpointMaxAttempts = 3U;
constexpr auto kEndpointRetryDelay = std::chrono::seconds{2};
constexpr auto kSignalReportSummaryInterval = std::chrono::seconds{60};

[[nodiscard]] rf_fm_demod::c2::UciOwpClientConfig
make_c2_config(const rf_fm_demod::runtime::AppConfig &config) {
  return rf_fm_demod::c2::UciOwpClientConfig{
      .uri = config.owp_uri,
      .service_id = config.owp_service_id,
      .schema_version = config.owp_schema_version,
      .owp_versions = config.owp_versions,
      .position_subscription_id = config.position_subscription_id,
      .position_topic = config.position_topic,
      .signal_topic = config.signal_topic,
      .service_status_topic = config.service_status_topic,
  };
}

void try_publish_degraded_status(
    const std::shared_ptr<rf_fm_demod::c2::DataC2Client> &c2_client,
    const rf_fm_demod::runtime::AppConfig &config,
    std::chrono::steady_clock::time_point start_time,
    std::string_view reason) noexcept {
  try {
    spdlog::warn("Publishing ServiceStatus state=DEGRADED reason={}", reason);
    rf_fm_demod::runtime::publish_service_status(c2_client, config, start_time,
                                                 "DEGRADED");
  } catch (const std::exception &error) {
    spdlog::warn("failed to publish degraded ServiceStatus: {}", error.what());
  } catch (...) {
    spdlog::warn("failed to publish degraded ServiceStatus: unknown failure");
  }
}

void receive_position_reports(
    std::stop_token stop_token,
    std::shared_ptr<rf_fm_demod::c2::DataC2Client> c2_client,
    rf_fm_demod::runtime::RuntimeFailure &failure) {
  try {
    while (!stop_token.stop_requested()) {
      static_cast<void>(c2_client->receive_once());
    }
  } catch (...) {
    failure.record(std::current_exception());
  }
}

void stop_runtime_threads(std::jthread &receive_thread,
                          std::jthread &status_thread,
                          std::jthread &feeder_thread) {
  if (receive_thread.joinable()) {
    receive_thread.request_stop();
  }
  if (status_thread.joinable()) {
    status_thread.request_stop();
  }
  if (feeder_thread.joinable()) {
    feeder_thread.request_stop();
  }
  if (receive_thread.joinable()) {
    receive_thread.join();
  }
  if (status_thread.joinable()) {
    status_thread.join();
  }
  if (feeder_thread.joinable()) {
    feeder_thread.join();
  }
}

void run_runtime_once(const rf_fm_demod::runtime::AppConfig &config,
                      std::uint64_t &report_count,
                      rf_fm_demod::health::HealthServer &health_server) {
  health_server.set_ready(false);
  const auto start_time = std::chrono::steady_clock::now();
  auto c2_client =
      std::make_shared<rf_fm_demod::c2::UciOwpClient>(make_c2_config(config));
  c2_client->connect_and_subscribe();

  auto runtime_ready = std::make_shared<std::atomic_bool>(false);
  std::jthread receive_thread;
  std::jthread status_thread;
  std::jthread feeder_thread;

  try {
    rf_fm_demod::runtime::publish_service_status(c2_client, config, start_time,
                                                 "INITIALIZING");

    const auto rf_mel_entry = rf_fm_demod::runtime::load_rf_mel_registry_entry(
        config.rf_mel_registry_path, config.rf_mel_id);
    auto rf_mel = rf_fm_demod::runtime::load_rf_mel_handles(rf_mel_entry);

    auto rx_endpoint =
        rf_fm_demod::runtime::create_product_rx_endpoint_with_retry(
            rf_mel.data_mel, kEndpointMaxAttempts, kEndpointRetryDelay);

    rf_fm_demod::runtime::TcpAudioSink audio_sink(
        config.audio_output_tcp_port, config.audio_output_tcp_address);

    rf_fm_demod::runtime::RxEndpointQueueBinding rx_binding(rx_endpoint, 1024U);

    auto job_detail = rf_fm_demod::runtime::request_idd_receive_flow(
        rf_mel.c2_mel, config, rx_endpoint->getEndpointID());

    if (rf_mel.admin_mel && rf_mel.admin_mel->getUCIControl() &&
        rf_mel.admin_mel->getUCIControl()->getStatusControl()) {
      rf_mel.admin_mel->getUCIControl()->getStatusControl()->commandState(
          ams::iface::mel::MFA_State::Operate);
      spdlog::info("Commanded RF MEL Operate state");
    } else {
      spdlog::warn(
          "RF MEL missing StatusControl; cannot command Operate state");
    }

    runtime_ready->store(true);
    health_server.set_ready(true);

    rf_fm_demod::runtime::RuntimeFailure runtime_failure;
    receive_thread = std::jthread(receive_position_reports, c2_client,
                                  std::ref(runtime_failure));
    status_thread = std::jthread(
        rf_fm_demod::runtime::publish_periodic_service_status, c2_client,
        config, runtime_ready, start_time, std::ref(runtime_failure));
    feeder_thread = std::jthread(rf_fm_demod::runtime::feed_job_intervals,
                                 job_detail, config, std::ref(runtime_failure));

    rf_fm_demod::dsp::Demodulator demodulator;
    rf_fm_demod::dsp::AverageDecimator audio_decimator(
        config.decimation_factor());
    rf_fm_demod::runtime::RateLimiter report_limiter(
        config.report_rate_limit_hz);
    const auto loop_start = std::chrono::steady_clock::now();
    auto summary_window_start = loop_start;
    std::uint64_t interval_published = 0;
    constexpr auto iq_log_interval = std::chrono::seconds{5};
    auto last_iq_log = loop_start;
    bool logged_first_iq_frame = false;
    std::uint64_t total_iq_frames = 0;
    std::uint64_t total_iq_samples = 0;
    std::uint64_t interval_iq_frames = 0;
    std::uint64_t interval_iq_samples = 0;
    auto last_detection_log = loop_start;

    while (!runtime_failure.has_error() &&
           !rf_fm_demod::runtime::shutdown_requested()) {
      const auto timeout = !logged_first_iq_frame ? std::chrono::seconds{30}
                                                  : kRuntimeHealthTimeout;
      auto maybe_frame = rx_binding.queue().pop_for(
          std::chrono::duration_cast<std::chrono::milliseconds>(timeout));
      if (rf_fm_demod::runtime::shutdown_requested()) {
        break;
      }
      runtime_failure.rethrow_if_set();
      if (!maybe_frame.has_value()) {
        throw std::runtime_error("no RF MEL IQ samples received within " +
                                 std::to_string(timeout.count()) + "s");
      }

      auto frame = std::move(*maybe_frame);
      ++total_iq_frames;
      ++interval_iq_frames;
      total_iq_samples += frame.data.size();
      interval_iq_samples += frame.data.size();

      const auto now = std::chrono::steady_clock::now();
      if (!logged_first_iq_frame) {
        spdlog::info("Received first IQ frame: samples={}", frame.data.size());
        logged_first_iq_frame = true;
        last_iq_log = now;
        interval_iq_frames = 0;
        interval_iq_samples = 0;
      } else if (now - last_iq_log >= iq_log_interval) {
        const auto elapsed = std::chrono::duration<double>(now - last_iq_log);
        const auto sample_rate =
            static_cast<double>(interval_iq_samples) / elapsed.count();
        spdlog::debug("IQ received: total_frames={} total_samples={} "
                      "interval_frames={} interval_samples={} "
                      "approx_samples_per_sec={}",
                      total_iq_frames, total_iq_samples, interval_iq_frames,
                      interval_iq_samples, sample_rate);
        last_iq_log = now;
        interval_iq_frames = 0;
        interval_iq_samples = 0;
      }

      const auto iq = rf_fm_demod::runtime::mel_complex_to_float(frame.data);
      // Measure received RF power BEFORE the phase-only FM discriminator.
      // Hiss can have more audio energy than a clean, strong FM signal.
      const auto iq_power = rf_fm_demod::dsp::mean_square_power(iq);
      const auto demodulated = demodulator.demodulate(iq);
      auto audio = audio_decimator.process(demodulated);
      const auto publish_time = std::chrono::steady_clock::now();
      const bool log_rf_gate =
          spdlog::should_log(spdlog::level::debug) &&
          (publish_time - last_detection_log >= iq_log_interval);
      const auto pre_squelch_audio_power =
          log_rf_gate
              ? std::optional<float>{rf_fm_demod::dsp::mean_square_power(audio)}
              : std::nullopt;
      const auto signal_present =
          rf_fm_demod::runtime::squelch_audio_if_below_threshold(
              audio, iq_power, config.energy_threshold);
      const auto pcm = rf_fm_demod::runtime::float_audio_to_s16le(audio);
      audio_sink.write(pcm);

      const auto published = rf_fm_demod::runtime::publish_detection_if_allowed(
          audio, config, report_limiter, publish_time, std::string_view{},
          *c2_client, report_count, iq_power);
      runtime_failure.rethrow_if_set();
      if (published) {
        ++interval_published;
        if (spdlog::should_log(spdlog::level::debug)) {
          const float audio_power = pre_squelch_audio_power.value_or(
              rf_fm_demod::dsp::mean_square_power(audio));
          spdlog::debug(
              "Published SignalReport count={} topic={} "
              "frequency_hz={} iq_power={} audio_power={} threshold={} "
              "system_id={} service_id={}",
              report_count, config.signal_topic, config.center_frequency_hz,
              iq_power, audio_power, config.energy_threshold,
              config.system_uuid, config.service_uuid);
        }
      }
      if (publish_time - summary_window_start >= kSignalReportSummaryInterval) {
        const auto interval_s =
            std::chrono::duration<double>(publish_time - summary_window_start)
                .count();
        const auto rate_hz =
            static_cast<double>(interval_published) / interval_s;
        spdlog::info(
            "SignalReport summary: total_published={} interval_published={} "
            "interval_s={:.1f} rate_hz={:.2f} topic={} frequency_hz={}",
            report_count, interval_published, interval_s, rate_hz,
            config.signal_topic, config.center_frequency_hz);
        summary_window_start = publish_time;
        interval_published = 0;
      }
      if (log_rf_gate) {
        spdlog::debug("RF gate: iq_power={} threshold={} signal_present={} "
                      "audio_power={} report_count={}",
                      iq_power, config.energy_threshold, signal_present,
                      *pre_squelch_audio_power, report_count);
        last_detection_log = publish_time;
      }
    }
    if (rf_fm_demod::runtime::shutdown_requested()) {
      runtime_ready->store(false);
      c2_client->close();
      stop_runtime_threads(receive_thread, status_thread, feeder_thread);
      return;
    }
    runtime_failure.rethrow_if_set();
  } catch (const rf_fm_demod::runtime::RfMelFatalStartupError &) {
    runtime_ready->store(false);
    health_server.set_ready(false);
    stop_runtime_threads(receive_thread, status_thread, feeder_thread);
    c2_client->close();
    throw;
  } catch (const rf_fm_demod::runtime::RfMelControlPathError &) {
    runtime_ready->store(false);
    health_server.set_ready(false);
    stop_runtime_threads(receive_thread, status_thread, feeder_thread);
    c2_client->close();
    throw;
  } catch (const std::exception &error) {
    runtime_ready->store(false);
    health_server.set_ready(false);
    stop_runtime_threads(receive_thread, status_thread, feeder_thread);
    try_publish_degraded_status(c2_client, config, start_time, error.what());
    c2_client->close();
    throw;
  } catch (...) {
    runtime_ready->store(false);
    health_server.set_ready(false);
    stop_runtime_threads(receive_thread, status_thread, feeder_thread);
    try_publish_degraded_status(c2_client, config, start_time,
                                "unknown runtime failure");
    c2_client->close();
    throw;
  }
}

[[nodiscard]] bool parse_health_check_args(int argc, const char *const argv[],
                                           std::uint16_t &port) {
  bool is_health_check = false;
  port = rf_fm_demod::health::resolve_health_port();
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--health-check") {
      is_health_check = true;
    } else if (arg == "--health-check-port") {
      if (i + 1 >= argc) {
        throw std::invalid_argument("--health-check-port requires a port");
      }
      const std::string_view raw_port(argv[++i]);
      std::uint16_t parsed = 0;
      const auto *begin = raw_port.data();
      const auto *end = begin + raw_port.size();
      const auto [ptr, ec] = std::from_chars(begin, end, parsed);
      if (ec != std::errc{} || ptr != end || parsed == 0) {
        throw std::invalid_argument("--health-check-port must be in 1..=65535");
      }
      port = parsed;
    }
  }
  return is_health_check;
}

} // namespace

int main(int argc, const char *const argv[]) {
  try {
    std::uint16_t hc_port = 0;
    if (parse_health_check_args(argc, argv, hc_port)) {
      return rf_fm_demod::health::run_self_health_check(hc_port) ? 0 : 1;
    }

    rf_fm_demod::logging::configure_logging_from_environment();
    rf_fm_demod::runtime::configure_runtime_signal_handling();

    const auto config_path =
        rf_fm_demod::runtime::parse_config_path(argc, argv);
    auto config = rf_fm_demod::runtime::load_config(config_path);

    rf_fm_demod::health::HealthServer health_server(
        rf_fm_demod::health::resolve_health_bind_address(),
        rf_fm_demod::health::resolve_health_port(), config.owp_service_id);
    health_server.start();

    spdlog::info("MissionID: {} ({})", config.mission_uuid,
                 config.mission_name);
    spdlog::info("SystemID: {}", config.system_uuid);
    spdlog::info("ServiceID: {}", config.service_uuid);

    std::uint64_t report_count = 0;
    for (;;) {
      if (rf_fm_demod::runtime::shutdown_requested()) {
        spdlog::info("Shutdown signal received; exiting cleanly");
        return 0;
      }
      try {
        config.run_nonce = rf_fm_demod::runtime::next_runtime_run_nonce();
        run_runtime_once(config, report_count, health_server);
      } catch (const rf_fm_demod::runtime::RfMelFatalStartupError &error) {
        spdlog::error("fatal RF MEL startup error: {}", error.what());
        throw;
      } catch (const rf_fm_demod::runtime::RfMelControlPathError &error) {
        spdlog::error("fatal RF MEL control-path error: {}", error.what());
        throw;
      } catch (const std::exception &error) {
        if (!rf_fm_demod::runtime::shutdown_requested()) {
          spdlog::warn("runtime error: {}; retrying in {}s", error.what(),
                       kRuntimeRetryDelay.count());
          static_cast<void>(rf_fm_demod::runtime::wait_for_runtime_retry(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  kRuntimeRetryDelay)));
        }
      } catch (...) {
        if (!rf_fm_demod::runtime::shutdown_requested()) {
          spdlog::warn("runtime error: unknown failure; retrying in {}s",
                       kRuntimeRetryDelay.count());
          static_cast<void>(rf_fm_demod::runtime::wait_for_runtime_retry(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  kRuntimeRetryDelay)));
        }
      }
      if (rf_fm_demod::runtime::shutdown_requested()) {
        spdlog::info("Shutdown signal received; exiting cleanly");
        return 0;
      }
    }
  } catch (const std::invalid_argument &error) {
    spdlog::error("{}", error.what());
    return 2;
  } catch (const std::exception &error) {
    spdlog::error("startup error: {}", error.what());
    return 1;
  }
}
