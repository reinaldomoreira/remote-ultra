/**
 * @file src/remote_ultra/pairing_source.h
 * @brief Who a pairing request comes from.
 */
#pragma once

// standard includes
#include <string>
#include <string_view>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <Simple-Web-Server/server_http.hpp>

namespace remote_ultra::pairing {
  constexpr int MAX_REQUESTS_PER_SOURCE = 4;  ///< Enough for the devices behind one router address, too few to fill the list.

  /**
   * @brief Group the addresses that one sender can use at will.
   *
   * @param address Normalized address of the sender.
   * @return The /64 network of an IPv6 address, or the address itself.
   */
  std::string source(const std::string &address);

  /**
   * @brief Tell whether a Host header names this computer in a way that no public DNS record can imitate.
   *
   * @param host Value of the header, with or without a port.
   * @param host_name Name of this computer.
   * @return Whether it is an IP address, localhost, or a local name of this computer.
   */
  bool is_own_host(std::string_view host, std::string_view host_name);

  /**
   * @brief Tell whether a web page made a request, rather than a client.
   *
   * @param headers Request headers.
   * @param from_this_computer Whether the peer is this computer, where a page can reach the host under any name (DNS rebinding).
   * @param host_name Name of this computer.
   * @return Whether to refuse the request.
   */
  bool is_web_page(const SimpleWeb::CaseInsensitiveMultimap &headers, bool from_this_computer, std::string_view host_name);

  /**
   * @brief Tell whether a peer is this computer.
   *
   * @param peer Address of the peer.
   * @return Whether the address is a loopback one or belongs to this computer.
   */
  bool is_this_computer(const boost::asio::ip::address &peer);
}  // namespace remote_ultra::pairing
