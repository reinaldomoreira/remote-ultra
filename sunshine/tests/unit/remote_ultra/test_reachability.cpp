/**
 * @file tests/unit/remote_ultra/test_reachability.cpp
 * @brief Test src/remote_ultra/reachability.*. Never calls finish() or release(), which talk to the router.
 */
#include "../../tests_common.h"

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

  bool from_internet(const char *peer, const char *local, const std::vector<interfaces::address_t> &addresses = {}) {
    return is_internet_peer(ip::make_address(peer), ip::make_address(local), addresses);
  }

  interfaces::address_t own(const char *address, unsigned prefix, bool stable = true, unsigned interface_index = 1) {
    return {ip::make_address(address), prefix, interface_index, stable};
  }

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
  EXPECT_FALSE(from_internet("192.168.1.20", "192.168.1.10"));
  EXPECT_FALSE(from_internet("::ffff:192.168.1.20", "::ffff:192.168.1.10"));
  EXPECT_FALSE(from_internet("fe80::2", "fe80::1"));
  EXPECT_FALSE(from_internet("fd7a:115c:a1e0::2", "fd7a:115c:a1e0::1"));
}

TEST(RemoteUltraReachability, TreatsPublicPeersAsInternet) {
  const std::vector addresses {own("192.168.1.10", 24), own("2001:db8:1::1", 64)};
  EXPECT_TRUE(from_internet("203.0.113.7", "192.168.1.10", addresses));
  EXPECT_TRUE(from_internet("::ffff:203.0.113.7", "::ffff:192.168.1.10", addresses));
  EXPECT_TRUE(from_internet("2001:db8:2::1", "2001:db8:1::1", addresses));
}

TEST(RemoteUltraReachability, TreatsOnLinkGlobalPeersAsLocal) {
  EXPECT_FALSE(from_internet("2001:db8:1::2", "2001:db8:1::1", {own("2001:db8:1::1", 64)}));
  EXPECT_FALSE(from_internet("203.0.113.7", "203.0.113.1", {own("203.0.113.1", 24)}));
}

TEST(RemoteUltraReachability, IgnoresPrefixesThatSpanTheInternet) {
  EXPECT_TRUE(from_internet("2001:0:1::2", "2001:0:2::1", {own("2001:0:2::1", 32)}));
  EXPECT_TRUE(from_internet("203.0.113.7", "10.0.0.1", {own("10.0.0.1", 0)}));
}

TEST(RemoteUltraReachability, TellsVpnPeersFromProviderNeighbors) {
  EXPECT_FALSE(from_internet("100.70.0.2", "100.70.0.1"));
  EXPECT_TRUE(from_internet("100.70.0.2", "192.168.1.10"));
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

TEST(RemoteUltraReachability, OwnsOnlyWhatItMapped) {
  mapper_t mapper;
  mapper.record("47989", "TCP", true);
  mapper.begin();  // a round that ends early keeps the ownership
  EXPECT_TRUE(mapper.owns("47989", "TCP"));
  EXPECT_FALSE(mapper.owns("47989", "UDP"));

  mapper.conflict("47989", "TCP");
  EXPECT_FALSE(mapper.owns("47989", "TCP"));
}

TEST(RemoteUltraReachability, IgnoresAnExternalAddressThatIsNotOne) {
  mapper_t mapper;
  mapper.external_ip("");
  mapper.external_ip("<script>");
  mapper.external_ip("0.0.0.0");
  EXPECT_EQ(mapper.collect(PORTS).external_ip, std::nullopt);
}

TEST(RemoteUltraReachability, NeedsEveryPinhole) {
  mapper_t mapper;
  mapper.pinhole("2001:db8::1", true);
  EXPECT_TRUE(mapper.collect(PORTS).pinholed);
  mapper.pinhole("2001:db8::1", false);
  EXPECT_FALSE(mapper.collect(PORTS).pinholed);
}

TEST_F(RemoteUltraReachabilityConfig, RefusesToPairFromTheInternet) {
  EXPECT_TRUE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, PairsOnTheLocalNetwork) {
  EXPECT_FALSE(refused("192.168.1.20"));
}

TEST_F(RemoteUltraReachabilityConfig, PairsFromTheInternetWithTheOverride) {
  config::nvhttp.pair_from_internet = true;
  EXPECT_FALSE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, LeavesPairingAloneWhileTheSwitchIsOff) {
  config::sunshine.flags[config::flag::UPNP] = false;
  EXPECT_FALSE(refused("203.0.113.7"));
}

TEST_F(RemoteUltraReachabilityConfig, AddsTheManualAddressToTheServerInfo) {
  config::nvhttp.external_ip = "198.51.100.1";
  boost::property_tree::ptree tree;
  add_server_info(tree);
  EXPECT_EQ(tree.get<std::string>("root.ExternalIP"), "198.51.100.1");
  EXPECT_EQ(tree.get<std::string>("root.RuNetwork"), "1;v4=manual;v6=none");
  EXPECT_FALSE(tree.get_child_optional("root.RuIPv6"));
}
