/**
 * @file tools/remote_ultra_vdd.h
 * @brief Pure parts of the virtual display driver installer.
 */
#pragma once

// standard includes
#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// platform includes
// clang-format off: the others need Windows.h first
#include <Windows.h>
#include <SetupAPI.h>
// clang-format on

// local includes
#include "src/remote_ultra/windows/vdd_settings.h"

namespace remote_ultra::vdd {
  /// Process exit codes, read by the setup script and by people.
  enum exit_code_e : int {
    exit_ok = 0,  ///< Done, or nothing to do.
    exit_failed = 1,  ///< A Windows call failed; the message has its error code.
    exit_usage = 2,  ///< Wrong arguments.
    exit_not_trusted = 3,  ///< The publisher was declined, or could not be asked about.
    exit_foreign = 4,  ///< The driver is installed by someone else and was left alone.
    exit_reboot = ERROR_SUCCESS_REBOOT_REQUIRED,  ///< Done, but Windows needs a restart.
  };

  struct options_t {
    bool install;  ///< Install when true, uninstall when false.
    bool silent;  ///< Fail instead of showing the publisher prompt.
  };

  /**
   * @brief Parse the arguments after the program name.
   * @param args Arguments.
   * @return The options, or nothing when they are not valid.
   */
  inline std::optional<options_t> parse(std::span<const char *const> args) {
    if (args.size() == 1 && args[0] == std::string_view {"uninstall"}) {
      return options_t {false, true};
    }
    if (args.empty() || args.size() > 2 || args[0] != std::string_view {"install"}) {
      return std::nullopt;
    }
    if (args.size() == 2 && args[1] != std::string_view {"--silent"}) {
      return std::nullopt;
    }
    return options_t {true, args.size() == 2};
  }

  /**
   * @brief Look for a hardware id in a REG_MULTI_SZ value, ignoring case as Windows does.
   * @param multi_sz Null-separated ids, ended by an empty one.
   * @param id Hardware id.
   * @return `true` when the list has the id.
   */
  inline bool has_hardware_id(std::wstring_view multi_sz, std::wstring_view id) {
    while (!multi_sz.empty() && multi_sz.front() != L'\0') {
      const auto entry = multi_sz.substr(0, multi_sz.find(L'\0'));
      if (CompareStringOrdinal(entry.data(), static_cast<int>(entry.size()), id.data(), static_cast<int>(id.size()), TRUE) == CSTR_EQUAL) {
        return true;
      }
      multi_sz.remove_prefix(std::min(entry.size() + 1, multi_sz.size()));
    }
    return false;
  }

  /**
   * @brief Tell our device from one that another program created for the same driver.
   * @param instance_id Device instance id.
   * @return `true` when the device has the name we give it.
   */
  inline bool is_our_device(std::wstring_view instance_id) {
    const auto prefix = std::wstring {device_filter} + L'\\';
    const auto start = instance_id.substr(0, prefix.size());
    return CompareStringOrdinal(start.data(), static_cast<int>(start.size()), prefix.data(), static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
  }

  /**
   * @brief Decide whether another program set the driver up, even if only its settings are left.
   * @param instance_ids The driver's devices.
   * @param registered Settings folder the driver uses, or empty.
   * @param ours Our settings folder.
   * @return `true` when the driver is not ours to change.
   */
  inline bool is_foreign(std::span<const std::wstring> instance_ids, std::wstring_view registered, std::wstring_view ours) {
    if (registered.empty()) {
      return !instance_ids.empty();
    }
    return registered != ours || !std::ranges::all_of(instance_ids, is_our_device);
  }

  /**
   * @brief Turn the result of a Windows call into an exit code.
   * @param error Windows or SetupAPI error.
   * @return The exit code.
   */
  inline exit_code_e to_exit_code(DWORD error) {
    switch (error) {
      case ERROR_SUCCESS:
        return exit_ok;
      case ERROR_SUCCESS_REBOOT_REQUIRED:
        return exit_reboot;
      case ERROR_CANCELLED:
      case static_cast<DWORD>(ERROR_AUTHENTICODE_DISALLOWED):
      case static_cast<DWORD>(ERROR_AUTHENTICODE_TRUSTED_PUBLISHER):
      case static_cast<DWORD>(ERROR_AUTHENTICODE_TRUST_NOT_ESTABLISHED):
      case static_cast<DWORD>(ERROR_AUTHENTICODE_PUBLISHER_NOT_TRUSTED):
        return exit_not_trusted;
      default:
        return exit_failed;
    }
  }
}  // namespace remote_ultra::vdd
