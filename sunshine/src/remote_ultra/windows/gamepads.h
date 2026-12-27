/**
 * @file src/remote_ultra/windows/gamepads.h
 * @brief Chooses the virtual gamepad driver of a Windows host and listens to its gamepads.
 */
#pragma once

#ifdef _WIN32
  // standard includes
  #include <chrono>
  #include <functional>
  #include <thread>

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
   * @brief Check whether ViGEmBus is there now, without opening it. Quick enough for each request of a client.
   *
   * @return True when Windows lists its device, which is where a new gamepad looks for it.
   */
  bool driver_present();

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
   * @param target The gamepad; only read during the call.
   * @param notify Called on that thread.
   * @return The thread, which ends soon after a stop is requested, whatever the gamepad does.
   */
  std::jthread listen(PVIGEM_TARGET target, std::function<void(const output_t &)> notify);
}  // namespace remote_ultra::gamepads
#endif
