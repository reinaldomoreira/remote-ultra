/**
 * @file src/remote_ultra/files_user.cpp
 * @brief Access to the files and the clipboard of the user signed in to the host.
 */
// standard includes
#include <chrono>
#include <cstdlib>
#include <exception>
#include <format>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

// platform includes
#ifdef _WIN32
  #include <Windows.h>
  // Windows.h must come first
  #include <ShlObj.h>
#elif defined(__APPLE__)
  #include <sys/xattr.h>
#endif

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // lib includes
  #include <QClipboard>
  #include <QGuiApplication>
  #include <QMimeData>
  #include <QStandardPaths>
  #include <QUrl>
#endif

// local includes
#include "files_user.h"
#include "src/utility.h"

#ifdef _WIN32
namespace platf {
  // Defined in src/platform/windows/misc.cpp, which has no header for them.
  bool is_running_as_system();
  HANDLE retrieve_users_token(bool elevated);
  std::error_code impersonate_current_user(HANDLE user_token, std::function<void()> callback);
}  // namespace platf
#endif

namespace remote_ultra::files {
  namespace fs = std::filesystem;

#ifdef _WIN32
  namespace {
    /**
     * @brief Check whether this is the Windows service. Call it first outside as_user(), which hides the answer.
     *
     * @return True when the process has the rights of the system.
     */
    bool is_service() {
      static const bool result = platf::is_running_as_system();
      return result;
    }
  }  // namespace

  bool as_user(const std::function<void()> &action) {
    if (!is_service()) {
      action();
      return true;
    }
    const auto token = platf::retrieve_users_token(false);
    if (!token) {
      return false;
    }
    const auto close_token = util::fail_guard([token]() {
      CloseHandle(token);
    });
    // An exception must not skip the return to our own rights.
    std::exception_ptr error;
    const auto failure = platf::impersonate_current_user(token, [&action, &error]() {
      try {
        action();
      } catch (...) {
        error = std::current_exception();
      }
    });
    if (error) {
      std::rethrow_exception(error);
    }
    return !failure;
  }

  fs::path downloads() {
    // Without the user's token this would be the folder of the system account, even while impersonating.
    HANDLE token = nullptr;
    OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_IMPERSONATE, TRUE, &token);
    PWSTR folder = nullptr;
    const auto release = util::fail_guard([&token, &folder]() {
      CoTaskMemFree(folder);
      if (token) {
        CloseHandle(token);
      }
    });
    if (!token && is_service()) {
      return {};
    }
    return SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, token, &folder)) ? fs::path {folder} : fs::path {};
  }

  bool is_link(const fs::path &path) {
    WIN32_FIND_DATAW data;
    const auto handle = FindFirstFileW(path.c_str(), &data);
    if (handle == INVALID_HANDLE_VALUE) {
      return false;
    }
    FindClose(handle);
    // Files kept in the cloud are reparse points too, but not links.
    return data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(data.dwReserved0);
  }

  void mark_downloaded(const fs::path &path) {
    auto stream = path;
    stream += L":Zone.Identifier";
    std::ofstream {stream, std::ios::binary} << "[ZoneTransfer]\r\nZoneId=3\r\n";
  }
#else
  bool as_user(const std::function<void()> &action) {
    action();
    return true;
  }

  fs::path downloads() {
    const char *const home = std::getenv("HOME");
    if (!home || !*home) {
      return {};
    }
    fs::path folder;
  #if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    folder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation).toStdString();
  #endif
    // Linux answers with the home folder when there is no other, where a new file such as .profile would be run.
    if (std::error_code ec; folder.empty() || fs::equivalent(folder, home, ec)) {
      folder = fs::path {home} / "Downloads";
    }
    fs::create_directories(folder);
    return folder;
  }

  bool is_link(const fs::path &path) {
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(path, ec));
  }

  void mark_downloaded([[maybe_unused]] const fs::path &path) {
  #ifdef __APPLE__
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto mark = std::format("0081;{:x};remote-ultra;", now);
    setxattr(path.c_str(), "com.apple.quarantine", mark.data(), mark.size(), 0, XATTR_NOFOLLOW);
  #endif
  }
#endif

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  std::optional<std::vector<fs::path>> copied() {
    using paths_t = std::optional<std::vector<fs::path>>;
    auto *const app = QCoreApplication::instance();
    if (!app) {
      return std::nullopt;
    }
  #if !defined(_WIN32) && !defined(__APPLE__)
    // Under Xwayland Qt sees this clipboard only at times.
    const char *const session = std::getenv("XDG_SESSION_TYPE");
    if (std::getenv("WAYLAND_DISPLAY") || (session && std::string {session} == "wayland") || QGuiApplication::platformName() != "xcb") {
      return std::nullopt;
    }
  #endif
    const auto promise = std::make_shared<std::promise<paths_t>>();
    auto result = promise->get_future();
    QMetaObject::invokeMethod(
      app,
      [promise]() {
        std::vector<fs::path> paths;
        if (const auto *const mime = QGuiApplication::clipboard()->mimeData()) {
          for (const auto &url : mime->urls()) {
            if (url.isLocalFile()) {
              paths.emplace_back(url.toLocalFile().toStdU16String());
            }
          }
        }
        promise->set_value(std::move(paths));
      },
      Qt::QueuedConnection
    );
    // Without a tray the application exists but never runs its events, and the app that copied may not answer.
    return result.wait_for(std::chrono::seconds {3}) == std::future_status::ready ? result.get() : std::nullopt;
  }
#else
  std::optional<std::vector<fs::path>> copied() {
    return std::nullopt;
  }
#endif
}  // namespace remote_ultra::files
