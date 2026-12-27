#include "faketunnel.h"

#include <QHostAddress>

#include <atomic>

std::vector<tunnel::Address> FakeTunnel::candidates;
int FakeTunnel::created = 0;
FakeTunnel* FakeTunnel::last = nullptr;

void FakeTunnel::change(tunnel::State newState, tunnel::End newEnd)
{
    state = newState;
    end = newEnd;
    config.changed(state, end);
}

namespace tunnel
{
struct Tunnel::Impl : FakeTunnel
{
};

Tunnel::Tunnel(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

Tunnel::~Tunnel()
{
    if (FakeTunnel::last == impl.get()) {
        FakeTunnel::last = nullptr;
    }
}

std::unique_ptr<Tunnel> Tunnel::create(Config config)
{
    auto impl = std::make_unique<Impl>();
    impl->config = std::move(config);
    const auto first = std::uint16_t(50001 + 10 * FakeTunnel::created);
    for (std::size_t i = 0; i < impl->ports.size(); i++) {
        impl->ports[i] = std::uint16_t(first + i);
    }
    FakeTunnel::last = impl.get();
    std::atomic_thread_fence(std::memory_order_release);
    FakeTunnel::created++; // after `last`, as a test waits for both from another thread
    return std::unique_ptr<Tunnel>(new Tunnel(std::move(impl)));
}

std::vector<Address> Tunnel::candidates() { return FakeTunnel::candidates; }

void Tunnel::start(const Key& send, const Key& receive, std::vector<Address> peer)
{
    impl->send = send;
    impl->receive = receive;
    impl->peer = std::move(peer);
    impl->state = State::probing;
}

Ports Tunnel::ports() const { return impl->ports; }
State Tunnel::state() const { return impl->state; }
End Tunnel::end() const { return impl->end; }
Address Tunnel::peer() const { return impl->peer.empty() ? Address() : impl->peer.front(); }
bool Tunnel::owns(std::uint16_t) const { return false; }

bool usable(const Address& address, bool test) { return QHostAddress(QString::fromStdString(address.ip)).isLoopback() == test; }
}
