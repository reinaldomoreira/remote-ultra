/**
 * @file src/remote_ultra/clipboard_desktop.cpp
 * @brief Access to the clipboard of the desktop the host runs on.
 */
// local includes
#include "clipboard_desktop.h"

namespace remote_ultra::clipboard {
  bool desktop_start(std::function<void(content_t)>, std::function<bool()>) {
    return false;
  }

  void desktop_write(content_t) {
  }
}  // namespace remote_ultra::clipboard
