/**
 * @file src/remote_ultra/pairing_source.cpp
 * @brief Who a pairing request comes from.
 */
// standard includes
#include <algorithm>
#include <array>

// lib includes
#include <boost/algorithm/string/predicate.hpp>
#include <boost/asio/ip/network_v6.hpp>

// local includes
#include "interfaces.h"
#include "pairing_source.h"
#include "src/network.h"

namespace remote_ultra::pairing {
  std::string source(const std::string &address) {
    boost::system::error_code error;
    const auto parsed = boost::asio::ip::make_address(address, error);
    if (error || !parsed.is_v6()) {
      return address;
    }
    return boost::asio::ip::make_network_v6(parsed.to_v6(), 64).network().to_string();
  }

  bool is_own_host(std::string_view host, std::string_view host_name) {
    // Only an IPv6 address has brackets.
    if (host.starts_with('[')) {
      return true;
    }
    host = host.substr(0, host.find(':'));
    boost::system::error_code error;
    boost::asio::ip::make_address_v4(host, error);
    if (!error || boost::iequals(host, "localhost") || boost::iequals(host, host_name)) {
      return true;
    }
    // Nobody can register a name under these domains. Any other domain could belong to the page.
    const auto label = host_name.substr(0, host_name.find('.'));
    constexpr std::array<std::string_view, 4> local_domains {"", ".local", ".lan", ".home.arpa"};
    return !label.empty() && boost::istarts_with(host, label) && std::ranges::any_of(local_domains, [&](const auto domain) {
      return boost::iequals(host.substr(label.size()), domain);
    });
  }

  bool is_web_page(const SimpleWeb::CaseInsensitiveMultimap &headers, bool from_this_computer, std::string_view host_name) {
    // Browsers leave out Sec-Fetch-Site on plain HTTP except to loopback, and Origin on images and same-origin requests.
    if (headers.contains("Origin") || headers.contains("Sec-Fetch-Site")) {
      return true;
    }
    if (!from_this_computer) {
      return false;
    }
    const auto [first, last] = headers.equal_range("Host");
    return first == last || !std::all_of(first, last, [&](const auto &header) {
      return is_own_host(header.second, host_name);
    });
  }

  bool is_this_computer(const boost::asio::ip::address &peer) {
    const auto address = net::normalize_address(peer);
    if (address.is_loopback()) {
      return true;
    }
    return std::ranges::any_of(interfaces::addresses(), [&](const auto &own) {
      // The scope of a link-local address only says which interface it was seen on.
      return own.address.is_v6() && address.is_v6() ? own.address.to_v6().to_bytes() == address.to_v6().to_bytes() : own.address == address;
    });
  }
}  // namespace remote_ultra::pairing
