/**
 * @file src/remote_ultra/state_file.cpp
 * @brief Writes the file with the paired devices and the web password so that no failure loses it.
 */
// standard includes
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <vector>

// lib includes
#include <boost/property_tree/json_parser.hpp>

// platform includes
#ifdef _WIN32
  #include <fcntl.h>
  #include <io.h>
  #include <Windows.h>
#else
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
  #ifdef __APPLE__
    #include <sys/acl.h>
  #else
    #include <sys/xattr.h>
  #endif
#endif

// local includes
#include "state_file.h"

namespace remote_ultra::state_file {
  namespace {
    namespace fs = std::filesystem;

#ifndef _WIN32
    /**
     * @brief Check whether a file has permissions beyond its mode, which a new file would not get.
     *
     * @param path File to check.
     * @return True when it has.
     */
    bool has_acl(const fs::path &path) {
  #ifdef __APPLE__
      auto *const acl = acl_get_file(path.c_str(), ACL_TYPE_EXTENDED);
      if (acl) {
        acl_free(acl);
      }
      return acl != nullptr;
  #else
      return getxattr(path.c_str(), "system.posix_acl_access", nullptr, 0) > 0;
  #endif
    }
#endif

    /**
     * @brief Create the file that will replace another, readable by nobody who cannot read that one.
     *
     * @param path File to create.
     * @param target File to replace, which may not exist.
     * @return The open file, or null with the reason in `errno`: `EPERM` when the target can only be written in place.
     */
    std::FILE *create(const fs::path &path, const fs::path &target) {
#ifdef _WIN32
      std::vector<std::byte> permissions;
      if (DWORD size = 0; !GetFileSecurityW(target.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &size) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        permissions.resize(size);
        if (!GetFileSecurityW(target.c_str(), DACL_SECURITY_INFORMATION, permissions.data(), size, &size)) {
          errno = EPERM;
          return nullptr;
        }
      } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        errno = EPERM;
        return nullptr;
      }
      SECURITY_ATTRIBUTES attributes {sizeof(attributes), permissions.empty() ? nullptr : permissions.data(), FALSE};
      auto *const handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        errno = error == ERROR_ACCESS_DENIED || error == ERROR_FILE_EXISTS || error == ERROR_SHARING_VIOLATION ? EPERM : EIO;
        return nullptr;
      }
      return _fdopen(_open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_BINARY), "wb");
#else
      struct stat old {};
      const bool exists = stat(target.c_str(), &old) == 0;
      if (exists && (access(target.c_str(), W_OK) != 0 || has_acl(target))) {
        errno = EPERM;
        return nullptr;
      }
      const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, exists ? 0600 : 0666);
      if (file < 0) {
        return nullptr;
      }
      // The new file may have got an access list from its folder.
      if (exists && (has_acl(path) || fchown(file, old.st_uid, old.st_gid) != 0 || fchmod(file, old.st_mode & 07777) != 0)) {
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
        if (errno == EACCES || errno == EEXIST || errno == EPERM || errno == EROFS) {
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
