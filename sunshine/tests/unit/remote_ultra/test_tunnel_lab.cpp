/**
 * @file tests/unit/remote_ultra/test_tunnel_lab.cpp
 * @brief Both ends of the tunnel-* rows of tooling/nat-lab. They need its routers, so they only run there.
 */
#include "../../../../tunnel/tunnel.h"
#include "../../tests_common.h"

// standard includes
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <nlohmann/json.hpp>

namespace asio = boost::asio;
namespace fs = std::filesystem;
using namespace std::literals;

namespace {
  constexpr std::size_t STREAM_SIZE = 1024 * 1024;
  constexpr std::uint32_t DATAGRAMS = 1000;
  constexpr std::uint32_t KNOCK = DATAGRAMS;  // the number of a datagram that only asks whether the path works

  bool wait_for(std::chrono::seconds limit, const std::function<bool()> &done) {
    for (const auto deadline = std::chrono::steady_clock::now() + limit; !done();) {
      if (std::chrono::steady_clock::now() > deadline) {
        return false;
      }
      std::this_thread::sleep_for(20ms);
    }
    return true;
  }

  /**
   * @brief Writes a file that never appears half written.
   */
  void write(const fs::path &file, const nlohmann::json &value) {
    auto unfinished = file;
    unfinished += ".new";
    std::ofstream {unfinished} << value;
    fs::rename(unfinished, file);
  }

  nlohmann::json to_json(const tunnel::Address &address) {
    return {{"ip", address.ip}, {"port", address.port}};
  }

  std::vector<tunnel::Address> read_addresses(const fs::path &file) {
    std::vector<tunnel::Address> addresses;
    std::ifstream input {file};
    for (const auto &address : nlohmann::json::parse(input)) {
      addresses.push_back({address.at("ip"), address.at("port")});
    }
    return addresses;
  }

  /**
   * @brief Stands for the host's services: sends back everything that arrives over TCP and UDP.
   */
  struct echo_t {
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor {io, {asio::ip::address_v4::loopback(), 0}};
    asio::ip::udp::socket udp {io, {asio::ip::address_v4::loopback(), 0}};
    asio::ip::udp::endpoint peer;
    std::array<char, 2048> datagram;
    std::thread thread;

    echo_t() {
      accept();
      receive();
      thread = std::thread {[this]() {
        io.run();
      }};
    }

    ~echo_t() {
      io.stop();
      thread.join();
    }

    void accept() {
      acceptor.async_accept([this](const boost::system::error_code &error, asio::ip::tcp::socket socket) {
        if (!error) {
          echo(std::make_shared<asio::ip::tcp::socket>(std::move(socket)), std::make_shared<std::array<char, 16384>>());
        }
        accept();
      });
    }

    void echo(std::shared_ptr<asio::ip::tcp::socket> socket, std::shared_ptr<std::array<char, 16384>> buffer) {
      auto &from = *socket;
      from.async_read_some(asio::buffer(*buffer), [this, socket, buffer](const boost::system::error_code &error, std::size_t size) {
        if (error) {
          return;
        }
        asio::async_write(*socket, asio::buffer(*buffer, size), [this, socket, buffer](const boost::system::error_code &error, std::size_t) {
          if (!error) {
            echo(socket, buffer);
          }
        });
      });
    }

    void receive() {
      udp.async_receive_from(asio::buffer(datagram), peer, [this](const boost::system::error_code &error, std::size_t size) {
        if (!error) {
          boost::system::error_code ignored;
          udp.send_to(asio::buffer(datagram, size), peer, 0, ignored);
        }
        receive();
      });
    }
  };

  /**
   * @brief How many of the datagrams came back. Waits first until one gets through, which may take a keep-alive of the host.
   */
  std::size_t move_datagrams(std::uint16_t port) {
    asio::io_context io;
    asio::ip::udp::socket socket {io, {asio::ip::address_v4::loopback(), 0}};
    socket.connect({asio::ip::address_v4::loopback(), port});
    socket.non_blocking(true);

    std::array<char, 1024> buffer {};
    const auto send = [&](std::uint32_t number) {
      std::memcpy(buffer.data(), &number, sizeof(number));
      boost::system::error_code ignored;
      socket.send(asio::buffer(buffer), 0, ignored);
    };
    std::set<std::uint32_t> returned;
    const auto receive = [&]() {
      std::array<char, 2048> answer;
      boost::system::error_code error;
      while (socket.receive(asio::buffer(answer), 0, error) == buffer.size() && !error) {
        std::uint32_t number;
        std::memcpy(&number, answer.data(), sizeof(number));
        returned.insert(number);
      }
    };

    wait_for(15s, [&]() {
      send(KNOCK);
      receive();
      return returned.contains(KNOCK);
    });
    returned.erase(KNOCK);
    std::uint32_t sent = 0;
    wait_for(15s, [&]() {
      receive();
      returned.erase(KNOCK);
      // At most 20 on the way: the lab tests routers, not buffers
      while (sent < DATAGRAMS && sent < returned.size() + 20) {
        send(sent++);
      }
      return returned.size() == DATAGRAMS;
    });
    return returned.size();
  }

  /**
   * @brief How many bytes of a stream came back as they were sent.
   */
  std::size_t move_stream(std::uint16_t port) {
    std::string sent(STREAM_SIZE, '\0');
    for (std::size_t i = 0; i < sent.size(); i++) {
      sent[i] = static_cast<char>(i * 31 + i / 251);
    }
    std::string returned(STREAM_SIZE, '\0');
    std::size_t received = 0;

    asio::io_context io;
    asio::ip::tcp::socket socket {io};
    boost::system::error_code error;
    socket.connect({asio::ip::address_v4::loopback(), port}, error);
    if (error) {
      return 0;
    }
    asio::async_write(socket, asio::buffer(sent), [](const boost::system::error_code &, std::size_t) {});
    asio::async_read(socket, asio::buffer(returned), [&](const boost::system::error_code &, std::size_t size) {
      received = size;
    });
    io.run_for(20s);
    return static_cast<std::size_t>(std::mismatch(returned.begin(), returned.begin() + received, sent.begin()).first - returned.begin());
  }
}  // namespace

/**
 * @brief Opens a tunnel to the other end, reports how it went, and moves data each time the lab asks, until `stop` appears.
 */
TEST(TunnelLabTest, OpensAPathThroughRouters) {
  const char *const lab = std::getenv("REMOTE_ULTRA_TEST_TUNNEL_LAB");
  const char *const role = std::getenv("REMOTE_ULTRA_TEST_TUNNEL_ROLE");
  if (!lab || !role) {
    GTEST_SKIP() << "Only runs in tooling/nat-lab";
  }
  const fs::path folder {lab};
  const bool host = role == "host"s;
  const auto other = host ? "client"s : "host"s;

  echo_t echo;
  tunnel::Config config;
  config.host = host;
  config.services[tunnel::HTTP] = echo.acceptor.local_endpoint().port();
  config.services[tunnel::VIDEO] = echo.udp.local_endpoint().port();
  config.stun = read_addresses(folder / "stun.json");
  if (host && std::getenv("REMOTE_ULTRA_TEST_TUNNEL_WAIT")) {
    config.wait = 2s;  // as after an attempt without a path
  }
  const auto tunnel = tunnel::Tunnel::create(std::move(config));
  ASSERT_TRUE(tunnel);

  auto candidates = nlohmann::json::array();
  for (const auto &address : tunnel->candidates()) {
    candidates.push_back(to_json(address));
  }
  const auto tell = [&]() {
    write(folder / std::format("{}.candidates", role), candidates);
  };
  if (!host) {
    tell();
  }
  const auto theirs = folder / (other + ".candidates");
  ASSERT_TRUE(wait_for(20s, [&]() {
    return fs::exists(theirs);
  }));

  if (!host && std::getenv("REMOTE_ULTRA_TEST_TUNNEL_HOLD")) {  // until the client's router has seen the host
    ASSERT_TRUE(wait_for(20s, [&]() {
      return fs::exists(folder / "go");
    }));
  }

  // In the product each tunnel has its own keys. Here nobody else listens.
  tunnel::Key from_client;
  tunnel::Key from_host;
  from_client.fill(1);
  from_host.fill(2);
  tunnel->start(host ? from_host : from_client, host ? from_client : from_host, read_addresses(theirs));
  if (host) {
    tell();  // as in the product, where the device starts with the host's answer
  }
  ASSERT_TRUE(wait_for(20s, [&]() {
    return tunnel->state() == tunnel::State::open || tunnel->state() == tunnel::State::ended;
  }));

  constexpr std::array ends {"none", "no_path", "silent", "idle", "moved", "closed", "error"};
  write(folder / std::format("{}.json", role), {
                                                 {"state", tunnel->state() == tunnel::State::open ? "open" : "ended"},
                                                 {"end", ends.at(static_cast<std::size_t>(tunnel->end()))},
                                                 {"candidates", candidates},
                                                 {"peer", to_json(tunnel->peer())},
                                               });

  for (int move = 1; !fs::exists(folder / "stop"); std::this_thread::sleep_for(20ms)) {
    if (!host && fs::exists(folder / std::format("move-{}", move))) {
      const auto datagrams = move_datagrams(tunnel->ports()[tunnel::VIDEO]);
      const auto stream = move_stream(tunnel->ports()[tunnel::HTTP]);
      write(folder / std::format("moved-{}.json", move), {{"stream", stream}, {"datagrams", datagrams}});
      move++;
    }
  }
}
