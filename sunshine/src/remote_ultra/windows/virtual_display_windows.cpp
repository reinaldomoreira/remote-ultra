/**
 * @file src/remote_ultra/windows/virtual_display_windows.cpp
 * @brief Virtual monitors on Windows, through the Virtual Display Driver.
 */
// standard includes
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <ranges>
#include <thread>
#include <utility>

// platform includes
#include <Windows.h>
#include <cfgmgr32.h>
#include <ShlObj.h>
#include <WtsApi32.h>

// lib includes
#include <display_device/windows/win_api_layer.h>
#include <display_device/windows/win_display_device.h>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/windows/misc.h"
#include "virtual_display_windows.h"

namespace fs = std::filesystem;
namespace dd = display_device;
using namespace std::literals;

namespace remote_ultra::virtual_display {
  std::vector<driver_mode_t> driver_modes(std::span<const request_t> requests) {
    std::vector<driver_mode_t> modes;
    for (const auto &request : requests) {
      modes.emplace_back(request.width, request.height, request.refresh_mhz);
      modes.emplace_back(request.width, request.height, std::max((request.refresh_mhz + 500) / 1000, 1) * 1000);
    }
    std::ranges::sort(modes);
    const auto repeated = std::ranges::unique(modes);
    modes.erase(repeated.begin(), repeated.end());
    return modes;
  }

  std::string driver_settings(std::size_t count, std::span<const driver_mode_t> modes, std::string_view gpu) {
    std::string gpu_name;
    for (const char c : gpu.empty() ? "default"sv : gpu) {
      if (c == '&') {
        gpu_name += "&amp;";
      } else if (c == '<') {
        gpu_name += "&lt;";
      } else {
        gpu_name += c;
      }
    }

    std::string resolutions;
    for (const auto &mode : modes) {
      resolutions += std::format("<resolution><width>{}</width><height>{}</height><refresh_rate>{}.{:03}</refresh_rate></resolution>\n", mode.width, mode.height, mode.refresh_mhz / 1000, mode.refresh_mhz % 1000);
    }

    // Without the hardware cursor Windows draws the pointer into the picture, and the stream shows it twice.
    return std::format(R"(<?xml version="1.0" encoding="utf-8"?>
<vdd_settings>
<monitors><count>{}</count></monitors>
<gpu><friendlyname>{}</friendlyname></gpu>
<resolutions>
{}</resolutions>
<colour><ColourFormat>RGB</ColourFormat></colour>
<cursor><HardwareCursor>true</HardwareCursor><CursorMaxX>128</CursorMaxX><CursorMaxY>128</CursorMaxY><AlphaCursorSupport>true</AlphaCursorSupport><XorCursorSupportLevel>2</XorCursorSupportLevel></cursor>
</vdd_settings>
)",
                       count, gpu_name, resolutions);
  }

  dd::ActiveTopology without(dd::ActiveTopology topology, const dd::StringSet &removed) {
    for (auto &group : topology) {
      std::erase_if(group, [&](const auto &id) {
        return removed.contains(id);
      });
    }
    std::erase_if(topology, [](const auto &group) {
      return group.empty();
    });
    return topology;
  }

  namespace {
    dd::StringSet virtual_ids(const dd::EnumeratedDeviceList &devices) {
      dd::StringSet ids;
      for (const auto &device : devices) {
        if (device.m_edid && device.m_edid->m_manufacturer_id == "MTT" && device.m_edid->m_product_code == "1337") {
          ids.insert(device.m_device_id);
        }
      }
      return ids;
    }
  }  // namespace

  std::optional<dd::ActiveTopology> physical_screens(const dd::ActiveTopology &topology, const dd::EnumeratedDeviceList &devices) {
    dd::StringSet on;
    for (const auto &device : devices) {
      // Only active displays have a name.
      if (device.m_info || !device.m_display_name.empty()) {
        on.insert(device.m_device_id);
      }
    }
    dd::StringSet listed;
    for (const auto &id : topology | std::views::join) {
      listed.insert(id);
    }
    if (on != listed) {
      return std::nullopt;
    }
    return without(topology, virtual_ids(devices));
  }

  namespace {
    // Agreed with the installer, tools/remote_ultra_vdd.cpp: it creates the device under this name, leaves it
    // disabled, and points the driver's registry value to our settings folder.
    constexpr auto device_filter = L"ROOT\\MttVDD";
    constexpr auto settings_key = L"SOFTWARE\\MikeTheTech\\VirtualDisplayDriver";
    constexpr auto settings_value = L"VDDPATH";
    constexpr auto settings_subdir = L"Remote Ultra\\Virtual Display";

    template<class Predicate>
    bool wait_until(std::chrono::milliseconds timeout, Predicate &&done) {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) {
          return false;
        }
        std::this_thread::sleep_for(50ms);
      }
      return true;
    }

    /**
     * @brief Find the driver's settings folder.
     * @return The folder, or an empty path when our installer did not set the driver up.
     */
    fs::path settings_dir() {
      PWSTR base = nullptr;
      const auto result = SHGetKnownFolderPath(FOLDERID_ProgramFilesX64, 0, nullptr, &base);
      const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard {base, CoTaskMemFree};
      if (FAILED(result)) {
        return {};
      }
      const auto ours = fs::path {base} / settings_subdir;
      std::array<wchar_t, MAX_PATH> value {};
      DWORD size = sizeof(value);
      const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, settings_key, settings_value, RRF_RT_REG_SZ, nullptr, value.data(), &size);
      return status == ERROR_SUCCESS && ours == value.data() ? ours : fs::path {};
    }

    std::optional<DEVINST> find_device() {
      std::array<wchar_t, 4096> ids {};
      DEVINST device;
      if (CM_Get_Device_ID_ListW(device_filter, ids.data(), ids.size(), CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS ||
          ids[0] == L'\0' || CM_Locate_DevNodeW(&device, ids.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        return std::nullopt;
      }
      return device;
    }

    /**
     * @brief The driver's adapter and the monitors that sessions stream from it.
     */
    class adapter_t {
    public:
      adapter_t(DEVINST device, fs::path dir):
          device {device},
          dir {std::move(dir)} {
      }

      std::expected<std::string, std::string> add(const request_t &request) {
        if (request.width <= 0 || request.height <= 0 || request.refresh_mhz <= 0) {
          return std::unexpected {"The requested display mode is not valid."s};
        }

        platf::syncThreadDesktop();
        // Read first: restarting the adapter can make Windows rearrange everything.
        std::optional<dd::ActiveTopology> physical {dd::ActiveTopology {}};
        // Windows doesn't answer while it switches to the lock screen or a UAC prompt.
        if (!dark && !wait_until(2s, [&]() {
              platf::syncThreadDesktop();
              physical = physical_topology();
              return physical.has_value();
            })) {
          return std::unexpected {"Windows did not report the host's screens. Try again."s};
        }
        const auto wanted = driver_modes({&request, 1});

        auto id = free_monitor();
        const bool restart = !id || !std::ranges::includes(modes, wanted);
        if (restart) {
          // shortcut: the driver reads its settings only when it starts, so a new monitor or mode restarts the
          // adapter: running virtual streams pause, and darkened screens light up for a moment. Upgrade to
          // libvirtualdisplay's driver once it has a signed release.
          auto error = restart_with(request);
          id = error ? std::nullopt : free_monitor();
          if (!id) {
            if (active.empty()) {
              disable();
            } else {
              // The restart may have lit the physical screens and reset the other streams.
              arrange(*physical, std::nullopt);
            }
            return std::unexpected {error.value_or("Windows did not add the virtual monitor.")};
          }
        }

        active.emplace(*id, request);
        if (!arrange(*physical, restart ? std::nullopt : id)) {
          remove(*id);
          return std::unexpected {"Windows refused the resolution or refresh rate of the virtual monitor."s};
        }
        return *id;
      }

      void remove(const std::string &id) {
        platf::syncThreadDesktop();
        active.erase(id);
        if (active.empty()) {
          disable();
          return;
        }
        const auto physical = dark ? dd::ActiveTopology {} : physical_topology();
        if (!physical || !arrange(*physical, std::nullopt)) {
          BOOST_LOG(warning) << "Could not remove the virtual monitor "sv << id << " from the desktop"sv;
        }
      }

      void make_primary(const std::string &id) {
        platf::syncThreadDesktop();
        active.at(id).primary = true;
        if (!device_display.setAsPrimary(id)) {
          BOOST_LOG(warning) << "Could not make the virtual monitor "sv << id << " the primary one"sv;
        }
      }

      bool has_physical() {
        platf::syncThreadDesktop();
        const auto physical = physical_topology();
        // Unknown counts as yes: nobody gets a virtual monitor by mistake.
        return !physical || !physical->empty();
      }

      bool darken() {
        platf::syncThreadDesktop();
        const auto physical = physical_topology();
        if (!physical || (!physical->empty() && active.empty())) {
          return false;
        }
        const bool was_dark = std::exchange(dark, true);
        if (!was_dark) {
          lit = *physical;
        }
        if (!physical->empty() && !arrange({}, std::nullopt)) {
          if (!was_dark) {
            light();
          }
          return false;
        }
        return true;
      }

      bool light() {
        if (!dark) {
          return true;
        }
        platf::syncThreadDesktop();
        dark = !(active.empty() ? wait_for_physical() : arrange(connected_lit(), std::nullopt));
        return !dark;
      }

      bool recover(const std::function<void()> &before_relight) {
        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, device, 0) != CR_SUCCESS || ((status & DN_HAS_PROBLEM) && problem == CM_PROB_DISABLED)) {
          return false;
        }
        BOOST_LOG(warning) << "Removing the virtual monitors of a previous run"sv;
        before_relight();
        platf::syncThreadDesktop();
        if (disable() && !wait_for_physical()) {
          BOOST_LOG(error) << "The physical screens are still off"sv;
        }
        return true;
      }

    private:
      DEVINST device;
      fs::path dir;
      std::shared_ptr<dd::WinApiLayer> api {std::make_shared<dd::WinApiLayer>()};
      // Not saved to Windows' database: it brings the physical screens back when the adapter stops.
      dd::WinDisplayDevice device_display {api, false};
      std::map<std::string, request_t> active;  ///< Streamed monitors by device id.
      std::vector<driver_mode_t> modes;  ///< Modes the running adapter offers.
      std::size_t count {0};  ///< Monitors of the running adapter; 0 while it is stopped.
      bool dark {false};
      dd::ActiveTopology lit;  ///< Physical screens to turn back on.

      dd::StringSet virtual_monitors() const {
        return virtual_ids(device_display.enumAvailableDevices());
      }

      /**
       * @brief Read which physical screens are on.
       * @return Them, or nothing when Windows didn't tell.
       */
      std::optional<dd::ActiveTopology> physical_topology() const {
        const auto topology = device_display.getCurrentTopology();
        const auto devices = device_display.enumAvailableDevices();
        // Both are also empty after an error, and nothing at all is rare enough to ask again.
        if (topology.empty() && devices.empty() && !api->queryDisplayConfig(dd::QueryType::Active)) {
          return std::nullopt;
        }
        return physical_screens(topology, devices);
      }

      dd::ActiveTopology topology_with(dd::ActiveTopology physical) const {
        for (const auto &id : active | std::views::keys) {
          physical.push_back({id});
        }
        return physical;
      }

      /**
       * @brief Physical screens to turn back on, without those unplugged in the meantime.
       */
      dd::ActiveTopology connected_lit() const {
        dd::StringSet missing;
        for (const auto &id : lit | std::views::join) {
          missing.insert(id);
        }
        for (const auto &device : device_display.enumAvailableDevices()) {
          missing.erase(device.m_device_id);
        }
        return without(lit, missing);
      }

      std::optional<std::string> free_monitor() const {
        if (count == 0) {
          return std::nullopt;
        }
        for (const auto &id : virtual_monitors()) {
          if (!active.contains(id)) {
            return id;
          }
        }
        return std::nullopt;
      }

      std::optional<std::string> restart_with(const request_t &request) {
        std::vector<request_t> requests {request};
        std::ranges::copy(active | std::views::values, std::back_inserter(requests));
        auto new_modes = driver_modes(requests);

        const auto path = dir / L"vdd_settings.xml";
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << driver_settings(requests.size(), new_modes, config::video.adapter_name);
        file.close();
        if (!file) {
          BOOST_LOG(error) << "Could not write "sv << path.string();
          return "The host can't change the virtual display settings; it must run as the installed service.";
        }

        if (!disable()) {
          return "The host could not restart the virtual display driver.";
        }
        if (const auto result = CM_Enable_DevNode(device, 0); result != CR_SUCCESS) {
          BOOST_LOG(error) << "Could not enable the virtual display adapter: "sv << result;
          return "The host could not start the virtual display driver.";
        }
        count = requests.size();
        modes = std::move(new_modes);

        const bool arrived = wait_until(10s, [&]() {
          const auto monitors = virtual_monitors();
          return monitors.size() >= count && std::ranges::all_of(active | std::views::keys, [&](const auto &id) {
                   return monitors.contains(id);
                 });
        });
        if (!arrived) {
          BOOST_LOG(error) << "The virtual display adapter started without its "sv << count << " monitors"sv;
          return "Windows did not add the virtual monitor.";
        }

        // Windows turns new monitors on by itself; arranging them earlier would race with it.
        wait_until(3s, [&]() {
          const auto on = device_display.getCurrentTopology();
          return std::ranges::all_of(virtual_monitors(), [&](const auto &id) {
            return std::ranges::contains(on | std::views::join, id);
          });
        });
        if (device_display.getCurrentTopology().empty()) {
          // The library can't change an empty topology.
          if (const auto result = api->setDisplayConfig({}, {}, SDC_APPLY | SDC_TOPOLOGY_EXTEND); result != ERROR_SUCCESS) {
            BOOST_LOG(error) << "Could not turn the virtual monitor on: "sv << api->getErrorString(result);
          }
        }
        return std::nullopt;
      }

      /**
       * @brief Put the streamed monitors on the desktop.
       * @param physical Physical screens to keep on.
       * @param only Monitor to configure, or nothing for all of them.
       * @return Whether all of them have their mode.
       */
      bool arrange(const dd::ActiveTopology &physical, const std::optional<std::string> &only) {
        if (!device_display.setTopology(topology_with(physical))) {
          return false;
        }

        dd::DeviceDisplayModeMap wanted_modes;
        for (const auto &[id, request] : active) {
          if (!only || id == *only) {
            wanted_modes[id] = {{static_cast<unsigned>(request.width), static_cast<unsigned>(request.height)}, {static_cast<unsigned>(request.refresh_mhz), 1000}};
          }
        }
        if (!device_display.setDisplayModes(wanted_modes)) {
          return false;
        }

        for (const auto &id : wanted_modes | std::views::keys) {
          const auto &request = active.at(id);
          const auto state = request.hdr ? dd::HdrState::Enabled : dd::HdrState::Disabled;
          const auto current = device_display.getCurrentHdrStates({id});
          const bool supported = current.contains(id) && current.at(id);
          if (supported ? !device_display.setHdrStates({{id, state}}) : request.hdr) {
            BOOST_LOG(warning) << "Could not set HDR on the virtual monitor "sv << id;
          }
          if (request.primary && !device_display.setAsPrimary(id)) {
            BOOST_LOG(warning) << "Could not make the virtual monitor "sv << id << " the primary one"sv;
          }
        }
        return true;
      }

      bool disable() {
        // Persistent, so that a restart of Windows doesn't bring the monitors back.
        const auto result = CM_Disable_DevNode(device, CM_DISABLE_UI_NOT_OK | CM_DISABLE_PERSIST);
        if (result != CR_SUCCESS) {
          BOOST_LOG(error) << "Could not disable the virtual display adapter: "sv << result;
          return false;
        }
        count = 0;
        modes.clear();
        return true;
      }

      /**
       * @brief Wait for Windows to turn the physical screens on after the adapter stopped, and ask it to if it doesn't.
       * @return Whether they are on, or none is connected.
       */
      bool wait_for_physical() {
        const auto is_lit = [&]() {
          const auto on = physical_topology();
          return on && !on->empty() && std::ranges::all_of(connected_lit() | std::views::join, [&](const auto &id) {
            return std::ranges::contains(*on | std::views::join, id);
          });
        };
        if (wait_until(3s, is_lit) || device_display.enumAvailableDevices().empty()) {
          return true;
        }
        BOOST_LOG(warning) << "Windows left physical screens off; restoring its saved arrangement"sv;
        if (const auto result = api->setDisplayConfig({}, {}, SDC_APPLY | SDC_USE_DATABASE_CURRENT); result != ERROR_SUCCESS) {
          BOOST_LOG(error) << "Could not restore the physical screens: "sv << api->getErrorString(result);
        }
        return wait_until(3s, is_lit);
      }
    };

    class windows_monitor_t: public monitor_t {
    public:
      windows_monitor_t(std::shared_ptr<adapter_t> adapter, std::string id):
          adapter {std::move(adapter)},
          id {std::move(id)} {
      }

      ~windows_monitor_t() override {
        adapter->remove(id);
      }

      std::string selector() const override {
        return id;
      }

      void make_primary() override {
        adapter->make_primary(id);
      }

    private:
      std::shared_ptr<adapter_t> adapter;
      std::string id;
    };

    /**
     * @brief Check that nobody can use the desktop without signing in.
     */
    bool is_locked() {
      const auto query = [](WTS_INFO_CLASS info, auto &&read) {
        LPWSTR buffer = nullptr;
        DWORD size = 0;
        if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, info, &buffer, &size)) {
          return false;
        }
        const bool result = read(buffer);
        WTSFreeMemory(buffer);
        return result;
      };
      return query(WTSSessionInfoEx, [](LPWSTR buffer) {
               const auto *session = reinterpret_cast<const WTSINFOEXW *>(buffer);
               return session->Level == 1 && session->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
             }) ||
             query(WTSUserName, [](LPWSTR buffer) {
               return *buffer == L'\0';
             });
    }

    class windows_backend_t: public backend_t {
    public:
      explicit windows_backend_t(std::shared_ptr<adapter_t> adapter):
          adapter {std::move(adapter)} {
      }

      std::expected<std::unique_ptr<monitor_t>, std::string> create(const request_t &request) override {
        auto id = adapter->add(request);
        if (!id) {
          return std::unexpected {std::move(id.error())};
        }
        return std::make_unique<windows_monitor_t>(adapter, std::move(*id));
      }

      bool has_physical_display() override {
        return adapter->has_physical();
      }

      bool set_physical_dark(bool dark) override {
        return dark ? adapter->darken() : adapter->light();
      }

      bool lock_host() override {
        if (is_locked()) {
          return true;
        }
        if (!LockWorkStation()) {
          BOOST_LOG(error) << "Could not lock the desktop: "sv << GetLastError();
          return false;
        }
        // Windows locks in the background.
        return wait_until(5s, is_locked);
      }

      bool recover(const std::function<void()> &before_relight) override {
        return adapter->recover(before_relight);
      }

    private:
      std::shared_ptr<adapter_t> adapter;
    };
  }  // namespace

  std::unique_ptr<backend_t> make_backend() {
    auto dir = settings_dir();
    const auto device = dir.empty() ? std::nullopt : find_device();
    if (!device) {
      // Asked again on every request for the app list.
      static std::once_flag logged;
      std::call_once(logged, []() {
        BOOST_LOG(info) << "Virtual monitors are unavailable: the virtual display driver is not installed"sv;
      });
      return nullptr;
    }
    return std::make_unique<windows_backend_t>(std::make_shared<adapter_t>(*device, std::move(dir)));
  }
}  // namespace remote_ultra::virtual_display
