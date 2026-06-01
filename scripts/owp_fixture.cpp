#include "logging.h"

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace beast = boost::beast;
namespace http = boost::beast::http;
namespace net = boost::asio;
namespace websocket = boost::beast::websocket;
using tcp = boost::asio::ip::tcp;

constexpr std::string_view kInfoFrame =
    R"json(INFO {"version":"1.0","server_id":"sleet-server-1","uuids":{"system":"123e4567-e89b-12d3-a456-426614174000","service":"550e8400-e29b-41d4-a716-446655440000"},"system_label":"Example OMS Platform"})json";

constexpr std::string_view kPositionReport =
    R"json({"PositionReport":{"SecurityInformation":{"Classification":"R","OwnerProducer":[{"GovernmentIdentifier":"FGI"}]},"MessageHeader":{"SystemID":{"UUID":"550e8400-e29b-41d4-a716-446655440000"},"Timestamp":"2026-01-01T00:00:00Z","SchemaVersion":"002.5.0","Mode":"LIVE"},"MessageData":{"SystemID":{"UUID":"550e8400-e29b-41d4-a716-446655440000"},"Source":"ACTUAL","CurrentOperatingDomain":"AIR","InertialState":{"Position":{"Latitude":1.0,"Longitude":1.0,"Altitude":1.0,"Timestamp":"2026-01-01T00:00:00Z"}}}}})json";
constexpr std::string_view kExpectedServiceId = "rf-fm-demod-skill";
constexpr std::string_view kExpectedSchema = "002.5.0";
constexpr std::string_view kExpectedOwpVersion = "1.0";
constexpr std::string_view kExpectedPositionSubscription = "pos1";
constexpr std::string_view kExpectedPositionMessage = "PositionReport";
constexpr std::string_view kExpectedPositionTopic = "mission.position-report";
constexpr std::string_view kExpectedServiceStatusTopic =
    "mission.service-status";
constexpr std::string_view kExpectedSignalTopic = "mission.signal-report";

struct Args {
  std::string listen;
  std::string capture_path;
  std::string ready_path;
};

[[nodiscard]] bool starts_with(std::string_view value,
                               std::string_view prefix) noexcept {
  return value.size() >= prefix.size() &&
         value.substr(0U, prefix.size()) == prefix;
}

[[nodiscard]] std::string json_escape(std::string_view value) {
  std::string output;
  output.reserve(value.size());
  for (const char ch : value) {
    switch (ch) {
    case '"':
      output.append("\\\"");
      break;
    case '\\':
      output.append("\\\\");
      break;
    case '\n':
      output.append("\\n");
      break;
    case '\r':
      output.append("\\r");
      break;
    case '\t':
      output.append("\\t");
      break;
    default:
      output.push_back(ch);
      break;
    }
  }
  return output;
}

[[nodiscard]] Args parse_args(int argc, char **argv) {
  Args args;
  for (int index = 1; index < argc; ++index) {
    const std::string arg(argv[index]);
    if (arg == "--listen") {
      if (index + 1 >= argc) {
        throw std::invalid_argument("--listen requires host:port");
      }
      args.listen = argv[++index];
    } else if (arg == "--capture") {
      if (index + 1 >= argc) {
        throw std::invalid_argument("--capture requires a path");
      }
      args.capture_path = argv[++index];
    } else if (arg == "--ready-file") {
      if (index + 1 >= argc) {
        throw std::invalid_argument("--ready-file requires a path");
      }
      args.ready_path = argv[++index];
    } else if (arg == "--print-info") {
      std::cout << kInfoFrame << '\n';
      std::exit(EXIT_SUCCESS);
    } else {
      throw std::invalid_argument("unknown argument: " + arg);
    }
  }
  if (args.listen.empty()) {
    throw std::invalid_argument("--listen is required");
  }
  if (args.capture_path.empty()) {
    throw std::invalid_argument("--capture is required");
  }
  return args;
}

[[nodiscard]] unsigned short parse_port(std::string_view value) {
  unsigned int parsed = 0;
  const auto *const begin = value.data();
  const auto *const end = value.data() + value.size();
  const auto [parsed_end, error] = std::from_chars(begin, end, parsed);
  if (value.empty() || error != std::errc{} || parsed_end != end ||
      parsed == 0U || parsed > 65535U) {
    throw std::invalid_argument("listen port must be in 1..65535");
  }
  return static_cast<unsigned short>(parsed);
}

[[nodiscard]] tcp::endpoint parse_endpoint(const std::string &listen) {
  const auto colon = listen.rfind(':');
  if (colon == std::string::npos || colon == 0U ||
      colon + 1U == listen.size()) {
    throw std::invalid_argument("listen address must be host:port");
  }
  const auto host = listen.substr(0U, colon);
  const auto port = parse_port(std::string_view{listen}.substr(colon + 1U));
  return tcp::endpoint{boost::asio::ip::make_address(host), port};
}

[[nodiscard]] std::pair<std::string, std::string>
split_first(std::string_view value) {
  const auto space = value.find(' ');
  if (space == std::string_view::npos) {
    return {std::string{value}, {}};
  }
  return {std::string{value.substr(0U, space)},
          std::string{value.substr(space + 1U)}};
}

[[nodiscard]] std::vector<std::string> split_fields(std::string_view value) {
  std::vector<std::string> fields;
  std::size_t pos = 0;
  while (pos < value.size()) {
    while (pos < value.size() && value[pos] == ' ') {
      ++pos;
    }
    if (pos >= value.size()) {
      break;
    }
    const auto end = value.find(' ', pos);
    fields.emplace_back(value.substr(pos, end == std::string_view::npos
                                              ? std::string_view::npos
                                              : end - pos));
    if (end == std::string_view::npos) {
      break;
    }
    pos = end + 1U;
  }
  return fields;
}

[[nodiscard]] bool has_string_array_value(const nlohmann::json &document,
                                          std::string_view field,
                                          std::string_view expected) {
  const auto key = std::string{field};
  if (!document.contains(key) || !document.at(key).is_array()) {
    return false;
  }
  for (const auto &item : document.at(key)) {
    if (item.is_string() && item.get<std::string>() == expected) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool has_string_field(const nlohmann::json &document,
                                    std::string_view field,
                                    std::string_view expected) {
  const auto key = std::string{field};
  return document.contains(key) && document.at(key).is_string() &&
         document.at(key).get<std::string>() == expected;
}

void validate_init_payload(std::string_view payload) {
  const auto document = nlohmann::json::parse(payload);
  if (!document.is_object() ||
      !has_string_array_value(document, "versions", kExpectedOwpVersion) ||
      !has_string_field(document, "schema", kExpectedSchema) ||
      !has_string_field(document, "service_id", kExpectedServiceId)) {
    throw std::runtime_error("unexpected INIT payload");
  }
}

void validate_sub_frame(std::string_view payload) {
  const auto fields = split_fields(payload);
  if (fields.size() != 3U || fields[0] != kExpectedPositionSubscription ||
      fields[1] != kExpectedPositionMessage ||
      fields[2] != kExpectedPositionTopic) {
    throw std::runtime_error("unexpected SUB frame");
  }
}

void validate_pub_frame(std::string_view payload) {
  const auto [topic, message] = split_first(payload);
  const auto document = nlohmann::json::parse(message);
  if (!document.is_object() || document.size() != 1U) {
    throw std::runtime_error("unexpected PUB payload");
  }

  if (topic == kExpectedServiceStatusTopic &&
      document.contains("ServiceStatus")) {
    return;
  }
  if (topic == kExpectedSignalTopic && document.contains("SignalReport")) {
    return;
  }
  throw std::runtime_error("unexpected PUB topic or payload root");
}

class CaptureFile {
public:
  explicit CaptureFile(std::string path) : path_(std::move(path)) {}

  void append(std::string_view frame) {
    std::lock_guard lock(mutex_);
    std::ofstream output(path_, std::ios::app);
    if (!output) {
      throw std::runtime_error("failed to open capture file");
    }
    output << "{\"frame\":\"" << json_escape(frame) << "\"}\n";
  }

private:
  std::string path_;
  std::mutex mutex_;
};

void write_ready_file(const std::string &path) {
  if (path.empty()) {
    return;
  }
  std::ofstream output(path);
  if (!output) {
    throw std::runtime_error("failed to create ready file");
  }
  output << "ready\n";
}

void write_text(websocket::stream<tcp::socket> &ws, std::string_view frame) {
  ws.text(true);
  ws.write(net::buffer(frame));
}

std::string read_text(websocket::stream<tcp::socket> &ws) {
  beast::flat_buffer buffer;
  ws.read(buffer);
  if (!ws.got_text()) {
    throw std::runtime_error("OWP fixture received non-text frame");
  }
  return beast::buffers_to_string(buffer.data());
}

void complete_init(websocket::stream<tcp::socket> &ws, CaptureFile &capture) {
  const std::string init_frame = read_text(ws);
  capture.append(init_frame);
  if (!starts_with(init_frame, "INIT ")) {
    write_text(ws, "-ERR expected INIT");
    throw std::runtime_error("expected INIT frame");
  }
  try {
    validate_init_payload(init_frame.substr(std::string_view{"INIT "}.size()));
  } catch (const std::exception &error) {
    write_text(ws, "-ERR " + std::string{error.what()});
    throw;
  }
  write_text(ws, "+OK");
  write_text(ws, kInfoFrame);
}

void handle_session(tcp::socket socket, CaptureFile &capture) {
  try {
    websocket::stream<tcp::socket> ws(std::move(socket));
    ws.set_option(websocket::stream_base::decorator(
        [](websocket::response_type &response) {
          response.set(http::field::sec_websocket_protocol, "owp");
        }));
    ws.accept();

    complete_init(ws, capture);
    while (true) {
      const std::string frame = read_text(ws);
      capture.append(frame);
      if (starts_with(frame, "SUB ")) {
        try {
          validate_sub_frame(frame.substr(std::string_view{"SUB "}.size()));
          write_text(ws, "+OK");
          write_text(ws, "MSG " + std::string{kExpectedPositionSubscription} +
                             " " + std::string{kPositionReport});
        } catch (const std::exception &error) {
          write_text(ws, "-ERR " + std::string{error.what()});
        }
      } else if (starts_with(frame, "PUB ")) {
        try {
          validate_pub_frame(frame.substr(std::string_view{"PUB "}.size()));
          write_text(ws, "+OK");
        } catch (const std::exception &error) {
          write_text(ws, "-ERR " + std::string{error.what()});
        }
      } else {
        write_text(ws, "-ERR unsupported operation");
      }
    }
  } catch (const std::exception &error) {
    spdlog::warn("OWP fixture session ended: {}", error.what());
  }
}

} // namespace

int main(int argc, char **argv) {
  try {
    rf_fm_demod::logging::configure_logging_from_environment();
    const Args args = parse_args(argc, argv);
    net::io_context ioc;
    tcp::acceptor acceptor(ioc, parse_endpoint(args.listen));
    CaptureFile capture(args.capture_path);
    write_ready_file(args.ready_path);

    std::vector<std::thread> sessions;
    while (true) {
      tcp::socket socket(ioc);
      acceptor.accept(socket);
      sessions.emplace_back(
          [session_socket = std::move(socket), &capture]() mutable {
            handle_session(std::move(session_socket), capture);
          });
      sessions.back().detach();
    }
  } catch (const std::exception &error) {
    spdlog::error("fatal: {}", error.what());
    return EXIT_FAILURE;
  }
}
