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
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

// platform includes
// clang-format off: the others need these two first
#include <WinSock2.h>
#include <Windows.h>
#include <AclAPI.h>
#include <iphlpapi.h>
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
  constexpr DWORD SETUP_TIMEOUT = 120'000;  ///< Of each program.
  constexpr DWORD LISTEN_TIMEOUT = 120'000;  ///< The host tries its encoders before it opens its ports.
  constexpr DWORD TURN_TIMEOUT = 60'000;  ///< For another copy of this tool to end.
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
  bool restore(const service_t &service, const service_state_t &state) {
    const bool configured = set_start_type(service, state.start_type, state.delayed);
    return (state.running ? start(service) : stop(service)) && configured;
  }

  /**
   * @brief Start a program without the user's environment, which could redirect what it loads.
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
    const auto started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | flags, environment, exe.parent_path().c_str(), &startup, &process);
    const auto error = GetLastError();
    DestroyEnvironmentBlock(environment);
    return started || report("Starting a program", error);
  }

  /**
   * @brief Run a program to its end, or end it and all that it started when it takes too long.
   * @param exe Full path.
   * @param args Arguments, already quoted.
   * @param flags More creation flags.
   * @return Its exit code, or nothing when it did not start or end.
   */
  std::optional<DWORD> run(const fs::path &exe, const std::wstring &args, DWORD flags = 0) {
    const handle_t job {CreateJobObjectW(nullptr, nullptr), CloseHandle};
    if (!job) {
      report("Preparing a program");
      return std::nullopt;
    }
    PROCESS_INFORMATION info {};
    if (!launch(exe, args, CREATE_SUSPENDED | flags, info)) {
      return std::nullopt;
    }
    const handle_t process {info.hProcess, CloseHandle};
    const handle_t thread {info.hThread, CloseHandle};
    if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
      report("Starting a program");
      TerminateProcess(process.get(), 1);
      return std::nullopt;
    }
    if (WaitForSingleObject(process.get(), SETUP_TIMEOUT) != WAIT_OBJECT_0) {
      TerminateJobObject(job.get(), 1);
      WaitForSingleObject(process.get(), STOP_TIMEOUT);  // Until it has let go of its files.
      report("Waiting for a program", ERROR_TIMEOUT);
      return std::nullopt;
    }
    DWORD code = 1;
    GetExitCodeProcess(process.get(), &code);
    return code;
  }

  /// Replace the permissions of a file or folder, and those that its content inherits.
  bool protect(const fs::path &path, const wchar_t *permissions) {
    void *raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(permissions, SDDL_REVISION_1, &raw, nullptr)) {
      return report("Preparing the permissions");
    }
    const std::unique_ptr<void, decltype(&LocalFree)> descriptor {raw, LocalFree};
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL list = nullptr;
    if (!GetSecurityDescriptorDacl(descriptor.get(), &present, &list, &defaulted)) {
      return report("Preparing the permissions");
    }
    auto name = path.native();
    const auto error = SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list, nullptr);
    return error == ERROR_SUCCESS || report("Protecting the settings", error);
  }

  /**
   * @brief Copy stock's settings if there are none yet.
   * @details This and the next do what sunshine-setup.ps1 does for the installers, without cmd.exe: that runs a command from the
   * user's registry.
   */
  bool copy_settings(const fs::path &root) {
    std::array<wchar_t, MAX_PATH> system {};
    if (const auto length = GetSystemDirectoryW(system.data(), system.size()); length == 0 || length >= system.size()) {
      return report("Finding the Windows folder");
    }
    // It says in this console why it refuses to copy.
    const auto args = std::format(L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{}\"", (root / L"scripts" / L"import-stock-config.ps1").native());
    const auto code = run(fs::path {system.data()} / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe", args);
    return code && (*code == 0 || report("Copying the settings of stock Sunshine", *code));
  }

  /// As migrate-config.bat: administrators alone may read the keys, and the hash of the web password.
  bool protect_settings(const fs::path &root) {
    const auto config = root / L"config";
    std::error_code ec;
    if (fs::create_directories(config / L"credentials", ec); ec) {
      return report("Creating the folder of the settings", ec.value());
    }
    const auto state = config / L"sunshine_state.json";
    if (!fs::exists(state, ec)) {
      std::ofstream file {state};
      file << "{}";  // The host keeps the permissions of a file that exists.
      if (!file.flush()) {
        return report("Creating the settings", ERROR_WRITE_FAULT);
      }
    }
    return protect(config / L"credentials", L"D:P(A;OICI;FA;;;BA)(A;;FR;;;BU)") && protect(state, L"D:P(A;;FA;;;BA)(A;;FA;;;SY)");
  }

  /// Whether the folder has any file. When that is not clear it has: this decides what may be deleted.
  bool has_files(const fs::path &folder) {
    std::error_code ec;
    if (!fs::exists(folder, ec)) {
      return static_cast<bool>(ec);
    }
    fs::recursive_directory_iterator item {folder, ec};
    for (; !ec && item != fs::recursive_directory_iterator {}; item.increment(ec)) {
      if (!item->is_directory(ec)) {
        return true;
      }
    }
    return static_cast<bool>(ec);
  }

  bool remove_folder(const fs::path &folder) {
    std::error_code ec;
    for (int tries = 0; fs::remove_all(folder, ec), ec; ++tries) {
      if (tries == 20) {
        return report("Deleting the new settings", ec.value());
      }
      Sleep(POLL_INTERVAL);
    }
    return true;
  }

  /// Whether the process is our host.
  bool is_host(DWORD id, const fs::path &host) {
    const handle_t process {OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id), CloseHandle};
    std::array<wchar_t, 32768> path {};
    DWORD size = path.size();
    std::error_code ec;
    return process && QueryFullProcessImageNameW(process.get(), 0, path.data(), &size) && fs::equivalent(path.data(), host, ec);
  }

  /// Add the TCP ports on which programs listen to `ours` or `others`.
  template<class Table>
  bool read_ports(ULONG family, const fs::path &host, std::set<std::uint16_t> &ours, std::set<std::uint16_t> &others) {
    std::vector<DWORD> buffer;
    DWORD error = ERROR_INSUFFICIENT_BUFFER;
    for (DWORD size = 0; error == ERROR_INSUFFICIENT_BUFFER; buffer.resize(size / sizeof(DWORD) + 1)) {
      size = std::max<DWORD>(size, buffer.size() * sizeof(DWORD));
      error = GetExtendedTcpTable(buffer.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
      if (error == NO_ERROR) {
        break;
      }
    }
    if (error != NO_ERROR) {
      return report("Reading the ports in use", error);
    }
    const auto *const table = reinterpret_cast<const Table *>(buffer.data());
    for (const auto &row : std::span {table->table, table->dwNumEntries}) {
      (is_host(row.dwOwningPid, host) ? ours : others).insert(ntohs(static_cast<u_short>(row.dwLocalPort)));
    }
    return true;
  }

  /// The service runs before the host does, and goes on when the host ends: only an open port shows that it works.
  bool wait_for_host(const fs::path &host) {
    for (const auto deadline = GetTickCount64() + LISTEN_TIMEOUT; GetTickCount64() < deadline; Sleep(POLL_INTERVAL)) {
      std::set<std::uint16_t> ours;
      std::set<std::uint16_t> others;
      if (!read_ports<MIB_TCPTABLE_OWNER_PID>(AF_INET, host, ours, others) || !read_ports<MIB_TCP6TABLE_OWNER_PID>(AF_INET6, host, ours, others)) {
        return false;
      }
      if (is_serving(ours, others)) {
        return true;
      }
    }
    return report("Waiting for the host, whose log is config\\sunshine.log,", ERROR_TIMEOUT);
  }

  fs::path key_file(const fs::path &root) {
    return root / L"config" / L"credentials" / L"app_key";
  }

  /// Open a file that nobody else has open. A new one gives access only to administrators and SYSTEM, and its owner is not the user.
  handle_t open_private(const fs::path &file, DWORD access, DWORD disposition, DWORD flags) {
    SECURITY_ATTRIBUTES attributes {.nLength = sizeof(attributes)};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAD:P(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr)) {
      return {nullptr, CloseHandle};
    }
    const auto raw = CreateFileW(file.c_str(), access, 0, &attributes, disposition, flags, nullptr);
    const auto error = GetLastError();
    LocalFree(attributes.lpSecurityDescriptor);
    SetLastError(error);
    return {raw == INVALID_HANDLE_VALUE ? nullptr : raw, CloseHandle};
  }

  /// Replace the hash in one step.
  bool write_key(const fs::path &file, const std::string &hash) {
    auto temporary = file;
    temporary += L".tmp";
    DeleteFileW(temporary.c_str());  // Left by a run that was ended; a file that exists would keep its permissions.
    {
      const auto out = open_private(temporary, GENERIC_WRITE, CREATE_NEW, FILE_ATTRIBUTE_NORMAL);
      if (!out) {
        return report("Creating the key file");
      }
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

    const auto config = root / L"config";
    const bool is_new = !before.running && !has_files(config);
    const auto result = [&]() {
      if (replace && (!set_start_type(stock, SERVICE_DISABLED) || !stop(stock))) {
        return exit_failed;
      }
      // Before any file is in the folder of the settings, or those of stock would not be copied.
      if (!before.running && !copy_settings(root)) {
        return exit_import;
      }
      const bool works = (before.running || protect_settings(root)) && (options.key_hash.empty() || write_key(key_file(root), options.key_hash)) && set_start_type(ours, SERVICE_AUTO_START) && start(ours) && wait_for_host(root / L"sunshine.exe");
      return works ? exit_ok : exit_failed;
    }();
    if (result != exit_ok) {
      bool restored = options.key_hash.empty() || delete_key(key_file(root));
      // Ours first: both use the same ports.
      const bool stopped = restore(ours, before);
      restored = stopped && restored;
      // Only what this run wrote, or the next one would take it for settings and not copy those of stock.
      if (is_new && stopped) {
        restored = remove_folder(config) && restored;
      }
      if (!before.running) {
        restored = remove_folder(root / L"config.importing") && restored;  // Of an import that was ended.
      }
      if (replace) {
        restored = restore(stock, stock_before) && restored;
      }
      return restored ? result : exit_not_restored;
    }

    // Only now, as an uninstall removes the driver only of a host that was set up. Without it only virtual monitors are missing.
    const auto driver = root / L"tools" / L"remote_ultra_vdd.exe";
    if (!before.running) {  // It would restart a virtual monitor in use.
      run(driver, L"install --silent", CREATE_NO_WINDOW);
    }
    // Windows asks here whether to trust the driver's publisher, and nobody has to answer for the rest to work.
    if (PROCESS_INFORMATION info {}; remote_ultra::vdd::registered_dir().empty() && launch(driver, L"install", CREATE_NO_WINDOW, info)) {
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
      return restore(ours, before) ? exit_failed : exit_not_restored;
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

  /**
   * @brief Wait until no other copy of this tool works.
   * @details With a file, because any program could take the name of a mutex and keep it, while only administrators can write here.
   * @return The lock, which ends with this process, or nothing.
   */
  handle_t take_turn(const fs::path &root) {
    const auto file = root / L"tools" / L"remote_ultra_host.lock";
    const auto deadline = GetTickCount64() + TURN_TIMEOUT;
    for (int refusals = 0;; Sleep(POLL_INTERVAL)) {
      auto lock = open_private(file, GENERIC_WRITE | DELETE, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE);
      const auto error = GetLastError();
      // Access is also denied for a moment while the file of the last copy goes away.
      const bool may_change = error == ERROR_SHARING_VIOLATION || (error == ERROR_ACCESS_DENIED && ++refusals < 20);
      if (lock || !may_change || GetTickCount64() >= deadline) {
        if (!lock) {
          report("Waiting for another copy of this program", error);
        }
        return lock;
      }
    }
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
  const auto turn = take_turn(root);
  if (!turn) {
    return exit_failed;
  }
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
