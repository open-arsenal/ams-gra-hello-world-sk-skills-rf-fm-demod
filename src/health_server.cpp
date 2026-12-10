#include "health_server.h"

#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace rf_fm_demod::health {
namespace {

void write_http_response(int fd, int status_code, const char *reason_phrase,
                         const std::string &body) noexcept {
  std::ostringstream oss;
  oss << "HTTP/1.1 " << status_code << ' ' << reason_phrase << "\r\n"
      << "Content-Type: application/json\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n\r\n"
      << body;
  const std::string payload = oss.str();
  const char *ptr = payload.data();
  std::size_t remaining = payload.size();
  while (remaining > 0) {
    const ssize_t written = ::send(fd, ptr, remaining, MSG_NOSIGNAL);
    if (written < 0 && errno == EINTR) {
      continue;
    }
    if (written <= 0) {
      break;
    }
    ptr += written;
    remaining -= static_cast<std::size_t>(written);
  }
}

} // namespace

std::uint16_t resolve_health_port() noexcept {
  const char *raw = std::getenv("RF_FM_SKILL_HEALTH_PORT");
  if (raw != nullptr && raw[0] != '\0') {
    const std::string_view sv(raw);
    std::uint16_t parsed = 0;
    const auto *begin = sv.data();
    const auto *end = begin + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, parsed);
    if (ec == std::errc{} && ptr == end && parsed > 0) {
      return parsed;
    }
  }
  return kDefaultHealthPort;
}

std::string resolve_health_bind_address() {
  const char *raw = std::getenv("RF_FM_SKILL_HEALTH_ADDRESS");
  if (raw != nullptr && raw[0] != '\0') {
    return std::string(raw);
  }
  return "127.0.0.1";
}

bool run_self_health_check(std::uint16_t port) noexcept {
  if (port == 0) {
    return false;
  }
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return false;
  }

  struct timeval tv{};
  tv.tv_sec = 2;
  tv.tv_usec = 0;
  (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  if (::connect(fd, reinterpret_cast<const struct sockaddr *>(&addr),
                sizeof(addr)) != 0) {
    ::close(fd);
    return false;
  }

  const std::string req =
      "GET /health HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
      "\r\nConnection: close\r\n\r\n";
  if (::send(fd, req.data(), req.size(), MSG_NOSIGNAL) !=
      static_cast<ssize_t>(req.size())) {
    ::close(fd);
    return false;
  }

  char buf[256]{};
  const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
  ::close(fd);
  if (n <= 0) {
    return false;
  }
  buf[n] = '\0';
  return std::strncmp(buf, "HTTP/1.1 200", 12) == 0 ||
         std::strncmp(buf, "HTTP/1.0 200", 12) == 0;
}

HealthServer::HealthServer(std::string bind_address, std::uint16_t port,
                           std::string service_name)
    : bind_address_(std::move(bind_address)), requested_port_(port),
      service_name_(std::move(service_name)),
      started_at_(std::chrono::steady_clock::now()) {}

HealthServer::~HealthServer() { stop(); }

void HealthServer::start() {
  if (listen_fd_ >= 0) {
    return;
  }

  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    throw std::runtime_error("failed to create health server socket");
  }

  int reuse = 1;
  (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(requested_port_);
  if (::inet_pton(AF_INET, bind_address_.c_str(), &addr.sin_addr) != 1) {
    ::close(fd);
    throw std::runtime_error("invalid health server IPv4 bind address: " +
                             bind_address_);
  }

  if (::bind(fd, reinterpret_cast<const struct sockaddr *>(&addr),
             sizeof(addr)) != 0) {
    ::close(fd);
    throw std::runtime_error("failed to bind health server on " +
                             bind_address_ + ":" +
                             std::to_string(requested_port_));
  }

  struct sockaddr_in bound{};
  socklen_t bound_len = sizeof(bound);
  if (::getsockname(fd, reinterpret_cast<struct sockaddr *>(&bound),
                    &bound_len) == 0) {
    bound_port_ = ntohs(bound.sin_port);
  } else {
    bound_port_ = requested_port_;
  }

  if (::listen(fd, 16) != 0) {
    ::close(fd);
    throw std::runtime_error("failed to listen on health server socket");
  }

  listen_fd_ = fd;
  stop_requested_.store(false, std::memory_order_release);
  worker_ = std::thread(&HealthServer::serve_loop, this);
}

void HealthServer::stop() noexcept {
  stop_requested_.store(true, std::memory_order_release);
  ready_.store(false, std::memory_order_release);
  if (worker_.joinable()) {
    worker_.join();
  }
  if (listen_fd_ >= 0) {
    ::close(listen_fd_);
    listen_fd_ = -1;
  }
}

void HealthServer::set_ready(bool ready) noexcept {
  ready_.store(ready, std::memory_order_release);
}

void HealthServer::serve_loop() noexcept {
  while (!stop_requested_.load(std::memory_order_acquire)) {
    struct pollfd pfd{};
    pfd.fd = listen_fd_;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, 200);
    if (rc <= 0 || (pfd.revents & POLLIN) == 0) {
      continue;
    }

    const int client_fd = ::accept(listen_fd_, nullptr, nullptr);
    if (client_fd < 0) {
      continue;
    }
    handle_client(client_fd);
    ::close(client_fd);
  }
}

void HealthServer::handle_client(int client_fd) const noexcept {
  struct timeval tv{};
  tv.tv_sec = 1;
  tv.tv_usec = 0;
  (void)::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)::setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  char req[1024]{};
  std::size_t total = 0;
  while (total < sizeof(req) - 1) {
    const ssize_t n =
        ::recv(client_fd, req + total, sizeof(req) - 1 - total, 0);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    if (n == 0) {
      break;
    }
    total += static_cast<std::size_t>(n);
    if (std::memchr(req, '\n', total) != nullptr) {
      break;
    }
  }
  if (total == 0) {
    return;
  }
  req[total] = '\0';

  if (std::strncmp(req, "GET /health ", 12) == 0) {
    write_http_response(client_fd, 200, "OK", "{\"status\":\"ok\"}");
    return;
  }

  if (std::strncmp(req, "GET /ready ", 11) == 0) {
    if (ready_.load(std::memory_order_acquire)) {
      write_http_response(client_fd, 200, "OK", "{\"status\":\"ready\"}");
    } else {
      write_http_response(client_fd, 503, "Service Unavailable",
                          "{\"status\":\"not_ready\"}");
    }
    return;
  }

  if (std::strncmp(req, "GET /status ", 12) == 0) {
    const bool is_ready = ready_.load(std::memory_order_acquire);
    const auto uptime = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - started_at_)
            .count());
    try {
      const nlohmann::json body = {
          {"service", service_name_},
          {"status", is_ready ? "ready" : "starting"},
          {"ready", is_ready},
          {"uptime_seconds", uptime},
      };
      write_http_response(
          client_fd, 200, "OK",
          body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    } catch (...) {
      write_http_response(client_fd, 500, "Internal Server Error",
                          "{\"error\":\"serialization_error\"}");
    }
    return;
  }

  write_http_response(client_fd, 404, "Not Found", "{\"error\":\"not_found\"}");
}

} // namespace rf_fm_demod::health
