/**
 * @file src/remote_ultra/windows/stock.h
 * @brief Keeps the host from running next to stock Sunshine, which uses the same ports.
 */
#pragma once

#ifdef _WIN32
namespace remote_ultra::stock {
  /**
   * @brief Check, before anything is changed or opened, whether the host must not start. Logs why.
   *
   * @return `true` when stock Sunshine is running, or another copy of the host holds our ports.
   */
  bool blocks_start();

  /**
   * @brief The same check for the Start menu shortcut, which shows the reason in a window.
   *
   * @return `true` when the service must not be started.
   */
  bool warn_user();
}  // namespace remote_ultra::stock
#endif
