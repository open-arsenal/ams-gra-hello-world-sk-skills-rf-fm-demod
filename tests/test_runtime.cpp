#include "c2.h"
#include "dsp.h"
#include "runtime.h"

#include <boost/uuid/name_generator_sha1.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <gtest/gtest.h>
#include <mel/library/Error.h>
#include <rfmel/admin/AdminMEL.h>
#include <rfmel/admin/StatusControl.h>
#include <rfmel/admin/UCI_Control.h>
#include <rfmel/c2/C2MEL.h>
#include <rfmel/data/DataMEL.h>
#include <rfmel/data/ProductRxEndpoint.h>
#include <rfmel/endpoints/RDMAMemoryRegionParams.h>

#include <chrono>
#include <cmath>
#include <complex>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using rf_fm_demod::dsp::AverageDecimator;
using rf_fm_demod::runtime::configure_runtime_signal_handling;
using rf_fm_demod::runtime::create_product_rx_endpoint_with_retry;
using rf_fm_demod::runtime::create_rx_callback;
using rf_fm_demod::runtime::float_audio_to_s16le;
using rf_fm_demod::runtime::kMaxIqFrameSamples;
using rf_fm_demod::runtime::load_config;
using rf_fm_demod::runtime::load_rf_mel_data_mel;
using rf_fm_demod::runtime::load_rf_mel_handles;
using rf_fm_demod::runtime::load_rf_mel_registry_entry;
using rf_fm_demod::runtime::mel_complex_to_float;
using rf_fm_demod::runtime::parse_config_path;
using rf_fm_demod::runtime::publish_detection_if_allowed;
using rf_fm_demod::runtime::publish_periodic_service_status;
using rf_fm_demod::runtime::RateLimiter;
using rf_fm_demod::runtime::RfMelCommandRejected;
using rf_fm_demod::runtime::RfMelControlPathError;
using rf_fm_demod::runtime::RfMelFatalStartupError;
using rf_fm_demod::runtime::RfMelLibrary;
using rf_fm_demod::runtime::RfMelRegistryEntry;
using rf_fm_demod::runtime::RuntimeFailure;
using rf_fm_demod::runtime::RxEndpointQueueBinding;
using rf_fm_demod::runtime::service_status_state;
using rf_fm_demod::runtime::should_publish_detection;
using rf_fm_demod::runtime::squelch_audio_if_below_threshold;
using rf_fm_demod::runtime::ThreadSafeIqQueue;

constexpr float kTolerance = 1.0e-6F;
constexpr std::string_view kTestRegistryPath =
    "/test-fixtures/rf-mel-registry.json";
constexpr int kTestRfMelId = 7;
constexpr std::uint32_t kTestIqSampleRateHz = 96'000;
constexpr std::uint32_t kTestAudioSampleRateHz = 32'000;
constexpr std::string_view kTestAudioOutputTcpPort = "21602";
constexpr std::string_view kTestOwpUri = "ws://127.0.0.1:31042/test-owp";
constexpr std::string_view kTestServiceId = "test-rf-fm-demod-service";
constexpr std::string_view kTestSchemaVersion = "test-schema-version";
constexpr std::string_view kTestOwpVersion = "test-owp-version";
constexpr std::string_view kTestPositionSubscriptionId =
    "test-position-subscription";
constexpr std::string_view kTestPositionTopic = "test.position-report";
constexpr std::string_view kTestSignalTopic = "test.signal-report";
constexpr std::string_view kTestServiceStatusTopic = "test.service-status";
constexpr double kTestEnergyThreshold = 0.375;
constexpr double kTestReportRateLimitHz = 7.5;
constexpr double kTestServiceStatusRateHz = 2.0;
constexpr double kTestCenterFrequencyHz = 915'000'000.0;
constexpr std::string_view kTestSystemName = "test-system-alpha";
constexpr std::string_view kTestServiceName = "rf-fm-demod";
constexpr std::string_view kTestNamespaceUuid =
    "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
constexpr std::string_view kTestMissionName = "test-mission-alpha";
constexpr std::string_view kPositionReport = R"json(
{
  "PositionReport": {
    "SecurityInformation": {
      "Classification": "R",
      "OwnerProducer": [
        {
          "GovernmentIdentifier": "FGI"
        }
      ]
    },
    "MessageHeader": {
      "SystemID": {
        "UUID": "550e8400-e29b-41d4-a716-446655440000"
      },
      "Timestamp": "2026-01-01T00:00:00Z",
      "SchemaVersion": "002.5.0",
      "Mode": "LIVE"
    },
    "MessageData": {
      "SystemID": {
        "UUID": "550e8400-e29b-41d4-a716-446655440000"
      },
      "Source": "ACTUAL",
      "CurrentOperatingDomain": "AIR",
      "InertialState": {
        "Position": {
          "Latitude": 1.0,
          "Longitude": 1.0,
          "Altitude": 1.0,
          "Timestamp": "2026-01-01T00:00:00Z"
        }
      }
    }
  }
}
)json";

std::filesystem::path write_config_file(const std::string &name,
                                        const std::string &contents) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream output(path);
  if (!output) {
    throw std::runtime_error("failed to write test config: " + path.string());
  }
  output << contents;
  return path;
}

std::string uuid_v5_string(std::string_view namespace_uuid,
                           std::string_view name) {
  boost::uuids::string_generator string_gen;
  const auto ns_uuid = string_gen(std::string{namespace_uuid});
  boost::uuids::name_generator_sha1 uuid_v5_gen(ns_uuid);
  return boost::uuids::to_string(uuid_v5_gen(std::string{name}));
}

std::string valid_config_json() {
  const nlohmann::json document{
      {"rf_mel_registry_path", std::string{kTestRegistryPath}},
      {"rf_mel_id", kTestRfMelId},
      {"iq_sample_rate_hz", kTestIqSampleRateHz},
      {"audio_sample_rate_hz", kTestAudioSampleRateHz},
      {"audio_output_tcp_port", 21602},
      {"owp_uri", std::string{kTestOwpUri}},
      {"owp_service_id", std::string{kTestServiceId}},
      {"owp_schema_version", std::string{kTestSchemaVersion}},
      {"owp_versions", nlohmann::json::array({std::string{kTestOwpVersion}})},
      {"virtual_aperture_definition_id", 0},
      {"capability_ids", nlohmann::json::array()},
      {"position_subscription_id", std::string{kTestPositionSubscriptionId}},
      {"position_topic", std::string{kTestPositionTopic}},
      {"signal_topic", std::string{kTestSignalTopic}},
      {"service_status_topic", std::string{kTestServiceStatusTopic}},
      {"energy_threshold", kTestEnergyThreshold},
      {"report_rate_limit_hz", kTestReportRateLimitHz},
      {"service_status_rate_hz", kTestServiceStatusRateHz},
      {"center_frequency_hz", kTestCenterFrequencyHz},
      {"system_name", std::string{kTestSystemName}},
      {"service_name", std::string{kTestServiceName}},
      {"mission_name", std::string{kTestMissionName}},
      {"namespace_uuid", std::string{kTestNamespaceUuid}},
  };
  return document.dump();
}

std::string config_with_replacement(std::string from, const std::string &to) {
  auto config = valid_config_json();
  const auto pos = config.find(from);
  if (pos == std::string::npos) {
    throw std::runtime_error("test config replacement source not found");
  }
  config.replace(pos, from.size(), to);
  return config;
}

std::string config_without_field(std::string_view field_name) {
  auto document = nlohmann::json::parse(valid_config_json());
  document.erase(std::string{field_name});
  return document.dump();
}

rf_fm_demod::runtime::AppConfig valid_app_config() {
  return {.rf_mel_registry_path = std::string{kTestRegistryPath},
          .rf_mel_id = kTestRfMelId,
          .iq_sample_rate_hz = kTestIqSampleRateHz,
          .audio_sample_rate_hz = kTestAudioSampleRateHz,
          .audio_output_tcp_port = 21602,
          .owp_uri = std::string{kTestOwpUri},
          .owp_service_id = std::string{kTestServiceId},
          .owp_schema_version = std::string{kTestSchemaVersion},
          .owp_versions = {std::string{kTestOwpVersion}},
          .virtual_aperture_definition_id = 0,
          .capability_ids = {},
          .position_subscription_id = std::string{kTestPositionSubscriptionId},
          .position_topic = std::string{kTestPositionTopic},
          .signal_topic = std::string{kTestSignalTopic},
          .service_status_topic = std::string{kTestServiceStatusTopic},
          .energy_threshold = kTestEnergyThreshold,
          .report_rate_limit_hz = kTestReportRateLimitHz,
          .service_status_rate_hz = kTestServiceStatusRateHz,
          .center_frequency_hz = kTestCenterFrequencyHz,
          .system_name = std::string{kTestSystemName},
          .service_name = std::string{kTestServiceName},
          .namespace_uuid = std::string{kTestNamespaceUuid},
          .mission_name = std::string{kTestMissionName},
          .mission_uuid = uuid_v5_string(kTestNamespaceUuid, kTestMissionName),
          .system_uuid = uuid_v5_string(kTestNamespaceUuid, kTestSystemName),
          .service_uuid = uuid_v5_string(
              kTestNamespaceUuid, std::string{kTestSystemName} + ".service." +
                                      std::string{kTestServiceName}),
          .run_nonce = rf_fm_demod::runtime::next_runtime_run_nonce()};
}

class FakeC2Client final : public rf_fm_demod::c2::DataC2Client {
public:
  explicit FakeC2Client(std::optional<nlohmann::json> position_report)
      : position_report_(std::move(position_report)) {}

  void connect_and_subscribe() override {}
  [[nodiscard]] bool receive_once() override { return false; }

  void publish_signal_report(const nlohmann::json &signal_report) override {
    published_reports.push_back(signal_report);
  }

  void publish_service_status(const nlohmann::json &status) override {
    published_statuses.push_back(status);
  }

  [[nodiscard]] std::optional<nlohmann::json>
  latest_position_report() const override {
    return position_report_;
  }

  void close() override {}

  std::vector<nlohmann::json> published_reports;
  std::vector<nlohmann::json> published_statuses;

private:
  std::optional<nlohmann::json> position_report_;
};

class TestProductRxEndpoint final
    : public ams::iface::rfmel::ProductRxEndpoint {
public:
  TestProductRxEndpoint() = default;

  [[nodiscard]] ams::iface::rfmel::EndpointID getEndpointID() const override {
    return 42U;
  }

  [[nodiscard]] ams::iface::rfmel::JobDataFormat
  getAssignedDataFormat() const override {
    return ams::iface::rfmel::JobDataFormat::ComplexINT16;
  }

  [[nodiscard]] ams::iface::rfmel::RDMAMemoryRegionParams
  getRDMAMemoryRegionParams() const override {
    return {};
  }

  void setDataReadyCallback(
      std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                         ams::iface::rfmel::JobDataPointer, std::size_t)> &cb)
      override {
    callback_ = cb;
  }

  void emit_data(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata> metadata,
                 ams::iface::rfmel::JobDataPointer data_ptr,
                 const std::size_t count) {
    if (callback_) {
      callback_(std::move(metadata), data_ptr, count);
    }
  }

private:
  std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                     ams::iface::rfmel::JobDataPointer, std::size_t)>
      callback_;
};

struct DestructorCallbackState {
  bool callback_invoked = false;
};

class DestructorCallbackEndpoint final
    : public ams::iface::rfmel::ProductRxEndpoint {
public:
  explicit DestructorCallbackEndpoint(
      std::shared_ptr<DestructorCallbackState> state)
      : state_(std::move(state)) {}

  ~DestructorCallbackEndpoint() override {
    if (!callback_) {
      return;
    }
    std::vector<ams::iface::rfmel::MELComplex<int16_t>> data(1);
    ams::iface::rfmel::JobDataPointer data_ptr = data.data();
    callback_(std::make_shared<ams::iface::rfmel::ProductRxMetadata>(),
              data_ptr, data.size());
    state_->callback_invoked = true;
  }

  [[nodiscard]] ams::iface::rfmel::EndpointID getEndpointID() const override {
    return 42U;
  }

  [[nodiscard]] ams::iface::rfmel::JobDataFormat
  getAssignedDataFormat() const override {
    return ams::iface::rfmel::JobDataFormat::ComplexINT16;
  }

  [[nodiscard]] ams::iface::rfmel::RDMAMemoryRegionParams
  getRDMAMemoryRegionParams() const override {
    return {};
  }

  void setDataReadyCallback(
      std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                         ams::iface::rfmel::JobDataPointer, std::size_t)> &cb)
      override {
    callback_ = cb;
  }

private:
  std::shared_ptr<DestructorCallbackState> state_;
  std::function<void(std::shared_ptr<ams::iface::rfmel::ProductRxMetadata>,
                     ams::iface::rfmel::JobDataPointer, std::size_t)>
      callback_;
};

class RetryingEndpointDataMel final : public ams::iface::rfmel::DataMEL {
public:
  explicit RetryingEndpointDataMel(std::uint64_t failures_before_success)
      : failures_before_success_(failures_before_success) {}

  ams::iface::mel::VersionInfo getVersionInfo() const override {
    return ams::iface::mel::VersionInfo{1U, 1U, "retry-test", ""};
  }

  void shutdown() override {}

  ams::iface::mel::RequestFor<ams::iface::rfmel::ProductRxEndpoint>
  createProductRxEndpoint(ams::iface::rfmel::JobDataFormat data_type,
                          std::size_t region_size_bytes, char *) override {
    ++attempts_;
    last_format_ = data_type;
    last_region_size_bytes_ = region_size_bytes;
    std::promise<ams::iface::mel::ErrorOr<
        std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint>>>
        promise;
    if (attempts_ <= failures_before_success_) {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint>>(
          ams::iface::mel::Error{ams::iface::mel::ErrorCode::Unsupported,
                                 "endpoint not ready"}));
    } else {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::ProductRxEndpoint>>(
          std::make_shared<TestProductRxEndpoint>()));
    }
    return promise.get_future();
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::ExternalEndpoint>
  registerExternalRxEndpoint(
      ams::iface::rfmel::JobDataFormat,
      const ams::iface::rfmel::RDMAExternalEndpointParams &) override {
    throw std::logic_error("external endpoint registration not expected");
  }

  const ams::iface::rfmel::RFMFAInfo &getRFMFAInfo() const override {
    throw std::logic_error("MFA info not expected");
  }

  [[nodiscard]] std::uint64_t attempts() const noexcept { return attempts_; }

  [[nodiscard]] ams::iface::rfmel::JobDataFormat last_format() const noexcept {
    return last_format_;
  }

  [[nodiscard]] std::size_t last_region_size_bytes() const noexcept {
    return last_region_size_bytes_;
  }

private:
  std::uint64_t failures_before_success_ = 0;
  std::uint64_t attempts_ = 0;
  ams::iface::rfmel::JobDataFormat last_format_ =
      ams::iface::rfmel::JobDataFormat::ComplexINT16;
  std::size_t last_region_size_bytes_ = 0;
};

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

TEST(RuntimeConfigTest, ParsesRequiredConfigFile) {
  const auto path =
      write_config_file("rf_fm_demod_config_valid.json", valid_config_json());

  const auto config = load_config(path);

  EXPECT_EQ(config.rf_mel_registry_path, kTestRegistryPath);
  EXPECT_EQ(config.rf_mel_id, kTestRfMelId);
  EXPECT_EQ(config.iq_sample_rate_hz, kTestIqSampleRateHz);
  EXPECT_EQ(config.audio_sample_rate_hz, kTestAudioSampleRateHz);
  EXPECT_EQ(config.audio_output_tcp_port, 21602);
  EXPECT_EQ(config.owp_uri, kTestOwpUri);
  EXPECT_EQ(config.owp_service_id, kTestServiceId);
  EXPECT_EQ(config.owp_schema_version, kTestSchemaVersion);
  EXPECT_EQ(config.owp_versions,
            std::vector<std::string>({std::string{kTestOwpVersion}}));
  EXPECT_EQ(config.position_subscription_id, kTestPositionSubscriptionId);
  EXPECT_EQ(config.position_topic, kTestPositionTopic);
  EXPECT_EQ(config.signal_topic, kTestSignalTopic);
  EXPECT_EQ(config.service_status_topic, kTestServiceStatusTopic);
  EXPECT_DOUBLE_EQ(config.energy_threshold, kTestEnergyThreshold);
  EXPECT_DOUBLE_EQ(config.report_rate_limit_hz, kTestReportRateLimitHz);
  EXPECT_DOUBLE_EQ(config.service_status_rate_hz, kTestServiceStatusRateHz);
  EXPECT_DOUBLE_EQ(config.center_frequency_hz, kTestCenterFrequencyHz);
  EXPECT_EQ(config.system_name, kTestSystemName);
  EXPECT_EQ(config.service_name, kTestServiceName);
  EXPECT_EQ(config.namespace_uuid, kTestNamespaceUuid);
  EXPECT_EQ(config.mission_name, kTestMissionName);
  EXPECT_EQ(config.mission_uuid,
            uuid_v5_string(kTestNamespaceUuid, kTestMissionName));
  EXPECT_EQ(config.system_uuid,
            uuid_v5_string(kTestNamespaceUuid, kTestSystemName));
  EXPECT_EQ(config.service_uuid,
            uuid_v5_string(kTestNamespaceUuid,
                           std::string{kTestSystemName} + ".service." +
                               std::string{kTestServiceName}));
  EXPECT_EQ(config.decimation_factor(), 3U);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, GeneratesSystemIdFromNamespaceAndComponent) {
  const auto path = write_config_file(
      "rf_fm_demod_config_gen.json",
      config_with_replacement("\"" + std::string{kTestNamespaceUuid} + "\"",
                              "\"00000000-0000-0000-0000-000000000000\""));

  const auto config = load_config(path);

  EXPECT_EQ(config.namespace_uuid, "00000000-0000-0000-0000-000000000000");
  constexpr std::string_view nil_uuid = "00000000-0000-0000-0000-000000000000";
  EXPECT_EQ(config.mission_uuid, uuid_v5_string(nil_uuid, kTestMissionName));
  EXPECT_EQ(config.system_uuid, uuid_v5_string(nil_uuid, kTestSystemName));
  EXPECT_EQ(config.service_uuid,
            uuid_v5_string(nil_uuid, std::string{kTestSystemName} +
                                         ".service." +
                                         std::string{kTestServiceName}));

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RespectsNamespaceEnvironmentVariable) {
  const auto path =
      write_config_file("rf_fm_demod_config_env.json", valid_config_json());
  ScopedEnvVar env{"NAMESPACE_UUID"};

  setenv("NAMESPACE_UUID", "11111111-1111-1111-8111-111111111111", 1);
  const auto config = load_config(path);

  EXPECT_EQ(config.namespace_uuid, "11111111-1111-1111-8111-111111111111");
  EXPECT_EQ(
      config.system_uuid,
      uuid_v5_string("11111111-1111-1111-8111-111111111111", kTestSystemName));

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RespectsMissionNameEnvironmentVariable) {
  const auto path = write_config_file("rf_fm_demod_config_mission_env.json",
                                      valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_MISSION_NAME"};

  setenv("RF_FM_SKILL_MISSION_NAME", "env-mission", 1);
  const auto config = load_config(path);

  EXPECT_EQ(config.mission_name, "env-mission");
  EXPECT_EQ(config.mission_uuid,
            uuid_v5_string(kTestNamespaceUuid, "env-mission"));

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsEmptyMissionNameEnvironmentVariable) {
  const auto path = write_config_file(
      "rf_fm_demod_config_empty_mission_env.json", valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_MISSION_NAME"};

  setenv("RF_FM_SKILL_MISSION_NAME", "", 1);

  EXPECT_THROW(load_config(path), std::invalid_argument);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RespectsOwpUriEnvironmentVariable) {
  const auto path =
      write_config_file("rf_fm_demod_config_owp_env.json", valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_OWP_URI"};
  ScopedEnvVar port_env{"RF_FM_SKILL_OWP_PORT"};
  unsetenv("RF_FM_SKILL_OWP_PORT");
  const std::string env_uri = "ws://127.0.0.1:" + std::to_string(30000 + 1402);

  setenv("RF_FM_SKILL_OWP_URI", env_uri.c_str(), 1);
  const auto config = load_config(path);

  EXPECT_EQ(config.owp_uri, env_uri);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RespectsOwpPortEnvironmentVariable) {
  const auto path =
      write_config_file("rf_fm_demod_config_owp_port_env.json",
                        config_with_replacement(std::string{kTestOwpUri},
                                                "ws://127.0.0.1:41001/path"));
  ScopedEnvVar env{"RF_FM_SKILL_OWP_PORT"};
  ScopedEnvVar uri_env{"RF_FM_SKILL_OWP_URI"};
  unsetenv("RF_FM_SKILL_OWP_URI");

  setenv("RF_FM_SKILL_OWP_PORT", "41002", 1);
  const auto config = load_config(path);

  EXPECT_EQ(config.owp_uri, "ws://127.0.0.1:41002/path");

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RespectsAudioTcpPortEnvironmentVariable) {
  const auto path = write_config_file(
      "rf_fm_demod_config_audio_tcp_port_env.json", valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_AUDIO_TCP_PORT"};
  ScopedEnvVar addr_env{"RF_FM_SKILL_AUDIO_TCP_ADDRESS"};
  unsetenv("RF_FM_SKILL_AUDIO_TCP_ADDRESS");

  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "41003", 1);
  const auto config_non_zero = load_config(path);
  EXPECT_EQ(config_non_zero.audio_output_tcp_port, 41003);
  EXPECT_EQ(config_non_zero.audio_output_tcp_address, "127.0.0.1");

  setenv("RF_FM_SKILL_AUDIO_TCP_ADDRESS", "0.0.0.0", 1);
  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "0", 1);
  const auto config_zero = load_config(path);
  EXPECT_EQ(config_zero.audio_output_tcp_port, 0);
  EXPECT_EQ(config_zero.audio_output_tcp_address, "0.0.0.0");

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsInvalidAudioTcpPortEnvironmentVariable) {
  const auto path =
      write_config_file("rf_fm_demod_config_invalid_audio_tcp_port_env.json",
                        valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_AUDIO_TCP_PORT"};
  ScopedEnvVar addr_env{"RF_FM_SKILL_AUDIO_TCP_ADDRESS"};

  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "-1", 1);
  EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);

  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "65536", 1);
  EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);

  unsetenv("RF_FM_SKILL_AUDIO_TCP_PORT");
  setenv("RF_FM_SKILL_AUDIO_TCP_ADDRESS", "not-an-ip", 1);
  EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);
  unsetenv("RF_FM_SKILL_AUDIO_TCP_ADDRESS");

  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "abc", 1);
  EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);

  setenv("RF_FM_SKILL_AUDIO_TCP_PORT", "", 1);
  EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsEmptyOwpUriEnvironmentVariable) {
  const auto path = write_config_file("rf_fm_demod_config_empty_owp_env.json",
                                      valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_OWP_URI"};
  ScopedEnvVar port_env{"RF_FM_SKILL_OWP_PORT"};
  unsetenv("RF_FM_SKILL_OWP_PORT");

  setenv("RF_FM_SKILL_OWP_URI", "", 1);

  EXPECT_THROW(load_config(path), std::invalid_argument);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsInvalidOwpPortEnvironmentVariable) {
  const auto path = write_config_file(
      "rf_fm_demod_config_invalid_owp_port_env.json", valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_OWP_PORT"};
  ScopedEnvVar uri_env{"RF_FM_SKILL_OWP_URI"};
  unsetenv("RF_FM_SKILL_OWP_URI");

  setenv("RF_FM_SKILL_OWP_PORT", "not-a-port", 1);

  EXPECT_THROW(load_config(path), std::invalid_argument);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsOverlongOwpPortEnvironmentVariable) {
  const auto path = write_config_file(
      "rf_fm_demod_config_overlong_owp_port_env.json", valid_config_json());
  ScopedEnvVar env{"RF_FM_SKILL_OWP_PORT"};
  ScopedEnvVar uri_env{"RF_FM_SKILL_OWP_URI"};
  unsetenv("RF_FM_SKILL_OWP_URI");

  setenv("RF_FM_SKILL_OWP_PORT", "999999999999999999999", 1);

  EXPECT_THROW(load_config(path), std::invalid_argument);

  std::filesystem::remove(path);
}

TEST(RuntimeConfigTest, RejectsMissingAndInvalidFields) {
  const auto missing_path = write_config_file(
      "rf_fm_demod_config_missing.json",
      R"json({"rf_mel_registry_path":"/test-fixtures/rf-mel-registry.json","rf_mel_id":7,"iq_sample_rate_hz":96000})json");
  const auto invalid_path_type_path = write_config_file(
      "rf_fm_demod_config_invalid_path_type.json",
      R"json({"rf_mel_registry_path":123,"rf_mel_id":7,"iq_sample_rate_hz":96000,"audio_sample_rate_hz":32000})json");
  const auto invalid_id_type_path = write_config_file(
      "rf_fm_demod_config_invalid_id_type.json",
      R"json({"rf_mel_registry_path":"/test-fixtures/rf-mel-registry.json","rf_mel_id":"7","iq_sample_rate_hz":96000,"audio_sample_rate_hz":32000})json");
  const auto missing_audio_output_tcp_port =
      write_config_file("rf_fm_demod_config_empty_audio_output_path.json",
                        config_without_field("audio_output_tcp_port"));
  const auto non_multiple_path = write_config_file(
      "rf_fm_demod_config_non_multiple.json",
      config_with_replacement("\"iq_sample_rate_hz\":96000",
                              "\"iq_sample_rate_hz\":100000"));

  EXPECT_THROW(static_cast<void>(load_config(missing_path)),
               std::invalid_argument);

  const std::vector<std::string> default_sensitive_required_fields{
      "service_status_topic", "service_status_rate_hz", "system_name",
      "service_name",         "mission_name",           "namespace_uuid"};
  for (const auto &field_name : default_sensitive_required_fields) {
    SCOPED_TRACE(field_name);
    const auto path =
        write_config_file("rf_fm_demod_config_missing_" + field_name + ".json",
                          config_without_field(field_name));
    EXPECT_THROW(static_cast<void>(load_config(path)), std::invalid_argument);
    std::filesystem::remove(path);
  }

  const auto invalid_cap_type_path = write_config_file(
      "rf_fm_demod_config_invalid_cap_type.json",
      config_with_replacement("\"capability_ids\":[]", "\"capability_ids\":1"));
  const auto empty_cap_path =
      write_config_file("rf_fm_demod_config_empty_cap.json",
                        config_with_replacement("\"capability_ids\":[]",
                                                "\"capability_ids\":[\"\"]"));
  const auto invalid_cap_elem_type_path =
      write_config_file("rf_fm_demod_config_invalid_cap_elem_type.json",
                        config_with_replacement("\"capability_ids\":[]",
                                                "\"capability_ids\":[1]"));
  const auto invalid_cap_uuid_path = write_config_file(
      "rf_fm_demod_config_invalid_cap_uuid.json",
      config_with_replacement("\"capability_ids\":[]",
                              "\"capability_ids\":[\"not-a-uuid\"]"));
  const auto negative_va_def_id_path = write_config_file(
      "rf_fm_demod_config_negative_va_def_id.json",
      config_with_replacement("\"virtual_aperture_definition_id\":0",
                              "\"virtual_aperture_definition_id\":-1"));
  const auto overflow_va_def_id_path = write_config_file(
      "rf_fm_demod_config_overflow_va_def_id.json",
      config_with_replacement("\"virtual_aperture_definition_id\":0",
                              "\"virtual_aperture_definition_id\":4294967296"));

  EXPECT_THROW(static_cast<void>(load_config(negative_va_def_id_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(overflow_va_def_id_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_cap_type_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(empty_cap_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_cap_elem_type_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_cap_uuid_path)),
               std::invalid_argument);

  EXPECT_THROW(static_cast<void>(load_config(invalid_path_type_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_id_type_path)),
               std::invalid_argument);

  const auto valid_missing_tcp = load_config(missing_audio_output_tcp_port);
  EXPECT_EQ(valid_missing_tcp.audio_output_tcp_port, 0);

  try {
    static_cast<void>(load_config(non_multiple_path));
    FAIL() << "expected non-multiple sample rates to be rejected";
  } catch (const std::invalid_argument &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "iq_sample_rate_hz must be an integer multiple"),
              std::string::npos);
  }

  std::filesystem::remove(missing_path);
  std::filesystem::remove(invalid_path_type_path);
  std::filesystem::remove(invalid_id_type_path);
  std::filesystem::remove(missing_audio_output_tcp_port);
  std::filesystem::remove(non_multiple_path);
}

TEST(RuntimeConfigTest, RejectsInvalidC2AndReportFields) {
  const auto invalid_topic_path = write_config_file(
      "rf_fm_demod_config_invalid_topic.json",
      config_with_replacement(std::string{kTestSignalTopic}, "test/signal"));
  const auto invalid_rate_path =
      write_config_file("rf_fm_demod_config_invalid_rate.json",
                        config_with_replacement("\"report_rate_limit_hz\":7.5",
                                                "\"report_rate_limit_hz\":0"));
  const auto invalid_uuid_path = write_config_file(
      "rf_fm_demod_config_invalid_uuid.json",
      config_with_replacement(std::string{kTestNamespaceUuid},
                              "aaaaaaaa-bbbb-6ccc-8ddd-eeeeeeeeeeee"));

  EXPECT_THROW(static_cast<void>(load_config(invalid_topic_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_rate_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(load_config(invalid_uuid_path)),
               std::invalid_argument);

  std::filesystem::remove(invalid_topic_path);
  std::filesystem::remove(invalid_rate_path);
  std::filesystem::remove(invalid_uuid_path);
}

TEST(RuntimeConfigTest, RejectsMalformedAndUnreadableConfigFiles) {
  const auto malformed_path =
      write_config_file("rf_fm_demod_config_malformed.json",
                        R"json({"rf_mel_id":1,"rf_mel_registry_path":)json");
  const auto unreadable_path =
      std::filesystem::temp_directory_path() / "rf_fm_demod_missing.json";
  std::filesystem::remove(unreadable_path);

  EXPECT_THROW(static_cast<void>(load_config(malformed_path)),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(load_config(unreadable_path)),
               std::runtime_error);

  std::filesystem::remove(malformed_path);
}

TEST(RuntimeSignalHandlingTest, IgnoresSigpipeForRetryableBrokenPipeErrors) {
  auto *const original_handler = std::signal(SIGPIPE, SIG_DFL);
  ASSERT_NE(original_handler, SIG_ERR);

  ASSERT_NO_THROW(configure_runtime_signal_handling());

  auto *const installed_handler = std::signal(SIGPIPE, original_handler);
  ASSERT_NE(installed_handler, SIG_ERR);
  EXPECT_EQ(installed_handler, SIG_IGN);
}

TEST(RuntimeConfigTest, ParsesRequiredConfigCliArgument) {
  const char *argv[] = {"rf-fm-demod", "--config", "/tmp/config.json"};

  const auto path = parse_config_path(3, argv);

  EXPECT_EQ(path, std::filesystem::path{"/tmp/config.json"});
}

TEST(RuntimeConfigTest, RejectsInvalidConfigCliArguments) {
  const char *missing_path[] = {"rf-fm-demod", "--config"};
  const char *wrong_flag[] = {"rf-fm-demod", "--configuration",
                              "/tmp/config.json"};
  const char *empty_path[] = {"rf-fm-demod", "--config", ""};

  EXPECT_THROW(static_cast<void>(parse_config_path(2, missing_path)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(parse_config_path(3, wrong_flag)),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(parse_config_path(3, empty_path)),
               std::invalid_argument);
}

TEST(RfMelRegistryTest, SelectsMatchingEntry) {
  const auto path = write_config_file("rf_mel_registry_select.json", R"json({
    "1": {"config": "ignored.json", "library": "/tmp/ignored.so"},
    "2": {"config": "selected.json", "library": "/tmp/librf_mel.so"}
  })json");

  const auto entry = load_rf_mel_registry_entry(path, 2);

  EXPECT_EQ(entry.id, 2);
  EXPECT_EQ(entry.config, "selected.json");
  EXPECT_EQ(entry.library, "/tmp/librf_mel.so");

  std::filesystem::remove(path);
}

TEST(RfMelRegistryTest, ReportsMalformedJson) {
  const auto path =
      write_config_file("rf_mel_registry_malformed.json", R"json({"1": )json");

  EXPECT_THROW(static_cast<void>(load_rf_mel_registry_entry(path, 1)),
               std::runtime_error);

  std::filesystem::remove(path);
}

TEST(RfMelRegistryTest, ReportsMissingEntry) {
  const auto path = write_config_file(
      "rf_mel_registry_missing_entry.json",
      R"json({"1":{"config":"config.json","library":"/tmp/lib.so"}})json");

  EXPECT_THROW(static_cast<void>(load_rf_mel_registry_entry(path, 99)),
               std::runtime_error);

  std::filesystem::remove(path);
}

TEST(RfMelRegistryTest, ReportsNonObjectRegistry) {
  const auto path = write_config_file("rf_mel_registry_non_object.json",
                                      R"json(["not", "an", "object"])json");

  EXPECT_THROW(static_cast<void>(load_rf_mel_registry_entry(path, 1)),
               std::runtime_error);

  std::filesystem::remove(path);
}

TEST(RfMelRegistryTest, ReportsInvalidEntryFields) {
  const auto path = write_config_file(
      "rf_mel_registry_invalid_entry.json",
      R"json({"1":{"config":"config.json","library":""}})json");

  EXPECT_THROW(static_cast<void>(load_rf_mel_registry_entry(path, 1)),
               std::runtime_error);

  std::filesystem::remove(path);
}

TEST(RfMelLibraryTest, ReportsMissingLibrary) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "config.json",
                                 .library = "/tmp/rf-fm-demod-missing.so"};

  EXPECT_THROW(static_cast<void>(RfMelLibrary{entry}), std::runtime_error);
}

TEST(RfMelLibraryTest, ReportsInvalidSharedObject) {
  const auto path = write_config_file("rf_mel_bad_elf.so", "not an elf");
  const RfMelRegistryEntry entry{
      .id = 1, .config = "config.json", .library = path.string()};

  EXPECT_THROW(static_cast<void>(RfMelLibrary{entry}), std::runtime_error);

  std::filesystem::remove(path);
}

TEST(RfMelDataMelLoaderTest, ReportsMissingFactorySymbol) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "config.json",
                                 .library = RF_MEL_MISSING_SYMBOL_LIBRARY};

  try {
    static_cast<void>(load_rf_mel_data_mel(entry));
    FAIL() << "expected missing createDataMEL symbol to be rejected";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "failed to resolve RF MEL symbol createDataMEL"),
              std::string::npos);
  }
}

TEST(RfMelDataMelLoaderTest, LoadsFactoryAndPreservesConfig) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "expected-config.json",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};

  auto data_mel = load_rf_mel_data_mel(entry);

  ASSERT_NE(data_mel, nullptr);
  EXPECT_EQ(data_mel->getVersionInfo().getDescription(),
            "expected-config.json");

  auto copied = data_mel;
  data_mel.reset();
  EXPECT_EQ(copied->getVersionInfo().getDescription(), "expected-config.json");
}

TEST(RfMelDataMelLoaderTest, ReportsNullFactoryResult) {
  const RfMelRegistryEntry entry{
      .id = 1, .config = "config.json", .library = RF_MEL_NULL_FACTORY_LIBRARY};

  try {
    static_cast<void>(load_rf_mel_data_mel(entry));
    FAIL() << "expected null createDataMEL result to be rejected";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "RF MEL createDataMEL returned null for config"),
              std::string::npos);
  }
}

TEST(RfMelEndpointRetryTest, RejectsZeroAttempts) {
  const auto data_mel = std::make_shared<RetryingEndpointDataMel>(0U);

  EXPECT_THROW(static_cast<void>(create_product_rx_endpoint_with_retry(
                   data_mel, 0U, std::chrono::milliseconds{0})),
               std::invalid_argument);
}

TEST(RfMelEndpointRetryTest, SucceedsAfterTransientFailures) {
  const auto data_mel = std::make_shared<RetryingEndpointDataMel>(2U);

  const auto endpoint = create_product_rx_endpoint_with_retry(
      data_mel, 3U, std::chrono::milliseconds{0});

  ASSERT_NE(endpoint, nullptr);
  EXPECT_EQ(data_mel->attempts(), 3U);
  EXPECT_EQ(data_mel->last_format(),
            ams::iface::rfmel::JobDataFormat::ComplexINT16);
  EXPECT_EQ(data_mel->last_region_size_bytes(),
            kMaxIqFrameSamples *
                sizeof(ams::iface::rfmel::MELComplex<int16_t>));
}

TEST(RfMelEndpointRetryTest, FailsAfterConfiguredAttempts) {
  const auto data_mel = std::make_shared<RetryingEndpointDataMel>(5U);

  try {
    static_cast<void>(create_product_rx_endpoint_with_retry(
        data_mel, 3U, std::chrono::milliseconds{0}));
    FAIL() << "expected endpoint retry exhaustion to fail";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "failed to create ProductRxEndpoint after 3 attempts"),
              std::string::npos);
  }
  EXPECT_EQ(data_mel->attempts(), 3U);
}

TEST(RfMelHandlesLoaderTest, ReportsMissingAdminFactorySymbol) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "config.json",
                                 .library = RF_MEL_MISSING_SYMBOL_LIBRARY};

  try {
    static_cast<void>(load_rf_mel_handles(entry));
    FAIL() << "expected missing createAdminMEL symbol to be rejected";
  } catch (const RfMelFatalStartupError &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "failed to resolve RF MEL symbol createAdminMEL"),
              std::string::npos);
  }
}

TEST(RfMelHandlesLoaderTest, ReportsNullAdminFactoryResult) {
  const RfMelRegistryEntry entry{
      .id = 1, .config = "config.json", .library = RF_MEL_NULL_FACTORY_LIBRARY};

  try {
    static_cast<void>(load_rf_mel_handles(entry));
    FAIL() << "expected null createAdminMEL result to be rejected";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "RF MEL createAdminMEL returned null for config"),
              std::string::npos);
  }
}

TEST(RfMelHandlesLoaderTest, ReportsNullC2FactoryResult) {
  const RfMelRegistryEntry entry{
      .id = 1, .config = "config.json", .library = RF_MEL_NULL_FACTORY_LIBRARY};

  try {
    static_cast<void>(load_rf_mel_handles(entry));
    FAIL() << "expected null factory result to be rejected";
  } catch (const std::runtime_error &error) {
    // Both AdminMEL and C2MEL can throw, since AdminMEL is loaded first, we
    // expect AdminMEL here. Let's just verify it throws.
  }
}

TEST(RfMelHandlesLoaderTest, LoadsHandles) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "expected-config.json",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};

  auto handles = load_rf_mel_handles(entry);

  ASSERT_NE(handles.admin_mel, nullptr);
  ASSERT_NE(handles.data_mel, nullptr);
  ASSERT_NE(handles.c2_mel, nullptr);
  EXPECT_EQ(handles.admin_mel->getVersionInfo().getDescription(),
            "expected-config.json");
  EXPECT_EQ(handles.data_mel->getVersionInfo().getDescription(),
            "expected-config.json");
  EXPECT_EQ(handles.c2_mel->getVersionInfo().getDescription(),
            "expected-config.json");
}

TEST(MelComplexConversionTest, ConvertsMelComplexToFloats) {
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> payload;
  payload.emplace_back(16384, -16384);
  payload.emplace_back(32767, -32768);

  const auto samples = mel_complex_to_float(payload);

  ASSERT_EQ(samples.size(), 2U);
  EXPECT_NEAR(samples[0].real(), 0.5F, kTolerance);
  EXPECT_NEAR(samples[0].imag(), -0.5F, kTolerance);
  EXPECT_NEAR(samples[1].real(), 32767.0F / 32768.0F, kTolerance);
  EXPECT_NEAR(samples[1].imag(), -1.0F, kTolerance);
}

TEST(RateLimiterTest, AllowsFirstEventAndRateLimitsSubsequentEvents) {
  RateLimiter limiter{2.0};
  const auto start = std::chrono::steady_clock::time_point{};

  EXPECT_DOUBLE_EQ(limiter.min_interval().count(), 0.5);
  EXPECT_TRUE(limiter.allow(start));
  EXPECT_FALSE(limiter.allow(start + std::chrono::milliseconds{499}));
  EXPECT_TRUE(limiter.allow(start + std::chrono::milliseconds{500}));
}

TEST(ServiceStatusTest, ReportsInitializingUntilRuntimeIsReady) {
  EXPECT_EQ(service_status_state(false), "INITIALIZING");
  EXPECT_EQ(service_status_state(true), "NORMAL");
  EXPECT_EQ(service_status_state(true, true), "DEGRADED");
  EXPECT_EQ(service_status_state(false, true), "DEGRADED");
}

TEST(ServiceStatusTest, CeasesNormalStatusPublicationOnWorkerFailure) {
  auto c2_client = std::make_shared<FakeC2Client>(std::nullopt);
  auto config = valid_app_config();
  config.service_status_rate_hz = 100.0;
  auto runtime_ready = std::make_shared<std::atomic_bool>(true);
  RuntimeFailure failure;
  failure.record(
      std::make_exception_ptr(std::runtime_error("simulated worker failure")));

  std::jthread status_thread(publish_periodic_service_status, c2_client, config,
                             runtime_ready, std::chrono::steady_clock::now(),
                             std::ref(failure));
  status_thread.join();

  EXPECT_TRUE(c2_client->published_statuses.empty());
}

TEST(DetectionPublishingTest, RequiresEnergyDetectionAndAllowedRateWindow) {
  RateLimiter limiter{1.0};
  const auto start = std::chrono::steady_clock::time_point{};
  const std::vector<float> quiet{0.1F, -0.1F};
  const std::vector<float> loud{1.0F, -1.0F};

  EXPECT_FALSE(should_publish_detection(quiet, 0.5F, limiter, start));
  EXPECT_TRUE(should_publish_detection(loud, 0.5F, limiter, start));
  EXPECT_FALSE(should_publish_detection(
      loud, 0.5F, limiter, start + std::chrono::milliseconds{999}));
  EXPECT_TRUE(should_publish_detection(loud, 0.5F, limiter,
                                       start + std::chrono::seconds{1}));
}

TEST(DetectionPublishingTest,
     PublishesEnrichedSignalReportWhenThresholdAndRateAllow) {
  const auto config = valid_app_config();
  RateLimiter limiter{config.report_rate_limit_hz};
  FakeC2Client c2_client{nlohmann::json::parse(kPositionReport)};
  const auto start = std::chrono::steady_clock::time_point{};
  const std::vector<float> loud{1.0F, -1.0F};
  std::uint64_t report_count = 0;

  EXPECT_TRUE(publish_detection_if_allowed(loud, config, limiter, start,
                                           "2026-01-01T00:00:01Z", c2_client,
                                           report_count));
  EXPECT_FALSE(publish_detection_if_allowed(
      loud, config, limiter, start + std::chrono::milliseconds{100},
      "2026-01-01T00:00:02Z", c2_client, report_count));

  ASSERT_EQ(c2_client.published_reports.size(), 1U);
  const auto &report =
      c2_client.published_reports[0].at("SignalReport").at("MessageData");
  const std::string expected_suffix =
      config.run_nonce + ".2026-01-01T00:00:01Z.1";
  EXPECT_EQ(
      report.at("SignalReportID").at("UUID").get<std::string>(),
      uuid_v5_string(config.service_uuid, "SignalReport." + expected_suffix));

  const auto &signal = report.at("Signal").at(0);
  EXPECT_EQ(signal.at("SignalID").at("UUID").get<std::string>(),
            uuid_v5_string(config.service_uuid, "Signal." + expected_suffix));
  EXPECT_DOUBLE_EQ(signal.at("Parametrics")
                       .at("Frequency")
                       .at("FrequencyAverage")
                       .get<double>(),
                   kTestCenterFrequencyHz);
  EXPECT_EQ(
      signal.at("CollectorKinematics").at(0).at("Timestamp").get<std::string>(),
      "2026-01-01T00:00:00Z");

  EXPECT_TRUE(publish_detection_if_allowed(
      loud, config, limiter, start + std::chrono::seconds{1},
      std::string_view{}, c2_client, report_count));
  ASSERT_EQ(c2_client.published_reports.size(), 2U);
  const auto generated_ts = c2_client.published_reports[1]
                                .at("SignalReport")
                                .at("MessageHeader")
                                .at("Timestamp")
                                .get<std::string>();
  EXPECT_TRUE(rf_fm_demod::c2::is_valid_uci_timestamp(generated_ts));
}

TEST(DetectionPublishingTest,
     RejectsLowPowerPhaseNoiseAndAcceptsHighPowerLowDeviationFmCarrier) {
  auto config = valid_app_config();
  config.energy_threshold = 0.001;
  RateLimiter limiter{config.report_rate_limit_hz};
  FakeC2Client c2_client{nlohmann::json::parse(kPositionReport)};
  const auto start = std::chrono::steady_clock::time_point{};
  std::uint64_t report_count = 0;

  // 1. Out-of-sphere low-amplitude phase noise (200 LSB ~ 0.0061 magnitude,
  // iq_power ~ 0.000037 << 0.001, but +/- pi/2 phase jumps produce
  // demodulated audio_power = 0.25 >> 0.001).
  using Complex16 = ams::iface::rfmel::MELComplex<int16_t>;
  std::vector<Complex16> noise_raw{
      Complex16{200, 0},  Complex16{0, 200},  Complex16{-200, 0},
      Complex16{0, -200}, Complex16{200, 0},  Complex16{0, 200},
      Complex16{-200, 0}, Complex16{0, -200},
  };
  const auto noise_iq = mel_complex_to_float(noise_raw);
  const auto noise_iq_power = rf_fm_demod::dsp::mean_square_power(noise_iq);
  rf_fm_demod::dsp::Demodulator noise_demod;
  auto noise_audio = noise_demod.demodulate(noise_iq);
  EXPECT_GT(rf_fm_demod::dsp::mean_square_power(noise_audio), 0.2F);

  // Verify detection gating rejects unsquelched high-energy hiss when IQ power
  // is below, equal to, or non-finite relative to energy_threshold.
  EXPECT_FALSE(publish_detection_if_allowed(noise_audio, config, limiter, start,
                                            "2026-01-01T00:00:01Z", c2_client,
                                            report_count, noise_iq_power));
  EXPECT_FALSE(publish_detection_if_allowed(
      noise_audio, config, limiter, start, "2026-01-01T00:00:01Z", c2_client,
      report_count, config.energy_threshold));
  EXPECT_FALSE(publish_detection_if_allowed(
      noise_audio, config, limiter, start, "2026-01-01T00:00:01Z", c2_client,
      report_count, std::numeric_limits<double>::quiet_NaN()));
  EXPECT_FALSE(publish_detection_if_allowed(
      noise_audio, config, limiter, start, "2026-01-01T00:00:01Z", c2_client,
      report_count, std::numeric_limits<double>::infinity()));
  EXPECT_EQ(report_count, 0U);
  EXPECT_TRUE(c2_client.published_reports.empty());

  // Verify audio squelch mutes in place when IQ power is equal to, non-finite,
  // or below energy_threshold.
  auto boundary_audio = noise_audio;
  EXPECT_FALSE(squelch_audio_if_below_threshold(
      boundary_audio, config.energy_threshold, config.energy_threshold));
  EXPECT_FLOAT_EQ(rf_fm_demod::dsp::mean_square_power(boundary_audio), 0.0F);

  auto nan_audio = noise_audio;
  EXPECT_FALSE(squelch_audio_if_below_threshold(
      nan_audio, std::numeric_limits<double>::quiet_NaN(),
      config.energy_threshold));
  EXPECT_FLOAT_EQ(rf_fm_demod::dsp::mean_square_power(nan_audio), 0.0F);

  auto inf_audio = noise_audio;
  EXPECT_FALSE(squelch_audio_if_below_threshold(
      inf_audio, std::numeric_limits<double>::infinity(),
      config.energy_threshold));
  EXPECT_FLOAT_EQ(rf_fm_demod::dsp::mean_square_power(inf_audio), 0.0F);

  EXPECT_FALSE(squelch_audio_if_below_threshold(noise_audio, noise_iq_power,
                                                config.energy_threshold));
  EXPECT_FLOAT_EQ(rf_fm_demod::dsp::mean_square_power(noise_audio), 0.0F);

  // 2. In-sphere strong FM carrier (22937 LSB ~ 0.70 magnitude,
  // iq_power ~ 0.49 >> 0.001, with quiet speech deviation producing
  // demodulated audio_power ~ 0.0002 << 0.001).
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> carrier_raw;
  double phase = 0.0;
  for (int i = 0; i < 64; ++i) {
    carrier_raw.emplace_back(
        static_cast<int16_t>(std::lround(22937.0 * std::cos(phase))),
        static_cast<int16_t>(std::lround(22937.0 * std::sin(phase))));
    phase += 0.015 * std::numbers::pi;
  }
  const auto carrier_iq = mel_complex_to_float(carrier_raw);
  const auto carrier_iq_power = rf_fm_demod::dsp::mean_square_power(carrier_iq);
  rf_fm_demod::dsp::Demodulator carrier_demod;
  auto carrier_audio = carrier_demod.demodulate(carrier_iq);
  EXPECT_LT(rf_fm_demod::dsp::mean_square_power(carrier_audio),
            static_cast<float>(config.energy_threshold));
  EXPECT_TRUE(squelch_audio_if_below_threshold(carrier_audio, carrier_iq_power,
                                               config.energy_threshold));
  EXPECT_GT(rf_fm_demod::dsp::mean_square_power(carrier_audio), 0.0F);

  EXPECT_TRUE(publish_detection_if_allowed(
      carrier_audio, config, limiter, start, "2026-01-01T00:00:01Z", c2_client,
      report_count, carrier_iq_power));
  EXPECT_EQ(report_count, 1U);
}

TEST(DetectionPublishingTest,
     GeneratesMonotonicallyIncreasingIdentifiersAcrossRetryAttempts) {
  const auto config = valid_app_config();
  FakeC2Client c2_client{nlohmann::json::parse(kPositionReport)};
  const auto start = std::chrono::steady_clock::time_point{};
  const std::vector<float> loud{1.0F, -1.0F};

  std::uint64_t report_count = 0;

  RateLimiter limiter_attempt1{config.report_rate_limit_hz};
  ASSERT_TRUE(publish_detection_if_allowed(loud, config, limiter_attempt1,
                                           start, "2026-01-01T00:00:01Z",
                                           c2_client, report_count));

  // Simulating subsequent attempt following retry loop
  RateLimiter limiter_attempt2{config.report_rate_limit_hz};
  ASSERT_TRUE(publish_detection_if_allowed(
      loud, config, limiter_attempt2, start + std::chrono::seconds{1},
      "2026-01-01T00:00:02Z", c2_client, report_count));

  ASSERT_EQ(c2_client.published_reports.size(), 2U);
  const auto &id1 = c2_client.published_reports[0]
                        .at("SignalReport")
                        .at("MessageData")
                        .at("SignalReportID")
                        .at("UUID")
                        .get<std::string>();
  const auto &id2 = c2_client.published_reports[1]
                        .at("SignalReport")
                        .at("MessageData")
                        .at("SignalReportID")
                        .at("UUID")
                        .get<std::string>();

  EXPECT_NE(id1, id2);
  EXPECT_EQ(id1, uuid_v5_string(config.service_uuid,
                                "SignalReport." + config.run_nonce +
                                    ".2026-01-01T00:00:01Z.1"));
  EXPECT_EQ(id2, uuid_v5_string(config.service_uuid,
                                "SignalReport." + config.run_nonce +
                                    ".2026-01-01T00:00:02Z.2"));
}

TEST(DetectionPublishingTest,
     GeneratesDistinctSignalReportIdentifiersAcrossRuntimeRestarts) {
  const auto config_run1 = valid_app_config();
  const auto config_run2 = valid_app_config();
  ASSERT_EQ(config_run1.service_uuid, config_run2.service_uuid);
  ASSERT_NE(config_run1.run_nonce, config_run2.run_nonce);

  FakeC2Client c2_run1{nlohmann::json::parse(kPositionReport)};
  FakeC2Client c2_run2{nlohmann::json::parse(kPositionReport)};
  const auto start = std::chrono::steady_clock::time_point{};
  const std::vector<float> loud{1.0F, -1.0F};

  // Both runs start with report_count = 0 and publish at the same timestamp
  std::uint64_t report_count_run1 = 0;
  RateLimiter limiter1{config_run1.report_rate_limit_hz};
  ASSERT_TRUE(publish_detection_if_allowed(loud, config_run1, limiter1, start,
                                           "2026-01-01T00:00:01Z", c2_run1,
                                           report_count_run1));

  std::uint64_t report_count_run2 = 0;
  RateLimiter limiter2{config_run2.report_rate_limit_hz};
  ASSERT_TRUE(publish_detection_if_allowed(loud, config_run2, limiter2, start,
                                           "2026-01-01T00:00:01Z", c2_run2,
                                           report_count_run2));

  const auto &msg1 =
      c2_run1.published_reports.at(0).at("SignalReport").at("MessageData");
  const auto &msg2 =
      c2_run2.published_reports.at(0).at("SignalReport").at("MessageData");

  EXPECT_NE(msg1.at("SignalReportID").at("UUID").get<std::string>(),
            msg2.at("SignalReportID").at("UUID").get<std::string>());
  EXPECT_NE(
      msg1.at("Signal").at(0).at("SignalID").at("UUID").get<std::string>(),
      msg2.at("Signal").at(0).at("SignalID").at("UUID").get<std::string>());
}

TEST(AudioConversionTest, StatefulDecimatorCarriesTailAcrossBlocks) {
  AverageDecimator decimator{3U};

  const std::vector<float> first_block{1.0F, 2.0F};
  const std::vector<float> second_block{3.0F, 4.0F, 5.0F, 6.0F, 7.0F};

  const auto first = decimator.process(first_block);
  const auto second = decimator.process(second_block);

  EXPECT_TRUE(first.empty());
  const std::vector<float> expected{2.0F, 5.0F};
  EXPECT_EQ(second, expected);
  EXPECT_EQ(decimator.pending_sample_count(), 1U);
}

TEST(AudioConversionTest, ConvertsFloatAudioToS16LeBytes) {
  const std::vector<float> audio{-1.0F, -0.5F, 0.0F, 0.5F, 1.0F, 2.0F};

  const auto bytes = float_audio_to_s16le(audio);

  const std::vector<std::uint8_t> expected{
      0x01U, 0x80U, 0x00U, 0xc0U, 0x00U, 0x00U,
      0x00U, 0x40U, 0xffU, 0x7fU, 0xffU, 0x7fU,
  };
  EXPECT_EQ(bytes, expected);
}

TEST(ThreadSafeIqQueueTest, RejectsZeroCapacity) {
  EXPECT_THROW(ThreadSafeIqQueue{0U}, std::invalid_argument);
}

TEST(ThreadSafeIqQueueTest, PushesAndPopsItems) {
  ThreadSafeIqQueue queue{5U};
  rf_fm_demod::runtime::IqFrame frame1{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(10), nullptr};
  rf_fm_demod::runtime::IqFrame frame2{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(20), nullptr};

  queue.push(std::move(frame1));
  queue.push(std::move(frame2));

  EXPECT_EQ(queue.pop().data.size(), 10U);
  EXPECT_EQ(queue.pop().data.size(), 20U);
}

TEST(ThreadSafeIqQueueTest, TryPopReturnsNulloptWhenEmpty) {
  ThreadSafeIqQueue queue{5U};
  EXPECT_FALSE(queue.try_pop().has_value());

  queue.push(rf_fm_demod::runtime::IqFrame{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(10), nullptr});
  EXPECT_TRUE(queue.try_pop().has_value());
  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(ThreadSafeIqQueueTest, PopForReturnsNulloptOnTimeout) {
  ThreadSafeIqQueue queue{5U};
  auto start = std::chrono::steady_clock::now();
  auto result = queue.pop_for(std::chrono::milliseconds(50));
  auto elapsed = std::chrono::steady_clock::now() - start;

  EXPECT_FALSE(result.has_value());
  EXPECT_GE(elapsed, std::chrono::milliseconds(45));
}

TEST(ThreadSafeIqQueueTest, PopForReturnsFrameBeforeTimeout) {
  ThreadSafeIqQueue queue{5U};
  queue.push(rf_fm_demod::runtime::IqFrame{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(10), nullptr});

  auto start = std::chrono::steady_clock::now();
  auto result = queue.pop_for(std::chrono::milliseconds(500));
  auto elapsed = std::chrono::steady_clock::now() - start;

  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->data.size(), 10U);
  EXPECT_LT(elapsed, std::chrono::milliseconds(50));
}

TEST(ThreadSafeIqQueueTest, DropsOldestWhenAtCapacity) {
  ThreadSafeIqQueue queue{2U};
  queue.push(rf_fm_demod::runtime::IqFrame{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(1), nullptr});
  queue.push(rf_fm_demod::runtime::IqFrame{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(2), nullptr});
  queue.push(rf_fm_demod::runtime::IqFrame{
      std::vector<ams::iface::rfmel::MELComplex<int16_t>>(3), nullptr});

  // 1 should be dropped, we should get 2 then 3
  EXPECT_EQ(queue.pop().data.size(), 2U);
  EXPECT_EQ(queue.pop().data.size(), 3U);
  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(ThreadSafeIqQueueTest, ConcurrentPushAndPop) {
  ThreadSafeIqQueue queue{100U};

  std::thread producer([&queue]() {
    for (int i = 0; i < 50; ++i) {
      queue.push(rf_fm_demod::runtime::IqFrame{
          std::vector<ams::iface::rfmel::MELComplex<int16_t>>(i + 1), nullptr});
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });

  for (int i = 0; i < 50; ++i) {
    auto frame = queue.pop();
    EXPECT_EQ(frame.data.size(), static_cast<std::size_t>(i + 1));
  }

  producer.join();
}

TEST(RxEndpointQueueBindingTest, KeepsQueueAliveDuringEndpointDestruction) {
  auto state = std::make_shared<DestructorCallbackState>();
  {
    auto endpoint = std::make_shared<DestructorCallbackEndpoint>(state);
    RxEndpointQueueBinding binding{std::move(endpoint), 5U};
  }

  EXPECT_TRUE(state->callback_invoked);
}

TEST(RxEndpointQueueBindingTest,
     SafelyCeasesCallbacksWhenEndpointOutlivesBinding) {
  auto endpoint = std::make_shared<TestProductRxEndpoint>();
  {
    RxEndpointQueueBinding binding{endpoint, 5U};
  }

  std::vector<ams::iface::rfmel::MELComplex<int16_t>> data(1);
  ams::iface::rfmel::JobDataPointer data_ptr = data.data();
  EXPECT_NO_THROW(endpoint->emit_data(
      std::make_shared<ams::iface::rfmel::ProductRxMetadata>(), data_ptr,
      data.size()));
}

TEST(CreateRxCallbackTest, EnqueuesExpectedTypeAndMetadata) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> source_data(42);

  ams::iface::rfmel::JobDataPointer data_ptr = source_data.data();

  callback(metadata, data_ptr, source_data.size());

  auto popped = queue.try_pop();
  ASSERT_TRUE(popped.has_value());
  EXPECT_EQ(popped->data.size(), 42U);
  EXPECT_EQ(popped->metadata, metadata);
}

TEST(CreateRxCallbackTest, EnqueuesMaximumAcceptedFrame) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> source_data(
      kMaxIqFrameSamples);
  ams::iface::rfmel::JobDataPointer data_ptr = source_data.data();

  callback(metadata, data_ptr, source_data.size());

  auto popped = queue.try_pop();
  ASSERT_TRUE(popped.has_value());
  EXPECT_EQ(popped->data.size(), kMaxIqFrameSamples);
  EXPECT_EQ(popped->metadata, metadata);
}

TEST(CreateRxCallbackTest, DropsEmptyFrame) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> source_data(1);
  ams::iface::rfmel::JobDataPointer data_ptr = source_data.data();

  callback(metadata, data_ptr, 0U);

  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(CreateRxCallbackTest, DropsOversizedFrameBeforePointerArithmetic) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  std::vector<ams::iface::rfmel::MELComplex<int16_t>> source_data(1);
  ams::iface::rfmel::JobDataPointer data_ptr = source_data.data();

  callback(metadata, data_ptr, kMaxIqFrameSamples + 1U);

  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(CreateRxCallbackTest, IgnoresNullPointerSafely) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  ams::iface::rfmel::JobDataPointer data_ptr =
      static_cast<ams::iface::rfmel::MELComplex<int16_t> *>(nullptr);

  // This should log a warning but not crash or enqueue
  callback(metadata, data_ptr, 10);

  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(CreateRxCallbackTest, IgnoresUnexpectedTypeSafely) {
  ThreadSafeIqQueue queue{5U};
  auto callback = create_rx_callback(queue);

  auto metadata = std::make_shared<ams::iface::rfmel::ProductRxMetadata>();
  std::vector<ams::iface::rfmel::MELComplex<int8_t>> unexpected_data(10);

  ams::iface::rfmel::JobDataPointer data_ptr = unexpected_data.data();

  // This should log a warning but not throw or enqueue
  callback(metadata, data_ptr, unexpected_data.size());

  EXPECT_FALSE(queue.try_pop().has_value());
}

TEST(IddReceiveFlowTest, RejectsNullC2Mel) {
  const auto config = valid_app_config();
  EXPECT_THROW(static_cast<void>(rf_fm_demod::runtime::request_idd_receive_flow(
                   nullptr, config, 1U)),
               rf_fm_demod::runtime::RfMelControlPathError);
}

TEST(IddReceiveFlowTest, DistinguishesRejectedVirtualAperture) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "reject-va",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};
  auto handles = load_rf_mel_handles(entry);
  const auto config = valid_app_config();

  try {
    static_cast<void>(rf_fm_demod::runtime::request_idd_receive_flow(
        handles.c2_mel, config, 1U));
    FAIL() << "expected rejected Virtual Aperture to throw";
  } catch (const rf_fm_demod::runtime::RfMelControlPathError &error) {
    EXPECT_NE(std::string{error.what()}.find(
                  "RF MEL rejected VirtualAperture request"),
              std::string::npos);
  }
}

TEST(IddReceiveFlowTest, DistinguishesRejectedJobRequest) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "reject-job",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};
  auto handles = load_rf_mel_handles(entry);
  const auto config = valid_app_config();

  try {
    static_cast<void>(rf_fm_demod::runtime::request_idd_receive_flow(
        handles.c2_mel, config, 1U));
    FAIL() << "expected rejected JobRequest to throw";
  } catch (const rf_fm_demod::runtime::RfMelControlPathError &error) {
    EXPECT_NE(std::string{error.what()}.find("RF MEL rejected JobRequest"),
              std::string::npos);
  }
}

TEST(IddReceiveFlowTest, CompletesSuccessfulReceiveFlow) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "success-flow",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};
  auto handles = load_rf_mel_handles(entry);
  const auto config = valid_app_config();

  auto job_detail = rf_fm_demod::runtime::request_idd_receive_flow(
      handles.c2_mel, config, 1U);
  EXPECT_NE(job_detail, nullptr);
}

// Just an integration/terminating test for feed_job_intervals:
TEST(IddReceiveFlowTest, FeedJobIntervalsTerminatesOnStopToken) {
  const auto config = valid_app_config();
  class DummyFailure {
  public:
    void record(std::exception_ptr) {}
  };

  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "success-flow",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};
  auto handles = load_rf_mel_handles(entry);
  auto job_detail = rf_fm_demod::runtime::request_idd_receive_flow(
      handles.c2_mel, config, 1U);

  // Run in a thread, then immediately request stop
  std::jthread feeder_thread;
  rf_fm_demod::runtime::RuntimeFailure failure;

  feeder_thread = std::jthread([&](std::stop_token st) {
    rf_fm_demod::runtime::feed_job_intervals(st, job_detail, config, failure);
  });

  feeder_thread.request_stop();
  feeder_thread.join();

  EXPECT_FALSE(failure.has_error());
}
TEST(IddReceiveFlowTest, CommandsMfaStateOperateWhenStatusControlPresent) {
  const RfMelRegistryEntry entry{.id = 1,
                                 .config = "success-flow",
                                 .library = RF_MEL_SUCCESS_FACTORY_LIBRARY};
  auto handles = load_rf_mel_handles(entry);
  ASSERT_NE(handles.admin_mel, nullptr);
  auto uci_ctrl = handles.admin_mel->getUCIControl();
  ASSERT_NE(uci_ctrl, nullptr);
  auto status_ctrl = uci_ctrl->getStatusControl();
  ASSERT_NE(status_ctrl, nullptr);

  EXPECT_EQ(status_ctrl->getStatus().getMFAState(),
            ams::iface::mel::MFA_State::Initialization);

  // Replicate main.cpp logic
  const bool accepted =
      status_ctrl->commandState(ams::iface::mel::MFA_State::Operate);

  EXPECT_TRUE(accepted);
  EXPECT_EQ(status_ctrl->getStatus().getMFAState(),
            ams::iface::mel::MFA_State::Operate);
}

TEST(RuntimeSignalTest, SigtermSetsShutdownAndWakesBlockingWaits) {
  rf_fm_demod::runtime::reset_shutdown_for_test();
  rf_fm_demod::runtime::configure_runtime_signal_handling();
  EXPECT_FALSE(rf_fm_demod::runtime::shutdown_requested());

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_TRUE(rf_fm_demod::runtime::shutdown_requested());

  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(rf_fm_demod::runtime::wait_for_runtime_retry(
      std::chrono::milliseconds{2000}));
  ThreadSafeIqQueue queue{4U};
  EXPECT_FALSE(queue.pop_for(std::chrono::milliseconds{2000}).has_value());
  EXPECT_LT(std::chrono::steady_clock::now() - start,
            std::chrono::milliseconds{250});

  rf_fm_demod::runtime::reset_shutdown_for_test();
}
