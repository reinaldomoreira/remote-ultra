/**
 * @file src/remote_ultra/windows/vdd_settings.h
 * @brief What the host and its driver installer, tools/remote_ultra_vdd.cpp, agree on.
 */
#pragma once

// standard includes
#include <array>
#include <filesystem>
#include <memory>
#include <string>

// platform includes
// clang-format off: the others need Windows.h first
#include <Windows.h>
#include <KnownFolders.h>
#include <ShlObj.h>
// clang-format on

namespace remote_ultra::vdd {
  /// The installer creates its device under this name, so its instance ids start with it.
  constexpr auto device_filter = L"ROOT\\MttVDD";

  // The driver reads its settings folder from this value.
  constexpr auto settings_key = L"SOFTWARE\\MikeTheTech\\VirtualDisplayDriver";
  constexpr auto settings_value = L"VDDPATH";

  /**
   * @brief Get our settings folder.
   * @details Program Files keeps it readable by the driver and writable only by administrators and the service.
   * @return The folder, or an empty path on failure.
   */
  inline std::filesystem::path settings_dir() {
    PWSTR base = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_ProgramFilesX64, 0, nullptr, &base);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard {base, CoTaskMemFree};
    return SUCCEEDED(result) ? std::filesystem::path {base} / L"Remote Ultra" / L"Virtual Display" : std::filesystem::path {};
  }

  /**
   * @brief Read the folder the driver uses, ours or not.
   * @return The folder, empty when none is set, or "?" when the value can't be read.
   */
  inline std::wstring registered_dir() {
    std::array<wchar_t, MAX_PATH> value {};
    DWORD size = sizeof(value);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, settings_key, settings_value, RRF_RT_REG_SZ, nullptr, value.data(), &size);
    return status == ERROR_SUCCESS ? value.data() : status == ERROR_FILE_NOT_FOUND ? L"" :
                                                                                     L"?";
  }
}  // namespace remote_ultra::vdd
