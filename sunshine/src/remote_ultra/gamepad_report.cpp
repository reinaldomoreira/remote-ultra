/**
 * @file src/remote_ultra/gamepad_report.cpp
 * @brief Tells our clients whether this host can create gamepads, so that they can tell the player.
 */
// standard includes
#include <string>

// local includes
#include "gamepad_report.h"
#include "keys.h"
#include "src/config.h"
#ifdef _WIN32
  #include "windows/gamepads.h"
#endif

namespace remote_ultra::gamepads {
  std::string_view report(const std::string_view host, const bool enabled, const bool has_driver) {
    if (host == "macos") {
      return "unsupported";
    }
    // A Linux host only finds out when it creates one
    if (host != "windows" || !enabled) {
      return {};
    }
    return has_driver ? "yes" : "no-driver";
  }

  void add_server_info(boost::property_tree::ptree &tree) {
    const bool enabled = config::input.controller && config::input.gamepad_driver != config::GAMEPAD_DRIVER_NONE;
#ifdef _WIN32
    const bool has_driver = enabled && driver_present();
#else
    const bool has_driver = false;
#endif
    if (const auto value = report(keys::platform, enabled, has_driver); !value.empty()) {
      tree.put("root.RemoteUltraGamepads", std::string {value});
    }
  }
}  // namespace remote_ultra::gamepads
