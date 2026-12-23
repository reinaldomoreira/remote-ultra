/**
 * @file src/video_capture_groups.h
 * @brief Share capture workers only between streams using the same encoder backend and monitor.
 */
#pragma once

// standard includes
#include <algorithm>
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
   * @brief Record which display each capture group uses.
   * @details Windows refuses a second duplication of one output in the same process, so sessions that
   *          want a display already being captured must share its worker.
   */
  class display_claims_t {
  public:
    /**
     * @brief Select the capture group of a new session and reserve its display.
     *
     * @param encoder Encoder of the session; workers are never shared between encoders.
     * @param output_name Monitor the session is pinned to; empty when unpinned.
     * @param display_name Display the session wants; empty while it is missing or unknown.
     * @return Monitor identifying the group, or empty for the unpinned group.
     */
    std::string route(const encoder_t *encoder, const std::string &output_name, const std::string &display_name) {
      std::lock_guard lock {mutex_};
      if (claims_.contains({encoder, output_name})) {
        return output_name;
      }
      if (const auto unpinned = claims_.find({encoder, {}}); unpinned != claims_.end() && unpinned->second.monitor == output_name) {
        return {};
      }
      if (!display_name.empty()) {
        for (auto &[group, claim] : claims_) {
          if (group.first == encoder && claim.display == display_name) {
            // The worker must not leave a monitor that one of its sessions asked for
            if (group.second.empty() && claim.monitor.empty()) {
              claim.monitor = output_name;
            }
            return group.second;
          }
        }
      }
      claims_[{encoder, output_name}] = {display_name, output_name};
      return output_name;
    }

    /**
     * @brief Get the monitor that a worker must stay on.
     *
     * @param encoder Encoder of the worker.
     * @param output_name Monitor the worker is pinned to; empty for the unpinned worker.
     * @return `output_name`, or the monitor that a session sharing the unpinned worker asked for.
     */
    std::string monitor(const encoder_t *encoder, const std::string &output_name) {
      if (!output_name.empty()) {
        return output_name;
      }
      std::lock_guard lock {mutex_};
      const auto claim = claims_.find({encoder, output_name});
      return claim == claims_.end() ? std::string {} : claim->second.monitor;
    }

    /**
     * @brief Apply a monitor switch and claim the resulting display, avoiding those of pinned workers.
     *
     * @param encoder Encoder of the worker.
     * @param output_name Monitor the worker is pinned to; empty when unpinned.
     * @param stays_on Monitor, from monitor(), for which `display_names` was refreshed.
     * @param request Latest monitor switch.
     * @param display_names Refreshed list of displays.
     * @param display_index Selected display.
     * @param applied_generation Last switch applied by this worker.
     * @return False when `stays_on` is outdated and the displays must be refreshed again.
     */
    bool select(const encoder_t *encoder, const std::string &output_name, const std::string &stays_on, const display_switch_state_t::request_t &request, const std::vector<std::string> &display_names, int &display_index, std::uint64_t &applied_generation) {
      std::lock_guard lock {mutex_};
      auto &claim = claims_[{encoder, output_name}];
      if (output_name.empty() && claim.monitor != stays_on) {
        return false;
      }
      const auto previous = display_index;
      request.apply(display_index, display_names.size(), applied_generation);
      if (stays_on.empty() && pinned(display_names[display_index])) {
        display_index = previous;
        if (pinned(display_names[display_index])) {
          const auto free = std::ranges::find_if_not(display_names, [this](const auto &name) {
            return pinned(name);
          });
          if (free != display_names.end()) {
            display_index = static_cast<int>(free - display_names.begin());
          }
        }
      }
      claim = {display_names[display_index], stays_on};
      return true;
    }

    /**
     * @brief Forget the display of a stopped worker.
     *
     * @param encoder Encoder of the worker.
     * @param output_name Monitor the worker was pinned to; empty when unpinned.
     */
    void release(const encoder_t *encoder, const std::string &output_name) {
      std::lock_guard lock {mutex_};
      claims_.erase({encoder, output_name});
    }

    /**
     * @brief Check whether a pinned worker uses a display.
     *
     * @param display_name Display to look up.
     * @return True when a pinned worker claimed it.
     */
    bool held_by_pinned(const std::string &display_name) {
      std::lock_guard lock {mutex_};
      return pinned(display_name);
    }

    /**
     * @brief Check whether a capture group has a display.
     *
     * @param encoder Encoder of the group.
     * @param output_name Monitor the group is pinned to; empty for the unpinned group.
     * @return True from the first session of the group until its worker stops.
     */
    bool active(const encoder_t *encoder, const std::string &output_name) {
      std::lock_guard lock {mutex_};
      return claims_.contains({encoder, output_name});
    }

    /**
     * @brief Check whether any pinned worker exists.
     *
     * @return True when at least one display is claimed by a pinned worker.
     */
    bool any_pinned() {
      std::lock_guard lock {mutex_};
      return std::ranges::any_of(claims_, [](const auto &claim) {
        return !claim.first.second.empty();
      });
    }

  private:
    /**
     * @brief Display of one worker.
     */
    struct claim_t {
      std::string display;  ///< Display in use; empty while missing.
      std::string monitor;  ///< Monitor the worker must stay on; empty when free to switch.
    };

    bool pinned(const std::string &display_name) const {
      return !display_name.empty() && std::ranges::any_of(claims_, [&display_name](const auto &claim) {
        return !claim.first.second.empty() && claim.second.display == display_name;
      });
    }

    std::mutex mutex_;  ///< Protects the claims.
    std::map<std::pair<const encoder_t *, std::string>, claim_t> claims_;  ///< Display of each encoder and pinned monitor.
  };

  /**
   * @brief Access the displays claimed by this process's capture workers.
   *
   * @return Claims shared by every capture group.
   */
  display_claims_t &capture_display_claims();

  /**
   * @brief Select the capture group of a new session from the displays of this host.
   *
   * @param claims Displays in use.
   * @param encoder Encoder of the session.
   * @param dev_type Encoder device type used for display lookup.
   * @param output_name Monitor the session is pinned to; empty when unpinned.
   * @param source Displays of this host.
   * @return Monitor identifying the group, or empty for the unpinned group.
   */
  std::string capture_group_output(display_claims_t &claims, const encoder_t *encoder, platf::mem_type_e dev_type, const std::string &output_name, const display_source_t &source = {});

  /**
   * @brief Refresh the displays of a worker, then select and claim the one to capture.
   *
   * @param claims Displays in use.
   * @param encoder Encoder of the worker.
   * @param dev_type Encoder device type used for display lookup.
   * @param output_name Monitor the worker is pinned to; empty when unpinned.
   * @param request Latest monitor switch.
   * @param display_names List of display names to repopulate.
   * @param display_index Selected display, or -1 if not yet known.
   * @param applied_generation Last switch applied by this worker.
   * @param source Displays of this host.
   * @return Monitor the worker must stay on, for open_display(); empty when any display will do.
   */
  std::string update_display(display_claims_t &claims, const encoder_t *encoder, platf::mem_type_e dev_type, const std::string &output_name, const display_switch_state_t::request_t &request, std::vector<std::string> &display_names, int &display_index, std::uint64_t &applied_generation, const display_source_t &source = {});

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
     * @param output_name Monitor the stream is pinned to; empty shares the unpinned group.
     * @return Shared worker handle, or an empty handle when startup fails.
     */
    ptr_t ref(const encoder_t *encoder, const std::string &output_name = {}) {
      if (!encoder) {
        return {};
      }
      std::lock_guard lock {mutex_};
      auto &group = groups_[{encoder, output_name}];
      if (!group) {
        group = std::make_unique<group_t>(construct_, [this, encoder, output_name](T &context) {
          destruct_(context);
          if (claims_) {
            claims_->release(encoder, output_name);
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
    std::map<std::pair<const encoder_t *, std::string>, std::unique_ptr<group_t>> groups_;  ///< One group per encoder backend and pinned monitor.
  };
}  // namespace video
