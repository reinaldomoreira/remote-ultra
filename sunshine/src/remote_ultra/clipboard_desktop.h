/**
 * @file src/remote_ultra/clipboard_desktop.h
 * @brief Access to the clipboard of the desktop the host runs on.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace remote_ultra::clipboard {
  constexpr auto text_type = "text/plain; charset=utf-8";  ///< MIME type of text items.
  constexpr auto png_type = "image/png";  ///< MIME type of image items.
  constexpr std::size_t max_body_size = 16 * 1024 * 1024;  ///< Largest item, in bytes.
  constexpr std::uint64_t max_pixels = 64'000'000;  ///< Largest image, in pixels.

  /**
   * @brief One clipboard item.
   */
  struct content_t {
    std::string type;  ///< MIME type: `text/plain; charset=utf-8` or `image/png`.
    std::string body;  ///< Raw bytes of the item.
  };

  /**
   * @brief Start watching the desktop clipboard.
   *
   * @param on_change Called with each new item, except those written by desktop_write().
   * @param is_active Whether any stream is running; the clipboard is not read while it returns false.
   * @return False when this host has no desktop clipboard to watch.
   */
  bool desktop_start(std::function<void(content_t)> on_change, std::function<bool()> is_active);

  /**
   * @brief Replace the desktop clipboard. Callable from any thread.
   *
   * @param content Item to write.
   */
  void desktop_write(content_t content);
}  // namespace remote_ultra::clipboard
