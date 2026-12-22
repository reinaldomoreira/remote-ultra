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
#if !defined(_WIN32) && !defined(__APPLE__)
  #include "src/platform/linux/wayland.h"

namespace platf {
  std::vector<std::string> monitor_names();
}
#endif

namespace remote_ultra::monitors {
  namespace {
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
      return active(devices);
#else
      std::vector<monitor_t> monitors;
      const auto names = platf::monitor_names();
      decltype(wl::monitors()) outputs;
      if (!names.empty() && !wl::init()) {
        outputs = wl::monitors();
      }
      for (const auto &name : names) {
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
  }  // namespace

  std::vector<monitor_t> active(const display_device::EnumeratedDeviceList &devices) {
    std::vector<monitor_t> monitors;
    for (const auto &device : devices) {
      if (!device.m_info) {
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
    if (monitors.size() < 2) {
      return {};
    }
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

  std::vector<entry_t> list() {
    std::set<int> app_ids;
    for (const auto &app : proc::proc.get_apps()) {
      app_ids.insert(static_cast<int>(util::from_view(app.id)));
    }
    return entries(read(), app_ids);
  }

  std::optional<std::string> find(int appid) {
    for (auto &entry : list()) {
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

  launch_plan_t plan_launch(bool is_monitor, int running_appid, int sessions) {
    return {
      .accept = is_monitor || running_appid <= 0,
      .configure_display = !is_monitor && sessions == 0,
      .probe_encoders = sessions == 0,
      .set_host_audio = sessions == 0,
      .execute = !is_monitor,
    };
  }

  bool cancel_ends_every_session(int running_appid) {
    return running_appid > 0;
  }
}  // namespace remote_ultra::monitors
