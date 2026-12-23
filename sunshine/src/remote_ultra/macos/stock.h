/**
 * @file src/remote_ultra/macos/stock.h
 * @brief Keeps the host from running next to stock Sunshine, which uses the same ports and settings.
 */
#pragma once

// standard includes
#include <cstdint>

namespace remote_ultra::stock {
  /**
   * @brief Check whether a program of this Mac accepts connections on a port.
   *
   * @param port TCP port.
   * @return `true` when one does.
   */
  bool is_port_taken(std::uint16_t port);

  /**
   * @brief Check, before anything is changed or opened, whether the host must not start. Tells the user why.
   *
   * @return `true` when stock Sunshine runs or a program holds our ports.
   */
  bool blocks_start();
}  // namespace remote_ultra::stock
