/**
 * @file tests/unit/remote_ultra/test_nat_lab.cpp
 * @brief The host's side of tooling/nat-lab. It opens ports on a real router, so it only runs there.
 */
#include "../../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <list>
#include <string>

// lib includes
#include <boost/asio.hpp>
#include <nlohmann/json.hpp>

// local includes
#include <src/config.h>
#include <src/confighttp.h>
#include <src/network.h>
#include <src/nvhttp.h>
#include <src/remote_ultra/reachability.h>
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/upnp.h>

namespace asio = boost::asio;
namespace fs = std::filesystem;
using namespace std::literals;

namespace {
  /**
   * @brief Tells whoever connects over TCP where the host thinks they come from.
   */
  struct tcp_port_t {
    asio::ip::tcp::acceptor acceptor;

    tcp_port_t(asio::io_context &io, std::uint16_t port):
        acceptor {io, {asio::ip::tcp::v6(), port}} {
      next();
    }

    void next() {
      acceptor.async_accept([this](const boost::system::error_code &error, asio::ip::tcp::socket socket) {
        if (error == asio::error::operation_aborted) {
          return;
        }
        boost::system::error_code ec = error;
        const auto peer = ec ? asio::ip::tcp::endpoint {} : socket.remote_endpoint(ec);
        const auto local = ec ? asio::ip::tcp::endpoint {} : socket.local_endpoint(ec);
        if (!ec) {
          const auto origin = remote_ultra::reachability::is_internet_peer(peer.address(), local.address()) ? "internet"s : "local"s;
          asio::write(socket, asio::buffer(origin), ec);
        }
        next();
      });
    }
  };

  /**
   * @brief Answers every datagram sent to one address, from that address like the real streams.
   */
  struct udp_port_t {
    asio::ip::udp::socket socket;
    asio::ip::udp::endpoint peer;
    std::array<char, 64> buffer;

    udp_port_t(asio::io_context &io, const asio::ip::address &address, std::uint16_t port):
        socket {io, {address, port}} {
      next();
    }

    void next() {
      socket.async_receive_from(asio::buffer(buffer), peer, [this](const boost::system::error_code &error, std::size_t) {
        if (error == asio::error::operation_aborted) {
          return;
        }
        if (!error) {
          boost::system::error_code ignored;
          socket.send_to(asio::buffer("host"sv), peer, 0, ignored);
        }
        next();
      });
    }
  };
}  // namespace

/**
 * @brief Runs the mapping thread and writes what the host reports to `state.json` until `stop` appears beside it.
 */
TEST(NatLabTest, OpensPortsOnTheRouter) {
  const char *const lab = std::getenv("REMOTE_ULTRA_TEST_NAT_LAB");
  if (!lab) {
    GTEST_SKIP() << "Only runs in tooling/nat-lab";
  }
  const fs::path folder {lab};

  config::sunshine.flags[config::flag::UPNP] = true;
  config::sunshine.address_family = "both";

  asio::io_context io;
  std::list<tcp_port_t> tcp_ports;
  for (const int port : {nvhttp::PORT_HTTP, nvhttp::PORT_HTTPS, confighttp::PORT_HTTPS, rtsp_stream::RTSP_SETUP_PORT}) {
    tcp_ports.emplace_back(io, net::map_port(port));
  }
  std::list<udp_port_t> udp_ports;
  for (const int port : {stream::VIDEO_STREAM_PORT, stream::CONTROL_PORT, stream::AUDIO_STREAM_PORT}) {
    for (const auto &own : remote_ultra::interfaces::addresses()) {
      udp_ports.emplace_back(io, own.address, net::map_port(port));
    }
  }

  auto mapping = upnp::start();
  ASSERT_TRUE(mapping);
  while (!fs::exists(folder / "stop")) {
    io.run_for(100ms);
    std::ofstream {folder / "state.new"} << remote_ultra::reachability::status();
    fs::rename(folder / "state.new", folder / "state.json");
  }

  // Closes the ports on the router, which the lab checks next.
  mail::man->event<bool>(mail::shutdown)->raise(true);
  mapping.reset();
}
