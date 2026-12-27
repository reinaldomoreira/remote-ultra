#include "tunnel.h"

#include <atomic>

namespace tunnel {
  // Placeholder with the final interface: every tunnel ends with End::error as soon as it starts
  struct Tunnel::Impl {
    Config config;
    std::atomic<State> state {State::waiting};
  };

  Tunnel::Tunnel(std::unique_ptr<Impl> impl):
      impl(std::move(impl)) {}

  Tunnel::~Tunnel() = default;

  std::unique_ptr<Tunnel> Tunnel::create(Config config) {
    auto impl = std::make_unique<Impl>();
    impl->config = std::move(config);
    return std::unique_ptr<Tunnel>(new Tunnel(std::move(impl)));
  }

  std::vector<Address> Tunnel::candidates() { return {}; }

  void Tunnel::start(const Key &, const Key &, std::vector<Address>) {
    impl->state = State::ended;
    if (impl->config.changed) {
      impl->config.changed(State::ended, End::error);
    }
  }

  Ports Tunnel::ports() const { return {}; }
  State Tunnel::state() const { return impl->state; }
  End Tunnel::end() const { return impl->state == State::ended ? End::error : End::none; }
  Address Tunnel::peer() const { return {}; }
  bool Tunnel::owns(std::uint16_t) const { return false; }

  bool usable(const Address &, bool) { return false; }
}
