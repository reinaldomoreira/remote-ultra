/**
 * @file src/remote_ultra/files.h
 * @brief Files sent between the host and the clients that are streaming from it.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// local includes
#include "files_user.h"
#include "src/nvhttp.h"

namespace remote_ultra::files {
  constexpr std::size_t max_chunk = 256 * 1024;  ///< Most bytes in one request or answer.
  constexpr std::size_t max_name = 200;  ///< Longest file name, in bytes.
  constexpr std::size_t max_copied = 1000;  ///< Most files and folders in one offer, as many as a client accepts.
  constexpr std::size_t max_offers = 16;  ///< Offers a stream keeps; the oldest goes first.
  constexpr std::uintmax_t min_free = 1024 * 1024 * 1024;  ///< Bytes that receiving a file leaves free on the disk.

  /**
   * @brief HTTPS server the files are mounted on.
   */
  using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;

  /**
   * @brief Access to the signed-in user, replaceable so that tests stay in a folder of their own.
   */
  struct user_t {
    std::function<bool(const std::function<void()> &)> run = as_user;  ///< See as_user().
    std::function<std::filesystem::path()> folder = downloads;  ///< See downloads().
    std::function<std::optional<std::vector<std::filesystem::path>>()> clipboard = copied;  ///< See copied().
    /// Bytes free for the user on the disk of a folder.
    std::function<std::uintmax_t(const std::filesystem::path &)> available = [](const std::filesystem::path &folder) {
      return std::filesystem::space(folder).available;
    };
    /// Wait before another try to name a file.
    std::function<void()> wait = []() {
      std::this_thread::sleep_for(std::chrono::milliseconds {50});
    };
  };

  /**
   * @brief Read one character of a UTF-8 text.
   *
   * @param text Text that starts with the character.
   * @return Its code point and length in bytes; the length is 0 when it is malformed.
   */
  std::pair<char32_t, std::size_t> decode(std::string_view text);

  /**
   * @brief Turn the name a client sent into one that is safe on every system.
   *
   * @param name Name, in UTF-8, possibly with a path before it.
   * @return Last component without its bidirectional overrides, or nothing when the name must be refused.
   */
  std::optional<std::string> clean_name(std::string_view name);

  /**
   * @brief Check that a file fits and leaves the disk some room.
   *
   * @param available Bytes free on the disk.
   * @param missing Bytes still to be written.
   * @return True when it fits.
   */
  constexpr bool has_room(std::uintmax_t available, std::uintmax_t missing) {
    return available >= min_free && available - min_free >= missing;
  }

  /**
   * @brief Serve the files, unless the configuration turned them off. Call before the server starts.
   *
   * @param server Server that receives the resource.
   * @param user Access to the signed-in user.
   * @return Guard that waits for the request in progress and drops the others; destroy it before the server.
   */
  [[nodiscard]] std::shared_ptr<void> mount(server_t &server, user_t user = {});
}  // namespace remote_ultra::files
