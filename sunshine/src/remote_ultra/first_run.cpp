/**
 * @file src/remote_ultra/first_run.cpp
 * @brief Who may create the first web UI credentials.
 */
// standard includes
#include <algorithm>
#include <array>

// local includes
#include "first_run.h"
#include "src/network.h"

namespace remote_ultra::first_run {
  bool is_from_host(const boost::asio::ip::address &remote, const boost::asio::ip::address &local, const SimpleWeb::CaseInsensitiveMultimap &headers) {
    // shortcut: a forwarder on the host that adds no header (plain nginx, a TCP tunnel) still looks local; use a one-time code if that matters.
    constexpr std::array forwarding_headers {"Forwarded", "Via", "X-Forwarded-For", "X-Forwarded-Host", "X-Forwarded-Proto", "X-Real-IP"};
    if (std::ranges::any_of(forwarding_headers, [&headers](const char *name) {
          return headers.find(name) != headers.end();
        })) {
      return false;
    }

    // The web library reports 0.0.0.0 for both ends once the peer has disconnected.
    const auto peer = net::normalize_address(remote);
    return !peer.is_unspecified() && peer == net::normalize_address(local);
  }
}  // namespace remote_ultra::first_run
