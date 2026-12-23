/**
 * @file src/remote_ultra/exit_limit.h
 * @brief Time limit for closing the host.
 */
#pragma once

// standard includes
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

// local includes
#include "src/thread_safe.h"

namespace remote_ultra {
  /**
   * @brief Ends a host that is still closing when the time is up.
   *
   * Its thread is never joined, so it can't delay the exit, and it shares no data with the rest of the host.
   */
  class exit_limit_t {
  public:
    /**
     * @brief Wait for the shutdown in the background.
     *
     * @param shutdown Event that starts the limit.
     * @param limit Time the host has to close.
     * @param force_end Called when the time is up before this object is destroyed.
     */
    exit_limit_t(std::shared_ptr<safe::event_t<bool>> shutdown, std::chrono::milliseconds limit, std::function<void()> force_end) {
      std::thread([state = _state, shutdown = std::move(shutdown), limit, force_end = std::move(force_end)]() {
        shutdown->view();
        // Held during force_end(), so that what it uses is not destroyed meanwhile
        std::unique_lock lock {state->mutex};
        if (!state->closed.wait_for(lock, limit, [&state]() {
              return state->done;
            })) {
          force_end();
        }
      }).detach();
    }

    exit_limit_t(const exit_limit_t &) = delete;
    exit_limit_t &operator=(const exit_limit_t &) = delete;

    /**
     * @brief End the limit: the host has closed.
     */
    ~exit_limit_t() {
      std::lock_guard lock {_state->mutex};
      _state->done = true;
      _state->closed.notify_all();
    }

  private:
    struct state_t {
      std::mutex mutex;
      std::condition_variable closed;
      bool done = false;
    };

    std::shared_ptr<state_t> _state = std::make_shared<state_t>();
  };
}  // namespace remote_ultra
