/**
 * @file tests/unit/remote_ultra/test_tunnel_host.cpp
 * @brief Test src/remote_ultra/tunnel_host.cpp with a client in this process. Everything stays on loopback.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <boost/property_tree/ptree.hpp>

// local includes
#include "../tunnel/tunnel.h"

#include <src/config.h>
#include <src/confighttp.h>
#include <src/network.h>
#include <src/nvhttp.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/account_format.h>
#include <src/remote_ultra/interfaces.h>
#include <src/remote_ultra/reachability.h>
#include <src/remote_ultra/tunnel_host.h>
#include <src/rtsp.h>
#include <src/stream.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra;
  using nlohmann::json;
  namespace format = account_format;
  namespace ip = boost::asio::ip;
  using ip::tcp;

  constexpr auto patience = 15s;  ///< Longest wait for what must happen.
  const auto loopback = ip::make_address("127.0.0.1");

  void set_mailbox(const char *address) {
#ifdef _WIN32
    _putenv_s("REMOTE_ULTRA_MAILBOX", address);
#else
    setenv("REMOTE_ULTRA_MAILBOX", address, 1);
#endif
  }

  /**
   * @brief The client's end of a tunnel.
   */
  struct client_t {
    client_t() {
      tunnel = tunnel::Tunnel::create({.host = false, .test = true, .changed = [this](tunnel::State state, tunnel::End) {
                                         if (state != tunnel::State::probing && !std::exchange(told, true)) {
                                           opened.set_value(state == tunnel::State::open);
                                         }
                                       }});
    }

    /**
     * @brief Make the field of a `ring`.
     */
    json request() {
      auto candidates = json::array();
      for (const auto &address : tunnel->candidates()) {
        candidates.push_back({{"ip", address.ip}, {"port", address.port}});
      }
      const auto ports = tunnel->ports();
      return {
        {"key", format::to_hex(format::public_key(key))},
        {"candidates", candidates},
        {"ports", {{"http", ports[tunnel::HTTP]}, {"https", ports[tunnel::HTTPS]}, {"rtsp", ports[tunnel::RTSP]}, {"video", ports[tunnel::VIDEO]}, {"control", ports[tunnel::CONTROL]}, {"audio", ports[tunnel::AUDIO]}}},
      };
    }

    /**
     * @brief Start with the answer of the host.
     *
     * @return Whether the path opened.
     */
    bool start(const json &answer, const std::string &device, const std::string &host_device) {
      const auto theirs = format::from_hex(answer.at("key").get<std::string>(), 32).value();
      const auto keys = format::tunnel_keys(key, theirs, format::public_key(key), theirs, device, host_device);
      std::vector<tunnel::Address> peer;
      for (const auto &address : answer.at("candidates")) {
        peer.push_back({address.at("ip").get<std::string>(), address.at("port").get<std::uint16_t>()});
      }
      auto result = opened.get_future();
      tunnel->start(keys.client, keys.host, peer);
      return result.wait_for(patience) == std::future_status::ready && result.get();
    }

    std::string key = crypto::rand(32);  ///< Its private key for the tunnel.
    std::promise<bool> opened;  ///< Whether the path opened, once known.
    bool told = false;  ///< Whether `opened` is set.
    std::unique_ptr<tunnel::Tunnel> tunnel;  ///< The tunnel. Last, as its thread uses the others.
  };

  struct TunnelHostTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      tunnel_host::close_all();
      tunnel_host::forget_closed();
      tunnel_host::closing_time = 0s;
      set_mailbox("http://127.0.0.1:1");
      config::nvhttp.pair_from_internet = false;
      config::stream.lan_encryption_mode = config::ENCRYPTION_MODE_NEVER;
      config::stream.wan_encryption_mode = config::ENCRYPTION_MODE_MANDATORY;
      config::sunshine.bind_address.clear();
      access::sync({device("phone"), device("laptop"), device("tablet")});
    }

    void TearDown() override {
      tunnel_host::close_all();
      tunnel_host::forget_closed();
      tunnel_host::closing_time = closing_time;
      tunnel_host::fail_to_start = false;
      set_mailbox("");
      access::sync({});
      config::nvhttp.pair_from_internet = pair_from_internet;
      config::stream.lan_encryption_mode = lan_encryption_mode;
      config::stream.wan_encryption_mode = wan_encryption_mode;
      config::sunshine.bind_address = bind_address;
      config::sunshine.port = port;
      BaseTest::TearDown();
    }

    static access::device_t device(const std::string &certificate) {
      return {certificate, certificate, certificate, true, {}};
    }

    [[nodiscard]] json offer(const json &request, const std::string &certificate = "phone") const {
      return tunnel_host::offer(host_key, format::public_key(device_key), certificate, json::parse(request.dump()));  // read from text, as from the mailbox: that decides the type of its numbers
    }

    /**
     * @brief Get a request that is right, from nobody who listens.
     */
    static json plain_request() {
      return {
        {"key", format::to_hex(format::public_key(std::string(32, 'k')))},
        {"candidates", json::array({{{"ip", "127.0.0.1"}, {"port", 50000}}})},
        {"ports", {{"http", 50001}, {"https", 50002}, {"rtsp", 50003}, {"video", 50004}, {"control", 50005}, {"audio", 50006}}},
      };
    }

    static bool counts_as_internet(const std::string &peer) {
      return reachability::is_internet_peer(ip::make_address(peer), loopback);
    }

    static bool refuses_pairing() {
      boost::property_tree::ptree tree;
      return reachability::refuse_pairing(loopback, loopback, tree);
    }

    static int told_app() {
      boost::property_tree::ptree tree;
      tree.put("root.currentgame", 5);
      reachability::redact_server_info(loopback, loopback, tree);
      return tree.get<int>("root.currentgame");
    }

    const std::string host_key = crypto::rand(32);  ///< Private device key of the host.
    const std::string device_key = crypto::rand(32);  ///< Private device key of the device.
    decltype(tunnel_host::closing_time) closing_time = tunnel_host::closing_time;
    bool pair_from_internet = config::nvhttp.pair_from_internet;
    int lan_encryption_mode = config::stream.lan_encryption_mode;
    int wan_encryption_mode = config::stream.wan_encryption_mode;
    std::string bind_address = config::sunshine.bind_address;
    decltype(config::sunshine.port) port = config::sunshine.port;
  };

  TEST_F(TunnelHostTest, ThisComputerIsLocalWithoutATunnel) {
    EXPECT_FALSE(tunnel_host::any());
    EXPECT_FALSE(counts_as_internet("127.0.0.1"));
    EXPECT_FALSE(counts_as_internet("::1"));
    EXPECT_EQ(net::encryption_mode_for_address(loopback, loopback), config::ENCRYPTION_MODE_NEVER);
    EXPECT_FALSE(refuses_pairing());
    EXPECT_EQ(told_app(), 5);
  }

  TEST_F(TunnelHostTest, ThisComputerIsTheInternetDuringATunnel) {
    ASSERT_FALSE(offer(plain_request()).is_null());
    EXPECT_TRUE(tunnel_host::any());
    for (const auto *const address : {"127.0.0.1", "127.0.0.2", "::ffff:127.0.0.1", "::1"}) {
      EXPECT_TRUE(counts_as_internet(address)) << address;
      EXPECT_EQ(net::encryption_mode_for_address(ip::make_address(address), loopback), config::ENCRYPTION_MODE_MANDATORY) << address;
    }
    for (const auto &own : interfaces::addresses()) {
      EXPECT_TRUE(reachability::is_internet_peer(own.address, own.address)) << own.address;  // with bind_address, a tunnel comes from it
    }
    EXPECT_TRUE(refuses_pairing());
    EXPECT_EQ(told_app(), 0);
  }

  TEST_F(TunnelHostTest, ThisComputerIsLocalAgainAfterTheLastTunnel) {
    ASSERT_FALSE(offer(plain_request()).is_null());
    tunnel_host::close_all();
    EXPECT_FALSE(tunnel_host::any());
    EXPECT_FALSE(counts_as_internet("127.0.0.1"));
  }

  TEST_F(TunnelHostTest, RequestsLeftBehindByATunnelAreNotLocal) {
    tunnel_host::closing_time = 1h;
    ASSERT_FALSE(offer(plain_request()).is_null());
    tunnel_host::close_all();
    EXPECT_TRUE(counts_as_internet("127.0.0.1"));
    EXPECT_TRUE(refuses_pairing());
  }

  TEST_F(TunnelHostTest, TheSettingForPairingFromTheInternetHoldsForTunnels) {
    ASSERT_FALSE(offer(plain_request()).is_null());
    config::nvhttp.pair_from_internet = true;
    EXPECT_FALSE(refuses_pairing());
  }

  TEST_F(TunnelHostTest, ConnectionsOfATunnelAreToldFromOthers) {
    boost::asio::io_context context;
    tcp::acceptor service {context, {loopback, 0}};
    config::sunshine.port = service.local_endpoint().port();  // the service HTTP has the offset 0
    ASSERT_EQ(net::map_port(nvhttp::PORT_HTTP), service.local_endpoint().port());

    client_t client;
    ASSERT_TRUE(client.tunnel);
    const auto ports = client.tunnel->ports();
    const auto answer = offer(client.request());
    ASSERT_FALSE(answer.is_null());
    ASSERT_TRUE(client.start(answer, format::public_key(device_key), format::public_key(host_key)));

    const auto connect = [&](std::uint16_t to, tcp::socket &from) {
      std::optional<tcp::socket> accepted;
      service.async_accept([&accepted](const boost::system::error_code &ec, tcp::socket socket) {
        if (!ec) {
          accepted.emplace(std::move(socket));
        }
      });
      from.connect({loopback, to});
      context.restart();
      context.run_for(patience);
      return accepted;
    };

    tcp::socket through {context};
    const auto tunneled = connect(ports[tunnel::HTTP], through);
    ASSERT_TRUE(tunneled);
    const auto peer = tunneled->remote_endpoint();
    ASSERT_TRUE(peer.address().is_loopback());
    EXPECT_TRUE(tunnel_host::is_peer(peer));
    EXPECT_EQ(tunnel_host::address_of(peer), "127.0.0.1");  // the device is on this computer too
    EXPECT_EQ(tunnel_host::port_for(peer, nvhttp::PORT_HTTPS), ports[tunnel::HTTPS]);
    EXPECT_EQ(tunnel_host::port_for(peer, rtsp_stream::RTSP_SETUP_PORT), ports[tunnel::RTSP]);
    EXPECT_EQ(tunnel_host::port_for(*tunneled, stream::VIDEO_STREAM_PORT), ports[tunnel::VIDEO]);
    EXPECT_EQ(tunnel_host::port_for(*tunneled, stream::CONTROL_PORT), ports[tunnel::CONTROL]);
    EXPECT_EQ(tunnel_host::port_for(*tunneled, stream::AUDIO_STREAM_PORT), ports[tunnel::AUDIO]);
    EXPECT_EQ(tunnel_host::port_for(peer, confighttp::PORT_HTTPS), net::map_port(confighttp::PORT_HTTPS));  // it has no other
    config::stream.wan_encryption_mode = config::ENCRYPTION_MODE_NEVER;
    EXPECT_EQ(tunnel_host::encryption_mode(peer, loopback), config::ENCRYPTION_MODE_MANDATORY);  // whatever the owner chose for others
    EXPECT_FALSE(tunnel_host::is_peer({ip::make_address("203.0.113.7"), peer.port()}));  // the same number on another computer

    tcp::socket direct {context};
    const auto local = connect(service.local_endpoint().port(), direct);
    ASSERT_TRUE(local);
    EXPECT_FALSE(tunnel_host::is_peer(local->remote_endpoint()));
    EXPECT_EQ(tunnel_host::encryption_mode(local->remote_endpoint(), loopback), config::ENCRYPTION_MODE_NEVER);
    EXPECT_EQ(tunnel_host::port_for(local->remote_endpoint(), nvhttp::PORT_HTTPS), net::map_port(nvhttp::PORT_HTTPS));
    EXPECT_TRUE(refuses_pairing());  // nothing tells an address alone from the tunnel's
  }

  TEST_F(TunnelHostTest, EveryPortIsTheOwnOneWithoutATunnel) {
    const tcp::endpoint peer {loopback, 50000};
    EXPECT_FALSE(tunnel_host::is_peer(peer));
    EXPECT_EQ(tunnel_host::address_of(peer), "127.0.0.1");
    EXPECT_EQ(tunnel_host::address_of({ip::make_address("::ffff:192.0.2.1"), 50000}), "192.0.2.1");
    for (const auto offset : {nvhttp::PORT_HTTPS, static_cast<int>(rtsp_stream::RTSP_SETUP_PORT), static_cast<int>(stream::VIDEO_STREAM_PORT)}) {
      EXPECT_EQ(tunnel_host::port_for(peer, offset), net::map_port(offset));
    }
  }

  TEST_F(TunnelHostTest, ASocketWithoutAPeerGetsTheOwnPort) {
    boost::asio::io_context context;
    const tcp::socket socket {context};
    EXPECT_EQ(tunnel_host::port_for(socket, stream::VIDEO_STREAM_PORT), net::map_port(stream::VIDEO_STREAM_PORT));
  }

  TEST_F(TunnelHostTest, TheRecordKeepsAddressesThatNoTunnelExplains) {
    EXPECT_EQ(tunnel_host::shown_address("phone", "127.0.0.1"), "127.0.0.1");
    ASSERT_FALSE(offer(plain_request()).is_null());
    EXPECT_EQ(tunnel_host::shown_address("phone", "203.0.113.7"), "203.0.113.7");
    EXPECT_EQ(tunnel_host::shown_address("laptop", "127.0.0.1"), "127.0.0.1");
    EXPECT_EQ(tunnel_host::shown_address("phone", "127.0.0.1"), "127.0.0.1");  // no path yet
  }

  TEST_F(TunnelHostTest, ADeviceThatLosesItsAccessLosesItsTunnel) {
    ASSERT_FALSE(offer(plain_request()).is_null());
    tunnel_host::check();
    EXPECT_TRUE(tunnel_host::any());
    access::sync({device("laptop")});
    tunnel_host::check();
    EXPECT_FALSE(tunnel_host::any());
  }

  TEST_F(TunnelHostTest, ATunnelThatCannotStartTakesNoPlace) {
    tunnel_host::fail_to_start = true;
    for (std::size_t i = 0; i <= tunnel_host::max_per_device; ++i) {
      EXPECT_TRUE(offer(plain_request()).is_null());
    }
    EXPECT_FALSE(tunnel_host::any());
    tunnel_host::fail_to_start = false;
    EXPECT_FALSE(offer(plain_request()).is_null());
  }

  TEST_F(TunnelHostTest, OnlyPublicAddressesAreAskedForOurs) {
    // Numbers, so no name is looked up.
    for (const auto *const server : {"127.0.0.1:3478", "10.0.0.1:3478", "192.168.1.1:3478", "169.254.169.254:3478", "100.64.0.1:3478"}) {
      EXPECT_TRUE(tunnel_host::resolve_stun(server).empty()) << server;
    }
    const auto found = tunnel_host::resolve_stun("203.0.113.7:3478");
    ASSERT_EQ(found.size(), 1);
    EXPECT_EQ(found.front().ip, "203.0.113.7");
    EXPECT_EQ(found.front().port, 3478);
  }

  TEST_F(TunnelHostTest, TheDeviceSendsFirstAfterAnAttemptWithoutAPath) {
    boost::asio::io_context context;
    ip::udp::socket device {context, {loopback, 0}};
    auto request = plain_request();
    request["candidates"][0]["port"] = device.local_endpoint().port();
    // How long the host leaves the device alone; then the attempt ends without a path
    const auto quiet = [&]() {
      const auto start = std::chrono::steady_clock::now();
      EXPECT_FALSE(offer(request).is_null());
      EXPECT_FALSE(offer(request).is_null());  // another program of the device, which fails with it
      while (!device.available() && std::chrono::steady_clock::now() - start < patience) {
        std::this_thread::sleep_for(20ms);
      }
      const auto took = std::chrono::steady_clock::now() - start;
      while (tunnel_host::any() && std::chrono::steady_clock::now() - start < patience) {
        tunnel_host::check();
        std::this_thread::sleep_for(20ms);
      }
      EXPECT_FALSE(tunnel_host::any());
      std::array<char, 64> packet;
      while (device.available()) {
        device.receive(boost::asio::buffer(packet));
      }
      return took;
    };
    EXPECT_LT(quiet(), 2s);
    EXPECT_GE(quiet(), 2s);
    EXPECT_LT(quiet(), 2s);
  }

  TEST_F(TunnelHostTest, ADeviceGetsOnlyItsShare) {
    for (std::size_t i = 0; i < tunnel_host::max_per_device; ++i) {
      ASSERT_FALSE(offer(plain_request()).is_null()) << i;
    }
    EXPECT_TRUE(offer(plain_request()).is_null());
    EXPECT_FALSE(offer(plain_request(), "laptop").is_null());
  }

  TEST_F(TunnelHostTest, AFullHostOffersNoMore) {
    for (std::size_t i = 0; i < tunnel_host::max_tunnels; ++i) {
      ASSERT_FALSE(offer(plain_request(), i % 2 ? "phone" : "laptop").is_null()) << i;
    }
    EXPECT_TRUE(offer(plain_request(), "tablet").is_null());
  }

  TEST_F(TunnelHostTest, MalformedRequestsGetNone) {
    const auto low_order = std::string(64, '0');
    for (const auto &patch : std::vector<json> {
           {{"key", nullptr}},
           {{"key", 5}},
           {{"key", "abc"}},
           {{"key", low_order}},
           {{"candidates", nullptr}},
           {{"candidates", json::array()}},
           {{"candidates", json::array({1})}},
           {{"candidates", json::array({{{"ip", "127.0.0.1"}}})}},
           {{"candidates", json::array({{{"ip", 1}, {"port", 50000}}})}},
           {{"candidates", json::array({{{"ip", "127.0.0.1"}, {"port", "50000"}}})}},
           {{"candidates", json::array({{{"ip", "127.0.0.1"}, {"port", 115536}}})}},  // 50000 in 16 bits
           {{"candidates", json::array({{{"ip", "127.0.0.1"}, {"port", -15536}}})}},
           {{"candidates", json::array({{{"ip", "192.168.1.1"}, {"port", 50000}}})}},
           {{"candidates", json(5, {{"ip", "127.0.0.1"}, {"port", 50000}})}},
           {{"ports", nullptr}},
           {{"ports", {{"audio", nullptr}}}},
           {{"ports", {{"audio", 0}}}},
           {{"ports", {{"audio", 65536}}}},
           {{"ports", {{"audio", 1.5}}}},
         }) {
      auto request = plain_request();
      request.merge_patch(patch);
      EXPECT_TRUE(offer(request).is_null()) << patch;
    }
    for (const auto &request : {json {}, json::array(), json("text"), json(1)}) {
      EXPECT_TRUE(offer(request).is_null()) << request;
    }
    EXPECT_FALSE(tunnel_host::any());
  }

  TEST_F(TunnelHostTest, NoneWithoutAMailbox) {
    set_mailbox("");
    if (!mailbox_client::origin()) {  // the product has none yet
      EXPECT_TRUE(offer(plain_request()).is_null());
    }
    EXPECT_FALSE(tunnel_host::allowed(std::nullopt, true, "stun.example:3478"));
  }

  TEST_F(TunnelHostTest, TheOwnersSwitchDecides) {
    const mailbox_client::origin_t real {true, "mailbox.example", "443"};
    EXPECT_TRUE(tunnel_host::allowed(real, true, "stun.example:3478"));
    EXPECT_FALSE(tunnel_host::allowed(real, false, "stun.example:3478"));
    EXPECT_FALSE(tunnel_host::allowed(real, true, ""));
  }

  TEST_F(TunnelHostTest, TheMailboxOfATestNeedsNoSwitch) {
    EXPECT_TRUE(tunnel_host::allowed(mailbox_client::origin_t {false, "127.0.0.1", "1"}, false, ""));
  }
}  // namespace
