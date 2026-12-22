/**
 * @file src/remote_ultra/reachability.cpp
 * @brief Whether this host can be reached from the internet, and who may pair from there.
 */
// standard includes
#include <algorithm>
#include <cstdlib>
#include <format>
#include <mutex>
#include <tuple>
#include <utility>

// lib includes
#include <boost/asio.hpp>
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "reachability.h"
#include "src/config.h"
#include "src/crypto.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/rtsp.h"
#include "src/stream.h"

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

  bool is_internet_peer(const ip::address &peer_address, const ip::address &local_address, const std::vector<interfaces::address_t> &addresses) {
    const auto peer = net::normalize_address(peer_address);
    const auto local = net::normalize_address(local_address);

    // Tailscale uses the range of carrier-grade NAT, and so do the neighbors behind the same provider.
    // Only the first connect to an address of ours in that range.
    constexpr auto SHARED = "100.64.0.0/10";
    if (peer.is_v4() && contains(SHARED, peer.to_v4())) {
      return !local.is_v4() || !contains(SHARED, local.to_v4());
    }

    if (net::from_address(peer.to_string()) != net::WAN) {
      return false;
    }

    // Computers on the same network also talk over their global addresses.
    return std::ranges::none_of(addresses, [&peer](const interfaces::address_t &own) {
      if (own.address.is_v4() != peer.is_v4()) {
        return false;
      }
      const auto prefix = static_cast<unsigned short>(own.prefix);
      if (peer.is_v4()) {
        return prefix >= 8 && ip::network_v4 {own.address.to_v4(), prefix}.network() == ip::network_v4 {peer.to_v4(), prefix}.network();
      }
      // Tunnels such as Teredo and 6to4 call a large part of the internet on-link.
      const auto network = [prefix](const ip::address_v6 &address) {
        return ip::network_v6 {ip::address_v6 {address.to_bytes()}, prefix}.network();
      };
      return prefix >= 64 && network(own.address.to_v6()) == network(peer.to_v6());
    });
  }

  bool refuse_pairing(const ip::address &peer, const ip::address &local, boost::property_tree::ptree &tree) {
    if (!is_enabled() || config::nvhttp.pair_from_internet || !is_internet_peer(peer, local, interfaces::addresses())) {
      return false;
    }
    BOOST_LOG(info) << "Refused to pair with "sv << net::addr_to_normalized_string(peer) << ", which is on the internet"sv;
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 403);
    tree.put("root.<xmlattr>.status_message", "This computer does not pair over the internet. Pair on its local network or through a VPN first.");
    return true;
  }

  void add_server_info(boost::property_tree::ptree &tree) {
    const auto summary = summarize(get_state(), is_enabled(), config::nvhttp.external_ip);
    if (!summary.external_ip.empty()) {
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
        conflicts.push_back(std::format("{} {}", port.udp ? "UDP" : "TCP", port.number));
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

  mapper_t::mapper_t() {
    const auto random = crypto::rand(nonce.size());
    std::ranges::copy(random, nonce.begin());
  }

  void mapper_t::begin() {
    results.clear();
    router_ip.reset();
    pinhole_address.reset();
    pinhole_failed = false;
  }

  void mapper_t::external_ip(const char *address) {
    boost::system::error_code ec;
    if (const auto parsed = ip::make_address_v4(address, ec); !ec && !parsed.is_unspecified()) {
      router_ip = parsed;
    }
  }

  void mapper_t::record(const std::string &port, std::string_view proto, bool mapped) {
    const auto key = to_port(port, proto);
    if (mapped) {
      results[key] = port_state_e::mapped;
      owned.insert(key);
    } else {
      results.try_emplace(key, port_state_e::failed);
    }
  }

  void mapper_t::conflict(const std::string &port, std::string_view proto) {
    const auto key = to_port(port, proto);
    results[key] = port_state_e::conflict;
    owned.erase(key);
  }

  bool mapper_t::owns(const std::string &port, std::string_view proto) const {
    return owned.contains(to_port(port, proto));
  }

  void mapper_t::pinhole(const char *address, bool opened) {
    boost::system::error_code ec;
    if (const auto parsed = ip::make_address_v6(address, ec); !ec && is_global(parsed)) {
      pinhole_address = parsed;
    }
    pinhole_failed |= !opened;
  }

  state_t mapper_t::collect(const std::vector<pcp::port_t> &required) const {
    state_t state;
    for (const auto &port : required) {
      const auto it = results.find(port);
      state.ports[port] = it == results.end() ? port_state_e::failed : it->second;
    }
    state.external_ip = router_ip;
    if (pinhole_address && !pinhole_failed) {
      state.ipv6 = pinhole_address;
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

  void mapper_t::release() {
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
