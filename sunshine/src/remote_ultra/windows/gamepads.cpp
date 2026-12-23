/**
 * @file src/remote_ultra/windows/gamepads.cpp
 * @brief Chooses the virtual gamepad driver of a Windows host.
 */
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

    BOOST_LOG(warning) << "gamepad_driver = "sv << input.gamepad_driver << " is not available in this build; using ViGEmBus, which creates Xbox 360 and DualShock 4 gamepads"sv;
    input.gamepad_driver = config::GAMEPAD_DRIVER_VIGEMBUS;
    if (input.gamepad != "x360"sv && input.gamepad != "ds4"sv) {
      input.gamepad = "auto";
    }
  }
}  // namespace remote_ultra::gamepads
