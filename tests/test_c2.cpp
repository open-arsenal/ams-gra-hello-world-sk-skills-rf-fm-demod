#include "c2.h"

#include <gtest/gtest.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <exception>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;

using rf_fm_demod::c2::is_owp_identifier;
using rf_fm_demod::c2::is_valid_altitude_reference;
using rf_fm_demod::c2::is_valid_geodetic_coordinate;
using rf_fm_demod::c2::is_valid_uci_timestamp;
using rf_fm_demod::c2::make_minimal_signal_report;
using rf_fm_demod::c2::make_service_status;
using rf_fm_demod::c2::make_signal_report;
using rf_fm_demod::c2::UciOwpClient;
using rf_fm_demod::c2::UciOwpClientConfig;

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
          "AltitudeReference": "WGS84",
          "Timestamp": "2026-01-01T00:00:00Z"
        }
      }
    }
  }
}
)json";

UciOwpClientConfig config_for_port(const unsigned short port) {
  return UciOwpClientConfig{.uri = "ws://127.0.0.1:" + std::to_string(port),
                            .service_id = "c2-client-test-service",
                            .schema_version = "002.5.0",
                            .owp_versions = {"1.0"},
                            .position_subscription_id = "pos1",
                            .position_topic = "position.report",
                            .signal_topic = "signal.report",
                            .service_status_topic = "status.report"};
}

std::string read_text(websocket::stream<tcp::socket> &ws) {
  beast::flat_buffer buffer;
  ws.read(buffer);
  if (!ws.got_text()) {
    throw std::runtime_error("expected text frame");
  }
  return beast::buffers_to_string(buffer.data());
}

void write_text(websocket::stream<tcp::socket> &ws, std::string_view frame) {
  ws.text(true);
  ws.write(net::buffer(frame));
}

class MockOwpServer {
public:
  using Handler = std::function<void(websocket::stream<tcp::socket> &,
                                     const http::request<http::string_body> &,
                                     std::size_t)>;

  explicit MockOwpServer(Handler handler, const std::size_t connection_count) {
    std::promise<unsigned short> port_ready;
    auto port_future = port_ready.get_future();
    thread_ = std::thread([this, handler = std::move(handler), connection_count,
                           port_ready = std::move(port_ready)]() mutable {
      std::vector<std::thread> sessions;
      try {
        auto ioc = std::make_shared<net::io_context>(1);
        tcp::acceptor acceptor{*ioc, {net::ip::make_address("127.0.0.1"), 0}};
        port_ready.set_value(acceptor.local_endpoint().port());

        for (std::size_t idx = 0; idx < connection_count; ++idx) {
          tcp::socket socket{*ioc};
          acceptor.accept(socket);
          sessions.emplace_back(
              [this, handler, idx, ioc, socket = std::move(socket)]() mutable {
                static_cast<void>(ioc);
                run_session(handler, std::move(socket), idx);
              });
        }
      } catch (...) {
        set_failure(std::current_exception());
      }

      for (auto &session : sessions) {
        if (session.joinable()) {
          session.join();
        }
      }
    });
    port_ = port_future.get();
  }

  ~MockOwpServer() {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  [[nodiscard]] unsigned short port() const noexcept { return port_; }

  void rethrow_if_failed() const {
    if (failure_) {
      std::rethrow_exception(failure_);
    }
  }

private:
  void set_failure(std::exception_ptr failure) {
    std::lock_guard lock{failure_mutex_};
    if (!failure_) {
      failure_ = failure;
    }
  }

  void run_session(const Handler &handler, tcp::socket socket,
                   const std::size_t idx) {
    try {
      beast::flat_buffer buffer;
      http::request<http::string_body> request;
      http::read(socket, buffer, request);
      if (!websocket::is_upgrade(request)) {
        throw std::runtime_error("request was not a WebSocket upgrade");
      }

      websocket::stream<tcp::socket> ws{std::move(socket)};
      ws.set_option(websocket::stream_base::decorator(
          [](websocket::response_type &response) {
            response.set(http::field::sec_websocket_protocol, "owp");
          }));
      ws.accept(request);
      handler(ws, request, idx);

      boost::system::error_code ignored;
      ws.close(websocket::close_code::normal, ignored);
    } catch (...) {
      set_failure(std::current_exception());
    }
  }

  unsigned short port_ = 0;
  std::thread thread_;
  std::exception_ptr failure_;
  std::mutex failure_mutex_;
};

void complete_init(websocket::stream<tcp::socket> &ws) {
  const auto init_frame = read_text(ws);
  ASSERT_TRUE(init_frame.starts_with("INIT "));
  const auto init = nlohmann::json::parse(init_frame.substr(5U));
  EXPECT_EQ(init.at("versions"), nlohmann::json::array({"1.0"}));
  EXPECT_EQ(init.at("schema"), "002.5.0");
  EXPECT_EQ(init.at("verbose"), true);
  EXPECT_EQ(init.at("service_id"), "c2-client-test-service");
  write_text(ws, "+OK");
  write_text(
      ws,
      R"json(INFO {"version":"1.0","server_id":"mock","uuids":{"system":"550e8400-e29b-41d4-a716-446655440000","service":"550e8400-e29b-41d4-a716-446655440001"},"system_label":"mock"})json");
}

void complete_init_and_subscription(websocket::stream<tcp::socket> &ws) {
  complete_init(ws);

  const auto sub_frame = read_text(ws);
  EXPECT_EQ(sub_frame, "SUB pos1 PositionReport position.report");
  write_text(ws, "+OK");
}

} // namespace

TEST(C2IdentifierTest, ValidatesOwpIdentifierGrammar) {
  EXPECT_TRUE(is_owp_identifier("abc-DEF_123.topic"));
  EXPECT_FALSE(is_owp_identifier(""));
  EXPECT_FALSE(is_owp_identifier("bad topic"));
  EXPECT_FALSE(is_owp_identifier("bad/topic"));
  EXPECT_FALSE(is_owp_identifier(std::string{"caf\xC3\xA9"}));
}

TEST(C2ValidationTest, ValidatesUciTimestampGrammar) {
  EXPECT_TRUE(is_valid_uci_timestamp("2026-01-01T00:00:00Z"));
  EXPECT_TRUE(is_valid_uci_timestamp("2026-10-06T12:34:56.789Z"));
  EXPECT_FALSE(is_valid_uci_timestamp(""));
  EXPECT_FALSE(is_valid_uci_timestamp("nonsenseZ"));
  EXPECT_FALSE(is_valid_uci_timestamp("2026-01-01T00:00:00"));
  EXPECT_FALSE(is_valid_uci_timestamp("2026-13-01T00:00:00Z"));
}

TEST(C2ValidationTest, ValidatesAltitudeReferenceEnum) {
  EXPECT_TRUE(is_valid_altitude_reference("WGS84"));
  EXPECT_TRUE(is_valid_altitude_reference("WGS_84"));
  EXPECT_TRUE(is_valid_altitude_reference("WGS_HAE"));
  EXPECT_TRUE(is_valid_altitude_reference("MSL"));
  EXPECT_TRUE(is_valid_altitude_reference("AGL"));
  EXPECT_TRUE(is_valid_altitude_reference("ALTITUDE_BAROMETRIC"));
  EXPECT_FALSE(is_valid_altitude_reference(""));
  EXPECT_FALSE(is_valid_altitude_reference("INVALID"));
  EXPECT_FALSE(is_valid_altitude_reference("wgs84"));
}

TEST(C2ValidationTest, ValidatesGeodeticRadianBounds) {
  EXPECT_TRUE(is_valid_geodetic_coordinate(0.0, 0.0));
  EXPECT_TRUE(
      is_valid_geodetic_coordinate(std::numbers::pi / 2.0, std::numbers::pi));
  EXPECT_TRUE(
      is_valid_geodetic_coordinate(-std::numbers::pi / 2.0, -std::numbers::pi));
  EXPECT_FALSE(is_valid_geodetic_coordinate(2.0, 0.0));
  EXPECT_FALSE(is_valid_geodetic_coordinate(0.0, 4.0));
  EXPECT_FALSE(is_valid_geodetic_coordinate(
      std::numeric_limits<double>::infinity(), 0.0));
}

TEST(UciOwpClientTest, AcceptsIpv4LiteralUriWithOptionalPath) {
  auto config = config_for_port(31042);
  config.uri = "ws://127.0.0.1:31042/owp";

  EXPECT_NO_THROW(static_cast<void>(UciOwpClient{config}));
}

TEST(UciOwpClientTest, RejectsHostnamesAndInvalidPorts) {
  const std::vector<std::string> invalid_uris{
      "ws://localhost:31042",  "ws://127.0.0.1:0",
      "ws://127.0.0.1:65536",  "ws://127.0.0.1:not-a-port",
      "ws://127.0.0.1:+31042", "ws://127.0.0.1:31042extra",
      "http://127.0.0.1:31042"};

  for (const auto &uri : invalid_uris) {
    SCOPED_TRACE(uri);
    auto config = config_for_port(31042);
    config.uri = uri;

    EXPECT_THROW(static_cast<void>(UciOwpClient{config}),
                 std::invalid_argument);
  }
}

TEST(SignalReportBuilderTest, BuildsMinimalUciSignalReport) {
  const auto report = make_minimal_signal_report(
      "11111111-2222-3333-4444-555555555555", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222",
      "550e8400-e29b-41d4-a716-446655440010",
      "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
      "002.5.0");

  ASSERT_TRUE(report.contains("SignalReport"));
  EXPECT_EQ(report.at("SignalReport")
                .at("MessageHeader")
                .at("SchemaVersion")
                .get<std::string>(),
            "002.5.0");
  EXPECT_EQ(report.at("SignalReport")
                .at("MessageHeader")
                .at("ServiceID")
                .at("UUID")
                .get<std::string>(),
            "22222222-2222-4222-8222-222222222222");
  EXPECT_EQ(report.at("SignalReport")
                .at("MessageData")
                .at("Signal")
                .at(0)
                .at("SignalState")
                .get<std::string>(),
            "NEW");
}

TEST(ServiceStatusBuilderTest, BuildsServiceStatusWithW3cDuration) {
  const auto report = make_service_status(
      "550e8400-e29b-41d4-a716-446655440099", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222", "rf-fm-demod",
      "2026-01-01T00:00:00Z", "002.5.0", "INITIALIZING", 42U);

  EXPECT_TRUE(report.is_object());
  EXPECT_EQ(report.size(), 1U);

  const auto &status = report.at("ServiceStatus");
  const auto &header = status.at("MessageHeader");
  const auto &data = status.at("MessageData");

  EXPECT_EQ(header.at("MissionID").at("UUID").get<std::string>(),
            "550e8400-e29b-41d4-a716-446655440099");
  EXPECT_EQ(header.at("MissionID").at("DescriptiveLabel").get<std::string>(),
            "mission");
  EXPECT_EQ(header.at("SystemID").at("UUID").get<std::string>(),
            "550e8400-e29b-41d4-a716-446655440000");
  EXPECT_EQ(header.at("ServiceID").at("UUID").get<std::string>(),
            "22222222-2222-4222-8222-222222222222");
  EXPECT_EQ(header.at("ServiceID").at("DescriptiveLabel").get<std::string>(),
            "rf-fm-demod");
  EXPECT_EQ(header.at("Timestamp").get<std::string>(), "2026-01-01T00:00:00Z");
  EXPECT_EQ(header.at("SchemaVersion").get<std::string>(), "002.5.0");

  EXPECT_EQ(data.at("ServiceID").at("UUID").get<std::string>(),
            "22222222-2222-4222-8222-222222222222");
  EXPECT_EQ(data.at("ServiceID").at("DescriptiveLabel").get<std::string>(),
            "rf-fm-demod");
  EXPECT_EQ(data.at("ServiceState").get<std::string>(), "INITIALIZING");
  EXPECT_EQ(data.at("TimeUp").get<std::string>(), "PT42S");
}

TEST(SignalReportBuilderTest, BuildsRfSignalReportWithFrequencyAndCollector) {
  const auto position = nlohmann::json::parse(kPositionReport);

  const auto report = make_signal_report(
      "11111111-2222-3333-4444-555555555555", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222",
      "550e8400-e29b-41d4-a716-446655440010",
      "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z", "002.5.0",
      106'300'000.0, std::optional<nlohmann::json>{position});

  const auto &signal =
      report.at("SignalReport").at("MessageData").at("Signal").at(0);
  EXPECT_DOUBLE_EQ(signal.at("Parametrics")
                       .at("Frequency")
                       .at("FrequencyAverage")
                       .get<double>(),
                   106'300'000.0);
  const auto &fixed_point = signal.at("CollectorKinematics")
                                .at(0)
                                .at("PlatformKinematics")
                                .at("Position")
                                .at("FixedPoint");
  EXPECT_DOUBLE_EQ(fixed_point.at("Latitude").get<double>(), 1.0);
  EXPECT_DOUBLE_EQ(fixed_point.at("Longitude").get<double>(), 1.0);
  EXPECT_DOUBLE_EQ(fixed_point.at("Altitude").get<double>(), 1.0);
  EXPECT_EQ(fixed_point.at("AltitudeReference").get<std::string>(), "WGS84");
  EXPECT_FALSE(fixed_point.contains("Timestamp"));
  EXPECT_EQ(
      signal.at("CollectorKinematics").at(0).at("Timestamp").get<std::string>(),
      "2026-01-01T00:00:00Z");
}

TEST(SignalReportBuilderTest, OmitsCollectorKinematicsWhenPositionIsMissing) {
  const auto report = make_signal_report(
      "11111111-2222-3333-4444-555555555555", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222",
      "550e8400-e29b-41d4-a716-446655440010",
      "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z", "002.5.0",
      106'300'000.0, std::nullopt);

  const auto &signal =
      report.at("SignalReport").at("MessageData").at("Signal").at(0);
  EXPECT_FALSE(signal.contains("CollectorKinematics"));
  EXPECT_DOUBLE_EQ(signal.at("Parametrics")
                       .at("Frequency")
                       .at("FrequencyAverage")
                       .get<double>(),
                   106'300'000.0);
}

TEST(SignalReportBuilderTest, RejectsMalformedPositionTimestamp) {
  auto invalid_position = nlohmann::json::parse(kPositionReport);
  invalid_position["PositionReport"]["MessageData"]["InertialState"]["Position"]
                  ["Timestamp"] = "invalid_timestamp";
  EXPECT_THROW(
      static_cast<void>(make_signal_report(
          "11111111-2222-3333-4444-555555555555", "mission",
          "550e8400-e29b-41d4-a716-446655440000",
          "22222222-2222-4222-8222-222222222222",
          "550e8400-e29b-41d4-a716-446655440010",
          "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
          "002.5.0", 106'300'000.0, invalid_position)),
      std::invalid_argument);
}

TEST(SignalReportBuilderTest, RejectsNonStringAltitudeReference) {
  auto invalid_position = nlohmann::json::parse(kPositionReport);
  invalid_position["PositionReport"]["MessageData"]["InertialState"]["Position"]
                  ["AltitudeReference"] = nlohmann::json{{"nested", "object"}};
  EXPECT_THROW(
      static_cast<void>(make_signal_report(
          "11111111-2222-3333-4444-555555555555", "mission",
          "550e8400-e29b-41d4-a716-446655440000",
          "22222222-2222-4222-8222-222222222222",
          "550e8400-e29b-41d4-a716-446655440010",
          "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
          "002.5.0", 106'300'000.0, invalid_position)),
      std::invalid_argument);
}

TEST(SignalReportBuilderTest, RejectsInvalidAltitudeReferenceEnum) {
  auto invalid_position = nlohmann::json::parse(kPositionReport);
  invalid_position["PositionReport"]["MessageData"]["InertialState"]["Position"]
                  ["AltitudeReference"] = "INVALID_ENUM";
  EXPECT_THROW(
      static_cast<void>(make_signal_report(
          "11111111-2222-3333-4444-555555555555", "mission",
          "550e8400-e29b-41d4-a716-446655440000",
          "22222222-2222-4222-8222-222222222222",
          "550e8400-e29b-41d4-a716-446655440010",
          "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
          "002.5.0", 106'300'000.0, invalid_position)),
      std::invalid_argument);
}

TEST(SignalReportBuilderTest, RejectsOutOfRangeGeodeticCoordinates) {
  auto invalid_latitude = nlohmann::json::parse(kPositionReport);
  invalid_latitude["PositionReport"]["MessageData"]["InertialState"]["Position"]
                  ["Latitude"] = 2.0;
  EXPECT_THROW(
      static_cast<void>(make_signal_report(
          "11111111-2222-3333-4444-555555555555", "mission",
          "550e8400-e29b-41d4-a716-446655440000",
          "22222222-2222-4222-8222-222222222222",
          "550e8400-e29b-41d4-a716-446655440010",
          "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
          "002.5.0", 106'300'000.0, invalid_latitude)),
      std::invalid_argument);

  auto invalid_longitude = nlohmann::json::parse(kPositionReport);
  invalid_longitude["PositionReport"]["MessageData"]["InertialState"]
                   ["Position"]["Longitude"] = 4.0;
  EXPECT_THROW(
      static_cast<void>(make_signal_report(
          "11111111-2222-3333-4444-555555555555", "mission",
          "550e8400-e29b-41d4-a716-446655440000",
          "22222222-2222-4222-8222-222222222222",
          "550e8400-e29b-41d4-a716-446655440010",
          "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
          "002.5.0", 106'300'000.0, invalid_longitude)),
      std::invalid_argument);
}

TEST(UciOwpClientTest, ConnectsSubscribesAndCachesPositionReport) {
  MockOwpServer server{
      [](websocket::stream<tcp::socket> &ws,
         const http::request<http::string_body> &request,
         const std::size_t idx) {
        EXPECT_EQ(request[http::field::sec_websocket_protocol], "owp");
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          write_text(ws, "MSG pos1 " + std::string{kPositionReport});
        } else {
          complete_init(ws);
        }
      },
      2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();

  EXPECT_TRUE(client.receive_once());
  const auto latest = client.latest_position_report();
  ASSERT_TRUE(latest.has_value());
  EXPECT_EQ(latest->at("PositionReport")
                .at("MessageData")
                .at("InertialState")
                .at("Position")
                .at("Latitude")
                .get<double>(),
            1.0);
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, RejectsMalformedPositionReportBeforeCaching) {
  constexpr std::string_view malformed_position_report = R"json(
{"PositionReport":{"MessageData":{"InertialState":{"Position":{"Latitude":1.0,"Longitude":2.0}}}}}
)json";
  MockOwpServer server{
      [malformed_position_report](websocket::stream<tcp::socket> &ws,
                                  const http::request<http::string_body> &,
                                  const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          write_text(ws, "MSG pos1 " + std::string{malformed_position_report});
        } else {
          complete_init(ws);
        }
      },
      2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();

  EXPECT_THROW(static_cast<void>(client.receive_once()), std::invalid_argument);
  EXPECT_FALSE(client.latest_position_report().has_value());
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, PublishesMinimalSignalReportToConfiguredTopic) {
  std::promise<nlohmann::json> published_payload;
  auto published_future = published_payload.get_future();
  MockOwpServer server{
      [&published_payload](websocket::stream<tcp::socket> &ws,
                           const http::request<http::string_body> &,
                           const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          return;
        }

        complete_init(ws);
        const auto pub_frame = read_text(ws);
        ASSERT_TRUE(pub_frame.starts_with("PUB signal.report "));
        published_payload.set_value(nlohmann::json::parse(
            pub_frame.substr(std::string{"PUB signal.report "}.size())));
        write_text(ws, "+OK");
      },
      2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();
  client.publish_signal_report(make_minimal_signal_report(
      "11111111-2222-3333-4444-555555555555", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222",
      "550e8400-e29b-41d4-a716-446655440010",
      "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
      "002.5.0"));

  const auto payload = published_future.get();
  ASSERT_TRUE(payload.contains("SignalReport"));
  EXPECT_EQ(payload.at("SignalReport")
                .at("MessageData")
                .at("Signal")
                .at(0)
                .at("SignalState")
                .get<std::string>(),
            "NEW");
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, PublishesWhileReceiveWaitsForPositionMessage) {
  std::promise<void> allow_position_message;
  auto allow_position_future = allow_position_message.get_future().share();
  std::promise<nlohmann::json> published_payload;
  auto published_future = published_payload.get_future();

  MockOwpServer server{
      [&allow_position_future, &published_payload](
          websocket::stream<tcp::socket> &ws,
          const http::request<http::string_body> &, const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          allow_position_future.wait();
          write_text(ws, "MSG pos1 " + std::string{kPositionReport});
          return;
        }

        complete_init(ws);
        const auto pub_frame = read_text(ws);
        ASSERT_TRUE(pub_frame.starts_with("PUB signal.report "));
        published_payload.set_value(nlohmann::json::parse(
            pub_frame.substr(std::string{"PUB signal.report "}.size())));
        write_text(ws, "+OK");
      },
      2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();

  auto receive_future = std::async(std::launch::async,
                                   [&client] { return client.receive_once(); });
  client.publish_signal_report(make_minimal_signal_report(
      "11111111-2222-3333-4444-555555555555", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222",
      "550e8400-e29b-41d4-a716-446655440010",
      "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
      "002.5.0"));

  const auto payload = published_future.get();
  ASSERT_TRUE(payload.contains("SignalReport"));
  allow_position_message.set_value();
  EXPECT_TRUE(receive_future.get());
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, TimesOutWaitingForPositionMessage) {
  MockOwpServer server{
      [](websocket::stream<tcp::socket> &ws,
         const http::request<http::string_body> &, const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
        } else {
          complete_init(ws);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{600});
      },
      2U};

  auto config = config_for_port(server.port());
  config.operation_timeout = std::chrono::milliseconds{200};
  UciOwpClient client{config};
  client.connect_and_subscribe();

  try {
    static_cast<void>(client.receive_once());
    FAIL() << "expected PositionReport read to time out";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(
        std::string{error.what()}.find("OWP transport operation timed out"),
        std::string::npos);
  }
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, TimesOutWaitingForPublishAcknowledgment) {
  MockOwpServer server{
      [](websocket::stream<tcp::socket> &ws,
         const http::request<http::string_body> &, const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          return;
        }

        complete_init(ws);
        const auto pub_frame = read_text(ws);
        ASSERT_TRUE(pub_frame.starts_with("PUB signal.report "));
        std::this_thread::sleep_for(std::chrono::milliseconds{600});
      },
      2U};

  auto config = config_for_port(server.port());
  config.operation_timeout = std::chrono::milliseconds{200};
  UciOwpClient client{config};
  client.connect_and_subscribe();

  try {
    client.publish_signal_report(make_minimal_signal_report(
        "11111111-2222-3333-4444-555555555555", "mission",
        "550e8400-e29b-41d4-a716-446655440000",
        "22222222-2222-4222-8222-222222222222",
        "550e8400-e29b-41d4-a716-446655440010",
        "550e8400-e29b-41d4-a716-446655440020", "2026-01-01T00:00:00Z",
        "002.5.0"));
    FAIL() << "expected publish acknowledgment read to time out";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(
        std::string{error.what()}.find("OWP transport operation timed out"),
        std::string::npos);
  }
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, RejectsNonPositiveOperationTimeout) {
  auto config = config_for_port(31042);
  config.operation_timeout = std::chrono::steady_clock::duration::zero();

  EXPECT_THROW(static_cast<void>(UciOwpClient{config}), std::invalid_argument);
}

TEST(UciOwpClientTest, RejectsEmptyOwpVersionAtConstruction) {
  auto config = config_for_port(31042);
  config.owp_versions = {"1.0", ""};

  EXPECT_THROW(static_cast<void>(UciOwpClient{config}), std::invalid_argument);
}

TEST(UciOwpClientTest, RejectsInvalidServiceStatusTopicAtConstruction) {
  auto config = config_for_port(31042);
  config.service_status_topic = "status/report";

  EXPECT_THROW(static_cast<void>(UciOwpClient{config}), std::invalid_argument);
}

TEST(UciOwpClientTest, FailsFastOnInitError) {
  MockOwpServer server{
      [](websocket::stream<tcp::socket> &ws,
         const http::request<http::string_body> &, const std::size_t) {
        const auto init_frame = read_text(ws);
        ASSERT_TRUE(init_frame.starts_with("INIT "));
        write_text(ws, "-ERR Unsupported-Service unknown service_id");
      },
      1U};

  UciOwpClient client{config_for_port(server.port())};
  EXPECT_THROW(client.connect_and_subscribe(), std::runtime_error);
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, FailsFastOnMalformedInfo) {
  const std::vector<std::string> invalid_info_frames{
      "INFO {}",
      R"json(INFO {"version":"1.0","server_id":"mock","uuids":"not-an-object","system_label":"mock"})json",
      R"json(INFO {"version":"1.0","server_id":"bad/server","uuids":{"system":"550e8400-e29b-41d4-a716-446655440000","service":"550e8400-e29b-41d4-a716-446655440001"},"system_label":"mock"})json",
      R"json(INFO {"version":"1.0","server_id":"mock","uuids":{"system":"550e8400-e29b-41d4-a716-446655440000"},"system_label":"mock"})json",
      R"json(INFO {"version":"1.0","server_id":"mock","uuids":{"system":"550e8400-e29b-41d4-a716-446655440000","service":"550e8400-e29b-41d4-a716-446655440001"},"system_label":"mock","connect_urls":"ws://127.0.0.1:9000"})json"};

  for (const auto &info_frame : invalid_info_frames) {
    SCOPED_TRACE(info_frame);
    MockOwpServer server{[&info_frame](websocket::stream<tcp::socket> &ws,
                                       const http::request<http::string_body> &,
                                       const std::size_t) {
                           const auto init_frame = read_text(ws);
                           ASSERT_TRUE(init_frame.starts_with("INIT "));
                           write_text(ws, "+OK");
                           write_text(ws, info_frame);
                         },
                         1U};

    UciOwpClient client{config_for_port(server.port())};
    EXPECT_THROW(client.connect_and_subscribe(), std::runtime_error);
    server.rethrow_if_failed();
  }
}

TEST(UciOwpClientTest, RejectsPublishPayloadWithoutSignalReportRoot) {
  MockOwpServer server{[](websocket::stream<tcp::socket> &ws,
                          const http::request<http::string_body> &,
                          const std::size_t idx) {
                         if (idx == 0U) {
                           complete_init_and_subscription(ws);
                         } else {
                           complete_init(ws);
                         }
                       },
                       2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();
  EXPECT_THROW(client.publish_signal_report(nlohmann::json{{"Other", {}}}),
               std::invalid_argument);
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, PublishesServiceStatusToConfiguredTopic) {
  std::promise<nlohmann::json> published_payload;
  auto published_future = published_payload.get_future();
  MockOwpServer server{
      [&published_payload](websocket::stream<tcp::socket> &ws,
                           const http::request<http::string_body> &,
                           const std::size_t idx) {
        if (idx == 0U) {
          complete_init_and_subscription(ws);
          return;
        }

        complete_init(ws);
        const auto pub_frame = read_text(ws);
        ASSERT_TRUE(pub_frame.starts_with("PUB status.report "));
        published_payload.set_value(nlohmann::json::parse(
            pub_frame.substr(std::string{"PUB status.report "}.size())));
        write_text(ws, "+OK");
      },
      2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();
  client.publish_service_status(make_service_status(
      "550e8400-e29b-41d4-a716-446655440099", "mission",
      "550e8400-e29b-41d4-a716-446655440000",
      "22222222-2222-4222-8222-222222222222", "rf-fm-demod",
      "2026-01-01T00:00:00Z", "002.5.0", "INITIALIZING", 42U));

  const auto payload = published_future.get();
  ASSERT_TRUE(payload.contains("ServiceStatus"));
  EXPECT_EQ(payload.at("ServiceStatus")
                .at("MessageData")
                .at("ServiceState")
                .get<std::string>(),
            "INITIALIZING");
  client.close();
  server.rethrow_if_failed();
}

TEST(UciOwpClientTest, RejectsPublishPayloadWithoutServiceStatusRoot) {
  MockOwpServer server{[](websocket::stream<tcp::socket> &ws,
                          const http::request<http::string_body> &,
                          const std::size_t idx) {
                         if (idx == 0U) {
                           complete_init_and_subscription(ws);
                         } else {
                           complete_init(ws);
                         }
                       },
                       2U};

  UciOwpClient client{config_for_port(server.port())};
  client.connect_and_subscribe();
  EXPECT_THROW(client.publish_service_status(nlohmann::json{{"Other", {}}}),
               std::invalid_argument);
  EXPECT_THROW(client.publish_service_status(
                   nlohmann::json{{"ServiceStatus", {}}, {"Other", {}}}),
               std::invalid_argument);
  client.close();
  server.rethrow_if_failed();
}
