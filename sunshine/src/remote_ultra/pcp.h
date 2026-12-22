/**
 * @file src/remote_ultra/pcp.h
 * @brief Port Control Protocol (RFC 6887) client that falls back to NAT-PMP (RFC 6886).
 */
#pragma once

// standard includes
#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>

namespace remote_ultra::pcp {
  /**
   * @brief How long the router keeps a mapping that is not refreshed.
   * @details Short, because the nonce that owns a mapping dies with the process: after a crash the router may
   * refuse a new one until this runs out.
   */
  constexpr std::uint32_t LIFETIME_SECONDS = 600;

  /**
   * @brief A local port that has to be reachable under the same number outside.
   */
  struct port_t {
    std::uint16_t number;  ///< Port number.
    bool udp;  ///< UDP when true, TCP otherwise.

    /**
     * @brief Order ports so that they can be keys.
     */
    auto operator<=>(const port_t &) const = default;
  };

  /**
   * @brief Result of asking for a mapping.
   */
  enum class outcome_e {
    mapped,  ///< The router opened the port under the same number.
    conflict,  ///< The router only offered another number, so someone else holds this one.
    refused,  ///< The router answered and said no.
    no_server  ///< Nothing that speaks the protocol answered.
  };

  /**
   * @brief Answer to a mapping request.
   */
  struct reply_t {
    outcome_e outcome;  ///< Result of the request.
    boost::asio::ip::address external_ip {};  ///< Address the port has outside, set when mapped.
  };

  using bytes_t = std::vector<std::uint8_t>;  ///< One datagram.
  using nonce_t = std::array<std::uint8_t, 12>;  ///< Secret that proves who owns a mapping.
  using accept_t = std::function<bool(const bytes_t &)>;  ///< Returns whether a datagram answers the request.
  using exchange_t = std::function<bool(const bytes_t &, const accept_t &)>;  ///< Sends a request until a datagram is accepted; false when none is.

  /**
   * @brief Asks one router to open and close ports.
   */
  class client_t {
  public:
    /**
     * @brief Create a client over a transport.
     *
     * @param exchange Transport to the router.
     * @param nonce Secret to use for every mapping.
     * @param address Local address the router sees as the source of the requests.
     */
    client_t(exchange_t exchange, const nonce_t &nonce, const boost::asio::ip::address &address);

    /**
     * @brief Open a port, or refresh it.
     *
     * @param port Port to open.
     * @return Answer of the router.
     */
    reply_t map(port_t port);

    /**
     * @brief Close a port opened with the same nonce.
     *
     * @param port Port to close.
     * @return Whether the router answered.
     */
    bool unmap(port_t port);

  private:
    /**
     * @brief Protocol the router is known to speak.
     */
    enum class protocol_e {
      unknown,  ///< It has not answered yet.
      pcp,  ///< Port Control Protocol.
      nat_pmp  ///< NAT-PMP.
    };

    reply_t request(port_t port, std::uint32_t lifetime);
    reply_t request_pcp(port_t port, std::uint32_t lifetime);
    reply_t request_nat_pmp(port_t port, std::uint32_t lifetime);
    bool query_nat_pmp_address();

    exchange_t exchange;
    nonce_t nonce;
    boost::asio::ip::address address;
    boost::asio::ip::address nat_pmp_external_ip;
    protocol_e protocol = protocol_e::unknown;
  };

  /**
   * @brief Create a client that talks to a real router.
   *
   * @param gateway Address of the router.
   * @param source Local address to send from, or an unspecified address to let the system choose.
   * @param nonce Secret to use for every mapping.
   * @return The client, or nothing when the router has no route.
   */
  std::optional<client_t> connect(const boost::asio::ip::address &gateway, const boost::asio::ip::address &source, const nonce_t &nonce);
}  // namespace remote_ultra::pcp
