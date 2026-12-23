/**
 * @file src/remote_ultra/reachability.h
 * @brief Whether this host can be reached from the internet, and who may pair from there.
 */
#pragma once

// standard includes
#include <functional>
#include <map>
#include <optional>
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
   * @details Doubtful peers count as internet.
   *
   * @param peer_address Address of the peer.
   * @param local_address Address of this computer that it connected to.
   * @param addresses Addresses of this computer.
   * @param gateways Default routers of this computer. Some replace the address of internet peers with their own.
   * @return Whether it may be a stranger.
   */
  bool is_internet_peer(const boost::asio::ip::address &peer_address, const boost::asio::ip::address &local_address, const std::vector<interfaces::address_t> &addresses, const std::vector<boost::asio::ip::address> &gateways);

  /**
   * @brief Tell whether a peer comes from the internet, with the current addresses and routers of this computer.
   *
   * @param peer Address of the peer.
   * @param local Address of this computer that it connected to.
   * @return Whether it may be a stranger.
   */
  bool is_internet_peer(const boost::asio::ip::address &peer, const boost::asio::ip::address &local);

  /**
   * @brief Tell whether a peer in 100.64.0.0/10 is another customer of the provider rather than a VPN peer.
   * @details Looser than is_internet_peer(): other subnets and VPNs are not strangers here, so it suits what a password protects as well.
   *
   * @param peer_address Address of the peer.
   * @param local_address Address of this computer that it connected to.
   * @param addresses Addresses of this computer.
   * @param gateways Default routers of this computer.
   * @return Whether it is a stranger.
   */
  bool is_carrier_neighbor(const boost::asio::ip::address &peer_address, const boost::asio::ip::address &local_address, const std::vector<interfaces::address_t> &addresses, const std::vector<boost::asio::ip::address> &gateways);

  /**
   * @brief Tell whether a peer is another customer of the provider, with the current addresses and routers of this computer.
   *
   * @param peer Address of the peer.
   * @param local Address of this computer that it connected to.
   * @return Whether it is a stranger.
   */
  bool is_carrier_neighbor(const boost::asio::ip::address &peer, const boost::asio::ip::address &local);

  /**
   * @brief Answer a pairing request with an error when it comes from the internet and that is not allowed.
   * @details Applies even while the internet switch is off, because the ports can be open anyway.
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
   * @brief Remove what an unpaired client on the internet has no use for from a server-info response.
   *
   * @param peer Address of the client.
   * @param local Address of this computer that it connected to.
   * @param tree Response to change.
   */
  void redact_server_info(const boost::asio::ip::address &peer, const boost::asio::ip::address &local, boost::property_tree::ptree &tree);

  /**
   * @brief Tell a program on this computer whether anybody streams from it. The state in the response leaves out monitors.
   *
   * @param peer Address of the client.
   * @param count_streams Counts the streams. Only called for this computer, because it may wait for one that is ending.
   * @param tree Response to change.
   */
  void add_streaming(const boost::asio::ip::address &peer, int (*count_streams)(), boost::property_tree::ptree &tree);

  /**
   * @brief Describe the network status for the web UI.
   *
   * @return JSON object.
   */
  nlohmann::json status();

  /**
   * @brief A port that this process opened over UPnP.
   */
  struct mapping_t {
    std::string control_url;  ///< Where the router takes commands.
    std::string service_type;  ///< Service that opened it.
    std::string client;  ///< Address of this computer it leads to.
  };

  /**
   * @brief An IPv6 firewall hole that this process opened over UPnP.
   */
  struct pinhole_t {
    std::string control_url;  ///< Where the router takes commands.
    std::string service_type;  ///< Service that opened it.
    std::string id;  ///< Identifier given by the router.
    std::string client {};  ///< Address of this computer it leads to, and that opened it.

    /**
     * @brief Tell whether both are the same hole to the router, which knows it by its identifier alone.
     */
    bool operator==(const pinhole_t &other) const {
      return control_url == other.control_url && service_type == other.service_type && id == other.id;
    }
  };

  /**
   * @brief The address to open IPv6 firewall holes for. The system replaces its temporary ones after a day or so.
   *
   * @param lan_client Address that miniupnpc uses.
   * @return The lasting address, or `lan_client` when there is none.
   */
  std::string stable_client(const char *lan_client);

  /**
   * @brief Open an IPv6 firewall hole, asking from the address it leads to.
   *
   * @param pinhole The hole. Receives the identifier, and the address when it is another one in the end.
   * @param fall_back Whether to use `lan_client` when the router refuses the address of the hole.
   * @param lan_client Address that miniupnpc uses.
   * @param port Port of this computer.
   * @param protocol IANA protocol number.
   * @param lifetime Seconds until the router closes it by itself.
   * @return A miniupnpc result.
   */
  int open_pinhole(pinhole_t &pinhole, bool fall_back, const std::string &lan_client, const std::string &port, const std::string &protocol, const std::string &lifetime);

  /**
   * @brief Close an IPv6 firewall hole, asking from the address it leads to while this computer has it.
   *
   * @param pinhole The hole.
   * @return A miniupnpc result.
   */
  int close_pinhole(const pinhole_t &pinhole);

  /**
   * @brief UPnP commands that close ports. They return a miniupnpc result.
   */
  struct commands_t {
    std::function<int(const mapping_t &, pcp::port_t)> delete_mapping;  ///< Close an IPv4 port.
    std::function<int(const pinhole_t &)> delete_pinhole;  ///< Close an IPv6 firewall hole.
  };

  /**
   * @brief Create the commands that talk to a real router.
   *
   * @return The commands.
   */
  commands_t router_commands();

  /**
   * @brief Collects what UPnP achieved, completes it with PCP, and publishes the result.
   * @details Used from the mapping thread only.
   */
  class mapper_t {
  public:
    /**
     * @brief Create a mapper.
     *
     * @param commands How to close ports.
     */
    explicit mapper_t(commands_t commands = router_commands());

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
     * @brief Record that a port belongs to another device, so it is not ours to close.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     */
    void conflict(const std::string &port, std::string_view proto);

    /**
     * @brief Remember a mapping to close later.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     * @param mapping The mapping.
     */
    void own(const std::string &port, std::string_view proto, mapping_t mapping);

    /**
     * @brief Delete a mapping that leads to an address this computer had before.
     *
     * @param port External port.
     * @param proto `TCP` or `UDP`.
     * @param client Address the mapping leads to.
     * @return Whether it was ours. False means that it belongs to another device.
     */
    bool reclaim(const std::string &port, std::string_view proto, std::string_view client);

    /**
     * @brief Remember an IPv6 firewall hole to close later, and close the one it replaces.
     *
     * @param port Port it was opened for.
     * @param proto `TCP` or `UDP`.
     * @param pinhole The hole.
     */
    void own_pinhole(const std::string &port, std::string_view proto, pinhole_t pinhole);

    /**
     * @brief Record the result of opening the IPv6 firewall for one port.
     *
     * @param address Local address it was opened for.
     * @param opened Whether it worked.
     */
    void pinhole(const char *address, bool opened);

    /**
     * @brief Reduce what was recorded since begin() to a state.
     * @details A few silent rounds repeat the last answer: the mappings outlive a lost discovery reply.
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
     * @brief Close every port this process opened and forget the state.
     */
    void release();

  private:
    /**
     * @brief What UPnP answered in one round.
     */
    struct round_t {
      std::map<pcp::port_t, port_state_e> results;  ///< State of each port.
      std::optional<boost::asio::ip::address_v4> router_ip;  ///< Address of the router outside.
      std::optional<boost::asio::ip::address_v6> pinhole_address;  ///< Address the firewall was opened for.
      bool pinhole_failed = false;  ///< Whether a port is missing in the firewall.
    };

    void map_ipv4(state_t &state);
    void map_ipv6(state_t &state);
    void release_upnp();

    commands_t commands;
    pcp::nonce_t nonce;
    round_t current;
    round_t previous;  ///< Last round with an answer.
    int silent_rounds = 0;  ///< Rounds without an answer since `previous`, without the current one.
    std::map<pcp::port_t, mapping_t> owned;
    std::map<pcp::port_t, pinhole_t> owned_pinholes;
    bool pcp_ipv4 = false;  ///< Whether release() has IPv4 mappings to close.
    std::optional<boost::asio::ip::address_v6> pcp_ipv6;  ///< Address release() has to close pinholes for.
  };
}  // namespace remote_ultra::reachability
