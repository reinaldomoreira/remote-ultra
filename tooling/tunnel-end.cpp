// One end of a tunnel (tunnel/tunnel.h) between two machines on the internet, for e2e-internet.mjs:
//   tunnel-end <stun ip:port>                                          the client's end
//   tunnel-end <stun ip:port> <http> <https> <rtsp> <video> <control> <audio>   the host's, whose services have these ports
// Prints `ports ...` and `candidates ...`, reads one line, `<key to send> <key to receive> <address of the peer>...`, then
// prints `open <address>` and `ended <tunnel::End>`. The keys only come through the input. It ends with its input.
#include "../tunnel/tunnel.h"

#include <iostream>
#include <sstream>

namespace {
  tunnel::Address read_address(const std::string &text) {
    const auto colon = text.rfind(':');
    return {text.substr(0, colon), std::uint16_t(std::stoi(text.substr(colon + 1)))};
  }

  tunnel::Key read_key(const std::string &hex) {
    tunnel::Key key {};
    for (std::size_t i = 0; i < key.size(); i++) {
      key[i] = std::uint8_t(std::stoi(hex.substr(i * 2, 2), nullptr, 16));
    }
    return key;
  }
}  // namespace

int main(int argc, char **argv) {
  if (argc != 2 && argc != 2 + tunnel::SERVICES) {
    std::cerr << "expected a STUN server, and for the host six ports\n";
    return 2;
  }

  std::unique_ptr<tunnel::Tunnel> tunnel;
  tunnel::Config config;
  config.host = argc > 2;
  config.stun = {read_address(argv[1])};
  for (int i = 2; i < argc; i++) {
    config.services[i - 2] = std::uint16_t(std::stoi(argv[i]));
  }
  config.changed = [&tunnel](tunnel::State state, tunnel::End end) {
    if (state == tunnel::State::open) {
      const auto peer = tunnel->peer();
      std::cout << "open " << peer.ip << ':' << peer.port << std::endl;
    } else if (state == tunnel::State::ended) {
      std::cout << "ended " << int(end) << std::endl;
    }
  };
  tunnel = tunnel::Tunnel::create(std::move(config));
  if (!tunnel) {
    std::cerr << "the tunnel has no sockets\n";
    return 1;
  }

  std::cout << "ports";
  for (const auto port : tunnel->ports()) {
    std::cout << ' ' << port;
  }
  std::cout << "\ncandidates";
  for (const auto &address : tunnel->candidates()) {
    std::cout << ' ' << address.ip << ':' << address.port;
  }
  std::cout << std::endl;

  std::string line;
  if (!std::getline(std::cin, line)) {
    return 0;
  }
  std::istringstream words {line};
  std::string send, receive;
  words >> send >> receive;
  std::vector<tunnel::Address> peer;
  for (std::string address; words >> address;) {
    peer.push_back(read_address(address));
  }
  tunnel->start(read_key(send), read_key(receive), std::move(peer));
  while (std::getline(std::cin, line)) {
  }
  return 0;  // the destructor tells the peer
}
