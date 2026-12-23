/**
 * @file src/remote_ultra/state_file.cpp
 * @brief Writes the file with the paired devices and the web password so that no failure loses it.
 */
// standard includes
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <system_error>

// lib includes
#include <boost/property_tree/json_parser.hpp>

// platform includes
#ifdef _WIN32
  #include <io.h>
  #include <Windows.h>
#else
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

// local includes
#include "state_file.h"

namespace remote_ultra::state_file {
  namespace {
    namespace fs = std::filesystem;

    /**
     * @brief Create the file that will replace another, readable by nobody who cannot read that one.
     *
     * @param path File to create.
     * @param target File to replace, which may not exist.
     * @return The open file, or null with the reason in `errno`.
     */
    std::FILE *create(const fs::path &path, [[maybe_unused]] const fs::path &target) {
#ifdef _WIN32
      return _wfopen(path.c_str(), L"wbx");  // The folder's permissions; put_in_place() restores those of the target.
#else
      struct stat old {};
      const bool exists = stat(target.c_str(), &old) == 0;
      const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, exists ? 0600 : 0666);
      if (file < 0) {
        return nullptr;
      }
      if (exists && (fchown(file, old.st_uid, old.st_gid) != 0 || fchmod(file, old.st_mode & 07777) != 0)) {
        close(file);
        unlink(path.c_str());
        errno = EPERM;
        return nullptr;
      }
      return fdopen(file, "wb");
#endif
    }

    /**
     * @brief Write everything to the disk and close the file.
     *
     * @param file File to write and close.
     * @param text Content.
     * @return False when any step failed, with the reason in `errno`.
     */
    bool fill(std::FILE *file, const std::string &text) {
      bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size() && std::fflush(file) == 0;
      if (written) {
        // Otherwise a power cut could leave the new name on an empty file.
#ifdef _WIN32
        written = _commit(_fileno(file)) == 0;
#else
        written = fsync(fileno(file)) == 0 || errno == EINVAL || errno == ENOTSUP;  // Some network disks have no such thing.
#endif
      }
      const auto error = errno;
      const bool closed = std::fclose(file) == 0;
      if (!written) {
        errno = error;
      }
      return written && closed;
    }

    /**
     * @brief Put a file in the place of another.
     *
     * @param path New file.
     * @param target File to replace, which may not exist.
     * @return Whether it worked.
     */
    bool put_in_place(const fs::path &path, const fs::path &target) {
      std::error_code ec;
#ifdef _WIN32
      // Unlike a rename, it keeps the permissions of the target. It can fail with the target already gone.
      if (ReplaceFileW(target.c_str(), path.c_str(), nullptr, 0, nullptr, nullptr)) {
        return true;
      }
      if (fs::exists(target, ec)) {
        return false;
      }
#endif
      fs::rename(path, target, ec);
      return !ec;
    }

    /**
     * @brief Replace a file in one step.
     *
     * @param file File to replace.
     * @param text New content.
     * @return False when it has to be written in place.
     * @throws std::system_error When there is no room for the new content; the file is then intact.
     */
    bool replace(const fs::path &file, const std::string &text) {
      std::error_code ec;
      auto target = file;
      if (fs::is_symlink(file, ec)) {
        target = fs::canonical(file, ec);
        if (ec) {
          return false;  // Writing creates what the link points to.
        }
      }
      auto temporary = target;
      temporary += ".tmp";
      fs::remove(temporary, ec);  // Left by a host that was killed.
      auto *const out = create(temporary, target);
      if (!out) {
        if (errno == EACCES || errno == EPERM || errno == EROFS) {
          return false;
        }
        throw std::system_error {errno, std::generic_category()};
      }
      if (!fill(out, text)) {
        const auto error = errno;
        fs::remove(temporary, ec);
        throw std::system_error {error, std::generic_category()};
      }
      if (!put_in_place(temporary, target)) {
        fs::remove(temporary, ec);
        return false;
      }
      return true;
    }
  }  // namespace

  void write(const std::string &file, const boost::property_tree::ptree &tree) {
    std::ostringstream text;
    boost::property_tree::write_json(text, tree);
    if (!replace(file, text.str())) {
      boost::property_tree::write_json(file, tree);
    }
  }
}  // namespace remote_ultra::state_file
