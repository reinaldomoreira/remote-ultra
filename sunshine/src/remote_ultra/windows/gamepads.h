/**
 * @file src/remote_ultra/windows/gamepads.h
 * @brief Chooses the virtual gamepad driver of a Windows host and listens to its gamepads.
 */
#pragma once

#ifdef _WIN32
  // standard includes
  #include <chrono>
  #include <functional>
  #include <memory>
  #include <stop_token>

  // platform includes
  #include <Windows.h>

  // lib includes
  #include <ViGEm/Client.h>

namespace remote_ultra::gamepads {
  /**
   * @brief Use ViGEmBus when the settings ask for a driver this build doesn't have. Logs it.
   */
  void use_available_driver();

  /**
   * @brief Limits how often a gamepad that could not be created is tried again: each of its packets asks for it.
   */
  class driver_search_t {
  public:
    using time_point = std::chrono::steady_clock::time_point;  ///< Clock of the searches.

    /**
     * @brief Check whether it is time to try again.
     *
     * @param now Current time.
     * @return True when the last failure is long enough ago.
     */
    bool due(time_point now) const;

    /**
     * @brief Note that the driver was missing or failed.
     *
     * @param now Current time.
     * @return True for the first failure since the driver last worked: the one to warn about.
     */
    bool failed(time_point now);

    /**
     * @brief Note that the driver created a gamepad.
     */
    void found();

  private:
    time_point next_ {};
    bool missing_ = false;
  };

  /**
   * @brief Connect to ViGEmBus. The connection closes when its last owner is gone, listeners included.
   *
   * @return The connection, or null when the driver is not installed or not running.
   */
  std::shared_ptr<_VIGEM_CLIENT_T> connect();

  /**
   * @brief What a game sent to a gamepad.
   */
  struct output_t {
    UCHAR large_motor;  ///< Strength of the large motor.
    UCHAR small_motor;  ///< Strength of the small motor.
    DS4_LIGHTBAR_COLOR color;  ///< Light bar; black on an Xbox 360 gamepad.
  };

  /**
   * @brief Pass on what games send to a plugged gamepad, from a thread of its own.
   *
   * @param client Connection of the gamepad, kept open until the thread ends.
   * @param target The gamepad. Its memory must stay valid for as long as the connection.
   * @param notify Called on that thread, and possibly once more just after the stop.
   * @return Stops the thread. Request it before the gamepad is unplugged, which wakes the thread.
   */
  std::stop_source listen(std::shared_ptr<_VIGEM_CLIENT_T> client, PVIGEM_TARGET target, std::function<void(const output_t &)> notify);
}  // namespace remote_ultra::gamepads
#endif
