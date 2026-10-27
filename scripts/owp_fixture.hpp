#pragma once

#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace rf_fm_demod {

[[nodiscard]] inline std::string json_escape(std::string_view value) {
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

} // namespace rf_fm_demod
