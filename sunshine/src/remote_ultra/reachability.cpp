/**
 * @file src/remote_ultra/reachability.cpp
 * @brief Whether this host can be reached from the internet, and who may pair from there.
 */
// standard includes
#include <algorithm>
#include <cstdlib>
#include <format>
#include <mutex>
#include <set>
#include <tuple>
#include <utility>

// lib includes
#include <boost/asio.hpp>
#include <boost/property_tree/ptree.hpp>
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>
#include <nlohmann/json.hpp>

// local includes
#include "pairing_source.h"
#include "reachability.h"
#include "src/config.h"
#include "src/crypto.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "tunnel_host.h"

using namespace std::literals;

namespace ip = boost::asio::ip;

namespace remote_ultra::reachability {
  namespace {
    std::mutex state_mutex;
    state_t current_state;

    state_t get_state() {
      std::scoped_lock lock {state_mutex};
      return current_state;
    }

    void set_state(state_t state) {
      std::scoped_lock lock {state_mutex};
      current_state = std::move(state);
    }

    bool is_enabled() {
      return config::sunshine.flags[config::flag::UPNP];
    }

    bool contains(const char *network, const ip::address_v4 &address) {
      const auto range = ip::make_network_v4(network);
      return ip::network_v4 {address, range.prefix_length()}.network() == range.network();
    }

    bool is_global(const ip::address_v6 &address) {
      return (address.to_bytes()[0] & 0xE0) == 0x20;  // 2000::/3
    }

    /**
     * @brief The ports a client needs. The web UI is deliberately not one of them.
     */
    std::vector<pcp::port_t> streaming_ports() {
      return {
        {net::map_port(nvhttp::PORT_HTTP), false},
        {net::map_port(nvhttp::PORT_HTTPS), false},
        {net::map_port(rtsp_stream::RTSP_SETUP_PORT), false},
        {net::map_port(stream::VIDEO_STREAM_PORT), true},
        {net::map_port(stream::CONTROL_PORT), true},
        {net::map_port(stream::AUDIO_STREAM_PORT), true},
      };
    }

    pcp::port_t to_port(const std::string &port, std::string_view proto) {
      return {static_cast<std::uint16_t>(std::atoi(port.c_str())), proto == "UDP"sv};
    }

    std::string to_string(pcp::port_t port) {
      return std::format("{} {}", port.udp ? "UDP" : "TCP", port.number);
    }

    bool all_mapped(const state_t &state) {
      return !state.ports.empty() && std::ranges::all_of(state.ports, [](const auto &entry) {
        return entry.second == port_state_e::mapped;
      });
    }

    /**
     * @brief Ask the system which IPv4 address it uses towards the internet. Sends no traffic.
     */
    std::optional<ip::address_v4> outgoing_ipv4() {
      boost::asio::io_context io;
      ip::udp::socket socket {io};
      boost::system::error_code ec;
      socket.connect({ip::make_address("8.8.8.8"), 53}, ec);
      if (ec) {
        return std::nullopt;
      }
      const auto local = socket.local_endpoint(ec);
      if (ec) {
        return std::nullopt;
      }
      return local.address().to_v4();
    }
  }  // namespace

  address_class_e classify(const ip::address_v4 &address) {
    // 192.0.0.0/29 is the customer side of DS-Lite, where the provider does the NAT as well.
    for (const auto *network : {"100.64.0.0/10", "192.0.0.0/29"}) {
      if (contains(network, address)) {
        return address_class_e::cgnat;
      }
    }
    for (const auto *network : {"0.0.0.0/8", "10.0.0.0/8", "127.0.0.0/8", "169.254.0.0/16", "172.16.0.0/12", "192.0.0.0/24", "192.168.0.0/16", "198.18.0.0/15", "224.0.0.0/3"}) {
      if (contains(network, address)) {
        return address_class_e::local;
      }
    }
    return address_class_e::internet;
  }

  std::string summary_t::network() const {
    return std::format("1;v4={};v6={}", v4, v6);
  }

  summary_t summarize(const state_t &state, bool enabled, const std::string &manual_ip) {
    summary_t summary {manual_ip, {}, "off", "none"};

    if (!manual_ip.empty()) {
      summary.v4 = "manual";
    } else if (enabled) {
      const auto external_class = state.external_ip ? classify(*state.external_ip) : address_class_e::internet;
      if (external_class == address_class_e::cgnat) {
        summary.v4 = "cgnat";
      } else if (external_class == address_class_e::local || !all_mapped(state)) {
        summary.v4 = "unmapped";
      } else {
        summary.v4 = "mapped";
        summary.external_ip = state.external_ip ? state.external_ip->to_string() : "";
      }
    }

    if (enabled && state.ipv6) {
      summary.ipv6 = state.ipv6->to_string();
      summary.v6 = state.pinholed ? "pinholed" : "unverified";
    }
    return summary;
  }

  std::optional<ip::address_v6> stable_ipv6(const std::vector<interfaces::address_t> &addresses, unsigned interface_index) {
    for (const auto &entry : addresses) {
      if (entry.address.is_v6() && entry.stable && is_global(entry.address.to_v6()) && (!interface_index || entry.interface_index == interface_index)) {
        return entry.address.to_v6();
      }
    }
    return std::nullopt;
  }

  std::string stable_client(const char *lan_client) {
    const auto gateway = interfaces::default_gateway(true);
    const auto stable = gateway ? stable_ipv6(interfaces::addresses(), gateway->to_v6().scope_id()) : std::nullopt;
    return stable ? stable->to_string() : lan_client;
  }

  bool is_internet_peer(const ip::address &peer_address, const ip::address &local_address, const std::vector<interfaces::address_t> &addresses, const std::vector<ip::address> &gateways) {
    const auto peer = net::normalize_address(peer_address);
    const auto local = net::normalize_address(local_address);

    if (peer.is_v6() && peer.to_v6().is_loopback()) {
      return false;
    }
    const auto same_host = [](const ip::address &a, const ip::address &b) {
      // The scope of a link-local address only says which interface it was seen on.
      return a.is_v6() && b.is_v6() ? a.to_v6().to_bytes() == b.to_v6().to_bytes() : a == b;
    };
    if (std::ranges::any_of(addresses, [&](const auto &own) {
          return same_host(own.address, peer);
        })) {
      return false;
    }
    if (std::ranges::any_of(gateways, [&](const auto &gateway) {
          return same_host(gateway, peer);
        })) {
      return true;
    }

    if (peer.is_v6()) {
      if (net::from_address(peer.to_string()) != net::WAN) {
        return false;
      }
      // Computers on the same network also talk over their global addresses.
      // Tunnels such as Teredo and 6to4 call a large part of the internet on-link.
      return std::ranges::none_of(addresses, [&peer](const auto &own) {
        const auto network = [&own](const ip::address &address) {
          return ip::network_v6 {ip::address_v6 {address.to_v6().to_bytes()}, static_cast<unsigned short>(own.prefix)}.network();
        };
        return own.address.is_v6() && own.prefix >= 64 && network(own.address) == network(peer);
      });
    }

    const auto peer_v4 = peer.to_v4();
    if (peer_v4.is_loopback()) {
      return false;
    }
    if (classify(peer_v4) == address_class_e::cgnat) {
      // Tailscale uses the range of carrier-grade NAT, but gives its interface a /32.
      // shortcut: a modem that also gets a /32 from its provider looks the same, tell them apart by interface if it matters.
      return std::ranges::none_of(addresses, [&local](const auto &own) {
        return own.address == local && own.prefix == 32 && local.is_v4() && classify(local.to_v4()) == address_class_e::cgnat;
      });
    }
    // Providers also use private ranges, and their public subnets are full of strangers,
    // so only the neighbors on a private network count as local.
    return std::ranges::none_of(addresses, [&peer_v4](const auto &own) {
      if (!own.address.is_v4() || own.prefix < 8 || classify(own.address.to_v4()) != address_class_e::local) {
        return false;
      }
      const auto prefix = static_cast<unsigned short>(own.prefix);
      return ip::network_v4 {own.address.to_v4(), prefix}.network() == ip::network_v4 {peer_v4, prefix}.network();
    });
  }

  bool is_carrier_neighbor(const ip::address &peer_address, const ip::address &local_address, const std::vector<interfaces::address_t> &addresses, const std::vector<ip::address> &gateways) {
    const auto is_shared = [](const ip::address &address) {
      return address.is_v4() && contains("100.64.0.0/10", address.to_v4());
    };
    const auto peer = net::normalize_address(peer_address);
    const auto local = net::normalize_address(local_address);
    if (!is_shared(peer)) {
      return false;
    }
    // A provider leads to the internet through this range. A VPN such as NetBird uses it without being the way out,
    // and Tailscale can be the way out, but always has a /32.
    const bool provider = std::ranges::any_of(gateways, is_shared);
    return std::ranges::none_of(addresses, [&](const auto &own) {
      return own.address == peer || (own.address == local && is_shared(local) && (own.prefix == 32 || !provider));
    });
  }

  namespace {
    std::vector<ip::address> default_gateways() {
      std::vector<ip::address> gateways;
      for (const bool ipv6 : {false, true}) {
        if (const auto gateway = interfaces::default_gateway(ipv6)) {
          gateways.push_back(*gateway);
        }
      }
      return gateways;
    }
  }  // namespace

  bool is_internet_peer(const ip::address &peer, const ip::address &local) {
    // Traffic of a tunnel comes from this computer's own addresses.
    return (tunnel_host::any() && pairing::is_this_computer(peer)) || is_internet_peer(peer, local, interfaces::addresses(), default_gateways());
  }

  bool is_carrier_neighbor(const ip::address &peer, const ip::address &local) {
    return is_carrier_neighbor(peer, local, interfaces::addresses(), default_gateways());
  }

  bool refuse_pairing(const ip::address &peer, const ip::address &local, boost::property_tree::ptree &tree) {
    if (config::nvhttp.pair_from_internet || !is_internet_peer(peer, local)) {
      return false;
    }
    BOOST_LOG(info) << "Refused to pair with "sv << net::addr_to_normalized_string(peer) << ", which may be on the internet. The option pair_from_internet allows it."sv;
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 403);
    tree.put("root.<xmlattr>.status_message", "This computer does not pair over the internet. Pair on its local network, or turn on \"Allow new devices to pair from the internet\" (pair_from_internet) in its network settings.");
    return true;
  }

  void redact_server_info(const ip::address &peer, const ip::address &local, boost::property_tree::ptree &tree) {
    if (!is_internet_peer(peer, local)) {
      return;
    }
    // Clients ignore a loopback LocalIP and read the rest again over HTTPS once paired. They need the name and the id to pair.
    tree.put("root.LocalIP", "127.0.0.1");
    tree.put("root.currentgame", 0);
    tree.put("root.state", "SUNSHINE_SERVER_FREE");
  }

  void add_streaming(const ip::address &peer, int (*count_streams)(), boost::property_tree::ptree &tree) {
    if (net::normalize_address(peer).is_loopback()) {
      tree.put("root.RuStreaming", count_streams() > 0 ? 1 : 0);
    }
  }

  void add_server_info(boost::property_tree::ptree &tree) {
    const auto summary = summarize(get_state(), is_enabled(), config::nvhttp.external_ip);
    // The caller already sent an address typed by the user.
    if (config::nvhttp.external_ip.empty() && !summary.external_ip.empty()) {
      tree.put("root.ExternalIP", summary.external_ip);
    }
    if (!summary.ipv6.empty()) {
      tree.put("root.RuIPv6", summary.ipv6);
    }
    tree.put("root.RuNetwork", summary.network());
  }

  nlohmann::json status() {
    const auto state = get_state();
    const auto summary = summarize(state, is_enabled(), config::nvhttp.external_ip);

    auto conflicts = nlohmann::json::array();
    for (const auto &[port, port_state] : state.ports) {
      if (port_state == port_state_e::conflict) {
        conflicts.push_back(to_string(port));
      }
    }

    nlohmann::json output;
    output["status"] = true;
    output["v4"] = summary.v4;
    output["v6"] = summary.v6;
    output["external_ip"] = summary.external_ip;
    output["ipv6"] = summary.ipv6;
    output["double_nat"] = state.external_ip && classify(*state.external_ip) == address_class_e::local;
    output["conflicts"] = std::move(conflicts);
    return output;
  }

  commands_t router_commands() {
    return {
      [](const mapping_t &mapping, pcp::port_t port) {
        return UPNP_DeletePortMapping(mapping.control_url.c_str(), mapping.service_type.c_str(), std::to_string(port.number).c_str(), port.udp ? "UDP" : "TCP", nullptr);
      },
      &close_pinhole
    };
  }

  mapper_t::mapper_t(commands_t commands):
      commands {std::move(commands)} {
    const auto random = crypto::rand(nonce.size());
    std::ranges::copy(random, nonce.begin());
  }

  void mapper_t::begin() {
    if (current.results.empty()) {
      ++silent_rounds;
    } else {
      silent_rounds = 0;
      previous = std::move(current);
    }
    current = {};
  }

  void mapper_t::external_ip(const char *address) {
    boost::system::error_code ec;
    if (const auto parsed = ip::make_address_v4(address, ec); !ec && !parsed.is_unspecified()) {
      current.router_ip = parsed;
    }
  }

  void mapper_t::record(const std::string &port, std::string_view proto, bool mapped) {
    const auto key = to_port(port, proto);
    if (mapped) {
      current.results[key] = port_state_e::mapped;
    } else {
      current.results.try_emplace(key, port_state_e::failed);
    }
  }

  void mapper_t::conflict(const std::string &port, std::string_view proto) {
    const auto key = to_port(port, proto);
    current.results[key] = port_state_e::conflict;
    owned.erase(key);
  }

  void mapper_t::own(const std::string &port, std::string_view proto, mapping_t mapping) {
    owned[to_port(port, proto)] = std::move(mapping);
  }

  bool mapper_t::reclaim(const std::string &port, std::string_view proto, std::string_view client) {
    const auto it = owned.find(to_port(port, proto));
    if (it == owned.end() || it->second.client != client) {
      return false;
    }
    commands.delete_mapping(it->second, it->first);
    return true;
  }

  void mapper_t::own_pinhole(const std::string &port, std::string_view proto, pinhole_t pinhole) {
    if (pinhole.id.empty()) {
      return;
    }
    const auto [it, inserted] = owned_pinholes.try_emplace(to_port(port, proto), pinhole);
    if (!inserted) {
      // A router that restarted counts from the start again, so the old identifier may now be another port's
      const bool reused = std::ranges::any_of(owned_pinholes, [&it](const auto &entry) {
        return entry.first != it->first && entry.second == it->second;
      });
      if (it->second != pinhole && !reused) {
        commands.delete_pinhole(it->second);
      }
      it->second = std::move(pinhole);
    }
  }

  void mapper_t::pinhole(const char *address, bool opened) {
    boost::system::error_code ec;
    if (const auto parsed = ip::make_address_v6(address, ec); !ec && is_global(parsed)) {
      current.pinhole_address = parsed;
    }
    current.pinhole_failed |= !opened;
  }

  state_t mapper_t::collect(const std::vector<pcp::port_t> &required) const {
    constexpr int MAX_SILENT_ROUNDS = 3;
    const auto &round = current.results.empty() && silent_rounds < MAX_SILENT_ROUNDS ? previous : current;

    state_t state;
    for (const auto &port : required) {
      const auto it = round.results.find(port);
      state.ports[port] = it == round.results.end() ? port_state_e::failed : it->second;
    }
    state.external_ip = round.router_ip;
    if (round.pinhole_address && !round.pinhole_failed) {
      state.ipv6 = round.pinhole_address;
      state.pinholed = true;
    }
    return state;
  }

  void mapper_t::finish(bool ipv6) {
    try {
      auto state = collect(streaming_ports());
      map_ipv4(state);
      if (ipv6) {
        map_ipv6(state);
      }
      const auto network = summarize(state, true, {}).network();
      if (network != summarize(get_state(), true, {}).network()) {
        BOOST_LOG(info) << "Internet access: "sv << network;
      }
      set_state(std::move(state));
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't check the internet access: "sv << e.what();
      set_state({});
    }
  }

  void mapper_t::map_ipv4(state_t &state) {
    const bool answered = std::ranges::any_of(state.ports, [](const auto &entry) {
      return entry.second != port_state_e::failed;
    });
    if (answered) {
      return;
    }

    // Without NAT there is nothing to map.
    if (const auto own = outgoing_ipv4(); own && classify(*own) == address_class_e::internet) {
      state.external_ip = own;
      for (auto &[port, port_state] : state.ports) {
        port_state = port_state_e::mapped;
      }
      return;
    }

    const auto gateway = interfaces::default_gateway(false);
    auto client = gateway ? pcp::connect(*gateway, ip::address_v4 {}, nonce) : std::nullopt;
    if (!client) {
      return;
    }
    for (auto &[port, port_state] : state.ports) {
      const auto reply = client->map(port);
      if (reply.outcome == pcp::outcome_e::no_server) {
        return;
      }
      if (reply.outcome == pcp::outcome_e::mapped) {
        pcp_ipv4 = true;
        port_state = port_state_e::mapped;
        if (reply.external_ip.is_v4()) {
          state.external_ip = reply.external_ip.to_v4();
        }
      } else if (reply.outcome == pcp::outcome_e::conflict) {
        port_state = port_state_e::conflict;
      }
    }
  }

  void mapper_t::map_ipv6(state_t &state) {
    const auto gateway = interfaces::default_gateway(true);
    if (!gateway) {
      return;
    }
    const auto stable = stable_ipv6(interfaces::addresses(), gateway->to_v6().scope_id());
    if (!stable || (state.pinholed && state.ipv6 == stable)) {
      return;
    }

    // UPnP may have opened a temporary address, which can be gone before the user needs it.
    if (auto client = pcp::connect(*gateway, *stable, nonce)) {
      const bool opened = std::ranges::all_of(streaming_ports(), [&](const pcp::port_t &port) {
        const auto reply = client->map(port);
        if (reply.outcome != pcp::outcome_e::mapped) {
          return false;
        }
        pcp_ipv6 = stable;
        return reply.external_ip == ip::address {*stable};
      });
      if (opened) {
        state.ipv6 = stable;
        state.pinholed = true;
      }
    }
    if (!state.pinholed) {
      state.ipv6 = stable;
    }
  }

  void mapper_t::release_upnp() {
    // A router that left would hold the shutdown for a timeout per port.
    std::set<std::string> unreachable;
    const auto close = [&unreachable](const std::string &control_url, const std::string &name, const auto &command) {
      if (unreachable.contains(control_url)) {
        return;
      }
      const int status = command();
      if (status == UPNPCOMMAND_HTTP_ERROR) {
        unreachable.insert(control_url);
      }
      if (status != UPNPCOMMAND_SUCCESS && status != 714 && status != 704) {  // NoSuchEntryInArray, NoSuchEntry
        BOOST_LOG(warning) << "Failed to close "sv << name << " on the router: "sv << status;
      } else {
        BOOST_LOG(debug) << "Closed "sv << name << " on the router"sv;
      }
    };

    for (const auto &[port, mapping] : owned) {
      close(mapping.control_url, to_string(port), [&]() {
        return commands.delete_mapping(mapping, port);
      });
    }
    for (const auto &[port, pinhole] : owned_pinholes) {
      close(pinhole.control_url, to_string(port) + " over IPv6", [&]() {
        return commands.delete_pinhole(pinhole);
      });
    }
    owned.clear();
    owned_pinholes.clear();
  }

  void mapper_t::release() {
    release_upnp();
    const auto close = [this](const ip::address &source) {
      const auto gateway = interfaces::default_gateway(source.is_v6());
      if (auto client = gateway ? pcp::connect(*gateway, source, nonce) : std::nullopt) {
        // Stops at the first silence, so a missing router delays the shutdown only once.
        std::ignore = std::ranges::all_of(streaming_ports(), [&client](const pcp::port_t &port) {
          return client->unmap(port);
        });
      }
    };
    try {
      if (pcp_ipv4) {
        close(ip::address_v4 {});
      }
      if (pcp_ipv6) {
        close(*pcp_ipv6);
      }
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "Couldn't close the ports on the router: "sv << e.what();
    }
    pcp_ipv4 = false;
    pcp_ipv6.reset();
    set_state({});
  }
}  // namespace remote_ultra::reachability
