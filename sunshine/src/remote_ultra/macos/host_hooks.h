/**
 * @file src/remote_ultra/macos/host_hooks.h
 * @brief What virtual monitors need from the rest of the macOS host.
 */
#pragma once

// standard includes
#include <atomic>
#include <functional>
#include <memory>

// local includes
#include "src/thread_safe.h"

namespace remote_ultra::virtual_display {
  /**
   * @brief Set by the backend while a removed monitor waits for the Mac to be unlocked and awake.
   *
   * Waking the displays meanwhile can wedge the window server until a forced restart.
   */
  extern std::atomic_bool removal_pending;

  /**
   * @brief Run the main thread as an app until shutdown; without it, new monitors list no modes.
   *
   * @param shutdown_event Event raised when the host should exit.
   */
  void run_main_event_loop(std::shared_ptr<safe::event_t<bool>> shutdown_event);

  /**
   * @brief Run a task while the main thread keeps serving events; without it, removed monitors never seem to go.
   *
   * @param task Runs on another thread. Call this on the main thread, after its event loop ended.
   */
  void serve_events_during(const std::function<void()> &task);
}  // namespace remote_ultra::virtual_display
