/**
 * @file src/remote_ultra/audio_start.cpp
 * @brief Opening a sound capture that may never return.
 */
// standard includes
#include <chrono>
#include <future>
#include <thread>
#include <utility>

// local includes
#include "audio_start.h"

namespace remote_ultra::audio_start {
  std::unique_ptr<platf::mic_t> open(std::function<std::unique_ptr<platf::mic_t>()> open, const std::function<bool()> &is_ending) {
    using namespace std::literals;
    std::packaged_task<std::unique_ptr<platf::mic_t>()> task {std::move(open)};
    auto opened = task.get_future();
    // Without a future left, a capture that opens too late is closed when this thread ends.
    std::thread {std::move(task)}.detach();
    while (opened.wait_for(100ms) != std::future_status::ready) {
      if (is_ending()) {
        return nullptr;
      }
    }
    return opened.get();
  }
}  // namespace remote_ultra::audio_start
