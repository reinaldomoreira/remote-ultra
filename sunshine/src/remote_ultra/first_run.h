/**
 * @file src/remote_ultra/first_run.h
 * @brief Where the first web UI credentials come from, and which requests are from the host itself.
 */
#pragma once

// lib includes
#include <boost/asio/ip/address.hpp>
#include <Simple-Web-Server/server_http.hpp>

namespace remote_ultra::first_run {
  constexpr auto REFUSED_MESSAGE =
    "For security, the first username and password can't be created here. On the host computer, open "
    "\"This computer\" in " PROJECT_NAME " and set the web page password, or run "
    "\"sunshine --creds <username> <password>\" and restart the host. Then reload this page.";  ///< Tells a refused user what to do.

  /**
   * @brief Check whether a request comes from the host itself.
   *
   * @param remote Address of the peer.
   * @param local Address the peer connected to.
   * @param headers Request headers; a forwarding header means the peer is only a proxy.
   * @return `true` when it does.
   */
  bool is_from_host(const boost::asio::ip::address &remote, const boost::asio::ip::address &local, const SimpleWeb::CaseInsensitiveMultimap &headers);
}  // namespace remote_ultra::first_run
