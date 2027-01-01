// One encrypted UDP path between two computers whose routers open no port, with local ports at each end.
// The format is in docs/account-format.md, section 11. Needs only ENet and OpenSSL.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tunnel {
  using Key = std::array<std::uint8_t, 32>;

  struct Address {
    std::string ip;  // literal IPv4 or IPv6, no zone
    std::uint16_t port = 0;
  };

  enum Service : std::uint8_t { HTTP, HTTPS, RTSP, VIDEO, CONTROL, AUDIO, SERVICES };
  using Ports = std::array<std::uint16_t, SERVICES>;

  enum class State { waiting, probing, open, ended };
  enum class End { none, no_path, silent, idle, moved, closed, error };

  constexpr std::size_t max_candidates = 4;

  struct Config {
    bool host = false;
    std::string service_address = "127.0.0.1";  // host: where its services listen
    Ports services {};  // host: their real ports
    std::vector<Address> stun;  // resolved, at most one for each family
    bool test = false;  // candidates are loopback and STUN is not asked
    std::chrono::milliseconds wait {};  // sends nothing for so long after start(), except answers
    std::function<void(State, End)> changed;  // on the tunnel's thread; must not destroy it
  };

  class Tunnel {
  public:
    static std::unique_ptr<Tunnel> create(Config config);  // sockets and listeners; null on failure
    ~Tunnel();  // tells the peer, ends the thread

    // These two in this order and one at a time; start() once. The other functions may be called from any thread.
    std::vector<Address> candidates();  // asks STUN; blocks up to 1 s; may be empty
    void start(const Key &send, const Key &receive, std::vector<Address> peer);  // starts the thread; what isn't usable() is left out

    Ports ports() const;  // client: its local ports
    State state() const;
    End end() const;
    Address peer() const;  // the chosen path, for records
    bool owns(std::uint16_t tcp_port) const;  // host: a source port of this tunnel's connections

  private:
    struct Impl;
    explicit Tunnel(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl;
  };

  bool usable(const Address &address, bool test);  // may it be a candidate? test: loopback only, else public only
}
