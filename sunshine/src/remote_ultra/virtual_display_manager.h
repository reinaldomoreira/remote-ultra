/**
 * @file src/remote_ultra/virtual_display_manager.h
 * @brief Lifetime of the virtual monitors, and the hooks the host calls besides attach() and startup().
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// lib includes
#include <boost/property_tree/ptree_fwd.hpp>

// local includes
#include "virtual_display.h"

namespace remote_ultra::virtual_display {
  /**
   * @brief Settings the manager reads on every use.
   */
  struct settings_t {
    bool privacy_mode;  ///< Darken the physical monitors while a client is connected.
    bool lock_on_disconnect;  ///< Lock the host when the last virtual monitor goes away.
    std::chrono::milliseconds keep;  ///< How long an unused monitor waits for its client to return.
    std::string privacy_blocker;  ///< Why this host must refuse privacy mode; empty when it can offer it.
  };

  /**
   * @brief What the manager needs from the outside, replaced by fakes in tests.
   */
  struct environment_t {
    std::function<std::unique_ptr<backend_t>()> make_backend;  ///< Creates the backend, or returns null.
    std::function<settings_t()> settings;  ///< Returns the current settings.
    std::function<void(std::chrono::milliseconds, std::function<void()>)> later;  ///< Runs a function after a delay, never inline.
    std::function<bool()> settle_displays;  ///< Finishes display changes that would later undo a new monitor; returns whether there were any.
    std::function<std::string()> blocker = []() {
      return std::string {};
    };  ///< Explains a missing backend to the client, if a setting is the reason.
  };

  /**
   * @brief Decides who gets a virtual monitor and removes it after its last lease.
   */
  class manager_t: public std::enable_shared_from_this<manager_t> {
  public:
    /**
     * @brief Create a manager; it must be owned by a shared pointer, which every lease copies.
     *
     * @param environment Outside world.
     */
    explicit manager_t(environment_t environment);

    /**
     * @brief Implementation of virtual_display::attach().
     *
     * @param session Session about to start.
     * @param others_streaming Whether other sessions are active.
     * @return Why the session must be refused, or nothing.
     */
    std::optional<std::string> attach(rtsp_stream::launch_session_t &session, bool others_streaming);

    /**
     * @brief Implementation of virtual_display::startup().
     *
     * @param headless_monitor Whether a host without a physical display gets a monitor.
     * @return Lease of that monitor, or null.
     */
    std::shared_ptr<void> startup(bool headless_monitor);

    /**
     * @brief Decide about a session that may not have a virtual monitor of its own.
     *
     * @param appid Application id it asked for.
     * @return Why the session must be refused, or nothing.
     */
    std::optional<std::string> admit_limited(int appid) const;

    /**
     * @brief Implementation of virtual_display::privacy_lost().
     *
     * @return Whether it is.
     */
    bool privacy_lost() const;

    /**
     * @brief Implementation of virtual_display::is_lease().
     *
     * @param lease What keeps a session's monitor alive, if anything.
     * @return Whether it is one of ours.
     */
    bool is_lease(const std::shared_ptr<void> &lease) const;

    /**
     * @brief Implementation of virtual_display::started().
     *
     * @param lease What keeps the session's monitor alive, if anything.
     */
    void started(const std::shared_ptr<void> &lease);

    /**
     * @brief Check whether this host can create virtual monitors right now.
     *
     * @return Whether there is a backend.
     */
    bool available();

    /**
     * @brief Check whether any virtual monitor exists. Never waits.
     *
     * @return Whether one does.
     */
    bool in_use() const;

    /**
     * @brief Implementation of virtual_display::leased().
     *
     * @return Whether a session holds a monitor.
     */
    bool leased();

    /**
     * @brief Implementation of virtual_display::selectors().
     *
     * @return One selector per monitor.
     */
    std::vector<std::string> selectors();

    /**
     * @brief Remove every monitor and the backend, for good: later sessions get none.
     */
    void shutdown();

  private:
    struct slot_t {
      std::uint64_t lease;
      std::string client;
      request_t request;
      std::unique_ptr<monitor_t> monitor;
      bool held;
    };

    using slots_t = std::vector<slot_t>;

    // All of these expect mutex_ to be held.
    backend_t *backend();
    slots_t::iterator find(std::uint64_t lease);
    std::expected<slots_t::iterator, std::string> acquire(const std::string &client, request_t request);
    void set_primary(slot_t &slot);
    void erase(slots_t::iterator slot);
    void remove(slots_t::iterator slot);
    void lock_if_used();
    void relight();
    void watch_screens();
    void settle_later();

    std::shared_ptr<void> lease(std::uint64_t id, bool keep);

    environment_t env_;
    std::mutex mutex_;
    std::unique_ptr<backend_t> backend_;
    slots_t slots_;
    std::atomic_bool in_use_ = false;  // mirrors slots_, for callers that must not wait for a monitor being created
    std::uint64_t last_lease_ = 0;
    bool dark_ = false;  // the physical monitors may be off
    bool watching_ = false;  // a check of the physical monitors is scheduled
    bool settling_ = false;  // a call of settle() is scheduled
    std::atomic_bool used_ = false;  // a client saw a monitor since the last lock
    bool stopped_ = false;  // shutdown() ran
  };

  /**
   * @brief Check whether an application id is the virtual monitor's entry of the app list.
   *
   * @param appid Application id requested by the client.
   * @return Whether it is.
   */
  bool is_entry(int appid);

  /**
   * @brief Add the virtual monitor's entry to the app list, if this host can create one.
   *
   * @param apps Root node of the app list.
   */
  void append_entry(boost::property_tree::ptree &apps);

  /**
   * @brief Check whether this host can create virtual monitors right now.
   *
   * @return Whether there is a backend.
   */
  bool available();

  /**
   * @brief Check whether any virtual monitor exists, which restoring the display configuration would drop.
   *
   * @return Whether one does. Never waits.
   */
  bool in_use();

  /**
   * @brief Check whether a session has a virtual monitor, also before its stream starts. Unlike in_use(), it leaves
   *        out monitors that only wait for their client to return. Waits for one that is being created.
   *
   * @return Whether one does.
   */
  bool leased();

  /**
   * @brief Check whether privacy mode is on without a virtual monitor, so that the host's screens show what is streamed.
   *
   * @return Whether that is so. Never waits.
   */
  bool privacy_lost();

  /**
   * @brief Check whether what keeps a session's monitor alive keeps a virtual one. Never waits.
   *
   * @param lease The session's `display_lease`.
   * @return Whether it does.
   */
  bool is_lease(const std::shared_ptr<void> &lease);

  /**
   * @brief Note that a session started. Only then does the host lock once its virtual monitor is gone. Never waits.
   *
   * @param lease The session's `display_lease`.
   */
  void started(const std::shared_ptr<void> &lease);

  /**
   * @brief List the live virtual monitors. Waits for one that is being created.
   *
   * @return Their selectors, which name them on the capture side.
   */
  std::vector<std::string> selectors();

  /**
   * @brief Remove every monitor; call it on exit, once no session runs. A launch that is still being handled gets none.
   */
  void shutdown();
}  // namespace remote_ultra::virtual_display
