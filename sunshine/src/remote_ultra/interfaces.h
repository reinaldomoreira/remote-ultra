/**
 * @file src/remote_ultra/interfaces.h
 * @brief Addresses and default routers of this computer.
 */
#pragma once

// standard includes
#include <optional>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>

namespace remote_ultra::interfaces {
  /**
   * @brief An address of this computer.
   */
  struct address_t {
    boost::asio::ip::address address;  ///< The address.
    unsigned prefix;  ///< Length of the on-link prefix.
    unsigned interface_index;  ///< Interface that holds it.
    bool stable;  ///< False for temporary, deprecated and unconfirmed IPv6 addresses.
  };

  /**
   * @brief List the addresses of the active interfaces.
   *
   * @return Every address, or nothing when the system refuses to tell.
   */
  std::vector<address_t> addresses();

  /**
   * @brief Find the router that leads to the internet. Sends no traffic.
   *
   * @param ipv6 Whether to look for the IPv6 router instead of the IPv4 one.
   * @return Its address, with the interface as the scope of a link-local one.
   */
  std::optional<boost::asio::ip::address> default_gateway(bool ipv6);
}  // namespace remote_ultra::interfaces
