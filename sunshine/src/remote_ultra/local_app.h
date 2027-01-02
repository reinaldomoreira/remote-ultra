/**
 * @file src/remote_ultra/local_app.h
 * @brief Lets the app on this computer manage the host: where the app finds it, and the key that stands for a login.
 */
#pragma once

// standard includes
#include <cstdint>
#ifdef SUNSHINE_TESTS
  #include <chrono>
  #include <filesystem>
  #include <optional>
#endif

// lib includes
#include <boost/asio/ip/address.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "src/confighttp.h"

namespace remote_ultra::local_app {
#ifdef SUNSHINE_TESTS
  inline std::filesystem::path data_dir_for_testing;  ///< Used instead of the host's data folder, which the tests must not change.
  inline std::optional<std::chrono::steady_clock::time_point> now_for_testing;  ///< Used instead of the clock.
#endif

  /**
   * @brief Write `app_link.json`, which tells the app the address and the certificate of this host.
   * @details It replaces the file in one step. A failure is only logged.
   *
   * @param port Port that the web UI listens on.
   */
  void write_link(std::uint16_t port);

  /**
   * @brief Delete the hash of the key when the app has not used it for 15 minutes, so that a stolen key doesn't last.
   * @details The time starts when the host first sees the hash.
   */
  void drop_unused_key();

  /**
   * @brief Call drop_unused_key() now and every minute.
   */
  void watch_key();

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
   * @brief Refuse a change by the app while a stream runs: its user could make it on the app's screen with injected input.
   * @details Refusing a pairing and unpairing only take access away, so they stay possible.
   *
   * @param response HTTP response, answered with 409 when refused.
   * @param request Request with the right key.
   * @return `true` when it was refused.
   */
  bool refuse_while_streaming(const confighttp::resp_https_t &response, const confighttp::req_https_t &request);

  /**
   * @brief Add the routes that only the app may use.
   *
   * @param server Server of the web UI.
   */
  void add_routes(confighttp::https_server_t &server);
}  // namespace remote_ultra::local_app
