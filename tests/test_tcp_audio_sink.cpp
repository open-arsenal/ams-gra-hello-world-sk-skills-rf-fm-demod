#include "runtime.h"

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int connect_to_port(int port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(static_cast<uint16_t>(port));

  if (::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) <
      0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

} // namespace

TEST(TcpAudioSinkTest, StartsListeningOnValidPort) {
  rf_fm_demod::runtime::TcpAudioSink sink(0); // Port 0 disables it
  EXPECT_FALSE(sink.is_listening());

  // Use a high ephemeral port
  rf_fm_demod::runtime::TcpAudioSink active_sink(45678);
  EXPECT_TRUE(active_sink.is_listening());
}

TEST(TcpAudioSinkTest, DropsWritesWhenNoClientConnected) {
  rf_fm_demod::runtime::TcpAudioSink sink(45679);
  EXPECT_TRUE(sink.is_listening());
  EXPECT_FALSE(sink.has_client());

  std::vector<uint8_t> data{1, 2, 3, 4};
  sink.write(data); // Should not block or fail
  EXPECT_FALSE(sink.has_client());
}

TEST(TcpAudioSinkTest, AcceptsClientAndWritesData) {
  rf_fm_demod::runtime::TcpAudioSink sink(45680);
  EXPECT_TRUE(sink.is_listening());

  int client_fd = connect_to_port(45680);
  ASSERT_GE(client_fd, 0);

  // Still no client accepted until write is called
  EXPECT_FALSE(sink.has_client());

  std::vector<uint8_t> data{42, 84, 126, 168};
  sink.write(data);

  EXPECT_TRUE(sink.has_client());

  // Read data on the client side
  std::vector<uint8_t> received(4);
  ssize_t bytes_read = ::read(client_fd, received.data(), received.size());
  EXPECT_EQ(bytes_read, 4);
  EXPECT_EQ(received, data);

  ::close(client_fd);
}

TEST(TcpAudioSinkTest, HandlesClientDisconnect) {
  rf_fm_demod::runtime::TcpAudioSink sink(45681);
  EXPECT_TRUE(sink.is_listening());

  int client_fd = connect_to_port(45681);
  ASSERT_GE(client_fd, 0);

  std::vector<uint8_t> data{1};
  sink.write(data); // accept the client
  EXPECT_TRUE(sink.has_client());

  // Disconnect client
  ::close(client_fd);

  // Write again, which should trigger a disconnect detection
  std::vector<uint8_t> more_data(1024, 0); // Need enough to cause an error

  // It might take two writes to trigger SIGPIPE / error depending on the OS TCP
  // buffer
  sink.write(more_data);
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  sink.write(more_data);

  EXPECT_FALSE(sink.has_client());
}
