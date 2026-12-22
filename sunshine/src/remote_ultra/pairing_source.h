/**
 * @file src/remote_ultra/pairing_source.h
 * @brief Who a pairing request counts against.
 */
#pragma once

// standard includes
#include <string>

namespace remote_ultra::pairing {
  constexpr int MAX_REQUESTS_PER_SOURCE = 4;  ///< Enough for the devices behind one router address, too few to fill the list.

  /**
   * @brief Group the addresses that one sender can use at will.
   *
   * @param address Normalized address of the sender.
   * @return The /64 network of an IPv6 address, or the address itself.
   */
  std::string source(const std::string &address);
}  // namespace remote_ultra::pairing
