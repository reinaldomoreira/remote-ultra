/**
 * @file src/remote_ultra/windows/gamepads.h
 * @brief Chooses the virtual gamepad driver of a Windows host.
 */
#pragma once

#ifdef _WIN32
namespace remote_ultra::gamepads {
  /**
   * @brief Move settings that ask for a driver this build doesn't have to ViGEmBus. Logs it.
   */
  void use_available_driver();
}  // namespace remote_ultra::gamepads
#endif
