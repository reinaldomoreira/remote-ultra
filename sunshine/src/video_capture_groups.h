/**
 * @file src/video_capture_groups.h
 * @brief Share capture workers only between streams using the same encoder backend and monitor.
 */
#pragma once

// standard includes
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// local includes
#include "display_device.h"
#include "globals.h"
#include "platform/common.h"
#include "thread_safe.h"
#include "video.h"

namespace video {
  struct encoder_t;

  /**
   * @brief Where the capture workers find and open displays; replaced in tests.
   */
  struct display_source_t {
    std::function<std::string(const std::string &)> map_output_name = display_device::map_output_name;  ///< Display name of a configured output, empty while missing.
    std::function<std::vector<std::string>(platf::mem_type_e)> display_names = platf::display_names;  ///< Displays that can be captured.
    std::function<std::shared_ptr<platf::display_t>(const platf::mem_type_e &, const std::string &, const config_t &)> display = platf::display;  ///< Opens a display for capture.
    std::function<std::chrono::steady_clock::time_point()> now = std::chrono::steady_clock::now;  ///< Current time.
  };

  /**
   * @brief Open a display, refusing a pinned monitor that is missing.
   *
   * @param type Encoder device type.
   * @param display_name Display to open.
   * @param config Stream configuration, whose `output_name` tells pinned sessions apart.
   * @param source Displays of this host.
   * @return Opened display, or null.
   */
  std::shared_ptr<platf::display_t> open_display(const platf::mem_type_e &type, const std::string &display_name, const config_t &config, const display_source_t &source = {});

  /**
   * @brief Update the list of display names before or during a stream.
   *
   * @param dev_type Encoder device type used for display lookup.
   * @param display_names List of display names to repopulate.
   * @param current_display_index Current display index, or -1 if not yet known.
   * @param pinned_output Monitor to capture exclusively; empty follows the configured output.
   * @param source Displays of this host.
   */
  void refresh_displays(platf::mem_type_e dev_type, std::vector<std::string> &display_names, int &current_display_index, const std::string &pinned_output, const display_source_t &source = {});

  /**
   * @brief Broadcast the latest monitor request to every active capture group.
   */
  class display_switch_state_t {
  public:
    /**
     * @brief Monitor request observed by one capture worker.
     */
    struct request_t {
      std::uint64_t generation = 0;  ///< Changes whenever a monitor request is consumed.
      std::optional<int> index;  ///< Requested monitor index for the current stream epoch.

      /**
       * @brief Apply a switch once to this worker's refreshed display list.
       *
       * @param display_index Selected display, already kept by name across re-enumeration.
       * @param display_count Number of displays in the refreshed list.
       * @param applied_generation Last switch applied by this worker.
       */
      void apply(int &display_index, std::size_t display_count, std::uint64_t &applied_generation) const {
        if (generation == applied_generation || !index.has_value() || display_count == 0) {
          return;
        }
        display_index = std::clamp(*index, 0, static_cast<int>(display_count) - 1);
        applied_generation = generation;
      }
    };

    /**
     * @brief Start a capture group, resetting stale requests between streaming sessions.
     */
    void start_worker() {
      std::lock_guard lock {mutex_};
      if (workers_++ == 0) {
        request_ = {};
      }
    }

    /**
     * @brief Release a stopped capture group's participation in the stream epoch.
     */
    void stop_worker() {
      std::lock_guard lock {mutex_};
      --workers_;
    }

    /**
     * @brief Consume pending requests once and share their generation with every worker.
     *
     * @param event Shared monitor-switch event produced by input handling; null for pinned workers.
     * @return Most recent request, even when another worker consumed the raw event.
     */
    request_t poll(const safe::mail_raw_t::event_t<int> &event) {
      if (!event) {
        return {};
      }
      std::lock_guard lock {mutex_};
      if (const auto request = event->try_pop(); request.has_value()) {
        request_.index = *request;
        ++request_.generation;
      }
      return request_;
    }

  private:
    std::mutex mutex_;  ///< Serializes event consumption and capture group lifetimes.
    std::size_t workers_ = 0;  ///< Number of active backend capture groups.
    request_t request_;  ///< Latest request shared during this streaming epoch.
  };

  /**
   * @brief Follow monitor switches from one capture worker, once it is free to change monitor.
   */
  class display_switch_listener_t {
  public:
    /**
     * @brief Prepare to follow switches without doing it yet.
     *
     * @param state Switches shared by every worker.
     * @param mailbox Mailbox of the event; opened by listen(), so that a pinned worker never keeps the event alive.
     */
    display_switch_listener_t(display_switch_state_t &state, safe::mail_t mailbox):
        state_ {state},
        mailbox_ {std::move(mailbox)} {
    }

    display_switch_listener_t(const display_switch_listener_t &) = delete;
    display_switch_listener_t &operator=(const display_switch_listener_t &) = delete;

    ~display_switch_listener_t() {
      if (event_) {
        state_.stop_worker();
      }
    }

    /**
     * @brief Start following switches.
     */
    void listen() {
      if (!event_) {
        state_.start_worker();
        event_ = mailbox_->event<int>(mail::switch_display);
      }
    }

    /**
     * @brief Check whether listen() was called.
     *
     * @return True once switches are followed.
     */
    bool listening() const {
      return static_cast<bool>(event_);
    }

    /**
     * @brief Get the latest switch.
     *
     * @return Latest switch, or none before listen().
     */
    display_switch_state_t::request_t poll() {
      return state_.poll(event_);
    }

  private:
    display_switch_state_t &state_;  ///< Switches shared by every worker.
    safe::mail_t mailbox_;  ///< Mailbox of the event.
    safe::mail_raw_t::event_t<int> event_;  ///< Event being followed; null for a pinned worker.
  };

  /**
   * @brief Place of a session in a capture group.
   */
  struct capture_group_t {
    int worker = 0;  ///< Number of the worker, unique for its encoder.
    std::shared_ptr<const std::string> monitor;  ///< Keeps the worker on the monitor the session asked for; null when any will do.
  };

  /**
   * @brief Record which display each capture worker uses.
   * @details Windows refuses a second duplication of one output in the same process, so sessions that
   *          want a display already being captured must share its worker. A worker stays on a monitor
   *          only while one of its sessions asked for it.
   */
  class display_claims_t {
  public:
    static constexpr std::chrono::seconds MISSING_TIMEOUT {5};  ///< How long a worker waits for a display; a UAC prompt or a mode change hides one for a moment.

    /**
     * @brief Find a running worker that suits a session, whatever its display.
     *
     * @param encoder Encoder of the session; workers are never shared between encoders.
     * @param output_name Monitor the session asks for; empty when unpinned.
     * @return Worker kept on that monitor or, for an unpinned session, one that is free to switch.
     */
    std::optional<capture_group_t> find(const encoder_t *encoder, const std::string &output_name) {
      std::lock_guard lock {mutex_};
      return find_unlocked(encoder, output_name);
    }

    /**
     * @brief Select the worker of a new session and reserve its display.
     *
     * @param encoder Encoder of the session; workers are never shared between encoders.
     * @param output_name Monitor the session asks for; empty when unpinned.
     * @param display_name Display the session wants; empty while it is missing or unknown.
     * @return Place of the session.
     */
    capture_group_t route(const encoder_t *encoder, const std::string &output_name, const std::string &display_name) {
      std::lock_guard lock {mutex_};
      if (auto group = find_unlocked(encoder, output_name)) {
        return *group;
      }
      const auto wanted = output_name.empty() ? nullptr : std::make_shared<const std::string>(output_name);
      if (!display_name.empty()) {
        for (auto &[key, claim] : claims_) {
          if (key.first == encoder && claim.display == display_name) {
            if (!wanted) {
              return {key.second, nullptr};
            }
            auto monitor = claim.monitor.lock();
            if (!monitor) {
              claim.monitor = monitor = wanted;
            }
            return {key.second, monitor};
          }
        }
      }
      int worker = 0;
      while (claims_.contains({encoder, worker})) {
        ++worker;
      }
      claims_[{encoder, worker}] = {display_name, wanted};
      return {worker, wanted};
    }

    /**
     * @brief Get the monitor that a worker must stay on.
     *
     * @param encoder Encoder of the worker.
     * @param worker Number of the worker.
     * @return Monitor one of its sessions asked for, or empty when it is free to switch.
     */
    std::string monitor(const encoder_t *encoder, int worker) {
      std::lock_guard lock {mutex_};
      const auto claim = claims_.find({encoder, worker});
      return claim == claims_.end() ? std::string {} : claim->second.wanted();
    }

    /**
     * @brief Apply a monitor switch and claim the resulting display, avoiding those of other workers.
     *
     * @param encoder Encoder of the worker.
     * @param worker Number of the worker.
     * @param stays_on Monitor, from monitor(), for which `display_names` was refreshed.
     * @param request Latest monitor switch.
     * @param display_names Refreshed list of displays.
     * @param display_index Selected display, or -1 while other workers hold every one; see ended().
     * @param applied_generation Last switch applied by this worker.
     * @param now Current time.
     * @return False when `stays_on` is outdated and the displays must be refreshed again.
     */
    bool select(const encoder_t *encoder, int worker, const std::string &stays_on, const display_switch_state_t::request_t &request, const std::vector<std::string> &display_names, int &display_index, std::uint64_t &applied_generation, std::chrono::steady_clock::time_point now) {
      std::lock_guard lock {mutex_};
      const std::pair own {encoder, worker};
      auto &claim = claims_[own];
      if (claim.wanted() != stays_on) {
        return false;
      }
      // Free workers of different encoders may show the same display, as upstream
      const auto taken = [this, &own](const std::string &name) {
        return !name.empty() && std::ranges::any_of(claims_, [&own, &name](const auto &other) {
          return other.first != own && other.second.display == name && (other.first.first == own.first || !other.second.monitor.expired());
        });
      };
      if (claim.missing_since) {
        // The index was lost with the display
        const auto own = std::ranges::find(display_names, claim.display);
        display_index = own != display_names.end() ? static_cast<int>(own - display_names.begin()) : std::max(display_index, 0);
      }
      const auto previous = display_index;
      request.apply(display_index, display_names.size(), applied_generation);
      if (stays_on.empty() && taken(display_names[display_index])) {
        display_index = previous;
        if (taken(display_names[display_index])) {
          if (const auto free = std::ranges::find_if_not(display_names, taken); free != display_names.end()) {
            display_index = static_cast<int>(free - display_names.begin());
          }
#ifdef _WIN32
          // Other platforms can capture the same display twice
          else {
            // The claim keeps the display, so that a session asking for it still joins this worker
            if (!claim.missing_since) {
              claim.missing_since = now;
            }
            if (now - *claim.missing_since >= MISSING_TIMEOUT) {
              claim.display.clear();
              claim.ended = true;
            }
            display_index = -1;
            return true;
          }
#endif
        }
      }
      claim.missing_since.reset();
      claim.display = display_names[display_index];
      return true;
    }

    /**
     * @brief Check whether a worker ended because other workers held every display for too long.
     *
     * @param encoder Encoder of the worker.
     * @param worker Number of the worker.
     * @return True when its sessions must join another worker.
     */
    bool ended(const encoder_t *encoder, int worker) {
      std::lock_guard lock {mutex_};
      const auto claim = claims_.find({encoder, worker});
      return claim != claims_.end() && claim->second.ended;
    }

    /**
     * @brief Forget the display of a stopped worker.
     *
     * @param encoder Encoder of the worker.
     * @param worker Number of the worker.
     */
    void release(const encoder_t *encoder, int worker) {
      std::lock_guard lock {mutex_};
      claims_.erase({encoder, worker});
    }

    /**
     * @brief Check whether a pinned worker uses a display.
     *
     * @param display_name Display to look up; empty for any display.
     * @return True when a worker that must stay on its monitor claimed it.
     */
    bool held_by_pinned(const std::string &display_name = {}) {
      std::lock_guard lock {mutex_};
      return std::ranges::any_of(claims_, [&display_name](const auto &claim) {
        return !claim.second.monitor.expired() && (display_name.empty() || claim.second.display == display_name);
      });
    }

  private:
    /**
     * @brief Display of one worker.
     */
    struct claim_t {
      std::string display;  ///< Display in use; empty while missing.
      std::weak_ptr<const std::string> monitor;  ///< Monitor its sessions asked for; expires when the last of them leaves.
      std::optional<std::chrono::steady_clock::time_point> missing_since;  ///< When other workers were first seen to hold every display.
      bool ended = false;  ///< Takes no new session; the claim stays until the last one leaves.

      std::string wanted() const {
        const auto name = monitor.lock();
        return name ? *name : std::string {};
      }
    };

    std::optional<capture_group_t> find_unlocked(const encoder_t *encoder, const std::string &output_name) const {
      for (const auto &[key, claim] : claims_) {
        const auto monitor = claim.monitor.lock();
        if (key.first == encoder && !claim.ended && (monitor ? *monitor : std::string {}) == output_name) {
          return capture_group_t {key.second, monitor};
        }
      }
      return std::nullopt;
    }

    std::mutex mutex_;  ///< Protects the claims.
    std::map<std::pair<const encoder_t *, int>, claim_t> claims_;  ///< Display of each encoder's workers.
  };

  /**
   * @brief Access the displays claimed by this process's capture workers.
   *
   * @return Claims shared by every capture group.
   */
  display_claims_t &capture_display_claims();

  /**
   * @brief Select the capture worker of a new session from the displays of this host.
   *
   * @param claims Displays in use.
   * @param encoder Encoder of the session.
   * @param dev_type Encoder device type used for display lookup.
   * @param output_name Monitor the session asks for; empty when unpinned.
   * @param source Displays of this host.
   * @return Place of the session; its display is claimed before the worker starts.
   */
  capture_group_t select_capture_group(display_claims_t &claims, const encoder_t *encoder, platf::mem_type_e dev_type, const std::string &output_name, const display_source_t &source = {});

  /**
   * @brief Refresh the displays of a worker, then select and claim the one to capture.
   *
   * @param claims Displays in use.
   * @param encoder Encoder of the worker.
   * @param dev_type Encoder device type used for display lookup.
   * @param worker Number of the worker.
   * @param request Latest monitor switch.
   * @param display_names List of display names to repopulate.
   * @param display_index Selected display, or -1 if not yet known. Returns -1 while other workers hold every one.
   * @param applied_generation Last switch applied by this worker.
   * @param source Displays of this host.
   * @return Monitor the worker must stay on, for open_display(); empty when any display will do.
   */
  std::string update_display(display_claims_t &claims, const encoder_t *encoder, platf::mem_type_e dev_type, int worker, const display_switch_state_t::request_t &request, std::vector<std::string> &display_names, int &display_index, std::uint64_t &applied_generation, const display_source_t &source = {});

  /**
   * @brief Maintain independent capture worker lifetimes for encoder backends and monitors.
   *
   * @tparam T Capture worker context managed by safe::shared_t.
   */
  template<class T>
  class capture_group_pool_t {
  public:
    using group_t = safe::shared_t<T>;  ///< Reference-counted capture worker storage.
    using ptr_t = typename group_t::ptr_t;  ///< Handle keeping one backend's worker alive.

    /**
     * @brief Configure the callbacks that start and stop each capture worker.
     *
     * @param construct Callback starting a newly referenced backend group.
     * @param destruct Callback stopping a group after its final stream leaves.
     * @param claims Displays in use, released with each group; null when not tracked.
     */
    capture_group_pool_t(typename group_t::construct_f construct, typename group_t::destruct_f destruct, display_claims_t *claims = nullptr):
        construct_ {std::move(construct)},
        destruct_ {std::move(destruct)},
        claims_ {claims} {
    }

    /**
     * @brief Acquire the capture worker belonging to a stream's encoder backend.
     *
     * @param encoder Stable encoder identity; null does not acquire a group.
     * @param worker Number of the worker among those of the encoder.
     * @return Shared worker handle, or an empty handle when startup fails.
     */
    ptr_t ref(const encoder_t *encoder, int worker = 0) {
      if (!encoder) {
        return {};
      }
      std::lock_guard lock {mutex_};
      auto &group = groups_[{encoder, worker}];
      if (!group) {
        group = std::make_unique<group_t>(construct_, [this, encoder, worker](T &context) {
          destruct_(context);
          if (claims_) {
            claims_->release(encoder, worker);
          }
        });
      }
      return group->ref();
    }

  private:
    typename group_t::construct_f construct_;  ///< Worker startup callback.
    typename group_t::destruct_f destruct_;  ///< Worker shutdown callback.
    display_claims_t *claims_;  ///< Displays in use by the groups.
    std::mutex mutex_;  ///< Protects stable group allocation.
    std::map<std::pair<const encoder_t *, int>, std::unique_ptr<group_t>> groups_;  ///< One group per encoder backend and worker.
  };
}  // namespace video
