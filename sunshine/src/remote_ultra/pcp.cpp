/**
 * @file src/remote_ultra/pcp.cpp
 * @brief Port Control Protocol (RFC 6887) client that falls back to NAT-PMP (RFC 6886).
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

// lib includes
#include <boost/asio.hpp>

// local includes
#include "pcp.h"

using namespace std::literals;

namespace ip = boost::asio::ip;

namespace remote_ultra::pcp {
  namespace {
    constexpr std::uint16_t SERVER_PORT = 5351;
    constexpr std::uint8_t PCP_VERSION = 2;
    constexpr std::uint8_t OPCODE_MAP = 1;
    constexpr std::uint8_t RESPONSE = 0x80;
    constexpr std::uint8_t UNSUPPORTED_VERSION = 1;
    constexpr std::size_t PCP_MAP_SIZE = 60;
    constexpr std::size_t NONCE_OFFSET = 24;

    void put16(bytes_t &out, std::uint16_t value) {
      out.push_back(value >> 8);
      out.push_back(value & 0xFF);
    }

    void put32(bytes_t &out, std::uint32_t value) {
      put16(out, value >> 16);
      put16(out, value & 0xFFFF);
    }

    std::uint16_t get16(const bytes_t &in, std::size_t offset) {
      return in[offset] << 8 | in[offset + 1];
    }

    void put_address(bytes_t &out, const ip::address &address) {
      const auto bytes = (address.is_v4() ? ip::make_address_v6(ip::v4_mapped, address.to_v4()) : address.to_v6()).to_bytes();
      out.insert(out.end(), bytes.begin(), bytes.end());
    }

    ip::address get_address(const bytes_t &in, std::size_t offset) {
      ip::address_v6::bytes_type bytes;
      std::copy_n(in.begin() + offset, bytes.size(), bytes.begin());
      const ip::address_v6 address {bytes};
      if (address.is_v4_mapped()) {
        return ip::make_address_v4(ip::v4_mapped, address);
      }
      return address;
    }

    /**
     * @brief A connected UDP socket with deadlines.
     */
    struct channel_t {
      boost::asio::io_context io;
      ip::udp::socket socket {io};
      std::array<std::uint8_t, 1100> buffer;  // the largest PCP message

      bool exchange(const bytes_t &request, const accept_t &accept) {
        boost::system::error_code ec;
        for (const auto timeout : {250ms, 500ms, 1000ms}) {
          socket.send(boost::asio::buffer(request), 0, ec);
          if (ec) {
            return false;
          }

          const auto deadline = std::chrono::steady_clock::now() + timeout;
          while (true) {
            std::optional<std::size_t> received;
            socket.async_receive(boost::asio::buffer(buffer), [&](const boost::system::error_code &error, std::size_t size) {
              ec = error;
              received = size;
            });
            io.restart();
            io.run_until(deadline);
            if (!received) {
              boost::system::error_code ignored;
              socket.cancel(ignored);
              io.restart();
              io.run();
              break;
            }
            if (ec) {
              return false;  // the router says that nothing listens there
            }
            if (accept({buffer.begin(), buffer.begin() + *received})) {
              return true;
            }
          }
        }
        return false;
      }
    };
  }  // namespace

  client_t::client_t(exchange_t exchange, const nonce_t &nonce, const ip::address &address):
      exchange {std::move(exchange)},
      nonce {nonce},
      address {address} {
  }

  reply_t client_t::map(port_t port) {
    const auto reply = request(port, LIFETIME_SECONDS);
    if (reply.outcome == outcome_e::conflict) {
      // The client expects the same number outside, so the one offered instead would only be a hole.
      request(port, 0);
    }
    return reply;
  }

  bool client_t::unmap(port_t port) {
    return request(port, 0).outcome != outcome_e::no_server;
  }

  reply_t client_t::request(port_t port, std::uint32_t lifetime) {
    if (protocol != protocol_e::nat_pmp) {
      const auto reply = request_pcp(port, lifetime);
      if (reply.outcome != outcome_e::no_server) {
        protocol = protocol_e::pcp;
        return reply;
      }
      // NAT-PMP is IPv4 only
      if (protocol == protocol_e::pcp || !address.is_v4() || !query_nat_pmp_address()) {
        return reply;
      }
      protocol = protocol_e::nat_pmp;
    }
    return request_nat_pmp(port, lifetime);
  }

  reply_t client_t::request_pcp(port_t port, std::uint32_t lifetime) {
    const std::uint8_t transport = port.udp ? 17 : 6;

    bytes_t message {PCP_VERSION, OPCODE_MAP, 0, 0};
    put32(message, lifetime);
    put_address(message, address);
    message.insert(message.end(), nonce.begin(), nonce.end());
    message.insert(message.end(), {transport, 0, 0, 0});
    put16(message, port.number);
    put16(message, lifetime ? port.number : 0);
    put_address(message, address.is_v4() ? ip::address {ip::address_v4 {}} : ip::address {ip::address_v6 {}});

    reply_t reply {outcome_e::no_server};
    exchange(message, [&](const bytes_t &in) {
      if (in.size() < 4 || !(in[1] & RESPONSE)) {
        return false;
      }
      if (in[0] != PCP_VERSION) {
        return in[3] == UNSUPPORTED_VERSION;
      }
      if (in.size() < PCP_MAP_SIZE || in[1] != (RESPONSE | OPCODE_MAP) || in[36] != transport || get16(in, 40) != port.number ||
          !std::equal(nonce.begin(), nonce.end(), in.begin() + NONCE_OFFSET)) {
        return false;
      }
      if (in[3] != 0) {
        reply = {outcome_e::refused};
      } else if (lifetime && get16(in, 42) != port.number) {
        reply = {outcome_e::conflict};
      } else {
        reply = {outcome_e::mapped, get_address(in, 44)};
      }
      return true;
    });
    return reply;
  }

  bool client_t::query_nat_pmp_address() {
    return exchange({0, 0}, [&](const bytes_t &in) {
      if (in.size() < 12 || in[0] != 0 || in[1] != RESPONSE || get16(in, 2) != 0) {
        return false;
      }
      nat_pmp_external_ip = ip::address_v4 {ip::address_v4::bytes_type {in[8], in[9], in[10], in[11]}};
      return true;
    });
  }

  reply_t client_t::request_nat_pmp(port_t port, std::uint32_t lifetime) {
    const std::uint8_t opcode = port.udp ? 1 : 2;

    bytes_t message {0, opcode, 0, 0};
    put16(message, port.number);
    put16(message, lifetime ? port.number : 0);
    put32(message, lifetime);

    reply_t reply {outcome_e::no_server};
    exchange(message, [&](const bytes_t &in) {
      if (in.size() < 16 || in[0] != 0 || in[1] != (RESPONSE | opcode) || get16(in, 8) != port.number) {
        return false;
      }
      if (get16(in, 2) != 0) {
        reply = {outcome_e::refused};
      } else if (lifetime && get16(in, 10) != port.number) {
        reply = {outcome_e::conflict};
      } else {
        reply = {outcome_e::mapped, nat_pmp_external_ip};
      }
      return true;
    });
    return reply;
  }

  std::optional<client_t> connect(const ip::address &gateway, const ip::address &source, const nonce_t &nonce) {
    const auto channel = std::make_shared<channel_t>();
    boost::system::error_code ec;
    channel->socket.open(gateway.is_v4() ? ip::udp::v4() : ip::udp::v6(), ec);
    if (!ec && !source.is_unspecified()) {
      channel->socket.bind({source, 0}, ec);
    }
    if (!ec) {
      channel->socket.connect({gateway, SERVER_PORT}, ec);
    }
    const auto local = ec ? ip::udp::endpoint {} : channel->socket.local_endpoint(ec);
    if (ec) {
      return std::nullopt;
    }
    return client_t {
      [channel](const bytes_t &request, const accept_t &accept) {
        return channel->exchange(request, accept);
      },
      nonce,
      local.address()
    };
  }
}  // namespace remote_ultra::pcp
