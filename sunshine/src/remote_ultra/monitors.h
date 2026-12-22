/**
 * @file src/remote_ultra/monitors.h
 * @brief The host's monitors, offered to clients as entries of the app list.
 */
#pragma once

// standard includes
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace remote_ultra::monitors {
  /**
   * @brief An active monitor in desktop coordinates.
   */
  struct monitor_t {
    std::string device_id;  ///< Identifier accepted by the `output_name` setting.
    std::string name;  ///< Friendly name reported by the monitor.
    int x;  ///< Left edge in pixels.
    int y;  ///< Top edge in pixels.
    int width;  ///< Width in pixels.
    int height;  ///< Height in pixels.
    bool primary;  ///< Whether this is the primary monitor.
  };

  /**
   * @brief A monitor as it appears in the app list.
   */
  struct entry_t {
    int appid;  ///< Application id; survives name and resolution changes.
    std::string title;  ///< Title shown by the client.
    std::string device_id;  ///< Monitor captured when this entry is launched.
  };

  /**
   * @brief Sort monitors left to right, then top to bottom.
   *
   * @param monitors Monitors in any order.
   * @return The same monitors, ordered.
   */
  std::vector<monitor_t> order(std::vector<monitor_t> monitors);

  /**
   * @brief Build the title `Monitor N: <name> (primary|left|right|above|below, WxH)`.
   *
   * @param ordered Monitors as returned by order().
   * @param index Position in `ordered` of the monitor to name.
   * @return Title of the entry.
   */
  std::string title(const std::vector<monitor_t> &ordered, std::size_t index);

  /**
   * @brief Derive the application id of a monitor.
   *
   * @param device_id Identifier of the monitor.
   * @param taken Ids already used by apps and other monitors.
   * @return First free id, starting from the hash of `device_id`.
   */
  int id(const std::string &device_id, const std::set<int> &taken);

  /**
   * @brief Build the app list entries.
   *
   * @param monitors Active monitors in any order.
   * @param app_ids Ids of the configured apps.
   * @return One entry per monitor, or none with fewer than two monitors.
   */
  std::vector<entry_t> entries(std::vector<monitor_t> monitors, const std::set<int> &app_ids);

  /**
   * @brief Build the app list entries of this host's monitors right now.
   *
   * @return Entries, as entries() builds them.
   */
  std::vector<entry_t> list();

  /**
   * @brief Find the monitor behind an application id.
   *
   * @param appid Application id requested by the client.
   * @return Device id for `output_name`, or nothing when the id is not a monitor's.
   */
  std::optional<std::string> find(int appid);
}  // namespace remote_ultra::monitors
