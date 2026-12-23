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
   * @return Exit code, or 0 to go on. ERROR_SHUTDOWN_IN_PROGRESS, which makes sunshinesvc stop, when stock's service
   *         is in charge; another one, which makes it try again, when a program holds our ports.
   */
  int blocks_start();

  /**
   * @brief The same check for the Start menu shortcut, which shows the reason in a window.
   *
   * @return `true` when the service must not be started.
   */
  bool warn_user();
}  // namespace remote_ultra::stock
#endif
