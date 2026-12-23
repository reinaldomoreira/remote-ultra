/**
 * @file src/remote_ultra/files_user.h
 * @brief Access to the files and the clipboard of the user signed in to the host.
 */
#pragma once

// standard includes
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace remote_ultra::files {
  /**
   * @brief Run something with the rights of the signed-in user, on the calling thread.
   *
   * The Windows service would otherwise read and write with the rights of the system.
   *
   * @param action What to run. Its exceptions reach the caller.
   * @return False, without running it, when nobody is signed in.
   */
  bool as_user(const std::function<void()> &action);

  /**
   * @brief Find the Downloads folder. Call inside as_user().
   *
   * @return Folder, or an empty path when there is none.
   */
  std::filesystem::path downloads();

  /**
   * @brief Read which files and folders are on the clipboard now. Not for the tray's thread.
   *
   * @return Their paths, or nothing when this host has no clipboard to read.
   */
  std::optional<std::vector<std::filesystem::path>> copied();

  /**
   * @brief Check whether a path is a link, to a folder or to a file.
   *
   * @param path Path to check.
   * @return True for a link, whether or not its target exists.
   */
  bool is_link(const std::filesystem::path &path);

  /**
   * @brief Mark a file as coming from another computer, so that the system warns before it runs. Not every disk can keep the mark.
   *
   * @param path File to mark.
   */
  void mark_downloaded(const std::filesystem::path &path);
}  // namespace remote_ultra::files
