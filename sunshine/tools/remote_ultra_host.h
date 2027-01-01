/**
 * @file tools/remote_ultra_host.h
 * @brief Pure parts of the tool that turns the control of this computer on and off.
 */
#pragma once

// standard includes
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

// platform includes
#include <Windows.h>

namespace remote_ultra::host_tool {
  /// Process exit codes. The app and the installer's tests read them.
  enum exit_code_e : int {
    exit_ok = 0,  ///< Done, or nothing to do.
    exit_failed = 1,  ///< Something failed; both services and the settings are as they were before.
    exit_usage = 2,  ///< Wrong arguments, or this computer was never set up.
    exit_stock = 3,  ///< Stock Sunshine is in the way; nothing was changed.
    exit_not_restored = 4,  ///< Something failed, and so did putting the earlier state back.
    exit_import = 5,  ///< The settings of stock Sunshine could not be copied; everything is as it was before.
  };

  enum class command_e {
    on,  ///< Let this computer be controlled.
    off,  ///< Stop that.
    allow,  ///< Accept the key of the app.
  };

  struct options_t {
    command_e command;
    bool replace_stock = false;  ///< Turn stock Sunshine off.
    std::string key_hash;  ///< SHA-256 of the app's key in hexadecimal, or empty.
  };

  /// What a service did before this tool touched it.
  struct service_state_t {
    DWORD start_type = SERVICE_DISABLED;
    bool delayed = false;  ///< Starts some time after Windows.
    bool running = false;
  };

  /**
   * @brief Check a hash before it is written with full rights.
   * @param text Text from the command line.
   * @return `true` for 64 lowercase hexadecimal digits.
   */
  inline bool is_hash(std::string_view text) {
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
  }

  /**
   * @brief Parse the arguments after the program name.
   * @param args Arguments.
   * @return The options, or nothing when they are not valid.
   */
  inline std::optional<options_t> parse(std::span<const char *const> args) {
    if (args.empty()) {
      return std::nullopt;
    }
    options_t options {};
    const std::string_view command = args[0];
    if (command == "on") {
      options.command = command_e::on;
    } else if (command == "off") {
      options.command = command_e::off;
    } else if (command == "allow") {
      options.command = command_e::allow;
    } else {
      return std::nullopt;
    }
    for (std::size_t i = 1; i < args.size(); ++i) {
      const std::string_view arg = args[i];
      if (arg == "--replace-stock" && options.command == command_e::on && !options.replace_stock) {
        options.replace_stock = true;
      } else if (arg == "--key-hash" && options.command != command_e::off && options.key_hash.empty() && i + 1 < args.size() && is_hash(args[i + 1])) {
        options.key_hash = args[++i];
      } else {
        return std::nullopt;
      }
    }
    if (options.command == command_e::allow && options.key_hash.empty()) {
      return std::nullopt;
    }
    return options;
  }

  /**
   * @brief Decide whether stock Sunshine would compete with our host, now or after a restart.
   * @param stock State of its service.
   * @return `true` when it has to be turned off first.
   */
  inline bool is_in_the_way(const service_state_t &stock) {
    return stock.running || stock.start_type != SERVICE_DISABLED;
  }

  /**
   * @brief Decide from the TCP ports in use whether our host works.
   * @details A host that finds one of its ports taken may listen on the others for a moment before it ends. The user can change
   * the first port, and the others keep their distance to it.
   * @param ours Ports on which our host listens.
   * @param others Ports on which any other program listens.
   * @return `true` when our host alone has all that it needs.
   */
  inline bool is_serving(const std::set<std::uint16_t> &ours, const std::set<std::uint16_t> &others) {
    return std::ranges::any_of(ours, [&](const int first) {
      // nvhttp::PORT_HTTPS, nvhttp::PORT_HTTP, confighttp::PORT_HTTPS and rtsp_stream::RTSP_SETUP_PORT
      return std::ranges::all_of(std::array {first - 5, first, first + 1, first + 21}, [&](const int port) {
        return port > 0 && port <= 0xFFFF && ours.contains(static_cast<std::uint16_t>(port)) && !others.contains(static_cast<std::uint16_t>(port));
      });
    });
  }
}  // namespace remote_ultra::host_tool
