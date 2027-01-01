/**
 * @file src/remote_ultra/local_app.h
 * @brief Lets the app on this computer manage the host: where the app finds it, and the key that stands for a login.
 */
#pragma once

// standard includes
#include <cstdint>
#ifdef SUNSHINE_TESTS
  #include <filesystem>
#endif

// lib includes
#include <boost/asio/ip/address.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "src/confighttp.h"

namespace remote_ultra::local_app {
#ifdef SUNSHINE_TESTS
  inline std::filesystem::path data_dir_for_testing;  ///< Used instead of the host's data folder, which the tests must not change.
#endif

  /**
   * @brief Write `app_link.json`, which tells the app the address and the certificate of this host.
   * @details It replaces the file in one step. A failure is only logged.
   *
   * @param port Port that the web UI listens on.
   */
  void write_link(std::uint16_t port);

  /**
   * @brief Check whether a request carries an app key, right or wrong.
   *
   * @param headers Request headers.
   * @return `true` when it does.
   */
  bool has_key(const SimpleWeb::CaseInsensitiveMultimap &headers);

  /**
   * @brief Check whether a request comes from this computer and carries the key whose hash is in `credentials/app_key`.
   *
   * @param remote Address of the peer.
   * @param local Address the peer connected to.
   * @param headers Request headers; a forwarding header means the peer is only a proxy.
   * @return `true` when the request needs no other login.
   */
  bool is_allowed(const boost::asio::ip::address &remote, const boost::asio::ip::address &local, const SimpleWeb::CaseInsensitiveMultimap &headers);

  /**
   * @brief Refuse to pair a device for the app while a stream runs: its user could approve more devices with injected input.
   *
   * @param response HTTP response, answered with 409 when refused.
   * @param request Authenticated request.
   * @return `true` when it was refused.
   */
  bool refuse_pairing(const confighttp::resp_https_t &response, const confighttp::req_https_t &request);

  /**
   * @brief Add the routes that only the app may use.
   *
   * @param server Server of the web UI.
   */
  void add_routes(confighttp::https_server_t &server);
}  // namespace remote_ultra::local_app
