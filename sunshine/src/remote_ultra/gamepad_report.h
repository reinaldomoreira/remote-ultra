/**
 * @file src/remote_ultra/gamepad_report.h
 * @brief Tells our clients whether this host can create gamepads, so that they can tell the player.
 */
#pragma once

// standard includes
#include <string_view>

// lib includes
#include <boost/property_tree/ptree.hpp>

namespace remote_ultra::gamepads {
  /**
   * @brief Choose the value of the `RemoteUltraGamepads` element of serverinfo.
   *
   * @param host Host operating system, one of the values of `keys::platform`.
   * @param enabled Whether the settings allow gamepads. Always false on a Mac host.
   * @param has_driver Whether the driver of a Windows host is there now.
   * @return `yes`, `no-driver` or `unsupported`; empty to send nothing: the owner turned gamepads off, or it is not known.
   */
  std::string_view report(std::string_view host, bool enabled, bool has_driver);

  /**
   * @brief Add the element to a serverinfo response.
   *
   * @param tree Response; stock clients ignore the element.
   */
  void add_server_info(boost::property_tree::ptree &tree);
}  // namespace remote_ultra::gamepads
