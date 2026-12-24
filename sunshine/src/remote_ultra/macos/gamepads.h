/**
 * @file src/remote_ultra/macos/gamepads.h
 * @brief A Mac host has no gamepads: the only driver for them needs a paid license.
 */
#pragma once

// local includes
#include "src/config.h"
#include "src/logging.h"

namespace remote_ultra::gamepads {
  /**
   * @brief Turn gamepad input off, so that the packets of a client's gamepad are dropped without a message.
   */
  inline void turn_off() {
    auto &input = config::input;
    if (input.controller && !input.gamepad_driver.empty() && input.gamepad_driver != config::GAMEPAD_DRIVER_NONE) {
      BOOST_LOG(info) << "gamepad_driver = " << input.gamepad_driver << " has no effect: a Mac host has no gamepads in this version";
    }
    input.controller = false;
  }
}  // namespace remote_ultra::gamepads
