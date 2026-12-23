/**
 * @file src/remote_ultra/clipboard_desktop.h
 * @brief Access to the clipboard of the desktop the host runs on.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class QMimeData;

namespace remote_ultra::clipboard {
  constexpr auto text_type = "text/plain; charset=utf-8";  ///< MIME type of text items.
  constexpr auto png_type = "image/png";  ///< MIME type of image items.
  constexpr auto marker = "application/x-remote-ultra";  ///< Format carried by everything we write.
  constexpr auto password_hint = "x-kde-passwordManagerHint";  ///< Format that marks a password as "secret" on Linux.
  constexpr std::size_t max_body_size = 16 * 1024 * 1024;  ///< Largest item, in bytes.
  constexpr std::uint64_t max_pixels = 36'000'000;  ///< Largest image, in pixels: above 8K, and 144 MB once decoded.

  /**
   * @brief One clipboard item.
   */
  struct content_t {
    std::string type;  ///< MIME type: `text/plain; charset=utf-8` or `image/png`.
    std::string body;  ///< Raw bytes of the item.
  };

  /**
   * @brief Start watching the desktop clipboard, unless it already is. Called for each request of a client that may use
   * it, and for no other: on GNOME it can ask the user of the host.
   *
   * @param on_change Called with each new item, except those written by desktop_write() or replaced while being encoded.
   * @param is_active Whether any stream is running; the clipboard is not read while it returns false.
   * @return False when this host has no desktop clipboard to watch.
   */
  bool desktop_start(std::function<void(content_t)> on_change, std::function<bool()> is_active);

  /**
   * @brief Replace the desktop clipboard. Callable from any thread.
   *
   * @param content Item to write.
   * @return False when there is no clipboard to write to.
   */
  bool desktop_write(content_t content);

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  /**
   * @brief Take what may be shared from a clipboard snapshot.
   *
   * @param mime Contents of the clipboard.
   * @return Slow encoding step, callable from any thread; empty when there is nothing to share.
   */
  std::function<content_t()> capture(const QMimeData &mime);

  /**
   * @brief Build the clipboard contents for an item, marked as ours so that capture() skips them.
   *
   * @param content Validated item.
   * @return Clipboard contents, or null when the image cannot be decoded.
   */
  std::unique_ptr<QMimeData> compose(const content_t &content);
#endif

#ifdef __APPLE__
  /**
   * @brief Read the counter that macOS increments on each clipboard change.
   *
   * @return Current change count.
   */
  long pasteboard_change_count();

  /**
   * @brief Check whether the clipboard holds a password or other content its owner marked as private.
   *
   * @return True when the content must not leave this machine.
   */
  bool pasteboard_is_sensitive();
#endif
}  // namespace remote_ultra::clipboard
