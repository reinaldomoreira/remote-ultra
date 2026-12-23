/**
 * @file src/remote_ultra/first_run.h
 * @brief Who may create the first web UI credentials.
 */
#pragma once

// lib includes
#include <boost/asio/ip/address.hpp>
#include <Simple-Web-Server/server_http.hpp>

namespace remote_ultra::first_run {
  constexpr auto REFUSED_MESSAGE =
    "For security, the first username and password can only be created on the host computer itself. "
    "On that computer, choose \"Open Sunshine\" in the tray menu, or run "
    "\"sunshine --creds <username> <password>\" and restart Sunshine. Then reload this page.";  ///< Tells a refused user what to do.

  /**
   * @brief Check whether a request comes from the host itself.
   *
   * @param remote Address of the peer.
   * @param local Address the peer connected to.
   * @param headers Request headers; a forwarding header means the peer is only a proxy.
   * @return `true` when the request may create the first credentials.
   */
  bool is_from_host(const boost::asio::ip::address &remote, const boost::asio::ip::address &local, const SimpleWeb::CaseInsensitiveMultimap &headers);
}  // namespace remote_ultra::first_run
