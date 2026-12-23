/**
 * @file tests/unit/remote_ultra/test_reachability.cpp
 * @brief Test src/remote_ultra/reachability.*. Never calls finish(), and calls release() with fake commands only, so nothing reaches the router.
 */
#include "../../tests_common.h"

// standard includes
#include <format>

// lib includes
#include <boost/property_tree/ptree.hpp>

// local includes
#include <src/config.h>
#include <src/remote_ultra/reachability.h>

namespace ip = boost::asio::ip;
using namespace remote_ultra;
using namespace remote_ultra::reachability;

namespace {
  const std::vector<pcp::port_t> PORTS {{47989, false}, {47998, true}};

  state_t mapped_state(const char *external_ip) {
    state_t state;
    for (const auto &port : PORTS) {
      state.ports[port] = port_state_e::mapped;
    }
    state.external_ip = ip::make_address_v4(external_ip);
    return state;
  }

  const std::vector GATEWAYS {ip::make_address("192.168.1.1"), ip::make_address("fe80::ff%3")};

  bool from_internet(const char *peer, const char *local, const std::vector<interfaces::address_t> &addresses = {}) {
    return is_internet_peer(ip::make_address(peer), ip::make_address(local), addresses, GATEWAYS);
  }

  interfaces::address_t own(const char *address, unsigned prefix, bool stable = true, unsigned interface_index = 1) {
    return {ip::make_address(address), prefix, interface_index, stable};
  }

  /**
   * @brief Records what a mapper closes.
   */
  struct router_t {
    std::vector<std::string> closed;
    int answer = 0;

    commands_t commands() {
      return {
        [this](const mapping_t &mapping, pcp::port_t port) {
          closed.push_back(std::format("{} {} {} {}", mapping.control_url, mapping.client, port.udp ? "UDP" : "TCP", port.number));
          return answer;
        },
        [this](const pinhole_t &pinhole) {
          closed.push_back(std::format("{} {}", pinhole.control_url, pinhole.id));
          return answer;
        }
      };
    }
  };

  using closed_t = std::vector<std::string>;

  /**
   * @brief Restores the settings that the pairing guard and the server info read.
   */
  struct RemoteUltraReachabilityConfig: testing::Test {
    decltype(config::sunshine.flags) flags = config::sunshine.flags;
    std::string external_ip = config::nvhttp.external_ip;
    bool pair_from_internet = config::nvhttp.pair_from_internet;

    void SetUp() override {
      config::sunshine.flags[config::flag::UPNP] = true;
      config::nvhttp.external_ip.clear();
      config::nvhttp.pair_from_internet = false;
    }

    void TearDown() override {
      config::sunshine.flags = flags;
      config::nvhttp.external_ip = external_ip;
      config::nvhttp.pair_from_internet = pair_from_internet;
    }

    static bool refused(const char *peer) {
      boost::property_tree::ptree tree;
      const bool result = refuse_pairing(ip::make_address(peer), ip::make_address("192.168.1.10"), tree);
      EXPECT_EQ(tree.get("root.<xmlattr>.status_code", 0), result ? 403 : 0);
      return result;
    }
  };
}  // namespace

TEST(RemoteUltraReachability, ClassifiesAddresses) {
  using enum address_class_e;
  const std::vector<std::pair<const char *, address_class_e>> cases {
    {"203.0.113.7", internet},
    {"100.63.255.255", internet},
    {"100.64.0.0", cgnat},
    {"100.127.255.255", cgnat},
    {"100.128.0.0", internet},
    {"192.0.0.2", cgnat},
    {"192.0.0.8", local},
    {"10.1.2.3", local},
    {"172.15.0.1", internet},
    {"172.31.0.1", local},
    {"192.168.0.1", local},
    {"0.0.0.0", local},
    {"255.255.255.255", local},
  };
  for (const auto &[address, expected] : cases) {
    EXPECT_EQ(classify(ip::make_address_v4(address)), expected) << address;
  }
}

TEST(RemoteUltraReachability, SaysOffUntilTheSwitchIsOn) {
  auto state = mapped_state("203.0.113.7");
  state.ipv6 = ip::make_address_v6("2001:db8::1");
  const auto summary = summarize(state, false, "");
  EXPECT_EQ(summary.network(), "1;v4=off;v6=none");
  EXPECT_EQ(summary.external_ip, "");
  EXPECT_EQ(summary.ipv6, "");
}

TEST(RemoteUltraReachability, GivesTheAddressWhenEveryPortIsMapped) {
  const auto summary = summarize(mapped_state("203.0.113.7"), true, "");
  EXPECT_EQ(summary.network(), "1;v4=mapped;v6=none");
  EXPECT_EQ(summary.external_ip, "203.0.113.7");
}

TEST(RemoteUltraReachability, HidesTheAddressWhenAPortIsMissing) {
  auto state = mapped_state("203.0.113.7");
  state.ports[PORTS[1]] = port_state_e::conflict;
  const auto summary = summarize(state, true, "");
  EXPECT_EQ(summary.v4, "unmapped");
  EXPECT_EQ(summary.external_ip, "");
}

TEST(RemoteUltraReachability, ReportsCarrierGradeNat) {
  const auto summary = summarize(mapped_state("100.70.0.1"), true, "");
  EXPECT_EQ(summary.v4, "cgnat");
  EXPECT_EQ(summary.external_ip, "");
}

TEST(RemoteUltraReachability, ReportsASecondRouterAsUnmapped) {
  const auto summary = summarize(mapped_state("192.168.0.2"), true, "");
  EXPECT_EQ(summary.v4, "unmapped");
  EXPECT_EQ(summary.external_ip, "");
}

TEST(RemoteUltraReachability, PrefersTheManualAddress) {
  const auto summary = summarize(mapped_state("203.0.113.7"), true, "198.51.100.1");
  EXPECT_EQ(summary.v4, "manual");
  EXPECT_EQ(summary.external_ip, "198.51.100.1");
}

TEST(RemoteUltraReachability, TellsPinholedIpv6FromUnverified) {
  state_t state;
  state.ipv6 = ip::make_address_v6("2001:db8::1");
  EXPECT_EQ(summarize(state, true, "").network(), "1;v4=unmapped;v6=unverified");
  state.pinholed = true;
  EXPECT_EQ(summarize(state, true, "").network(), "1;v4=unmapped;v6=pinholed");
  EXPECT_EQ(summarize(state, true, "").ipv6, "2001:db8::1");
}

TEST(RemoteUltraReachability, ChoosesTheStableGlobalAddressOfTheInterface) {
  const std::vector addresses {
    own("192.168.1.10", 24, true, 2),
    own("fe80::1", 64, true, 2),
    own("fd00::1", 64, true, 2),
    own("2001:db8:1::1", 64, true, 1),
    own("2001:db8:2::1", 64, false, 2),
    own("2001:db8:2::2", 64, true, 2),
  };
  EXPECT_EQ(stable_ipv6(addresses, 2), ip::make_address_v6("2001:db8:2::2"));
  EXPECT_EQ(stable_ipv6(addresses, 3), std::nullopt);
}

TEST(RemoteUltraReachability, TreatsLocalPeersAsLocal) {
  EXPECT_FALSE(from_internet("127.0.0.1", "127.0.0.1"));
  EXPECT_FALSE(from_internet("::1", "::1"));
  const std::vector addresses {own("192.168.1.10", 24)};
  EXPECT_FALSE(from_internet("192.168.1.20", "192.168.1.10", addresses));
  EXPECT_FALSE(from_internet("::ffff:192.168.1.20", "::ffff:192.168.1.10", addresses));
  EXPECT_FALSE(from_internet("fe80::2", "fe80::1"));
  EXPECT_FALSE(from_internet("fd7a:115c:a1e0::2", "fd7a:115c:a1e0::1"));
}

TEST(RemoteUltraReachability, TreatsPublicPeersAsInternet) {
  const std::vector addresses {own("192.168.1.10", 24), own("2001:db8:1::1", 64)};
  EXPECT_TRUE(from_internet("203.0.113.7", "192.168.1.10", addresses));
  EXPECT_TRUE(from_internet("::ffff:203.0.113.7", "::ffff:192.168.1.10", addresses));
  EXPECT_TRUE(from_internet("2001:db8:2::1", "2001:db8:1::1", addresses));
}

TEST(RemoteUltraReachability, TreatsOnLinkGlobalIpv6PeersAsLocal) {
  EXPECT_FALSE(from_internet("2001:db8:1::2", "2001:db8:1::1", {own("2001:db8:1::1", 64)}));
}

TEST(RemoteUltraReachability, TreatsThisComputerAsLocal) {
  EXPECT_FALSE(from_internet("203.0.113.1", "203.0.113.1", {own("203.0.113.1", 24)}));
}

TEST(RemoteUltraReachability, TreatsZeroTierPeersAsLocal) {
  EXPECT_FALSE(from_internet("10.147.17.20", "10.147.17.10", {own("192.168.1.10", 24), own("10.147.17.10", 24, true, 2)}));
}

TEST(RemoteUltraReachability, TreatsNeighborsInAPublicSubnetAsInternet) {
  EXPECT_TRUE(from_internet("203.0.113.7", "203.0.113.1", {own("203.0.113.1", 24)}));
}

TEST(RemoteUltraReachability, TreatsPrivatePeersOfAnotherNetworkAsInternet) {
  EXPECT_TRUE(from_internet("10.5.6.7", "192.168.1.10", {own("192.168.1.10", 24)}));
  EXPECT_TRUE(from_internet("172.16.6.7", "192.168.1.10", {own("192.168.1.10", 24)}));
}

TEST(RemoteUltraReachability, TreatsTheRouterAsInternet) {
  EXPECT_TRUE(from_internet("192.168.1.1", "192.168.1.10", {own("192.168.1.10", 24)}));
  EXPECT_TRUE(from_internet("fe80::ff%4", "fe80::1", {own("fe80::1", 64)}));
}

TEST(RemoteUltraReachability, IgnoresPrefixesThatSpanTheInternet) {
  EXPECT_TRUE(from_internet("2001:0:1::2", "2001:0:2::1", {own("2001:0:2::1", 32)}));
  EXPECT_TRUE(from_internet("203.0.113.7", "10.0.0.1", {own("10.0.0.1", 0)}));
}

TEST(RemoteUltraReachability, TellsVpnPeersFromProviderNeighbors) {
  EXPECT_FALSE(from_internet("100.70.0.2", "100.70.0.1", {own("100.70.0.1", 32)}));
  EXPECT_FALSE(from_internet("::ffff:100.70.0.2", "::ffff:100.70.0.1", {own("100.70.0.1", 32)}));
  EXPECT_TRUE(from_internet("100.70.0.2", "192.168.1.10", {own("192.168.1.10", 24), own("100.70.0.1", 32)}));
  EXPECT_TRUE(from_internet("100.70.0.2", "100.70.0.1", {own("100.70.0.1", 30)}));  // LTE modem
}

TEST(RemoteUltraReachability, TellsCarrierNeighborsFromTheOwnersNetworks) {
  const auto neighbor = [](const char *peer, const char *local, const std::vector<interfaces::address_t> &addresses, const char *gateway) {
    return is_carrier_neighbor(ip::make_address(peer), ip::make_address(local), addresses, {ip::make_address(gateway)});
  };
  const std::vector lan {own("192.168.1.10", 24)};
  EXPECT_FALSE(neighbor("192.168.1.20", "192.168.1.10", lan, "192.168.1.1"));
  EXPECT_FALSE(neighbor("192.168.1.1", "192.168.1.10", lan, "192.168.1.1"));
  EXPECT_FALSE(neighbor("192.168.20.5", "192.168.1.10", lan, "192.168.1.1"));  // VLAN
  EXPECT_FALSE(neighbor("10.8.0.2", "10.8.0.1", {own("10.8.0.1", 32)}, "192.168.1.1"));  // WireGuard
  EXPECT_FALSE(neighbor("100.70.0.2", "100.70.0.1", {own("100.70.0.1", 32)}, "192.168.1.1"));  // Tailscale
  EXPECT_FALSE(neighbor("100.70.0.2", "100.70.0.1", {own("100.70.0.1", 32)}, "100.100.100.100"));  // Tailscale exit node
  EXPECT_FALSE(neighbor("::ffff:100.70.0.2", "::ffff:100.70.0.1", {own("100.70.0.1", 16)}, "192.168.1.1"));  // NetBird
  EXPECT_FALSE(neighbor("100.70.0.1", "100.70.0.1", {own("100.70.0.1", 30)}, "100.70.0.2"));  // This computer
  EXPECT_TRUE(neighbor("100.70.0.2", "100.70.0.1", {own("100.70.0.1", 30)}, "100.70.0.2"));  // LTE modem
  EXPECT_TRUE(neighbor("::ffff:100.70.0.2", "::ffff:192.168.1.10", lan, "192.168.1.1"));
}

TEST(RemoteUltraReachability, KeepsAConflictOverTheFailureItCaused) {
  mapper_t mapper;
  mapper.begin();
  mapper.record("47989", "TCP", true);
  mapper.conflict("47998", "UDP");
  mapper.record("47998", "UDP", false);
  mapper.external_ip("203.0.113.7");

  const auto state = mapper.collect(PORTS);
  EXPECT_EQ(state.ports.at(PORTS[0]), port_state_e::mapped);
  EXPECT_EQ(state.ports.at(PORTS[1]), port_state_e::conflict);
  EXPECT_EQ(state.external_ip, ip::make_address_v4("203.0.113.7"));
}

TEST(RemoteUltraReachability, ClosesItsPortsAfterAFailedDiscovery) {
  router_t router;
  mapper_t mapper {router.commands()};
  mapper.begin();
  mapper.own("47989", "TCP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.record("47989", "TCP", true);
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "7"});
  mapper.begin();
  mapper.release();
  EXPECT_EQ(router.closed, (closed_t {"http://router/ip 192.168.1.10 TCP 47989", "http://router/ip6 7"}));

  mapper.release();
  EXPECT_EQ(router.closed.size(), 2);
}

TEST(RemoteUltraReachability, LeavesPortsItDidNotOpen) {
  router_t router;
  mapper_t mapper {router.commands()};
  mapper.record("47989", "TCP", true);  // forwarded by hand
  mapper.own("47998", "UDP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.conflict("47998", "UDP");  // taken by another device since
  mapper.release();
  EXPECT_EQ(router.closed, closed_t {});
}

TEST(RemoteUltraReachability, StopsClosingWhenTheRouterIsGone) {
  router_t router;
  router.answer = -3;  // UPNPCOMMAND_HTTP_ERROR
  mapper_t mapper {router.commands()};
  mapper.own("47989", "TCP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.own("47998", "UDP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.release();
  EXPECT_EQ(router.closed.size(), 1);
}

TEST(RemoteUltraReachability, KeepsClosingAfterARefusal) {
  router_t router;
  router.answer = 606;  // Unauthorized
  mapper_t mapper {router.commands()};
  mapper.own("47989", "TCP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.own("47998", "UDP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});
  mapper.release();
  EXPECT_EQ(router.closed.size(), 2);
}

TEST(RemoteUltraReachability, ReclaimsAPortFromItsFormerAddress) {
  router_t router;
  mapper_t mapper {router.commands()};
  mapper.own("47989", "TCP", {"http://router/ip", "WANIPConnection", "192.168.1.10"});

  EXPECT_FALSE(mapper.reclaim("47989", "TCP", "192.168.1.30"));
  EXPECT_FALSE(mapper.reclaim("47989", "UDP", "192.168.1.10"));
  EXPECT_EQ(router.closed, closed_t {});

  EXPECT_TRUE(mapper.reclaim("47989", "TCP", "192.168.1.10"));
  EXPECT_EQ(router.closed, closed_t {"http://router/ip 192.168.1.10 TCP 47989"});
}

TEST(RemoteUltraReachability, ClosesAPinholeWhenAnotherReplacesIt) {
  router_t router;
  mapper_t mapper {router.commands()};
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "7"});
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "7"});
  EXPECT_EQ(router.closed, closed_t {});
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "8"});
  EXPECT_EQ(router.closed, closed_t {"http://router/ip6 7"});
}

TEST(RemoteUltraReachability, KeepsAPinholeThatGotTheIdentifierOfAnOldOne) {
  router_t router;
  mapper_t mapper {router.commands()};
  mapper.own_pinhole("47989", "TCP", {"http://router/ip6", "WANIPv6FirewallControl", "1"});
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "2"});
  // The router restarted, and another computer got the first identifier
  mapper.own_pinhole("47989", "TCP", {"http://router/ip6", "WANIPv6FirewallControl", "2"});
  router.closed.clear();
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "3"});
  EXPECT_EQ(router.closed, closed_t {});
}

TEST(RemoteUltraReachability, ClosesAPinholeFromTheAddressThatOpenedItLast) {
  std::string client;
  mapper_t mapper {{{}, [&client](const pinhole_t &pinhole) {
                      client = pinhole.client;
                      return 0;
                    }}};
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "7", "2001:db8::1"});
  mapper.own_pinhole("47998", "UDP", {"http://router/ip6", "WANIPv6FirewallControl", "7", "2001:db8::2"});
  EXPECT_EQ(client, "");  // the router gave the number to the new one
  mapper.release();
  EXPECT_EQ(client, "2001:db8::2");
}

TEST(RemoteUltraReachability, RemembersTheAnswerForAFewSilentRounds) {
  mapper_t mapper;
  mapper.begin();
  for (const auto &[port, proto] : {std::pair {"47989", "TCP"}, std::pair {"47998", "UDP"}}) {
    mapper.record(port, proto, true);
  }
  mapper.external_ip("203.0.113.7");
  for (int round = 0; round < 3; ++round) {
    mapper.begin();
    EXPECT_EQ(summarize(mapper.collect(PORTS), true, "").v4, "mapped") << round;
  }
  mapper.begin();
  EXPECT_EQ(summarize(mapper.collect(PORTS), true, "").v4, "unmapped");
}

TEST(RemoteUltraReachability, IgnoresAnExternalAddressThatIsNotOne) {
  mapper_t mapper;
  mapper.record("47989", "TCP", true);
  mapper.external_ip("");
  mapper.external_ip("<script>");
  mapper.external_ip("0.0.0.0");
  EXPECT_EQ(mapper.collect(PORTS).external_ip, std::nullopt);
}

TEST(RemoteUltraReachability, NeedsEveryPinhole) {
  mapper_t mapper;
  mapper.record("47989", "TCP", true);
  mapper.pinhole("2001:db8::1", true);
  EXPECT_TRUE(mapper.collect(PORTS).pinholed);
  mapper.pinhole("2001:db8::1", false);
  EXPECT_FALSE(mapper.collect(PORTS).pinholed);
}

TEST_F(RemoteUltraReachabilityConfig, RefusesToPairFromTheInternet) {
  EXPECT_TRUE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, PairsWithThisComputer) {
  EXPECT_FALSE(refused("127.0.0.1"));
}

TEST_F(RemoteUltraReachabilityConfig, PairsFromTheInternetWithTheOverride) {
  config::nvhttp.pair_from_internet = true;
  EXPECT_FALSE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, RefusesToPairFromTheInternetWhileTheSwitchIsOff) {
  config::sunshine.flags[config::flag::UPNP] = false;
  EXPECT_TRUE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, NamesTheOptionWhenItRefuses) {
  boost::property_tree::ptree tree;
  refuse_pairing(ip::make_address("203.0.113.7"), ip::make_address("192.168.1.10"), tree);
  EXPECT_NE(tree.get<std::string>("root.<xmlattr>.status_message").find("pair_from_internet"), std::string::npos);
}

TEST_F(RemoteUltraReachabilityConfig, RedactsTheServerInfoOnlyForTheInternet) {
  for (const auto &[peer, redacted] : {std::pair {"203.0.113.7", true}, std::pair {"127.0.0.1", false}}) {
    boost::property_tree::ptree tree;
    tree.put("root.uniqueid", "id");
    tree.put("root.LocalIP", "192.168.1.10");
    tree.put("root.currentgame", 5);
    tree.put("root.state", "SUNSHINE_SERVER_BUSY");
    redact_server_info(ip::make_address(peer), ip::make_address("192.168.1.10"), tree);
    EXPECT_EQ(tree.get<std::string>("root.uniqueid"), "id");
    EXPECT_EQ(tree.get<std::string>("root.LocalIP"), redacted ? "127.0.0.1" : "192.168.1.10");
    EXPECT_EQ(tree.get<int>("root.currentgame"), redacted ? 0 : 5);
    EXPECT_EQ(tree.get<std::string>("root.state"), redacted ? "SUNSHINE_SERVER_FREE" : "SUNSHINE_SERVER_BUSY");
  }
}

TEST_F(RemoteUltraReachabilityConfig, TellsOnlyThisComputerAboutStreams) {
  for (const auto &[peer, told] : {std::pair {"127.0.0.1", true}, std::pair {"::ffff:127.0.0.1", true}, std::pair {"192.168.1.20", false}}) {
    boost::property_tree::ptree tree;
    add_streaming(ip::make_address(peer), [] {
      return 2;
    }, tree);
    EXPECT_EQ(tree.get("root.RuStreaming", 0), told ? 1 : 0) << peer;
  }
}

TEST_F(RemoteUltraReachabilityConfig, LeavesTheManualAddressToTheCaller) {
  config::nvhttp.external_ip = "198.51.100.1";
  boost::property_tree::ptree tree;
  add_server_info(tree);
  EXPECT_FALSE(tree.get_child_optional("root.ExternalIP"));
  EXPECT_EQ(tree.get<std::string>("root.RuNetwork"), "1;v4=manual;v6=none");
  EXPECT_FALSE(tree.get_child_optional("root.RuIPv6"));
}
