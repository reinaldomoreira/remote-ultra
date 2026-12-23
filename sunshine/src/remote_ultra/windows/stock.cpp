/**
 * @file src/remote_ultra/windows/stock.cpp
 * @brief Keeps the host from running next to stock Sunshine, which uses the same ports.
 */
// clang-format off: the others need these first
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <Windows.h>
#include <TlHelp32.h>
// clang-format on

// standard includes
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// local includes
#include "src/confighttp.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/platform/windows/utf_utils.h"
#include "src/rtsp.h"
#include "stock.h"

using namespace std::literals;

namespace remote_ultra::stock {
  namespace {
    constexpr auto SERVICE = L"SunshineService";
    constexpr auto PROGRAM = L"sunshine.exe";  // of both products

    bool is_service_active() {
      using handle_t = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
      const handle_t manager {OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle};
      const handle_t service {manager ? OpenServiceW(manager.get(), SERVICE, SERVICE_QUERY_STATUS) : nullptr, CloseServiceHandle};
      SERVICE_STATUS status {};
      return service && QueryServiceStatus(service.get(), &status) && status.dwCurrentState != SERVICE_STOPPED;
    }

    /**
     * @brief List the processes that listen on one of our TCP ports.
     *
     * @tparam Table Table for the address family.
     * @param family AF_INET or AF_INET6.
     * @param owners List to add their identifiers to.
     */
    template<class Table>
    void add_listeners(ULONG family, std::vector<DWORD> &owners) {
      const std::array ports {
        net::map_port(nvhttp::PORT_HTTP),
        net::map_port(nvhttp::PORT_HTTPS),
        net::map_port(confighttp::PORT_HTTPS),
        net::map_port(rtsp_stream::RTSP_SETUP_PORT)
      };
      std::vector<std::max_align_t> buffer;
      ULONG size = 0;
      DWORD result;
      while ((result = GetExtendedTcpTable(buffer.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0)) == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(size / sizeof(std::max_align_t) + 1);
      }
      if (result != NO_ERROR || buffer.empty()) {
        return;
      }
      const auto *table = reinterpret_cast<const Table *>(buffer.data());
      for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto &row = table->table[i];
        if (std::ranges::find(ports, ntohs(static_cast<u_short>(row.dwLocalPort))) != ports.end()) {
          owners.push_back(row.dwOwningPid);
        }
      }
    }

    /**
     * @brief Check who has our ports. Binding would not tell: Windows lets two hosts share a port, and each gets some connections.
     *
     * @return `true` when it is stock Sunshine or another copy of the host.
     */
    bool are_ports_taken() {
      std::vector<DWORD> owners;
      add_listeners<MIB_TCPTABLE_OWNER_PID>(AF_INET, owners);
      add_listeners<MIB_TCP6TABLE_OWNER_PID>(AF_INET6, owners);
      if (owners.empty()) {
        return false;
      }

      // Unlike opening the process, this also names those of other users.
      const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
      if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
      }
      const std::unique_ptr<void, decltype(&CloseHandle)> guard {snapshot, CloseHandle};
      PROCESSENTRY32W process {};
      process.dwSize = sizeof(process);
      for (auto found = Process32FirstW(snapshot, &process); found; found = Process32NextW(snapshot, &process)) {
        if (_wcsicmp(process.szExeFile, PROGRAM) == 0 && std::ranges::find(owners, process.th32ProcessID) != owners.end()) {
          return true;
        }
      }
      return false;
    }

    /**
     * @brief Find out why the host can't start.
     *
     * @param as_service Whether it starts as a service. Stock's service then counts from the moment Windows
     *                   starts it: at boot, neither of the two has opened its ports yet.
     * @return Sentence for the user, or an empty string.
     */
    std::string reason(bool as_service) {
      if (as_service && is_service_active()) {
        return "Sunshine is running on this computer, and " PROJECT_NAME " can't run at the same time. In the Windows Services app, stop \"Sunshine Service\" and set its startup type to Disabled. Then open " PROJECT_NAME " again."s;
      }
      if (are_ports_taken()) {
        return "Sunshine or another copy of " PROJECT_NAME " is running on this computer and uses the same ports. Close it, then open " PROJECT_NAME " again."s;
      }
      return {};
    }
  }  // namespace

  bool blocks_start() {
    // As platf::restart() tells them apart: a service has no console.
    const auto text = reason(GetConsoleWindow() == nullptr);
    if (!text.empty()) {
      BOOST_LOG(fatal) << text;
    }
    return !text.empty();
  }

  bool warn_user() {
    const auto text = reason(true);
    if (!text.empty()) {
      MessageBoxW(nullptr, utf_utils::from_utf8(text).c_str(), utf_utils::from_utf8(PROJECT_NAME).c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
    return !text.empty();
  }
}  // namespace remote_ultra::stock
