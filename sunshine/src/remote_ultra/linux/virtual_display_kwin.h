/**
 * @file src/remote_ultra/linux/virtual_display_kwin.h
 * @brief Decisions of the KDE Plasma backend that need no compositor.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display::kwin {
  /**
   * @brief A mode of a monitor, as kscreen-doctor reports it.
   */
  struct mode_t {
    std::string id;  ///< Identifier that kscreen-doctor accepts.
    int width;  ///< Width in pixels.
    int height;  ///< Height in pixels.
    int refresh_mhz;  ///< Refresh rate in millihertz.
  };

  /**
   * @brief A monitor, as kscreen-doctor reports it.
   */
  struct output_t {
    std::string name;  ///< Connector name.
    bool connected;  ///< Whether it is plugged in.
    std::vector<mode_t> modes;  ///< Modes it accepts.
  };

  /**
   * @brief Name to request for a monitor.
   *
   * @param id Identity of the monitor.
   * @return The name, without the prefix KWin adds.
   */
  std::string requested_name(std::uint64_t id);

  /**
   * @brief Name KWin gives a monitor.
   *
   * @param id Identity of the monitor.
   * @return The connector name.
   */
  std::string output_name(std::uint64_t id);

  /**
   * @brief Check whether a monitor was created by this backend.
   *
   * @param name Connector name.
   * @return Whether it was.
   */
  bool is_ours(std::string_view name);

  /**
   * @brief Read the output of `kscreen-doctor --json`.
   *
   * @param json Text to parse.
   * @return The monitors; empty when the text is not what we expect.
   */
  std::vector<output_t> parse_outputs(const std::string &json);

  /**
   * @brief Check whether a refresh rate is the requested one.
   *
   * KWin rounds the pixel clock of custom modes to 250 kHz: 1920x1080 at 120 Hz becomes 119.93 Hz.
   *
   * @param refresh_mhz Refresh rate in millihertz.
   * @param request The wanted mode.
   * @return Whether it is, within that rounding.
   */
  bool same_refresh(int refresh_mhz, const request_t &request);

  /**
   * @brief Find the mode with the requested size and the closest refresh rate.
   *
   * @param outputs All monitors.
   * @param name Connector name of the monitor.
   * @param request The wanted mode.
   * @return The mode, or nothing when no mode has that size.
   */
  std::optional<mode_t> closest_mode(const std::vector<output_t> &outputs, std::string_view name, const request_t &request);

  /**
   * @brief Build the kscreen-doctor argument that adds the requested mode to a monitor.
   *
   * @param name Connector name.
   * @param request The wanted mode.
   * @return The argument.
   */
  std::string custom_mode_argument(std::string_view name, const request_t &request);

  /**
   * @brief Build the kscreen-doctor arguments that turn monitors on or off.
   *
   * @param outputs All monitors; one unknown name makes kscreen-doctor ignore the whole command.
   * @param names Connector names to change; unplugged ones are skipped.
   * @param enabled Whether they should be on.
   * @return The arguments, one per monitor that is plugged in.
   */
  std::vector<std::string> enable_arguments(const std::vector<output_t> &outputs, const std::vector<std::string> &names, bool enabled);
}  // namespace remote_ultra::virtual_display::kwin
