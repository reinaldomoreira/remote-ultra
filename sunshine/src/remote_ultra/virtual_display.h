/**
 * @file src/remote_ultra/virtual_display.h
 * @brief Monitors that exist only while a session streams them.
 */
#pragma once

// standard includes
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace rtsp_stream {
  struct launch_session_t;
}

namespace remote_ultra::virtual_display {
  /**
   * @brief The monitor a session needs.
   */
  struct request_t {
    std::uint64_t id;  ///< Identity of the monitor; stable for a client, so the OS can remember its arrangement.
    int width;  ///< Width in pixels.
    int height;  ///< Height in pixels.
    int refresh_mhz;  ///< Refresh rate in millihertz.
    bool hdr;  ///< Whether the monitor should be in HDR.
    bool primary;  ///< Whether the monitor should become the primary one.
  };

  /**
   * @brief A live virtual monitor; destroying it removes it.
   */
  class monitor_t {
  public:
    virtual ~monitor_t() = default;

    /**
     * @brief Name that capture uses to find the monitor.
     *
     * @return Value for `output_name`, accepted by display_device::map_output_name().
     */
    virtual std::string selector() const = 0;

    /**
     * @brief Make this the primary monitor, because the previous primary one was removed.
     */
    virtual void make_primary() = 0;
  };

  /**
   * @brief What the operating system does for virtual monitors.
   *
   * The manager never makes two calls at once, but they come from different threads.
   */
  class backend_t {
  public:
    virtual ~backend_t() = default;

    /**
     * @brief Create a monitor and wait until capture can find it.
     *
     * @param request The monitor to create.
     * @return The monitor, or the reason it could not be created, shown to the client.
     */
    virtual std::expected<std::unique_ptr<monitor_t>, std::string> create(const request_t &request) = 0;

    /**
     * @brief Put the monitors back in order if the system rearranged them after a create().
     *
     * Called a moment after every create(), and again for as long as it returns true.
     *
     * @return Whether the system may still do that.
     */
    virtual bool settle() {
      return false;
    }

    /**
     * @brief Check for an active monitor that is not one of ours.
     *
     * @return Whether there is one.
     */
    virtual bool has_physical_display() = 0;

    /**
     * @brief Turn the physical monitors off or back on.
     *
     * Repeated every few seconds while they should be off, to catch monitors plugged in meanwhile, and until
     * it succeeds when they should be on.
     *
     * @param dark Whether they should be off.
     * @return Whether all of them are now in that state.
     */
    virtual bool set_physical_dark(bool dark) = 0;

    /**
     * @brief Lock the desktop of the host.
     *
     * @return Whether it is locked.
     */
    virtual bool lock_host() = 0;

    /**
     * @brief Clean up what a crash of this process left behind; called once, before any create().
     *
     * @param before_relight Locks the host if configured; call it once something was found, before any
     *                       physical monitor can turn on.
     * @return Whether there was anything.
     */
    virtual bool recover(const std::function<void()> &before_relight) = 0;
  };

  /**
   * @brief Create the backend of this operating system.
   *
   * @return The backend, or null while virtual monitors are unavailable; asked again on the next need.
   */
  std::unique_ptr<backend_t> make_backend();

  /**
   * @brief Give a session a virtual monitor if it needs one.
   *
   * @param session Session about to start; receives the lease and the display name.
   * @return Why the session must be refused, shown to the client, or nothing.
   */
  std::optional<std::string> attach(rtsp_stream::launch_session_t &session);

  /**
   * @brief Recover from a crash and, without a physical display, keep a monitor for the encoder probe.
   *
   * @return Lease to hold until the probe is over.
   */
  std::shared_ptr<void> startup();
}  // namespace remote_ultra::virtual_display
