#include "logging.h"
#include "runtime.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <string>

int main(int argc, char *argv[]) {
  try {
    rf_fm_demod::logging::configure_logging_from_environment();

    if (argc != 3) {
      spdlog::error("usage: rf_mel_loader_smoke <registry-path> <rf-mel-id>");
      return 2;
    }

    const auto rf_mel_id = std::stoi(std::string{argv[2]});
    const auto entry =
        rf_fm_demod::runtime::load_rf_mel_registry_entry(argv[1], rf_mel_id);
    const auto data_mel = rf_fm_demod::runtime::load_rf_mel_data_mel(entry);
    static_cast<void>(data_mel);
    spdlog::info("RF MEL loaded: {}", entry.library);
    return 0;
  } catch (const std::exception &error) {
    spdlog::error("{}", error.what());
    return 1;
  }
}
