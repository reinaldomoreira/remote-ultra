/**
 * @file src/remote_ultra/windows/virtual_display_windows.h
 * @brief Pure parts of the virtual monitors on Windows.
 */
#pragma once

// standard includes
#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <display_device/windows/types.h>

// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display {
  /**
   * @brief A display mode the driver offers.
   */
  struct driver_mode_t {
    int width;  ///< Width in pixels.
    int height;  ///< Height in pixels.
    int refresh_mhz;  ///< Refresh rate in millihertz.

    auto operator<=>(const driver_mode_t &) const = default;
  };

  /**
   * @brief List the modes the driver must offer for some monitors.
   *
   * A fractional rate comes with its rounded one, which Windows falls back to: the driver computes
   * its signal timings in 32 bits, so large fractional modes overflow and are not offered.
   *
   * @param requests The monitors.
   * @return Sorted modes without duplicates.
   */
  std::vector<driver_mode_t> driver_modes(std::span<const request_t> requests);

  /**
   * @brief Write the driver's settings file.
   *
   * @param count Number of monitors.
   * @param modes Modes every monitor offers.
   * @param gpu Name of the GPU that renders the monitors, in UTF-8; empty lets Windows choose.
   * @return Contents of vdd_settings.xml.
   */
  std::string driver_settings(std::size_t count, std::span<const driver_mode_t> modes, std::string_view gpu);

  /**
   * @brief Remove displays from a topology.
   *
   * @param topology Groups of mirrored displays.
   * @param removed Device ids to remove.
   * @return The topology without them and without the groups they leave empty.
   */
  display_device::ActiveTopology without(display_device::ActiveTopology topology, const display_device::StringSet &removed);

  /**
   * @brief Leave out the displays that are no longer connected.
   *
   * @param topology Groups of mirrored displays.
   * @param devices Available displays.
   * @return The topology without those that are not available.
   */
  display_device::ActiveTopology connected(const display_device::ActiveTopology &topology, const display_device::EnumeratedDeviceList &devices);

  /**
   * @brief Find which physical screens are on.
   *
   * @param topology Active displays, as Windows reports them; also empty when it failed to answer.
   * @param devices Available displays.
   * @return Their part of the topology, or nothing when the two disagree and it can't be trusted.
   */
  std::optional<display_device::ActiveTopology> physical_screens(const display_device::ActiveTopology &topology, const display_device::EnumeratedDeviceList &devices);
}  // namespace remote_ultra::virtual_display
