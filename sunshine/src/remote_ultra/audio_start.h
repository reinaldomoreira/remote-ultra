/**
 * @file src/remote_ultra/audio_start.h
 * @brief Opening a sound capture that may never return.
 */
#pragma once

// standard includes
#include <functional>
#include <memory>

// local includes
#include "src/platform/common.h"

namespace remote_ultra::audio_start {
  /**
   * @brief Open a sound capture, unless the stream ends first.
   *
   * @param open Opens the capture, on a thread of its own that outlives this call when the stream ends first. It must not refer to the stream.
   * @param is_ending Whether the stream is ending.
   * @return The capture, or null when it failed or the stream ended.
   */
  std::unique_ptr<platf::mic_t> open(std::function<std::unique_ptr<platf::mic_t>()> open, const std::function<bool()> &is_ending);
}  // namespace remote_ultra::audio_start
