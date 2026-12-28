/**
 * @file src/remote_ultra/socket_ends.h
 * @brief Both addresses of a connection, read once and without exceptions.
 */
#pragma once

// standard includes
#include <optional>

// lib includes
#include <boost/asio/ip/tcp.hpp>

namespace remote_ultra {
  /**
   * @brief The addresses of a connection.
   */
  struct socket_ends_t {
    boost::asio::ip::tcp::endpoint remote;  ///< Of the client, with its port.
    boost::asio::ip::address local;  ///< Of this host.
  };

  /**
   * @brief Read the addresses of a connection.
   *
   * @param socket Connection.
   * @return The addresses, or nothing when the client is gone.
   */
  inline std::optional<socket_ends_t> socket_ends(const boost::asio::ip::tcp::socket &socket) {
    boost::system::error_code remote_error;
    boost::system::error_code local_error;
    const auto remote = socket.remote_endpoint(remote_error);
    const auto local = socket.local_endpoint(local_error);
    return remote_error || local_error ? std::nullopt : std::optional {socket_ends_t {remote, local.address()}};
  }
}  // namespace remote_ultra
