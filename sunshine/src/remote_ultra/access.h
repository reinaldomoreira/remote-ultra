/**
 * @file src/remote_ultra/access.h
 * @brief What each paired device may do, and until when.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>

namespace proc {
  struct ctx_t;
}

namespace remote_ultra::access {
  /**
   * @brief Access levels, from least to most.
   */
  enum class level_e {
    none,  ///< Nothing: unknown, removed, disabled or expired.
    view,  ///< Watch and listen.
    gamepad,  ///< View, plus controllers.
    full  ///< Everything.
  };

  /**
   * @brief Access given to a device. The default is what devices paired before levels existed have.
   */
  struct grant_t {
    level_e level = level_e::full;  ///< Access level.
    std::int64_t granted_at = 0;  ///< When it was given, in UTC seconds.
    std::int64_t expires_at = 0;  ///< When it ends, in UTC seconds; 0 for never.
  };

  /**
   * @brief A paired device.
   */
  struct device_t {
    std::string cert;  ///< Certificate, in the PEM form the TLS check produces.
    std::string uuid;  ///< Identifier of the device.
    std::string name;  ///< Name given by the owner.
    bool enabled;  ///< Whether the owner lets it connect.
    grant_t grant;  ///< Its access.
    std::optional<bool> before_leaving = {};  ///< Set when the host left the account that paired it: whether it is to be enabled again on joining.
  };

  /**
   * @brief A moment on both clocks: UTC, which the user can change, and one that only moves forward.
   */
  struct instant_t {
    std::int64_t utc;  ///< UTC seconds.
    std::chrono::steady_clock::time_point monotonic;  ///< Monotonic time.
  };

  /**
   * @brief Read both clocks.
   *
   * @return The current moment.
   */
  instant_t now();

  /**
   * @brief Make a grant that starts now.
   *
   * @param level Access level.
   * @param seconds How long it lasts; 0 for no end.
   * @param at Current moment.
   * @return The grant.
   */
  grant_t make_grant(level_e level, std::int64_t seconds, const instant_t &at = now());

  /**
   * @brief Access chosen by the owner in the web UI.
   */
  struct choice_t {
    std::optional<level_e> level;  ///< Level, if chosen.
    std::optional<std::int64_t> expires_in;  ///< Seconds it lasts, 0 for no end, if chosen.
  };

  /**
   * @brief Read `access` and `expires_in` from the body of a request.
   *
   * @param body Parsed body.
   * @return What it holds.
   * @throws std::invalid_argument When a value is not valid.
   */
  choice_t read_choice(const nlohmann::json &body);

  /**
   * @brief Live access of one device; a stream keeps it and sees every change.
   */
  class handle_t {
  public:
    /**
     * @brief Get the access the device has at a given moment.
     *
     * @param at Moment to check.
     * @return Its level, or `none` once it expired, was disabled or was removed.
     */
    level_e level(const instant_t &at = now()) const;

    /**
     * @brief Check whether temporary access has ended.
     * @details Show this instead of comparing `expires_at` with the clock: access that ended while the clock was
     * wrong stays ended until it is granted again, even if `expires_at` is still ahead.
     *
     * @param at Moment to check.
     * @return True once it expired, whether or not the device is enabled.
     */
    bool expired(const instant_t &at = now()) const;

  private:
    friend void sync(const std::vector<device_t> &devices, const instant_t &at);

    /**
     * @brief Check whether temporary access has ended. The handle must be locked.
     *
     * @param at Moment to check.
     * @return True once it expired.
     */
    bool has_ended(const instant_t &at) const;

    mutable std::mutex mutex;  ///< Protects the other members.
    grant_t grant {level_e::none};  ///< Current access.
    std::chrono::steady_clock::time_point counted_from;  ///< Monotonic time at which `remaining` was computed.
    std::int64_t remaining = 0;  ///< Seconds of access left at `counted_from`.
  };

  /**
   * @brief Apply the list of paired devices to every handle and log what changed.
   *
   * @param devices All paired devices. A certificate listed twice gets no access, as in the TLS check.
   * @param at Current moment.
   */
  void sync(const std::vector<device_t> &devices, const instant_t &at = now());

  /**
   * @brief Get the handle of a device.
   *
   * @param cert Certificate of the device, in the form given to sync().
   * @return Its handle, never null. A removed device that is paired again gets a new one.
   */
  std::shared_ptr<const handle_t> handle(std::string_view cert);

  /**
   * @brief Check whether a level may send an input packet.
   *
   * @param level Access level.
   * @param input_magic Packet type, in host byte order.
   * @return True when allowed. Unknown types need full access.
   */
  bool allows(level_e level, std::uint32_t input_magic);

  /**
   * @brief Check that launching an app runs no command on the host.
   *
   * @param app App as loaded, so including the global prep commands.
   * @return True when it only shows the desktop.
   */
  bool starts_nothing(const proc::ctx_t &app);

  /**
   * @brief Check whether a level may launch an entry of the app list, monitors aside.
   *
   * @param level Access level.
   * @param apps Configured apps.
   * @param appid Requested entry.
   * @return True with full access, or when the app starts nothing.
   */
  bool may_launch(level_e level, const std::vector<proc::ctx_t> &apps, int appid);

  /**
   * @brief Get the stored and exchanged name of a level.
   *
   * @param level Access level.
   * @return `none`, `view`, `gamepad` or `full`.
   */
  std::string_view to_string(level_e level);

  /**
   * @brief Read the name of a level that can be granted.
   *
   * @param name Name to read.
   * @return The level, or nothing unless it is `view`, `gamepad` or `full`.
   */
  std::optional<level_e> parse_level(std::string_view name);
}  // namespace remote_ultra::access
