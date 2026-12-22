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

// lib includes
#include <boost/property_tree/ptree.hpp>

// local includes
#include "src/display_device.h"

namespace remote_ultra::monitors {
  /**
   * @brief An active monitor in desktop coordinates.
   */
  struct monitor_t {
    std::string device_id;  ///< Identifier accepted by the `output_name` setting.
    std::string name;  ///< Friendly name reported by the monitor; may be empty.
    int x {};  ///< Left edge in desktop units (pixels on Windows, points on macOS, logical on Linux).
    int y {};  ///< Top edge in desktop units.
    int width {};  ///< Width in desktop units; 0 when the host cannot tell.
    int height {};  ///< Height in desktop units; 0 when the host cannot tell.
    bool primary {};  ///< Whether this is the primary monitor.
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
   * @brief What `/launch` does for a request.
   */
  struct launch_plan_t {
    bool accept;  ///< Whether the request may proceed next to what is already running.
    bool configure_display;  ///< Whether to apply (and on failure revert) the display settings.
    bool probe_encoders;  ///< Whether to probe the encoders first.
    bool set_host_audio;  ///< Whether to store the host audio choice shared by all sessions.
    bool execute;  ///< Whether the id names an app to start.
  };

  /**
   * @brief Keep the active devices.
   *
   * @param devices Devices as enumerated by display_device.
   * @return Active monitors in the same order.
   */
  std::vector<monitor_t> active(const display_device::EnumeratedDeviceList &devices);

  /**
   * @brief Sort monitors left to right, then top to bottom.
   *
   * @param monitors Monitors in any order.
   * @return The same monitors, ordered.
   */
  std::vector<monitor_t> order(std::vector<monitor_t> monitors);

  /**
   * @brief Build the title `Monitor N: <name> (primary|left|right|above|below, WxH)`, leaving out what is unknown.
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

  /**
   * @brief Append the monitors to the app list response.
   *
   * @param apps Root node of the app list.
   * @param entries Entries to append.
   * @param hdr Whether HDR streaming is available.
   */
  void append_to(boost::property_tree::ptree &apps, const std::vector<entry_t> &entries, bool hdr);

  /**
   * @brief Decide how to handle a `/launch` request.
   *
   * @param is_monitor Whether the requested id is a monitor's.
   * @param running_appid Id of the running app, or 0.
   * @param sessions Number of active sessions.
   * @return Steps to take.
   */
  launch_plan_t plan_launch(bool is_monitor, int running_appid, int sessions);

  /**
   * @brief Decide whose sessions `/cancel` ends.
   *
   * @param running_appid Id of the running app, or 0.
   * @return True to end all sessions, false to end only those of the calling client.
   */
  bool cancel_ends_every_session(int running_appid);
}  // namespace remote_ultra::monitors
