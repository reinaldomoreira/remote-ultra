/**
 * @file src/remote_ultra/linux/clipboard_wayland.h
 * @brief Clipboard of a Wayland session, through the data-control protocol (KDE Plasma, wlroots).
 */
#pragma once

// standard includes
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// local includes
#include "src/remote_ultra/clipboard_desktop.h"

namespace remote_ultra::clipboard::wayland {
  /**
   * @brief What the host's session allows.
   */
  enum class session_e {
    none,  ///< Not a Wayland session.
    unsupported,  ///< A Wayland session that keeps its clipboard from background programs, such as GNOME.
    shared,  ///< The clipboard is being watched.
  };

  /**
   * @brief Reads one format of a clipboard offer, given its name and a size limit.
   *
   * It returns nothing when the format cannot be read in time or is over the limit.
   */
  using fetch_t = std::function<std::optional<std::string>(const std::string &, std::size_t)>;

  /**
   * @brief Take what may be shared from a clipboard offer. The content of a password is never read.
   *
   * @param formats Formats on offer.
   * @param fetch Reads one of them.
   * @return The item, or nothing when there is nothing to share.
   */
  std::optional<content_t> read_offer(const std::vector<std::string> &formats, const fetch_t &fetch);

  /**
   * @brief Start watching the clipboard. Only for the web server's thread.
   *
   * @param on_change Called with each new item, except those written by write().
   * @param is_active Whether any stream is running; the clipboard is not read while it returns false.
   * @return Whether it is being watched, and if not, why.
   */
  session_e start(std::function<void(content_t)> on_change, std::function<bool()> is_active);

  /**
   * @brief Replace the clipboard, if start() returned `shared`. Callable from any thread.
   *
   * @param content Item to write.
   * @return False when this clipboard is not in use.
   */
  bool write(const content_t &content);
}  // namespace remote_ultra::clipboard::wayland
