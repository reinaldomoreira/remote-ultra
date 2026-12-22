/**
 * @file src/remote_ultra/pairing_source.cpp
 * @brief Who a pairing request counts against.
 */
// lib includes
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/network_v6.hpp>

// local includes
#include "pairing_source.h"

namespace remote_ultra::pairing {
  std::string source(const std::string &address) {
    boost::system::error_code error;
    const auto parsed = boost::asio::ip::make_address(address, error);
    if (error || !parsed.is_v6()) {
      return address;
    }
    return boost::asio::ip::make_network_v6(parsed.to_v6(), 64).network().to_string();
  }
}  // namespace remote_ultra::pairing
