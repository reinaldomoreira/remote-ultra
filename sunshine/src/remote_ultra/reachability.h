/**
 * @file src/remote_ultra/reachability.h
 * @brief Whether this host can be reached from the internet, and who may pair from there.
 */
#pragma once

// standard includes
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <boost/property_tree/ptree_fwd.hpp>
#include <nlohmann/json_fwd.hpp>

// local includes
#include "interfaces.h"
#include "pcp.h"

namespace remote_ultra::reachability {
  /**
   * @brief Who can reach an IPv4 address.
   */
  enum class address_class_e {
    internet,  ///< Anyone.
    local,  ///< Only a local network.
    cgnat  ///< Only the network of a provider that shares public addresses among customers.
  };

  /**
   * @brief Classify an IPv4 address.
   *
   * @param address Address to classify.
   * @return Its class.
   */
  address_class_e classify(const boost::asio::ip::address_v4 &address);

  /**
   * @brief State of one port on the router.
   */
  enum class port_state_e {
    failed,  ///< Not open.
    mapped,  ///< Open towards this host.
    conflict  ///< Open towards another device.
  };

  /**
   * @brief What the last look at the router found.
   */
  struct state_t {
    std::map<pcp::port_t, port_state_e> ports;  ///< Streaming ports over IPv4.
    std::optional<boost::asio::ip::address_v4> external_ip;  ///< Address of the router outside.
    std::optional<boost::asio::ip::address_v6> ipv6;  ///< Global address clients should use.
    bool pinholed = false;  ///< Whether the router opened every streaming port for `ipv6`.
  };

  /**
   * @brief What paired clients are told.
   */
  struct summary_t {
    std::string external_ip;  ///< `ExternalIP`, empty when unknown or useless.
    std::string ipv6;  ///< `RuIPv6`, empty when there is none.
    std::string v4;  ///< mapped, manual, cgnat, unmapped or off.
    std::string v6;  ///< pinholed, unverified or none.

    /**
     * @brief Format the `RuNetwork` field.
     *
     * @return `1;v4=...;v6=...`.
     */
    [[nodiscard]] std::string network() const;
  };

  /**
   * @brief Reduce the state to what clients are told. Never claims that the host is reachable: it cannot know.
   *
   * @param state Last state of the router.
   * @param enabled Whether connections from the internet are allowed.
   * @param manual_ip Address typed by the user, which wins over the detected one.
   * @return The summary.
   */
  summary_t summarize(const state_t &state, bool enabled, const std::string &manual_ip);

  /**
   * @brief Choose the global IPv6 address that will still exist while the user is away.
   *
   * @param addresses Addresses of this computer.
   * @param interface_index Interface that leads to the internet, or 0 for any.
   * @return The address, if there is one.
   */
  std::optional<boost::asio::ip::address_v6> stable_ipv6(const std::vector<interfaces::address_t> &addresses, unsigned interface_index);

  /**
   * @brief Tell whether a peer comes from the internet rather than from a local network or a VPN.
   *
   * @param peer_address Address of the peer.
   * @param local_address Address of this computer that it connected to.
   * @param addresses Addresses of this computer.
   * @return Whether it may be a stranger.
   */
  bool is_internet_peer(const boost::asio::ip::address &peer_address, const boost::asio::ip::address &local_address, const std::vector<interfaces::address_t> &addresses);

  /**
   * @brief Answer a pairing request with an error when it comes from the internet and that is not allowed.
   *
   * @param peer Address of the client.
   * @param local Address of this computer that it connected to.
   * @param tree Response to fill.
   * @return Whether the request was refused.
   */
  bool refuse_pairing(const boost::asio::ip::address &peer, const boost::asio::ip::address &local, boost::property_tree::ptree &tree);

  /**
   * @brief Add the addresses and the network status to a server-info response. Only for paired clients.
   *
   * @param tree Response to fill.
   */
  void add_server_info(boost::property_tree::ptree &tree);

  /**
   * @brief Describe the network status for the web UI.
   *
   * @return JSON object.
   */
  nlohmann::json status();

  /**
   * @brief Collects what UPnP achieved, completes it with PCP, and publishes the result.
   * @details Used from the mapping thread only.
   */
  class mapper_t {
  public:
    mapper_t();

    /**
     * @brief Start a new look at the router.
     */
    void begin();

    /**
     * @brief Record the external address reported over UPnP.
     *
     * @param address Text sent by the router.
     */
    void external_ip(const char *address);

    /**
     * @brief Record the result of mapping a port. A conflict recorded in the same round stays.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     * @param mapped Whether it worked.
     */
    void record(const std::string &port, std::string_view proto, bool mapped);

    /**
     * @brief Record that a port belongs to another device.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     */
    void conflict(const std::string &port, std::string_view proto);

    /**
     * @brief Tell whether a mapping is ours to delete.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     * @return Whether this process mapped it and no other device took it since.
     */
    [[nodiscard]] bool owns(const std::string &port, std::string_view proto) const;

    /**
     * @brief Record the result of opening the IPv6 firewall for one port.
     *
     * @param address Local address it was opened for.
     * @param opened Whether it worked.
     */
    void pinhole(const char *address, bool opened);

    /**
     * @brief Reduce what was recorded since begin() to a state.
     *
     * @param required Ports that streaming needs.
     * @return The state before PCP.
     */
    [[nodiscard]] state_t collect(const std::vector<pcp::port_t> &required) const;

    /**
     * @brief Try PCP for whatever UPnP did not do and publish the state.
     *
     * @param ipv6 Whether the host listens on IPv6.
     */
    void finish(bool ipv6);

    /**
     * @brief Close the ports opened over PCP and forget the state.
     */
    void release();

  private:
    void map_ipv4(state_t &state);
    void map_ipv6(state_t &state);

    pcp::nonce_t nonce;
    std::map<pcp::port_t, port_state_e> results;
    std::set<pcp::port_t> owned;
    std::optional<boost::asio::ip::address_v4> router_ip;
    std::optional<boost::asio::ip::address_v6> pinhole_address;
    bool pinhole_failed = false;
    bool pcp_ipv4 = false;  ///< Whether release() has IPv4 mappings to close.
    std::optional<boost::asio::ip::address_v6> pcp_ipv6;  ///< Address release() has to close pinholes for.
  };
}  // namespace remote_ultra::reachability
