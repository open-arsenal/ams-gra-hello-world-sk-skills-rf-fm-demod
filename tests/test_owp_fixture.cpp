#include "../scripts/owp_fixture.hpp"

#include <filesystem>
#include <future>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {

TEST(CaptureFileLifetimeTest, PreservesCaptureFileAcrossEarlyScopeExit) {
  const auto temp_path =
      std::filesystem::temp_directory_path() / "test_rf_capture_lifetime.jsonl";
  std::filesystem::remove(temp_path);

  std::weak_ptr<rf_fm_demod::CaptureFile> weak_capture;
  std::promise<void> scope_exited;
  std::future<void> scope_exited_future = scope_exited.get_future();
  std::promise<void> worker_ready;
  std::future<void> worker_ready_future = worker_ready.get_future();

  std::thread worker;
  {
    auto capture =
        std::make_shared<rf_fm_demod::CaptureFile>(temp_path.string());
    weak_capture = capture;

    worker = std::thread([capture, &worker_ready, &scope_exited_future]() {
      worker_ready.set_value();
      scope_exited_future.wait();
      capture->append("session_frame_data");
    });

    worker_ready_future.wait();
  }

  EXPECT_EQ(weak_capture.use_count(), 1);

  scope_exited.set_value();
  worker.join();

  EXPECT_TRUE(weak_capture.expired());
  EXPECT_TRUE(std::filesystem::exists(temp_path));
  std::filesystem::remove(temp_path);
}

} // namespace
