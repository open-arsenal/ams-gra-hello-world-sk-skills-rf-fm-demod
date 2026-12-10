#include "c2.h"
#include "shutdown_signal.h"

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <mutex>
#include <numbers>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace rf_fm_demod::c2 {

bool is_valid_uci_timestamp(std::string_view ts) noexcept {
  if (ts.length() < 20 || ts.back() != 'Z') {
    return false;
  }
  if (ts[4] != '-' || ts[7] != '-' || ts[10] != 'T' || ts[13] != ':' ||
      ts[16] != ':') {
    return false;
  }
  auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
  for (std::size_t i = 0; i < 4; ++i) {
    if (!is_digit(ts[i])) {
      return false;
    }
  }
  if (!is_digit(ts[5]) || !is_digit(ts[6])) {
    return false;
  }
  const int month = (ts[5] - '0') * 10 + (ts[6] - '0');
  if (month < 1 || month > 12) {
    return false;
  }
  if (!is_digit(ts[8]) || !is_digit(ts[9])) {
    return false;
  }
  const int day = (ts[8] - '0') * 10 + (ts[9] - '0');
  if (day < 1 || day > 31) {
    return false;
  }
  if (!is_digit(ts[11]) || !is_digit(ts[12])) {
    return false;
  }
  const int hour = (ts[11] - '0') * 10 + (ts[12] - '0');
  if (hour < 0 || hour > 23) {
    return false;
  }
  if (!is_digit(ts[14]) || !is_digit(ts[15])) {
    return false;
  }
  const int minute = (ts[14] - '0') * 10 + (ts[15] - '0');
  if (minute < 0 || minute > 59) {
    return false;
  }
  if (!is_digit(ts[17]) || !is_digit(ts[18])) {
    return false;
  }
  const int second = (ts[17] - '0') * 10 + (ts[18] - '0');
  if (second < 0 || second > 60) {
    return false;
  }
  if (ts.length() > 20) {
    if (ts[19] != '.') {
      return false;
    }
    if (ts.length() == 21) {
      return false;
    }
    for (std::size_t i = 20; i < ts.length() - 1; ++i) {
      if (!is_digit(ts[i])) {
        return false;
      }
    }
  }
  return true;
}

bool is_valid_altitude_reference(std::string_view value) noexcept {
  return value == "WGS84" || value == "WGS_84" || value == "WGS_HAE" ||
         value == "MSL" || value == "AGL" || value == "ALTITUDE_BAROMETRIC";
}

bool is_valid_geodetic_coordinate(double latitude, double longitude) noexcept {
  return std::isfinite(latitude) && std::isfinite(longitude) &&
         latitude >= -std::numbers::pi / 2.0 &&
         latitude <= std::numbers::pi / 2.0 && longitude >= -std::numbers::pi &&
         longitude <= std::numbers::pi;
}

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;
using WebSocketStream = websocket::stream<beast::tcp_stream>;

constexpr std::string_view kOwpSubprotocol = "owp";
constexpr std::string_view kPositionMessageName = "PositionReport";
constexpr std::string_view kSignalMessageName = "SignalReport";

struct ParsedUri {
  net::ip::address_v4 address;
  unsigned short port;
  std::string target;
};

[[nodiscard]] bool is_delim(const char value) noexcept {
  return value == ' ' || value == '\t';
}

[[nodiscard]] bool is_ascii_alnum(const unsigned char value) noexcept {
  return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
         (value >= '0' && value <= '9');
}

[[nodiscard]] std::pair<std::string_view, std::string_view>
split_first_token(std::string_view input) {
  const auto begin = std::ranges::find_if_not(input, is_delim);
  if (begin == input.end()) {
    return {std::string_view{}, std::string_view{}};
  }

  const auto token_end = std::find_if(begin, input.end(), is_delim);
  const auto rest_begin = std::find_if_not(token_end, input.end(), is_delim);
  const auto token_offset = static_cast<std::size_t>(begin - input.begin());
  const auto token_size = static_cast<std::size_t>(token_end - begin);
  const auto rest_offset = static_cast<std::size_t>(rest_begin - input.begin());
  return {input.substr(token_offset, token_size), input.substr(rest_offset)};
}

[[nodiscard]] ParsedUri parse_ws_uri(const std::string &uri) {
  constexpr std::string_view scheme = "ws://";
  if (!uri.starts_with(scheme)) {
    throw std::invalid_argument("OWP server URI must use the ws:// scheme");
  }

  const auto authority_begin = scheme.size();
  const auto path_begin = uri.find('/', authority_begin);
  const auto authority =
      uri.substr(authority_begin, path_begin == std::string::npos
                                      ? std::string::npos
                                      : path_begin - authority_begin);
  const auto colon = authority.rfind(':');
  if (authority.empty() || colon == std::string::npos || colon == 0U ||
      colon + 1U == authority.size()) {
    throw std::invalid_argument("OWP server URI must include a host and port");
  }

  const auto host = authority.substr(0U, colon);
  boost::system::error_code address_error;
  const auto address = net::ip::make_address_v4(host, address_error);
  if (address_error) {
    throw std::invalid_argument("OWP server URI host must be an IPv4 literal");
  }

  const auto port = authority.substr(colon + 1U);
  unsigned int port_value = 0;
  const auto *const port_begin = port.data();
  const auto *const port_end = port.data() + port.size();
  const auto [parsed_end, port_error] =
      std::from_chars(port_begin, port_end, port_value);
  if (port_error != std::errc{} || parsed_end != port_end || port_value == 0U ||
      port_value > 65535U) {
    throw std::invalid_argument(
        "OWP server URI port must be a decimal integer in 1..65535");
  }

  return ParsedUri{
      .address = address,
      .port = static_cast<unsigned short>(port_value),
      .target = path_begin == std::string::npos ? "/" : uri.substr(path_begin),
  };
}

void validate_config(const UciOwpClientConfig &config) {
  if (config.uri.empty()) {
    throw std::invalid_argument("OWP server URI is required");
  }
  static_cast<void>(parse_ws_uri(config.uri));
  if (!is_owp_identifier(config.service_id)) {
    throw std::invalid_argument("service_id is not a valid OWP identifier");
  }
  if (config.schema_version.empty()) {
    throw std::invalid_argument("schema_version is required");
  }
  if (config.owp_versions.empty()) {
    throw std::invalid_argument("at least one OWP version is required");
  }
  if (std::ranges::any_of(config.owp_versions, [](const std::string &version) {
        return version.empty();
      })) {
    throw std::invalid_argument("OWP versions must be non-empty");
  }
  if (!is_owp_identifier(config.position_subscription_id)) {
    throw std::invalid_argument(
        "position_subscription_id is not a valid OWP identifier");
  }
  if (!is_owp_identifier(config.position_topic)) {
    throw std::invalid_argument("position_topic is not a valid OWP identifier");
  }
  if (!is_owp_identifier(config.signal_topic)) {
    throw std::invalid_argument("signal_topic is not a valid OWP identifier");
  }
  if (!is_owp_identifier(config.service_status_topic)) {
    throw std::invalid_argument(
        "service_status_topic is not a valid OWP identifier");
  }
  if (config.operation_timeout <= std::chrono::seconds::zero()) {
    throw std::invalid_argument("operation_timeout must be positive");
  }
}

void validate_info_payload(const nlohmann::json &payload);

void ensure_ok_frame(const std::string &frame) {
  const auto parsed = parse_server_frame(frame);
  if (parsed.op == "+OK") {
    return;
  }
  if (parsed.op == "-ERR") {
    throw std::runtime_error("OWP server returned " + parsed.first + ": " +
                             parsed.second);
  }
  throw std::runtime_error("expected +OK, received " + parsed.op);
}

void require_string_field(const nlohmann::json &payload,
                          const std::string_view field) {
  const auto key = std::string{field};
  if (!payload.contains(key) || !payload.at(key).is_string()) {
    throw std::runtime_error("INFO payload field is missing or not a string: " +
                             key);
  }
}

void validate_info_payload(const nlohmann::json &payload) {
  if (!payload.is_object()) {
    throw std::runtime_error("INFO payload must be an object");
  }

  require_string_field(payload, "version");
  require_string_field(payload, "server_id");
  require_string_field(payload, "system_label");
  if (!is_owp_identifier(payload.at("server_id").get<std::string>())) {
    throw std::runtime_error(
        "INFO payload server_id is not a valid OWP identifier");
  }

  if (!payload.contains("uuids") || !payload.at("uuids").is_object()) {
    throw std::runtime_error(
        "INFO payload uuids field is missing or not an object");
  }
  const auto &uuids = payload.at("uuids");
  require_string_field(uuids, "system");
  require_string_field(uuids, "service");

  if (payload.contains("connect_urls")) {
    const auto &connect_urls = payload.at("connect_urls");
    if (!connect_urls.is_array() ||
        !std::ranges::all_of(connect_urls, &nlohmann::json::is_string)) {
      throw std::runtime_error(
          "INFO payload connect_urls field is not a string array");
    }
  }
}

void ensure_signal_report_root(const nlohmann::json &signal_report) {
  if (!signal_report.is_object() || signal_report.size() != 1U ||
      !signal_report.contains(std::string{kSignalMessageName})) {
    throw std::invalid_argument("payload root must be SignalReport");
  }
}

void require_number_field(const nlohmann::json &payload,
                          const std::string_view field) {
  const auto key = std::string{field};
  if (!payload.contains(key) || !payload.at(key).is_number()) {
    throw std::invalid_argument("PositionReport field is missing or not a "
                                "number: " +
                                key);
  }
}

[[nodiscard]] double require_angle_field(const nlohmann::json &payload,
                                         const std::string_view field,
                                         const double min_val,
                                         const double max_val) {
  const auto key = std::string{field};
  if (!payload.contains(key) || !payload.at(key).is_number()) {
    throw std::invalid_argument("PositionReport field is missing or not a "
                                "number: " +
                                key);
  }
  const auto val = payload.at(key).get<double>();
  if (!std::isfinite(val) || val < min_val || val > max_val) {
    throw std::invalid_argument("PositionReport " + key +
                                " is out of valid geodetic radian bounds");
  }
  return val;
}

void require_position_timestamp(const nlohmann::json &position) {
  if (!position.contains("Timestamp") ||
      !position.at("Timestamp").is_string()) {
    throw std::invalid_argument(
        "PositionReport Position.Timestamp is missing or invalid");
  }
  const auto ts = position.at("Timestamp").get<std::string>();
  if (!is_valid_uci_timestamp(ts)) {
    throw std::invalid_argument("PositionReport Position.Timestamp must be a "
                                "valid ISO-8601 UTC Zulu timestamp");
  }
}

[[nodiscard]] nlohmann::json collector_kinematics_from_position_report(
    const nlohmann::json &position_report) {
  if (!position_report.is_object() || position_report.size() != 1U ||
      !position_report.contains(std::string{kPositionMessageName})) {
    throw std::invalid_argument("position_report root must be PositionReport");
  }

  const auto &position = position_report.at(std::string{kPositionMessageName})
                             .at("MessageData")
                             .at("InertialState")
                             .at("Position");
  if (!position.is_object()) {
    throw std::invalid_argument("PositionReport Position must be an object");
  }
  const auto lat = require_angle_field(
      position, "Latitude", -std::numbers::pi / 2.0, std::numbers::pi / 2.0);
  const auto lon = require_angle_field(position, "Longitude", -std::numbers::pi,
                                       std::numbers::pi);
  require_number_field(position, "Altitude");
  require_position_timestamp(position);

  const auto fixed_point_base = nlohmann::json{
      {"Latitude", lat},
      {"Longitude", lon},
      {"Altitude", position.at("Altitude")},
  };

  auto fixed_point = fixed_point_base;
  if (position.contains("AltitudeReference")) {
    const auto &alt_ref = position.at("AltitudeReference");
    if (!alt_ref.is_string() ||
        !is_valid_altitude_reference(alt_ref.get<std::string>())) {
      throw std::invalid_argument(
          "PositionReport Position.AltitudeReference must be a valid UCI "
          "altitude reference enum");
    }
    fixed_point["AltitudeReference"] = alt_ref;
  }

  return nlohmann::json{
      {"Timestamp", position.at("Timestamp")},
      {"PlatformKinematics", {{"Position", {{"FixedPoint", fixed_point}}}}},
  };
}

} // namespace

struct UciOwpClient::Impl {
  net::io_context receive_ioc;
  WebSocketStream receive_ws;
  bool receive_connected = false;

  net::io_context publish_ioc;
  WebSocketStream publish_ws;
  bool publish_connected = false;

  Impl()
      : receive_ioc(1), receive_ws(receive_ioc), publish_ioc(1),
        publish_ws(publish_ioc) {}
};

template <typename Initiate>
void run_with_timeout(net::io_context &ioc, WebSocketStream &ws,
                      const std::chrono::steady_clock::duration timeout,
                      Initiate initiate) {
  boost::system::error_code ec;
  bool done = false;
  bool timed_out = false;
  net::steady_timer timer{ioc};

  timer.expires_after(timeout);
  timer.async_wait([&](const boost::system::error_code &timer_error) {
    if (!timer_error && !done) {
      timed_out = true;
      beast::get_lowest_layer(ws).close();
    }
  });

  beast::get_lowest_layer(ws).expires_after(timeout);
  initiate([&](boost::system::error_code error, auto &&...) {
    ec = error;
    done = true;
    static_cast<void>(timer.cancel());
  });

  ioc.restart();
  bool shutdown_cancelled = false;
  while (!done) {
    if (!shutdown_cancelled && rf_fm_demod::runtime::shutdown_requested()) {
      shutdown_cancelled = true;
      boost::system::error_code ignored;
      beast::get_lowest_layer(ws).socket().cancel(ignored);
      beast::get_lowest_layer(ws).close();
    }
    if (ioc.run_one_for(std::chrono::milliseconds{100}) == 0U && !done &&
        ioc.stopped()) {
      ioc.restart();
    }
  }
  ioc.restart();
  static_cast<void>(ioc.poll());
  beast::get_lowest_layer(ws).expires_never();

  if (timed_out || ec == beast::error::timeout) {
    throw std::runtime_error("OWP transport operation timed out");
  }
  if (ec) {
    throw boost::system::system_error(ec);
  }
}

std::string read_text_frame(WebSocketStream &ws,
                            const std::chrono::steady_clock::duration timeout) {
  beast::flat_buffer buffer;
  auto &ioc = static_cast<net::io_context &>(ws.get_executor().context());
  run_with_timeout(ioc, ws, timeout, [&](auto handler) {
    ws.async_read(buffer, std::move(handler));
  });
  if (!ws.got_text()) {
    throw std::runtime_error(
        "received non-text WebSocket frame from OWP server");
  }
  return beast::buffers_to_string(buffer.data());
}

void write_text_frame(WebSocketStream &ws, const std::string &frame,
                      const std::chrono::steady_clock::duration timeout) {
  auto &ioc = static_cast<net::io_context &>(ws.get_executor().context());
  ws.text(true);
  run_with_timeout(ioc, ws, timeout, [&](auto handler) {
    ws.async_write(net::buffer(frame), std::move(handler));
  });
}

void open_websocket(net::io_context &ioc, WebSocketStream &ws,
                    const ParsedUri &uri,
                    const std::chrono::steady_clock::duration timeout) {
  const auto endpoint = tcp::endpoint{uri.address, uri.port};
  run_with_timeout(ioc, ws, timeout, [&](auto handler) {
    beast::get_lowest_layer(ws).async_connect(endpoint, std::move(handler));
  });
  const auto host_header =
      uri.address.to_string() + ':' + std::to_string(endpoint.port());

  ws.set_option(
      websocket::stream_base::decorator([](websocket::request_type &request) {
        request.set(http::field::user_agent, "rf-fm-demod");
        request.set(http::field::sec_websocket_protocol,
                    std::string{kOwpSubprotocol});
      }));

  websocket::response_type response;
  run_with_timeout(ioc, ws, timeout, [&](auto handler) {
    ws.async_handshake(response, host_header, uri.target, std::move(handler));
  });
  const auto subprotocol = response[http::field::sec_websocket_protocol];
  if (subprotocol != kOwpSubprotocol) {
    throw std::runtime_error(
        "OWP server did not select the owp WebSocket subprotocol");
  }
}

void initialize_owp_session(WebSocketStream &ws,
                            const UciOwpClientConfig &config) {
  const auto init_payload = nlohmann::json{{"versions", config.owp_versions},
                                           {"schema", config.schema_version},
                                           {"verbose", true},
                                           {"service_id", config.service_id}};
  write_text_frame(ws, "INIT " + init_payload.dump(), config.operation_timeout);
  ensure_ok_frame(read_text_frame(ws, config.operation_timeout));

  const auto info =
      parse_server_frame(read_text_frame(ws, config.operation_timeout));
  if (info.op != "INFO") {
    throw std::runtime_error("expected INFO after INIT acknowledgment");
  }
}

void request_websocket_interrupt(net::io_context &ioc,
                                 WebSocketStream &ws) noexcept {
  net::post(ioc, [&ws]() noexcept {
    boost::system::error_code ec;
    beast::get_lowest_layer(ws).socket().cancel(ec);
    beast::get_lowest_layer(ws).close();
  });
}

void close_websocket(WebSocketStream &ws, bool &connected) {
  if (!connected) {
    return;
  }

  beast::get_lowest_layer(ws).close();
  connected = false;
}

ServerFrame parse_server_frame(std::string_view frame) {
  const auto [op, rest] = split_first_token(frame);
  if (op.empty()) {
    throw std::runtime_error("empty OWP server frame");
  }

  if (op == "+OK") {
    if (!rest.empty()) {
      throw std::runtime_error("+OK frame contains unexpected fields");
    }
    return {std::string{op}, {}, {}};
  }

  if (op == "-ERR") {
    const auto [error, details] = split_first_token(rest);
    if (error.empty()) {
      throw std::runtime_error("-ERR frame is missing an error code");
    }
    return {std::string{op}, std::string{error}, std::string{details}};
  }

  if (op == "INFO") {
    if (rest.empty()) {
      throw std::runtime_error("INFO frame is missing a payload");
    }
    validate_info_payload(nlohmann::json::parse(rest));
    return {std::string{op}, std::string{rest}, {}};
  }

  if (op == "MSG") {
    const auto [sid, payload] = split_first_token(rest);
    if (!is_owp_identifier(sid)) {
      throw std::runtime_error("MSG frame contains an invalid subscription id");
    }
    if (payload.empty()) {
      throw std::runtime_error("MSG frame is missing a payload");
    }
    return {std::string{op}, std::string{sid}, std::string{payload}};
  }

  throw std::runtime_error("unknown OWP server frame: " + std::string{op});
}

bool is_owp_identifier(std::string_view value) noexcept {
  return !value.empty() &&
         std::ranges::all_of(value, [](const unsigned char ch) {
           return is_ascii_alnum(ch) || ch == '_' || ch == '-' || ch == '.';
         });
}

nlohmann::json make_minimal_signal_report(
    const std::string_view mission_uuid, const std::string_view mission_label,
    const std::string_view system_uuid, const std::string_view service_uuid,
    const std::string_view signal_report_uuid,
    const std::string_view signal_uuid, const std::string_view timestamp,
    const std::string_view schema_version) {
  return nlohmann::json{
      {"SignalReport",
       {{"SecurityInformation",
         {{"Classification", "U"},
          {"OwnerProducer",
           nlohmann::json::array({{{"GovernmentIdentifier", "USA"}}})}}},
        {"MessageHeader",
         {{"MissionID",
           {{"UUID", mission_uuid}, {"DescriptiveLabel", mission_label}}},
          {"SystemID", {{"UUID", system_uuid}}},
          {"ServiceID", {{"UUID", service_uuid}}},
          {"Timestamp", timestamp},
          {"SchemaVersion", schema_version},
          {"Mode", "LIVE"}}},
        {"MessageData",
         {{"SignalReportID", {{"UUID", signal_report_uuid}}},
          {"Signal",
           nlohmann::json::array({{{"SignalID", {{"UUID", signal_uuid}}},
                                   {"SignalState", "NEW"}}})}}}}}};
}

nlohmann::json make_signal_report(
    const std::string_view mission_uuid, const std::string_view mission_label,
    const std::string_view system_uuid, const std::string_view service_uuid,
    const std::string_view signal_report_uuid,
    const std::string_view signal_uuid, const std::string_view timestamp,
    const std::string_view schema_version, const double center_frequency_hz,
    const std::optional<nlohmann::json> &position_report) {
  if (!std::isfinite(center_frequency_hz) || center_frequency_hz <= 0.0) {
    throw std::invalid_argument("center_frequency_hz must be positive");
  }

  auto report = make_minimal_signal_report(
      mission_uuid, mission_label, system_uuid, service_uuid,
      signal_report_uuid, signal_uuid, timestamp, schema_version);
  auto &signal =
      report.at("SignalReport").at("MessageData").at("Signal").at(0U);
  signal["Parametrics"]["Frequency"]["FrequencyAverage"] = center_frequency_hz;

  if (position_report.has_value()) {
    signal["CollectorKinematics"] = nlohmann::json::array(
        {collector_kinematics_from_position_report(*position_report)});
  }

  return report;
}

nlohmann::json make_service_status(
    const std::string_view mission_uuid, const std::string_view mission_label,
    const std::string_view system_uuid, const std::string_view service_uuid,
    const std::string_view service_label, const std::string_view timestamp,
    const std::string_view schema_version, const std::string_view service_state,
    const std::uint64_t time_up_seconds) {
  return nlohmann::json{
      {"ServiceStatus",
       {{"SecurityInformation",
         {{"Classification", "U"},
          {"OwnerProducer",
           nlohmann::json::array({{{"GovernmentIdentifier", "USA"}}})}}},
        {"MessageHeader",
         {{"MissionID",
           {{"UUID", mission_uuid}, {"DescriptiveLabel", mission_label}}},
          {"SystemID", {{"UUID", system_uuid}}},
          {"ServiceID",
           {{"UUID", service_uuid}, {"DescriptiveLabel", service_label}}},
          {"Timestamp", timestamp},
          {"SchemaVersion", schema_version},
          {"Mode", "LIVE"}}},
        {"MessageData",
         {{"ServiceID",
           {{"UUID", service_uuid}, {"DescriptiveLabel", service_label}}},
          {"TimeUp", "PT" + std::to_string(time_up_seconds) + "S"},
          {"ServiceState", service_state}}}}}};
}

UciOwpClient::UciOwpClient(UciOwpClientConfig config)
    : config_(std::move(config)), impl_(std::make_unique<Impl>()) {
  validate_config(config_);
}

UciOwpClient::~UciOwpClient() { close(); }

void UciOwpClient::connect_and_subscribe() {
  std::scoped_lock lock{receive_mutex_, publish_mutex_};
  if (impl_->receive_connected || impl_->publish_connected) {
    throw std::runtime_error("UCI/OWP client is already connected");
  }

  const auto uri = parse_ws_uri(config_.uri);
  try {
    open_websocket(impl_->receive_ioc, impl_->receive_ws, uri,
                   config_.operation_timeout);
    impl_->receive_connected = true;
    initialize_owp_session(impl_->receive_ws, config_);

    const auto sub_frame = "SUB " + config_.position_subscription_id + " " +
                           std::string{kPositionMessageName} + " " +
                           config_.position_topic;
    write_text_frame(impl_->receive_ws, sub_frame, config_.operation_timeout);
    ensure_ok_frame(
        read_text_frame(impl_->receive_ws, config_.operation_timeout));

    open_websocket(impl_->publish_ioc, impl_->publish_ws, uri,
                   config_.operation_timeout);
    impl_->publish_connected = true;
    initialize_owp_session(impl_->publish_ws, config_);
  } catch (...) {
    close_websocket(impl_->receive_ws, impl_->receive_connected);
    close_websocket(impl_->publish_ws, impl_->publish_connected);
    throw;
  }
}

bool UciOwpClient::receive_once() {
  std::lock_guard receive_lock{receive_mutex_};
  if (!impl_->receive_connected) {
    throw std::runtime_error("UCI/OWP client is not connected");
  }

  const auto parsed = parse_server_frame(
      read_text_frame(impl_->receive_ws, config_.operation_timeout));
  if (parsed.op == "-ERR") {
    throw std::runtime_error("OWP server returned " + parsed.first + ": " +
                             parsed.second);
  }
  if (parsed.op != "MSG") {
    return false;
  }
  if (parsed.first != config_.position_subscription_id) {
    throw std::runtime_error(
        "MSG subscription id does not match PositionReport subscription");
  }

  auto payload = nlohmann::json::parse(parsed.second);
  if (!payload.is_object() || payload.size() != 1U ||
      !payload.contains(std::string{kPositionMessageName})) {
    throw std::runtime_error("MSG payload root is not PositionReport");
  }
  static_cast<void>(collector_kinematics_from_position_report(payload));

  std::lock_guard position_lock{position_mutex_};
  latest_position_report_ = std::move(payload);

  spdlog::debug(
      "Received and cached PositionReport update via subscription '{}'",
      config_.position_subscription_id);

  return true;
}

void UciOwpClient::publish_signal_report(const nlohmann::json &signal_report) {
  ensure_signal_report_root(signal_report);

  std::lock_guard publish_lock{publish_mutex_};
  if (!impl_->publish_connected) {
    throw std::runtime_error("UCI/OWP client is not connected");
  }

  write_text_frame(impl_->publish_ws,
                   "PUB " + config_.signal_topic + " " + signal_report.dump(),
                   config_.operation_timeout);
  ensure_ok_frame(
      read_text_frame(impl_->publish_ws, config_.operation_timeout));
}

void UciOwpClient::publish_service_status(
    const nlohmann::json &service_status) {
  if (!service_status.is_object() || service_status.size() != 1U ||
      !service_status.contains("ServiceStatus")) {
    throw std::invalid_argument(
        "payload must have a single ServiceStatus root object");
  }

  std::lock_guard publish_lock{publish_mutex_};
  if (!impl_->publish_connected) {
    throw std::runtime_error("UCI/OWP client is not connected");
  }

  write_text_frame(impl_->publish_ws,
                   "PUB " + config_.service_status_topic + " " +
                       service_status.dump(),
                   config_.operation_timeout);
  ensure_ok_frame(
      read_text_frame(impl_->publish_ws, config_.operation_timeout));
}

std::optional<nlohmann::json> UciOwpClient::latest_position_report() const {
  std::lock_guard lock{position_mutex_};
  return latest_position_report_;
}

void UciOwpClient::close() {
  if (impl_ == nullptr) {
    return;
  }

  std::unique_lock receive_lock{receive_mutex_, std::try_to_lock};
  if (!receive_lock.owns_lock()) {
    request_websocket_interrupt(impl_->receive_ioc, impl_->receive_ws);
    receive_lock.lock();
  }

  std::unique_lock publish_lock{publish_mutex_, std::try_to_lock};
  if (!publish_lock.owns_lock()) {
    request_websocket_interrupt(impl_->publish_ioc, impl_->publish_ws);
    publish_lock.lock();
  }

  close_websocket(impl_->receive_ws, impl_->receive_connected);
  close_websocket(impl_->publish_ws, impl_->publish_connected);
}

} // namespace rf_fm_demod::c2
