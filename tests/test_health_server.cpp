#include "health_server.h"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace {

std::string http_get(std::uint16_t port, const char *path) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return {};
  }
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(fd, reinterpret_cast<const struct sockaddr *>(&addr),
                sizeof(addr)) != 0) {
    ::close(fd);
    return {};
  }
  const std::string req =
      std::string("GET ") + path +
      " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
  (void)::send(fd, req.data(), req.size(), 0);
  std::string resp;
  char buf[512];
  for (;;) {
    const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      break;
    }
    resp.append(buf, static_cast<std::size_t>(n));
  }
  ::close(fd);
  return resp;
}

} // namespace

TEST(HealthServerTest, ServesHealthReadyAndStatus) {
  rf_fm_demod::health::HealthServer server("127.0.0.1", 0);
  server.start();
  const auto port = server.bound_port();
  ASSERT_GT(port, 0);
  EXPECT_TRUE(rf_fm_demod::health::run_self_health_check(port));
  EXPECT_EQ(http_get(port, "/ready").find("HTTP/1.1 503"), 0U);

  server.set_ready(true);
  EXPECT_EQ(http_get(port, "/ready").find("HTTP/1.1 200"), 0U);
  const auto status_resp = http_get(port, "/status");
  EXPECT_EQ(status_resp.find("HTTP/1.1 200"), 0U);
  EXPECT_NE(status_resp.find("\"ready\":true"), std::string::npos);

  server.stop();
}
