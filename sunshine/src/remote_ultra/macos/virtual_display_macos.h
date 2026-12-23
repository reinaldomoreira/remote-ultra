/**
 * @file src/remote_ultra/macos/virtual_display_macos.h
 * @brief Parts of the macOS virtual monitors that tests replace.
 */
#pragma once

// standard includes
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <vector>

// lib includes
#include <virtual_display/driver/macos_virtual_display.h>

// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display {
  /**
   * @brief The macOS calls the backend makes besides the library's.
   */
  class desktop_t {
  public:
    virtual ~desktop_t() = default;

    /**
     * @brief List the monitors that are connected, virtual ones included.
     *
     * @return Their display ids, or nothing if macOS can't tell.
     */
    virtual std::optional<std::vector<std::uint32_t>> displays() = 0;

    /**
     * @brief Make a monitor the primary one, for as long as this process runs.
     *
     * @param display_id The monitor.
     * @return Whether it is now.
     */
    virtual bool make_primary(std::uint32_t display_id) = 0;

    /**
     * @brief Take a monitor for this process, which turns it black.
     *
     * @param display_id The monitor.
     * @return Whether it was taken.
     */
    virtual bool capture(std::uint32_t display_id) = 0;

    /**
     * @brief Give a captured monitor back.
     *
     * @param display_id The monitor.
     * @return Whether it was given back.
     */
    virtual bool release(std::uint32_t display_id) = 0;

    /**
     * @brief Hide monitors behind black windows, which the lock screen can still cover.
     *
     * @param display_ids The monitors.
     * @return Keeps them hidden while it lives; null if one of them couldn't be hidden.
     */
    virtual std::shared_ptr<void> cover(const std::set<std::uint32_t> &display_ids) = 0;

    /**
     * @brief Ask macOS to lock the session, which it does a moment later, but never while a monitor is captured.
     *
     * @return Whether it could be asked.
     */
    virtual bool request_lock() = 0;

    /**
     * @brief Wait a moment between two checks of the same state.
     */
    virtual void pause() = 0;
  };

  /**
   * @brief Convert a request to what macOS can create: SDR, from 24 to 240 Hz.
   *
   * @param request The monitor to create.
   * @return The library's request.
   */
  ::virtual_display::driver::MacDisplayRequest to_library_request(const request_t &request);

  /**
   * @brief Create the backend over the given system; its monitors must be destroyed before it.
   *
   * @param system Creates and removes the monitors.
   * @param desktop Everything else.
   * @param pending Set while a removal is postponed; must outlive the process's last postponed removal.
   * @return The backend, or null if this macOS can't create virtual monitors.
   */
  std::unique_ptr<backend_t> make_backend(std::shared_ptr<::virtual_display::driver::MacDisplaySystem> system, std::unique_ptr<desktop_t> desktop, std::atomic_bool &pending);
}  // namespace remote_ultra::virtual_display
