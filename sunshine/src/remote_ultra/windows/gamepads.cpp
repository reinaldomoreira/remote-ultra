/**
 * @file src/remote_ultra/windows/gamepads.cpp
 * @brief Chooses the virtual gamepad driver of a Windows host and listens to its gamepads.
 */
// standard includes
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

// local includes
#include "gamepads.h"
#include "src/config.h"
#include "src/logging.h"

using namespace std::literals;

namespace remote_ultra::gamepads {
  void use_available_driver() {
    auto &input = config::input;
    if (input.gamepad_driver == config::GAMEPAD_DRIVER_VIGEMBUS || input.gamepad_driver == config::GAMEPAD_DRIVER_NONE) {
      return;
    }

    if (!input.gamepad_driver.empty()) {
      BOOST_LOG(warning) << "gamepad_driver = "sv << input.gamepad_driver << " is not available in this build; using ViGEmBus, which creates Xbox 360 and DualShock 4 gamepads"sv;
    }
    input.gamepad_driver = config::GAMEPAD_DRIVER_VIGEMBUS;
    if (input.gamepad != "x360"sv && input.gamepad != "ds4"sv) {
      input.gamepad = "auto";
    }
  }

  bool driver_search_t::due(const time_point now) const {
    return !missing_ || now >= next_;
  }

  bool driver_search_t::failed(const time_point now) {
    next_ = now + 5s;
    return !std::exchange(missing_, true);
  }

  void driver_search_t::found() {
    missing_ = false;
  }

  std::shared_ptr<_VIGEM_CLIENT_T> connect() {
    auto *client = vigem_alloc();
    if (!VIGEM_SUCCESS(vigem_connect(client))) {
      vigem_free(client);
      return nullptr;
    }
    return {client, [](PVIGEM_CLIENT connected) {
              vigem_disconnect(connected);
              vigem_free(connected);
            }};
  }

  std::stop_source listen(std::shared_ptr<_VIGEM_CLIENT_T> client, PVIGEM_TARGET target, std::function<void(const output_t &)> notify) {
    std::stop_source stop;
    std::thread {[client = std::move(client), target, notify = std::move(notify), stopped = stop.get_token()] {
      std::mutex mutex;
      std::condition_variable_any pause;
      // A gamepad may not be ready at once. One that fails for this long is gone.
      for (int failures = 0; failures < 20 && !stopped.stop_requested();) {
        output_t output {};
        VIGEM_ERROR status;
        // Both wait for the next output, or until the gamepad is unplugged.
        if (vigem_target_get_type(target) == DualShock4Wired) {
          DS4_OUTPUT_DATA data {};
          status = vigem_target_ds4_get_output(client.get(), target, &data);
          output = {data.LargeMotor, data.SmallMotor, data.LightbarColor};
        } else {
          XUSB_OUTPUT_DATA data {};
          status = vigem_target_x360_get_output(client.get(), target, &data);
          output = {data.LargeMotor, data.SmallMotor, {}};
        }

        if (VIGEM_SUCCESS(status)) {
          failures = 0;
          if (!stopped.stop_requested()) {
            BOOST_LOG(debug) << "Gamepad output: large motor "sv << (int) output.large_motor << ", small motor "sv << (int) output.small_motor;
            notify(output);
          }
          continue;
        }
        ++failures;
        std::unique_lock lock {mutex};
        pause.wait_for(lock, stopped, 100ms, [] {
          return false;
        });
      }
    }}.detach();
    return stop;
  }
}  // namespace remote_ultra::gamepads
