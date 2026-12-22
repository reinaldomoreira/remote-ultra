/**
 * @file src/remote_ultra/virtual_display.cpp
 * @brief Lifetime of the virtual monitors.
 */
// standard includes
#include <algorithm>
#include <cstring>
#include <iterator>
#include <thread>
#include <utility>

// lib includes
#include <boost/property_tree/ptree.hpp>

// local includes
#include "src/config.h"
#include "src/crypto.h"
#include "src/globals.h"
#include "src/logging.h"
#include "src/rtsp.h"
#include "src/video.h"
#include "virtual_display_manager.h"

using namespace std::literals;

namespace remote_ultra::virtual_display {
  namespace {
    // Fixed, so clients keep the entry's shortcut; the ids of apps are CRC32 values, so a clash is improbable.
    constexpr int ENTRY_APPID = 0x52555644;

    request_t make_request(const rtsp_stream::launch_session_t &session, const bool primary) {
      constexpr int max_size = 16384;
      constexpr int max_fps = 1000;
      request_t request {.id = 0, .width = 1920, .height = 1080, .refresh_mhz = 60000, .hdr = session.enable_hdr, .primary = primary};
      if (session.width > 0 && session.width <= max_size && session.height > 0 && session.height <= max_size) {
        request.width = session.width;
        request.height = session.height;
      }
      if (session.fps > 0 && session.fps <= max_fps) {
        request.refresh_mhz = session.fps * 1000;
      }
      return request;
    }

    bool same_monitor(const request_t &a, const request_t &b) {
      return a.width == b.width && a.height == b.height && a.refresh_mhz == b.refresh_mhz && a.hdr == b.hdr && a.primary == b.primary;
    }

    std::uint64_t client_id(const std::string &client) {
      const auto digest = crypto::hash(client);
      std::uint64_t id;
      std::memcpy(&id, digest.data(), sizeof(id));
      return id;
    }

    // Removing a monitor can take seconds, and the task pool also delivers the input of other sessions.
    std::jthread &removal_thread() {
      static std::jthread thread;
      return thread;
    }

    manager_t &manager() {
      static const auto instance = std::make_shared<manager_t>(environment_t {
        .make_backend = make_backend,
        .settings = []() {
          return settings_t {
            .privacy_mode = config::virtual_display.privacy_mode,
            .lock_on_disconnect = config::virtual_display.lock_on_disconnect,
            .keep = config::video.dd.config_revert_delay,
#ifdef _WIN32
            // Virtual Display Driver 26.12.3, the newest release, can crash when it becomes the only display
            // (its issue #531). Empty this once the installer ships a release with its commit e0fc5eff.
            .privacy_blocker = "Privacy mode is not available on Windows yet: a bug in the virtual display driver can leave the host's screen black. Turn privacy mode off on the host to connect.",
#else
            .privacy_blocker = {},
#endif
          };
        },
        .later = [](std::chrono::milliseconds delay, std::function<void()> task) {
          task_pool.pushDelayed([task = std::move(task)]() {
            removal_thread() = std::jthread {task};
          },
                                delay);
        },
      });
      return *instance;
    }
  }  // namespace

  manager_t::manager_t(environment_t environment):
      env_ {std::move(environment)} {
  }

  backend_t *manager_t::backend() {
    if (!backend_) {
      backend_ = env_.make_backend();
      if (backend_ && backend_->recover()) {
        BOOST_LOG(warning) << "Removed virtual monitors left by a crash"sv;
        used_ = true;
        lock_if_used();
      }
    }
    return backend_.get();
  }

  manager_t::slots_t::iterator manager_t::find(const std::uint64_t lease) {
    return std::ranges::find(slots_, lease, &slot_t::lease);
  }

  std::expected<manager_t::slots_t::iterator, std::string> manager_t::acquire(const std::string &client, request_t request) {
    const auto idle = [&client](const slot_t &slot) {
      return !slot.held && slot.client == client;
    };

    if (const auto slot = std::ranges::find_if(slots_, [&](const slot_t &candidate) {
          return idle(candidate) && same_monitor(candidate.request, request);
        });
        slot != slots_.end()) {
      // A new number makes the pending removal miss.
      slot->lease = ++last_lease_;
      slot->held = true;
      return slot;
    }

    // While the physical monitors are dark, the old monitor stays until the new one exists: without any
    // virtual monitor, the desktop would light up on the physical ones.
    std::uint64_t replaced = 0;
    if (const auto slot = std::ranges::find_if(slots_, idle); slot != slots_.end()) {
      if (dark_) {
        replaced = slot->lease;
      } else {
        slots_.erase(slot);
      }
    }

    request.id = client_id(client);
    while (std::ranges::any_of(slots_, [&request](const slot_t &slot) {
      return slot.request.id == request.id;
    })) {
      ++request.id;
    }

    auto monitor = backend_->create(request);
    if (!monitor) {
      if (slots_.empty()) {
        lock_if_used();
      }
      return std::unexpected {std::move(monitor.error())};
    }
    if (const auto slot = find(replaced); slot != slots_.end()) {
      slots_.erase(slot);
    }

    BOOST_LOG(info) << "Created virtual monitor ["sv << (*monitor)->selector() << "] "sv << request.width << 'x' << request.height << '@' << request.refresh_mhz / 1000;
    slots_.push_back({.lease = ++last_lease_, .client = client, .request = request, .monitor = std::move(*monitor), .held = true});
    return std::prev(slots_.end());
  }

  void manager_t::lock_if_used() {
    if (std::exchange(used_, false) && env_.settings().lock_on_disconnect && !backend_->lock_host()) {
      BOOST_LOG(error) << "Couldn't lock the host"sv;
    }
  }

  void manager_t::relight() {
    if (dark_) {
      dark_ = !backend_->set_physical_dark(false);
      if (dark_) {
        BOOST_LOG(error) << "Couldn't turn the physical monitors back on"sv;
      }
    }
  }

  void manager_t::remove(const slots_t::iterator slot) {
    // The order matters: nobody at the host may see the desktop before it is locked.
    if (slots_.size() == 1) {
      lock_if_used();
    }
    slots_.erase(slot);
    if (slots_.empty()) {
      relight();
    }
  }

  std::shared_ptr<void> manager_t::lease(const std::uint64_t id, const bool keep) {
    return {static_cast<void *>(this), [self = shared_from_this(), id, keep](void *) {
              {
                std::scoped_lock lock {self->mutex_};
                const auto slot = self->find(id);
                if (slot == self->slots_.end()) {
                  return;
                }
                if (!keep) {
                  self->remove(slot);
                  return;
                }
                slot->held = false;
              }
              self->env_.later(self->env_.settings().keep, [self, id]() {
                std::scoped_lock lock {self->mutex_};
                if (const auto slot = self->find(id); slot != self->slots_.end()) {
                  self->remove(slot);
                }
              });
            }};
  }

  std::optional<std::string> manager_t::attach(rtsp_stream::launch_session_t &session, const bool others_streaming) {
    const auto settings = env_.settings();
    if (settings.privacy_mode && !settings.privacy_blocker.empty()) {
      return settings.privacy_blocker;
    }

    const bool asked = is_entry(session.appid);
    std::scoped_lock lock {mutex_};
    if (!backend()) {
      if (settings.privacy_mode) {
        return "Privacy mode is on, but this host can't create virtual monitors.";
      }
      if (asked) {
        return "This host can't create virtual monitors.";
      }
      return std::nullopt;
    }
    if (!asked && !settings.privacy_mode && backend_->has_physical_display()) {
      return std::nullopt;
    }

    // Apps open on the primary monitor, so the first session needs it and later ones must not take it.
    const bool primary = !others_streaming && std::ranges::none_of(slots_, &slot_t::held);
    const auto slot = acquire(session.client_cert, make_request(session, primary));
    if (!slot) {
      BOOST_LOG(error) << "Couldn't create a virtual monitor: "sv << slot.error();
      if (!asked && !settings.privacy_mode) {
        // Nobody asked for it, so let the usual path try: the physical display may only be asleep.
        return std::nullopt;
      }
      return "Couldn't create a virtual monitor: " + slot.error();
    }

    if (settings.privacy_mode) {
      dark_ = true;
      if (!backend_->set_physical_dark(true)) {
        remove(*slot);
        return "Privacy mode is on, but the host's screens couldn't be turned off.";
      }
    }

    used_ = true;
    session.output_name = (*slot)->monitor->selector();
    session.display_lease = lease((*slot)->lease, true);
    return std::nullopt;
  }

  std::shared_ptr<void> manager_t::startup(const bool headless_monitor) {
    std::scoped_lock lock {mutex_};
    if (!backend() || !headless_monitor || backend_->has_physical_display()) {
      return nullptr;
    }

    const auto slot = acquire({}, {.id = 0, .width = 1920, .height = 1080, .refresh_mhz = 60000, .hdr = false, .primary = true});
    if (!slot) {
      BOOST_LOG(warning) << "Couldn't create a virtual monitor to probe the encoders: "sv << slot.error();
      return nullptr;
    }
    return lease((*slot)->lease, false);
  }

  bool manager_t::available() {
    std::scoped_lock lock {mutex_};
    return backend() != nullptr;
  }

  void manager_t::shutdown() {
    std::scoped_lock lock {mutex_};
    while (!slots_.empty()) {
      remove(slots_.begin());
    }
    backend_.reset();
  }

  std::optional<std::string> attach(rtsp_stream::launch_session_t &session) {
    // Counted first: it ends finished sessions, whose leases need the manager.
    const bool others_streaming = rtsp_stream::session_count() > 0;
    return manager().attach(session, others_streaming);
  }

  std::shared_ptr<void> startup() {
#ifdef __APPLE__
    // The window server only reports a new monitor once the main event loop runs, which is after the probe.
    return manager().startup(false);
#else
    return manager().startup(true);
#endif
  }

  bool is_entry(const int appid) {
    return appid == ENTRY_APPID;
  }

  void append_entry(boost::property_tree::ptree &apps) {
    if (!available()) {
      return;
    }
    boost::property_tree::ptree app;
    app.put("IsHdrSupported", video::active_hevc_mode >= 3 ? 1 : 0);
    app.put("AppTitle", "Virtual monitor");
    app.put("ID", ENTRY_APPID);
    app.put("RemoteUltraMonitor", 1);
    apps.push_back({"App", app});
  }

  bool available() {
    return manager().available();
  }

  void shutdown() {
    if (auto &thread = removal_thread(); thread.joinable()) {
      thread.join();
    }
    manager().shutdown();
  }
}  // namespace remote_ultra::virtual_display
