/**
 * @file src/remote_ultra/windows/gamepads.cpp
 * @brief Chooses the virtual gamepad driver of a Windows host and listens to its gamepads.
 */
// standard includes
#include <array>
#include <cstddef>
#include <memory>
#include <utility>

// platform includes
#include <Windows.h>
// must come after Windows.h
#include <SetupAPI.h>
#include <winioctl.h>

// lib includes
#include <ViGEm/km/BusShared.h>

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

  bool driver_present() {
    const auto devices = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_BUSENUM_VIGEM, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    SP_DEVICE_INTERFACE_DATA device {.cbSize = sizeof(device)};
    const bool present = SetupDiEnumDeviceInterfaces(devices, nullptr, &GUID_DEVINTERFACE_BUSENUM_VIGEM, 0, &device) != FALSE;
    SetupDiDestroyDeviceInfoList(devices);
    return present;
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

  namespace {
    using handle_t = std::unique_ptr<void, decltype(&CloseHandle)>;

    /**
     * @brief Open the driver. It takes requests about a gamepad on any handle of the process that plugged it in.
     *
     * @return The driver, or `INVALID_HANDLE_VALUE`.
     */
    HANDLE open_driver() {
      HANDLE driver = INVALID_HANDLE_VALUE;
      const auto devices = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_BUSENUM_VIGEM, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
      SP_DEVICE_INTERFACE_DATA device {.cbSize = sizeof(device)};
      for (DWORD index = 0; driver == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(devices, nullptr, &GUID_DEVINTERFACE_BUSENUM_VIGEM, index, &device); ++index) {
        alignas(SP_DEVICE_INTERFACE_DETAIL_DATA_W) std::array<std::byte, 2048> buffer {};
        auto *detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buffer.data());
        detail->cbSize = sizeof(*detail);
        if (SetupDiGetDeviceInterfaceDetailW(devices, &device, detail, static_cast<DWORD>(buffer.size()), nullptr, nullptr)) {
          driver = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        }
      }
      SetupDiDestroyDeviceInfoList(devices);
      return driver;
    }
  }  // namespace

  std::jthread listen(PVIGEM_TARGET target, std::function<void(const output_t &)> notify) {
    return std::jthread {[serial = vigem_target_get_index(target), ds4 = vigem_target_get_type(target) == DualShock4Wired, notify = std::move(notify)](const std::stop_token &stopped) {
      const handle_t driver {open_driver(), CloseHandle};
      const handle_t wake {CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle};
      const handle_t done {CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle};
      const std::stop_callback on_stop {stopped, [&wake] {
                                          SetEvent(wake.get());
                                        }};

      // Waits for the next output, or for the stop.
      const auto request = [&](const DWORD code, auto &data) {
        OVERLAPPED io {};
        io.hEvent = done.get();
        if (DeviceIoControl(driver.get(), code, &data, sizeof(data), &data, sizeof(data), nullptr, &io)) {
          return true;
        }
        if (GetLastError() != ERROR_IO_PENDING) {
          return false;
        }
        const std::array events {wake.get(), done.get()};
        if (WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
          CancelIoEx(driver.get(), &io);
        }
        DWORD size;
        return GetOverlappedResult(driver.get(), &io, &size, TRUE) != FALSE;
      };

      while (!stopped.stop_requested()) {
        output_t output {};
        bool heard;
        if (ds4) {
          DS4_REQUEST_NOTIFICATION data;
          DS4_REQUEST_NOTIFICATION_INIT(&data, serial);
          heard = request(IOCTL_DS4_REQUEST_NOTIFICATION, data);
          output = {data.Report.LargeMotor, data.Report.SmallMotor, data.Report.LightbarColor};
        } else {
          XUSB_REQUEST_NOTIFICATION data;
          XUSB_REQUEST_NOTIFICATION_INIT(&data, serial);
          heard = request(IOCTL_XUSB_REQUEST_NOTIFICATION, data);
          output = {data.LargeMotor, data.SmallMotor, {}};
        }

        if (!heard) {
          // The gamepad may not be ready yet.
          WaitForSingleObject(wake.get(), 100);
        } else if (!stopped.stop_requested()) {
          BOOST_LOG(debug) << "Gamepad output: large motor "sv << (int) output.large_motor << ", small motor "sv << (int) output.small_motor;
          notify(output);
        }
      }
    }};
  }
}  // namespace remote_ultra::gamepads
