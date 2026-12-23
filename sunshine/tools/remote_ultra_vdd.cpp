/**
 * @file tools/remote_ultra_vdd.cpp
 * @brief Installs and removes the bundled Virtual Display Driver. Needs administrator rights.
 */
// Defines the GUIDs and property keys used below in this file.
#define INITGUID

// standard includes
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

// platform includes
// clang-format off: the others need Windows.h first
#include <Windows.h>
#include <cfgmgr32.h>
#include <devguid.h>
#include <devpkey.h>
#include <newdev.h>
#include <SetupAPI.h>
// clang-format on

// local includes
#include "remote_ultra_vdd.h"

namespace fs = std::filesystem;
using namespace remote_ultra::vdd;

namespace {
  constexpr std::wstring_view hardware_id = L"Root\\MttVDD";

  struct device_t {
    SP_DEVINFO_DATA data;
    std::wstring instance_id;
  };

  using device_set_t = std::unique_ptr<std::remove_pointer_t<HDEVINFO>, decltype(&SetupDiDestroyDeviceInfoList)>;

  DWORD report(const char *step, DWORD error) {
    if (error != ERROR_SUCCESS && error != ERROR_SUCCESS_REBOOT_REQUIRED) {
      std::fprintf(stderr, "%s failed: error 0x%08lX\n", step, error);
    }
    return error;
  }

  DWORD last_error(const char *step) {
    return report(step, GetLastError());
  }

  DWORD find_devices(const device_set_t &set, std::vector<device_t> &devices) {
    if (set.get() == INVALID_HANDLE_VALUE) {
      return last_error("Listing devices");
    }
    SP_DEVINFO_DATA device {.cbSize = sizeof(device)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set.get(), i, &device); ++i) {
      std::array<wchar_t, 1024> ids {};
      if (SetupDiGetDeviceRegistryPropertyW(set.get(), &device, SPDRP_HARDWAREID, nullptr, reinterpret_cast<PBYTE>(ids.data()), sizeof(ids), nullptr) && has_hardware_id({ids.data(), ids.size()}, hardware_id)) {
        std::array<wchar_t, MAX_DEVICE_ID_LEN + 1> instance_id {};
        if (!SetupDiGetDeviceInstanceIdW(set.get(), &device, instance_id.data(), instance_id.size(), nullptr)) {
          return last_error("Listing devices");
        }
        devices.emplace_back(device, instance_id.data());
      }
    }
    return GetLastError() == ERROR_NO_MORE_ITEMS ? ERROR_SUCCESS : last_error("Listing devices");
  }

  device_set_t root_devices() {
    return {SetupDiGetClassDevsW(nullptr, L"ROOT", nullptr, DIGCF_ALLCLASSES), SetupDiDestroyDeviceInfoList};
  }

  DWORD create_device(const device_set_t &set, SP_DEVINFO_DATA &device) {
    // REG_MULTI_SZ: the literal's own terminator is the second one.
    constexpr wchar_t ids[] = L"Root\\MttVDD\0";
    if (!SetupDiCreateDeviceInfoW(set.get(), L"MttVDD", &GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DICD_GENERATE_ID, &device) || !SetupDiSetDeviceRegistryPropertyW(set.get(), &device, SPDRP_HARDWAREID, reinterpret_cast<const BYTE *>(ids), sizeof(ids)) || !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set.get(), &device)) {
      return last_error("Creating the device");
    }
    return ERROR_SUCCESS;
  }

  /// Install the staged driver on a device and leave it disabled, so that no monitor appears until the host wants one.
  DWORD set_up_device(const device_set_t &set, SP_DEVINFO_DATA &device) {
    BOOL reboot = FALSE;
    if (!DiInstallDevice(nullptr, set.get(), &device, nullptr, DIIDFLAG_NOFINISHINSTALLUI, &reboot)) {
      return last_error("Installing the driver on the device");
    }
    const auto result = CM_Disable_DevNode(device.DevInst, CM_DISABLE_UI_NOT_OK | CM_DISABLE_PERSIST);
    if (result == CR_NEED_RESTART) {
      reboot = TRUE;
    } else if (result != CR_SUCCESS) {
      // Most of these codes, "a program still uses it" among them, have no Windows error.
      std::fprintf(stderr, "Windows answered CONFIGRET %lu.\n", result);
      return report("Disabling the device", CM_MapCrToWin32Err(result, ERROR_GEN_FAILURE));
    }
    return reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS;
  }

  /// Remove our devices, their driver package if nothing else uses it, the registry value and the settings folder.
  DWORD remove_driver(const fs::path &dir) {
    const auto set = root_devices();
    std::vector<device_t> devices;
    if (const auto error = find_devices(set, devices)) {
      return error;
    }
    std::erase_if(devices, [](const auto &device) {
      return !is_our_device(device.instance_id);
    });

    BOOL reboot = FALSE;
    std::vector<std::wstring> packages;
    for (auto &[device, instance_id] : devices) {
      std::array<wchar_t, MAX_PATH> inf {};
      DEVPROPTYPE type;
      if (SetupDiGetDevicePropertyW(set.get(), &device, &DEVPKEY_Device_DriverInfPath, &type, reinterpret_cast<PBYTE>(inf.data()), sizeof(inf), nullptr, 0)) {
        packages.emplace_back(inf.data());
      }
      BOOL device_reboot = FALSE;
      if (!DiUninstallDevice(nullptr, set.get(), &device, 0, &device_reboot)) {
        return last_error("Removing the device");
      }
      reboot |= device_reboot;
    }

    DWORD failure = ERROR_SUCCESS;
    for (const auto &package : packages) {
      if (!SetupUninstallOEMInfW(package.c_str(), 0, nullptr) && GetLastError() != static_cast<DWORD>(ERROR_INF_IN_USE_BY_DEVICES)) {
        failure = last_error("Removing the driver package");
      }
    }
    if (dir == registered_dir()) {
      if (const auto error = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, settings_key, settings_value)) {
        failure = report("Removing the registry value", error);
      }
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (ec) {
      failure = report("Removing the settings folder", ec.value());
    }
    fs::remove(dir.parent_path(), ec);  // Stays when something else is in it.
    return failure ? failure : reboot ? ERROR_SUCCESS_REBOOT_REQUIRED :
                                        ERROR_SUCCESS;
  }

  int install(const fs::path &inf, const fs::path &dir) {
    const auto set = root_devices();
    std::vector<device_t> devices;
    if (const auto error = find_devices(set, devices)) {
      return to_exit_code(error);
    }
    std::vector<std::wstring> instance_ids;
    for (const auto &device : devices) {
      instance_ids.push_back(device.instance_id);
    }
    if (is_foreign(instance_ids, registered_dir(), dir.native())) {
      std::fputs("Virtual Display Driver was set up by another program and was left unchanged.\nIf that program is gone, delete the registry value VDDPATH in HKLM\\SOFTWARE\\MikeTheTech\\VirtualDisplayDriver and try again.\n", stderr);
      return exit_foreign;
    }

    // Shows the publisher prompt, so it comes before any other change.
    std::array<wchar_t, MAX_PATH> staged {};
    PWSTR package = nullptr;
    if (!SetupCopyOEMInfW(inf.c_str(), nullptr, SPOST_PATH, 0, staged.data(), staged.size(), nullptr, &package)) {
      const auto code = to_exit_code(last_error("Adding the driver to Windows"));
      if (code == exit_not_trusted && !devices.empty()) {
        std::puts("Kept the virtual display driver that is already installed.");
        return exit_ok;
      }
      if (code == exit_not_trusted) {
        std::fputs("The driver's publisher is not trusted, so virtual monitors are unavailable. Everything else works.\nTo add them later, run \"remote_ultra_vdd.exe install\" as administrator and accept the prompt.\n", stderr);
      }
      return code;
    }

    const bool fresh = devices.empty();
    const auto error = [&]() -> DWORD {
      std::error_code ec;
      fs::create_directories(dir, ec);
      if (ec) {
        return report("Creating the settings folder", ec.value());
      }
      const auto &path = dir.native();
      if (const auto status = RegSetKeyValueW(HKEY_LOCAL_MACHINE, settings_key, settings_value, REG_SZ, path.c_str(), static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t)))) {
        return report("Writing the registry value", status);
      }

      if (fresh) {
        const device_set_t created {SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_DISPLAY, nullptr), SetupDiDestroyDeviceInfoList};
        if (created.get() == INVALID_HANDLE_VALUE) {
          return last_error("Creating the device");
        }
        SP_DEVINFO_DATA device {.cbSize = sizeof(device)};
        const auto status = create_device(created, device);
        return status ? status : set_up_device(created, device);
      }

      DWORD result = ERROR_SUCCESS;
      for (auto &[device, instance_id] : devices) {
        const auto status = set_up_device(set, device);
        if (status && status != ERROR_SUCCESS_REBOOT_REQUIRED) {
          return status;
        }
        result = status ? status : result;
      }
      return result;
    }();

    const auto code = to_exit_code(error);
    if (fresh && code != exit_ok && code != exit_reboot) {
      std::fputs("Undoing the installation.\n", stderr);
      remove_driver(dir);
      // Already gone when the device had it installed.
      SetupUninstallOEMInfW(package, 0, nullptr);
    }
    return code;
  }

  int uninstall(const fs::path &dir) {
    // The folder is also proof: another program may have changed the registry value since.
    std::error_code ec;
    if (dir != registered_dir() && !fs::exists(dir, ec)) {
      std::puts("The virtual display driver was not installed by this program; nothing to remove.");
      return exit_ok;
    }
    return to_exit_code(remove_driver(dir));
  }
}  // namespace

int main(int argc, char *argv[]) {
  const auto options = parse({argv + 1, static_cast<std::size_t>(std::max(argc - 1, 0))});
  if (!options) {
    std::fputs("Usage: remote_ultra_vdd install [--silent] | uninstall\n", stderr);
    return exit_usage;
  }

  // Services and MSI actions run in session 0, where a prompt would wait forever unseen.
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  SetupSetNonInteractiveMode(options->silent || session == 0);

  const auto dir = settings_dir();
  std::array<wchar_t, MAX_PATH> exe {};
  const auto length = GetModuleFileNameW(nullptr, exe.data(), exe.size());
  if (dir.empty() || length == 0 || length == exe.size()) {
    std::fputs("Could not find the program folders.\n", stderr);
    return exit_failed;
  }

  const auto root = fs::path {exe.data()}.parent_path().parent_path();
  const auto code = options->install ? install(root / L"drivers" / L"virtual-display" / L"MttVDD.inf", dir) : uninstall(dir);
  if (code == exit_reboot) {
    std::puts("Restart Windows to finish.");
  }
  return code;
}
