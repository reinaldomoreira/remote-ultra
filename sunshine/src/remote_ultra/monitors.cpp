/**
 * @file src/remote_ultra/monitors.cpp
 * @brief The host's monitors, offered to clients as entries of the app list.
 */
// standard includes
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <tuple>
#include <utility>

// platform includes
#ifdef __APPLE__
  #include <CoreGraphics/CoreGraphics.h>
#endif

// local includes
#include "monitors.h"
#include "src/platform/common.h"
#include "src/process.h"
#include "src/utility.h"
#include "virtual_display_manager.h"
#if !defined(_WIN32) && !defined(__APPLE__)
  #include "src/platform/linux/wayland.h"

namespace platf {
  std::vector<std::string> monitor_names();
}
#endif

namespace remote_ultra::monitors {
  using namespace std::literals;

  namespace {
    // Longer than a client tries to reconnect, which is about 2 minutes
    constexpr auto RECENT = 5min;

    opened_t &opened() {
      static const auto instance = std::make_shared<opened_t>();
      return *instance;
    }

    /**
     * @brief Describe where a monitor is, relative to the primary one.
     */
    std::string position(const monitor_t &monitor, const monitor_t &primary) {
      if (monitor.primary) {
        return "primary";
      }
      // Distance between centers in units of the combined size: adjacent sides give 1, whatever the sizes.
      const double dx = static_cast<double>(2 * (monitor.x - primary.x) + monitor.width - primary.width) / (monitor.width + primary.width);
      const double dy = static_cast<double>(2 * (monitor.y - primary.y) + monitor.height - primary.height) / (monitor.height + primary.height);
      if (std::abs(dx) >= std::abs(dy)) {
        return dx < 0 ? "left" : "right";
      }
      return dy < 0 ? "above" : "below";
    }

    /**
     * @brief Read the monitors of this host.
     */
    std::vector<monitor_t> read() {
#if defined(_WIN32) || defined(__APPLE__)
      auto devices = display_device::enumerate_devices();
  #ifdef __APPLE__
      // The library reports the size in pixels and the origin in points; relative positions need one unit.
      for (auto &device : devices) {
        if (device.m_info) {
          const auto bounds = CGDisplayBounds(static_cast<CGDirectDisplayID>(std::stoul(device.m_display_name)));
          device.m_info->m_resolution = {static_cast<unsigned int>(bounds.size.width), static_cast<unsigned int>(bounds.size.height)};
        }
      }
  #endif
      // Asked after the enumeration, which may already show a monitor that is still being created
      return active(devices, virtual_display::selectors());
#else
      std::vector<monitor_t> monitors;
      const auto names = platf::monitor_names();
      decltype(wl::monitors()) outputs;
      if (!names.empty() && !wl::init()) {
        outputs = wl::monitors();
      }
      const auto virtual_monitors = virtual_display::selectors();
      for (const auto &name : names) {
        if (std::ranges::contains(virtual_monitors, name)) {
          continue;
        }
        monitor_t monitor {.device_id = name, .name = name};
        if (const auto output = std::ranges::find(outputs, name, [](const auto &candidate) {
              return candidate->name;
            });
            output != outputs.end()) {
          const auto &viewport = (*output)->viewport;
          monitor.x = viewport.offset_x;
          monitor.y = viewport.offset_y;
          monitor.width = viewport.logical_width;
          monitor.height = viewport.logical_height;
        }
        monitors.push_back(std::move(monitor));
      }
      return monitors;
#endif
    }

    std::vector<entry_t> all() {
      std::set<int> app_ids;
      for (const auto &app : proc::proc.get_apps()) {
        app_ids.insert(static_cast<int>(util::from_view(app.id)));
      }
      return entries(read(), app_ids);
    }
  }  // namespace

  opened_t::opened_t(std::function<clock_t::time_point()> now):
      now_ {std::move(now)} {
  }

  std::shared_ptr<void> opened_t::hold(const std::string &client, const std::string &device_id) {
    const std::pair key {client, device_id};
    std::scoped_lock lock {mutex_};
    ++uses_[key].sessions;
    return {static_cast<void *>(this), [self = shared_from_this(), key](void *) {
              std::scoped_lock lock {self->mutex_};
              auto &use = self->uses_[key];
              --use.sessions;
              use.ended = self->now_();
            }};
  }

  bool opened_t::has(const std::string &client, const std::string &device_id) {
    std::scoped_lock lock {mutex_};
    const auto use = uses_.find({client, device_id});
    return use != uses_.end() && (use->second.sessions > 0 || now_() - use->second.ended < RECENT);
  }

  std::vector<monitor_t> active(const display_device::EnumeratedDeviceList &devices, const std::vector<std::string> &virtual_monitors) {
    std::vector<monitor_t> monitors;
    for (const auto &device : devices) {
      // A selector is a device id or a display name, depending on the platform
      if (!device.m_info || std::ranges::contains(virtual_monitors, device.m_device_id) || std::ranges::contains(virtual_monitors, device.m_display_name)) {
        continue;
      }
      const auto &info = *device.m_info;
      monitors.push_back({
        .device_id = device.m_device_id,
        .name = device.m_friendly_name,
        .x = info.m_origin_point.m_x,
        .y = info.m_origin_point.m_y,
        .width = static_cast<int>(info.m_resolution.m_width),
        .height = static_cast<int>(info.m_resolution.m_height),
        .primary = info.m_primary,
      });
    }
    return monitors;
  }

  std::vector<monitor_t> order(std::vector<monitor_t> monitors) {
    // Stable: Linux may not know the positions, and then the capture backend's own order is kept.
    std::ranges::stable_sort(monitors, {}, [](const monitor_t &monitor) {
      return std::pair {monitor.x, monitor.y};
    });
    return monitors;
  }

  std::string title(const std::vector<monitor_t> &ordered, std::size_t index) {
    const auto &monitor = ordered.at(index);
    auto title = std::format("Monitor {}", index + 1);
    // Built-in panels often report no name.
    if (!monitor.name.empty()) {
      title += ": " + monitor.name;
    }
    if (monitor.width <= 0 || monitor.height <= 0) {
      return title;
    }
    const auto primary = std::ranges::find_if(ordered, &monitor_t::primary);
    const auto where = primary == ordered.end() ? std::string {} : position(monitor, *primary) + ", ";
    return title + std::format(" ({}{}x{})", where, monitor.width, monitor.height);
  }

  int id(const std::string &device_id, const std::set<int> &taken) {
    int id = std::stoi(std::get<0>(proc::calculate_app_id("remote-ultra:" + device_id, "", 0)));
    // Clients and launch() treat ids below 1 as "no app".
    while (id <= 0 || taken.contains(id)) {
      id = id <= 0 || id == std::numeric_limits<int>::max() ? 1 : id + 1;
    }
    return id;
  }

  std::vector<entry_t> entries(std::vector<monitor_t> monitors, const std::set<int> &app_ids) {
    // KMS reports a monitor once per active plane.
    std::set<std::string> seen;
    std::erase_if(monitors, [&seen](const auto &monitor) {
      return !seen.insert(monitor.device_id).second;
    });
    const auto ordered = order(std::move(monitors));
    auto taken = app_ids;
    std::vector<entry_t> entries;
    for (std::size_t i = 0; i < ordered.size(); ++i) {
      const auto appid = id(ordered[i].device_id, taken);
      taken.insert(appid);
      entries.push_back({appid, title(ordered, i), ordered[i].device_id});
    }
    return entries;
  }

  std::vector<entry_t> offered(std::vector<entry_t> entries, const std::function<bool(const std::string &)> &opened) {
    if (entries.size() < 2) {
      std::erase_if(entries, [&opened](const entry_t &entry) {
        return !opened(entry.device_id);
      });
    }
    return entries;
  }

  std::vector<entry_t> list(const std::string &client) {
    return offered(all(), [&client](const std::string &device_id) {
      return opened().has(client, device_id);
    });
  }

  std::shared_ptr<void> hold(const std::string &client, const std::string &device_id) {
    return opened().hold(client, device_id);
  }

  std::optional<std::string> find(int appid) {
    for (auto &entry : all()) {
      if (entry.appid == appid) {
        return std::move(entry.device_id);
      }
    }
    return std::nullopt;
  }

  void append_to(boost::property_tree::ptree &apps, const std::vector<entry_t> &entries, bool hdr) {
    for (const auto &entry : entries) {
      boost::property_tree::ptree app;
      app.put("IsHdrSupported", hdr ? 1 : 0);
      app.put("AppTitle", entry.title);
      app.put("ID", entry.appid);
      app.put("RemoteUltraMonitor", 1);
      apps.push_back({"App", app});
    }
  }

  launch_plan_t plan_launch(bool is_monitor, int running_appid, int app_sessions) {
    return {
      .accept = is_monitor || running_appid <= 0,
      .configure_display = !is_monitor && app_sessions == 0,
    };
  }
}  // namespace remote_ultra::monitors
