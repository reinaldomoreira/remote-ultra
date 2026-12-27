/**
 * @file src/remote_ultra/tunnel_host.h
 * @brief The host's end of the tunnels that devices of the account ask for, as docs/account-format.md section 11 defines them.
 * @details A tunnel hands its traffic to the host from this computer's own address, so whatever trusts that address must ask here first.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <boost/asio/ip/tcp.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "mailbox_client.h"

namespace tunnel {
  struct Address;
}

namespace remote_ultra::tunnel_host {
  constexpr std::size_t max_tunnels = 16;  ///< Tunnels of this host.
  constexpr std::size_t max_per_device = 8;  ///< Tunnels of one device.

  /// How long any() stays true after the last tunnel: a request can still wait in the host when its connection is gone. Tests shorten it.
  inline std::chrono::steady_clock::duration closing_time = std::chrono::seconds {30};

#ifdef SUNSHINE_TESTS
  inline bool fail_to_start = false;  ///< Whether tunnels fail to start, as when the system gives no thread.

  /**
   * @brief Forget that a tunnel closed, so that the next test finds this computer local again.
   */
  void forget_closed();
#endif

  /**
   * @brief Tell whether this host may offer tunnels.
   *
   * @param origin Where the mailbox is, or nothing without one.
   * @param from_internet Whether the owner allows connections from the internet.
   * @param stun STUN server, `name:port`, or nothing.
   * @return Whether it may. With the mailbox of a test, everything stays on this computer and needs neither of the others.
   */
  bool allowed(const std::optional<mailbox_client::origin_t> &origin, bool from_internet, std::string_view stun);

  /**
   * @brief Get the addresses of the STUN server.
   *
   * @param server Server, `name:port`.
   * @return At most one for each family, and only public ones; none when it takes longer than 1 s.
   */
  std::vector<tunnel::Address> resolve_stun(std::string_view server);

  /**
   * @brief Open this end of a tunnel that a device asked for. Blocks up to 2 s.
   * @details Call it and close_all() from one thread at a time. The account does so under its lock.
   *
   * @param own_private Private device key of this host.
   * @param sender Public device key of the device.
   * @param certificate_pem Certificate of the device.
   * @param request The field `tunnel` of its `ring`.
   * @return The field `tunnel` of the answer, or null when tunnels are off or all in use, or the request is malformed.
   */
  nlohmann::json offer(std::string_view own_private, std::string_view sender, const std::string &certificate_pem, const nlohmann::json &request);

  /**
   * @brief Tell whether a connection from this computer's own addresses may come from a tunnel.
   *
   * @return True from before a tunnel carries its first packet until `closing_time` after the last one closed.
   */
  bool any();

  /**
   * @brief Get the port that a client must connect to.
   *
   * @param peer Who asks.
   * @param service Port offset of a service, such as nvhttp::PORT_HTTPS.
   * @return The client's own local port for it when a tunnel asks, else net::map_port().
   */
  std::uint16_t port_for(const boost::asio::ip::tcp::endpoint &peer, int service);

  /**
   * @brief Get the port that a client must connect to. Never throws when it is already gone, unlike asking its socket.
   *
   * @param socket Connection of who asks.
   * @param service Port offset of a service.
   * @return As above.
   */
  std::uint16_t port_for(const boost::asio::ip::tcp::socket &socket, int service);

  /**
   * @brief Tell whether a connection comes from a tunnel.
   *
   * @param peer The other end of the connection.
   * @return Whether a tunnel made it.
   */
  bool is_peer(const boost::asio::ip::tcp::endpoint &peer);

  /**
   * @brief Get how much encryption a connection needs.
   *
   * @param peer The other end of the connection.
   * @param local Address of this end.
   * @return config::ENCRYPTION_MODE_MANDATORY for a tunnel, whatever the settings say, else net::encryption_mode_for_address().
   */
  int encryption_mode(const boost::asio::ip::tcp::endpoint &peer, const boost::asio::ip::address &local);

  /**
   * @brief Get the address that a connection really comes from.
   *
   * @param peer The other end of the connection.
   * @return Address of the device behind a tunnel, else that of the connection.
   */
  std::string address_of(const boost::asio::ip::tcp::endpoint &peer);

  /**
   * @brief Get the address to show for the stream of a device.
   *
   * @param certificate_pem Certificate of the device.
   * @param address Address that the stream comes from.
   * @return Address of the device behind its tunnel, if it has one and the stream comes from this computer, else `address`.
   */
  std::string shown_address(const std::string &certificate_pem, const std::string &address);

  /**
   * @brief Close the tunnels that ended and those of devices that lost their access. Runs every 2 s by itself.
   */
  void check();

  /**
   * @brief Close every tunnel.
   */
  void close_all();
}  // namespace remote_ultra::tunnel_host
