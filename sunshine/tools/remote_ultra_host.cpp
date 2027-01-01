/**
 * @file tools/remote_ultra_host.cpp
 * @brief Turns the control of this computer on and off for the app, which starts it as administrator.
 * @details Any program can ask the user to start it, so it takes no paths, and runs only files that administrators alone can
 * change, by their full path and without the user's environment.
 */
// standard includes
#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <type_traits>

// platform includes
// clang-format off: the others need Windows.h first
#include <Windows.h>
#include <sddl.h>
#include <UserEnv.h>
// clang-format on

// local includes
#include "remote_ultra_host.h"
#include "src/remote_ultra/windows/vdd_settings.h"

namespace fs = std::filesystem;
using namespace remote_ultra::host_tool;

namespace {
  constexpr DWORD START_TIMEOUT = 30'000;
  constexpr DWORD STOP_TIMEOUT = 40'000;  ///< sunshinesvc gives the host 20 seconds before it ends it.
  constexpr DWORD SETUP_TIMEOUT = 300'000;
  constexpr DWORD POLL_INTERVAL = 250;

  using service_t = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
  using handle_t = std::unique_ptr<void, decltype(&CloseHandle)>;

  bool report(const char *step, DWORD error = GetLastError()) {
    std::fprintf(stderr, "%s failed: error %lu\n", step, error);
    return false;
  }

  bool query(const service_t &service, SERVICE_STATUS_PROCESS &status) {
    DWORD size = 0;
    return QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status), sizeof(status), &size) || report("Asking for the state of a service");
  }

  bool read(const service_t &service, service_state_t &state) {
    SERVICE_STATUS_PROCESS status {};
    if (!query(service, status)) {
      return false;
    }
    alignas(QUERY_SERVICE_CONFIGW) std::array<BYTE, 8192> buffer;  // The most that Windows returns.
    auto *const config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data());
    SERVICE_DELAYED_AUTO_START_INFO delayed {};
    DWORD size = 0;
    if (!QueryServiceConfigW(service.get(), config, buffer.size(), &size) || !QueryServiceConfig2W(service.get(), SERVICE_CONFIG_DELAYED_AUTO_START_INFO, reinterpret_cast<BYTE *>(&delayed), sizeof(delayed), &size)) {
      return report("Reading the settings of a service");
    }
    state = {config->dwStartType, delayed.fDelayedAutostart != FALSE, status.dwCurrentState != SERVICE_STOPPED && status.dwCurrentState != SERVICE_STOP_PENDING};
    return true;
  }

  bool set_start_type(const service_t &service, DWORD type, bool delayed = false) {
    if (!ChangeServiceConfigW(service.get(), SERVICE_NO_CHANGE, type, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
      return report("Changing the start of a service");
    }
    SERVICE_DELAYED_AUTO_START_INFO info {delayed};
    return type != SERVICE_AUTO_START || ChangeServiceConfig2W(service.get(), SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &info) || report("Changing the start of a service");
  }

  bool stop(const service_t &service) {
    const auto deadline = GetTickCount64() + STOP_TIMEOUT;
    for (SERVICE_STATUS_PROCESS status {}; query(service, status); Sleep(POLL_INTERVAL)) {
      if (status.dwCurrentState == SERVICE_STOPPED) {
        return true;
      }
      if (GetTickCount64() >= deadline) {
        return report("Stopping a service", ERROR_SERVICE_REQUEST_TIMEOUT);
      }
      // Repeated, because a service that is still starting refuses it.
      if (SERVICE_STATUS ignored {}; status.dwCurrentState != SERVICE_STOP_PENDING) {
        ControlService(service.get(), SERVICE_CONTROL_STOP, &ignored);
      }
    }
    return false;
  }

  bool start(const service_t &service) {
    if (!StartServiceW(service.get(), 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) {
      return report("Starting a service");
    }
    const auto deadline = GetTickCount64() + START_TIMEOUT;
    for (SERVICE_STATUS_PROCESS status {}; query(service, status); Sleep(POLL_INTERVAL)) {
      if (status.dwCurrentState == SERVICE_RUNNING) {
        return true;
      }
      if (status.dwCurrentState == SERVICE_STOPPED) {
        return report("Starting a service", status.dwWin32ExitCode);
      }
      if (GetTickCount64() >= deadline) {
        return report("Starting a service", ERROR_SERVICE_REQUEST_TIMEOUT);
      }
    }
    return false;
  }

  /// Each step is tried even when another failed: the closer to the earlier state, the better.
  void restore(const service_t &service, const service_state_t &state) {
    set_start_type(service, state.start_type, state.delayed);
    state.running ? start(service) : stop(service);
  }

  /**
   * @brief Start a program without a window and without the user's environment, which could redirect what it loads.
   * @param exe Full path.
   * @param args Arguments, already quoted.
   * @param flags More creation flags.
   * @param process Receives the process and its thread, both for the caller to close.
   * @return Whether it started.
   */
  bool launch(const fs::path &exe, const std::wstring &args, DWORD flags, PROCESS_INFORMATION &process) {
    void *environment = nullptr;
    if (!CreateEnvironmentBlock(&environment, nullptr, FALSE)) {
      return report("Preparing the environment");
    }
    auto command = std::format(L"\"{}\" {}", exe.native(), args);
    STARTUPINFOW startup {.cb = sizeof(startup)};
    const auto started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | flags, environment, exe.parent_path().c_str(), &startup, &process);
    const auto error = GetLastError();
    DestroyEnvironmentBlock(environment);
    return started || report("Starting a program", error);
  }

  /// Copies stock's settings, protects the files and installs the driver if Windows has nothing to ask.
  bool set_up(const fs::path &root) {
    std::array<wchar_t, MAX_PATH> system {};
    if (const auto length = GetSystemDirectoryW(system.data(), system.size()); length == 0 || length >= system.size()) {
      return report("Finding the Windows folder");
    }
    // Ends everything the script started when it takes too long.
    const handle_t job {CreateJobObjectW(nullptr, nullptr), CloseHandle};
    PROCESS_INFORMATION info {};
    const auto args = std::format(L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{}\" -Silent -Action install", (root / L"scripts" / L"sunshine-setup.ps1").native());
    if (!job || !launch(fs::path {system.data()} / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe", args, CREATE_SUSPENDED, info)) {
      return false;
    }
    const handle_t process {info.hProcess, CloseHandle};
    const handle_t thread {info.hThread, CloseHandle};
    if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
      report("Starting the setup");
      TerminateProcess(process.get(), 1);
      return false;
    }
    if (WaitForSingleObject(process.get(), SETUP_TIMEOUT) != WAIT_OBJECT_0) {
      TerminateJobObject(job.get(), 1);
      return report("The setup", ERROR_TIMEOUT);
    }
    DWORD code = 1;
    return (GetExitCodeProcess(process.get(), &code) && code == 0) || report("The setup", code);
  }

  fs::path key_file(const fs::path &root) {
    return root / L"config" / L"credentials" / L"app_key";
  }

  /// Replace the hash in one step. Only administrators and SYSTEM get access, and the owner is not the user.
  bool write_key(const fs::path &file, const std::string &hash) {
    SECURITY_ATTRIBUTES attributes {.nLength = sizeof(attributes)};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAD:P(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr)) {
      return report("Preparing the permissions");
    }
    const std::unique_ptr<void, decltype(&LocalFree)> descriptor {attributes.lpSecurityDescriptor, LocalFree};

    auto temporary = file;
    temporary += L".tmp";
    DeleteFileW(temporary.c_str());  // Left by a run that was ended; a file that exists would keep its permissions.
    {
      const auto raw = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (raw == INVALID_HANDLE_VALUE) {
        return report("Creating the key file");
      }
      const handle_t out {raw, CloseHandle};
      DWORD written = 0;
      if (!WriteFile(out.get(), hash.data(), static_cast<DWORD>(hash.size()), &written, nullptr) || written != hash.size()) {
        return report("Writing the key file");
      }
    }
    // The host may be reading the old one at this moment.
    for (int tries = 0; !MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); ++tries) {
      if (tries == 20) {
        report("Replacing the key file");
        DeleteFileW(temporary.c_str());
        return false;
      }
      Sleep(POLL_INTERVAL);
    }
    return true;
  }

  bool delete_key(const fs::path &file) {
    for (int tries = 0; !DeleteFileW(file.c_str()); ++tries) {
      const auto error = GetLastError();
      if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        break;
      }
      if (tries == 20) {
        return report("Deleting the key file", error);
      }
      Sleep(POLL_INTERVAL);
    }
    return true;
  }

  int turn_on(const fs::path &root, const options_t &options, const service_t &ours, const service_t &stock) {
    service_state_t before;
    service_state_t stock_before;
    if (!read(ours, before) || (stock && !read(stock, stock_before))) {
      return exit_failed;
    }
    const bool replace = stock && is_in_the_way(stock_before);
    if (replace && !options.replace_stock) {
      std::fputs("Stock Sunshine is installed and can't run beside this host. Add --replace-stock to turn it off and copy its settings.\n", stderr);
      return exit_stock;
    }

    const bool done = [&]() {
      if (replace && (!set_start_type(stock, SERVICE_DISABLED) || !stop(stock))) {
        return false;
      }
      // Not for a host that runs: it had its setup, which would also restart a virtual monitor in use.
      // Before any file is in the folder of the settings, or those of stock would not be copied.
      if (!before.running && !set_up(root)) {
        return false;
      }
      return (options.key_hash.empty() || write_key(key_file(root), options.key_hash)) && set_start_type(ours, SERVICE_AUTO_START) && start(ours);
    }();
    if (!done) {
      if (!options.key_hash.empty()) {
        delete_key(key_file(root));
      }
      // Ours first: both use the same ports.
      restore(ours, before);
      if (replace) {
        restore(stock, stock_before);
      }
      return exit_failed;
    }

    // Windows asks here whether to trust the driver's publisher, and nobody has to answer for the rest to work.
    if (PROCESS_INFORMATION info {}; remote_ultra::vdd::registered_dir().empty() && launch(root / L"tools" / L"remote_ultra_vdd.exe", L"install", 0, info)) {
      CloseHandle(info.hThread);
      CloseHandle(info.hProcess);
    }
    return exit_ok;
  }

  int turn_off(const fs::path &root, const service_t &ours) {
    service_state_t before;
    if (!read(ours, before) || !delete_key(key_file(root))) {
      return exit_failed;
    }
    if (!set_start_type(ours, SERVICE_DISABLED) || !stop(ours)) {
      restore(ours, before);
      return exit_failed;
    }
    return exit_ok;
  }

  int allow(const fs::path &root, const std::string &hash) {
    const auto file = key_file(root);
    if (std::error_code ec; !fs::is_directory(file.parent_path(), ec)) {
      std::fputs("The control of this computer was never turned on.\n", stderr);
      return exit_usage;
    }
    return write_key(file, hash) ? exit_ok : exit_failed;
  }
}  // namespace

int main(int argc, char *argv[]) {
  const auto options = parse({argv + 1, static_cast<std::size_t>(std::max(argc - 1, 0))});
  if (!options) {
    std::fputs("Usage: remote_ultra_host on [--replace-stock] [--key-hash <hash>] | off | allow --key-hash <hash>\nIt needs administrator rights.\n", stderr);
    return exit_usage;
  }

  std::array<wchar_t, MAX_PATH> exe {};
  if (const auto length = GetModuleFileNameW(nullptr, exe.data(), exe.size()); length == 0 || length == exe.size()) {
    report("Finding the program folder");
    return exit_failed;
  }
  const auto root = fs::path {exe.data()}.parent_path().parent_path();
  if (options->command == command_e::allow) {
    return allow(root, options->key_hash);
  }

  const service_t manager {OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle};
  if (!manager) {
    report("Opening the list of services");
    return exit_failed;
  }
  const auto open = [&manager](const wchar_t *name) {
    return service_t {OpenServiceW(manager.get(), name, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_STOP), CloseServiceHandle};
  };
  const auto ours = open(L"" REMOTE_ULTRA_SERVICE_NAME);
  if (!ours) {
    const auto error = GetLastError();
    report("Opening our service", error);
    return error == ERROR_SERVICE_DOES_NOT_EXIST ? exit_usage : exit_failed;
  }
  if (options->command == command_e::off) {
    return turn_off(root, ours);
  }
  const auto stock = open(L"SunshineService");
  if (!stock && GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) {
    report("Opening the service of stock Sunshine");
    return exit_failed;
  }
  return turn_on(root, *options, ours, stock);
}
