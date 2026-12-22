/**
 * @file src/remote_ultra/interfaces.cpp
 * @brief Addresses and default routers of this computer.
 */
// standard includes
#include <algorithm>
#include <cstring>
#include <memory>

// lib includes
#include <boost/asio.hpp>

// platform includes
#ifdef _WIN32
  // clang-format off
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <iphlpapi.h>
  #include <netioapi.h>
  // clang-format on
#else
  #include <bit>
  #include <ifaddrs.h>
  #include <iterator>
  #include <net/if.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #ifdef __APPLE__
    #include <net/route.h>
    #include <netinet/in_var.h>
    #include <sys/ioctl.h>
    #include <sys/sysctl.h>
    #include <unistd.h>
  #else
    #include <charconv>
    #include <cstdlib>
    #include <fstream>
    #include <map>
    #include <sstream>
    #include <string>
  #endif
#endif

// local includes
#include "interfaces.h"

namespace ip = boost::asio::ip;

namespace remote_ultra::interfaces {
  namespace {
    std::optional<ip::address> from_sockaddr(const sockaddr *address) {
      if (address && address->sa_family == AF_INET) {
        return ip::address_v4 {ntohl(reinterpret_cast<const sockaddr_in *>(address)->sin_addr.s_addr)};
      }
      if (address && address->sa_family == AF_INET6) {
        const auto *in6 = reinterpret_cast<const sockaddr_in6 *>(address);
        ip::address_v6::bytes_type bytes;
        std::copy_n(reinterpret_cast<const std::uint8_t *>(&in6->sin6_addr), bytes.size(), bytes.begin());
        return ip::address_v6 {bytes, in6->sin6_scope_id};
      }
      return std::nullopt;
    }
  }  // namespace

#ifdef _WIN32
  std::vector<address_t> addresses() {
    std::vector<std::uint64_t> buffer;  // 64 bits wide for the alignment of the structures inside
    const auto adapters = [&buffer]() {
      return reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    };
    ULONG size = 0;
    ULONG status;
    do {
      buffer.resize((size + 7) / 8);
      status = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, adapters(), &size);
    } while (status == ERROR_BUFFER_OVERFLOW);
    if (status != NO_ERROR) {
      return {};
    }

    std::vector<address_t> found;
    for (auto *adapter = adapters(); adapter; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp) {
        continue;
      }
      for (auto *unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
        if (const auto address = from_sockaddr(unicast->Address.lpSockaddr)) {
          const bool temporary = address->is_v6() && unicast->SuffixOrigin == IpSuffixOriginRandom;
          found.push_back({*address, unicast->OnLinkPrefixLength, address->is_v6() ? adapter->Ipv6IfIndex : adapter->IfIndex, !temporary && unicast->DadState == IpDadStatePreferred});
        }
      }
    }
    return found;
  }

  std::optional<ip::address> default_gateway(bool ipv6) {
    // Any public address does: this only looks the route up.
    const ip::udp::endpoint target {ipv6 ? ip::make_address("2001:4860:4860::8888") : ip::make_address("8.8.8.8"), 0};
    SOCKADDR_INET destination {};
    std::memcpy(&destination, target.data(), target.size());

    MIB_IPFORWARD_ROW2 route {};
    SOCKADDR_INET source {};
    if (GetBestRoute2(nullptr, 0, nullptr, &destination, 0, &route, &source) != NO_ERROR) {
      return std::nullopt;
    }
    const auto gateway = from_sockaddr(reinterpret_cast<const sockaddr *>(&route.NextHop));
    if (!gateway || gateway->is_unspecified()) {
      return std::nullopt;
    }
    if (gateway->is_v6() && gateway->to_v6().is_link_local()) {
      return ip::address_v6 {gateway->to_v6().to_bytes(), route.InterfaceIndex};
    }
    return gateway;
  }
#else
  namespace {
  #ifdef __APPLE__
    /**
     * @brief Tells temporary IPv6 addresses apart.
     */
    class stability_t {
    public:
      stability_t():
          fd {socket(AF_INET6, SOCK_DGRAM, 0)} {
      }

      stability_t(const stability_t &) = delete;
      stability_t &operator=(const stability_t &) = delete;

      ~stability_t() {
        if (fd >= 0) {
          close(fd);
        }
      }

      bool operator()(const ifaddrs &entry, const ip::address_v6 &) const {
        in6_ifreq request {};
        std::strncpy(request.ifr_name, entry.ifa_name, sizeof(request.ifr_name) - 1);
        std::memcpy(&request.ifr_ifru.ifru_addr, entry.ifa_addr, sizeof(sockaddr_in6));
        if (fd < 0 || ioctl(fd, SIOCGIFAFLAG_IN6, &request) != 0) {
          return false;
        }
        return !(request.ifr_ifru.ifru_flags6 & (IN6_IFF_TEMPORARY | IN6_IFF_DEPRECATED | IN6_IFF_TENTATIVE | IN6_IFF_DUPLICATED));
      }

    private:
      int fd;
    };
  #else
    template<class T>
    std::optional<T> parse_hex(const std::string &text) {
      T value;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
      if (error != std::errc {} || end != text.data() + text.size()) {
        return std::nullopt;
      }
      return value;
    }

    std::optional<ip::address_v6> parse_ipv6(const std::string &hex, unsigned scope = 0) {
      ip::address_v6::bytes_type bytes;
      if (hex.size() != bytes.size() * 2) {
        return std::nullopt;
      }
      for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto byte = parse_hex<std::uint8_t>(hex.substr(i * 2, 2));
        if (!byte) {
          return std::nullopt;
        }
        bytes[i] = *byte;
      }
      return ip::address_v6 {bytes, scope};
    }

    /**
     * @brief Tells temporary IPv6 addresses apart.
     */
    class stability_t {
    public:
      stability_t() {
        std::ifstream file {"/proc/net/if_inet6"};
        std::string address;
        std::string index;
        std::string prefix;
        std::string scope;
        std::string flags;
        std::string name;
        while (file >> address >> index >> prefix >> scope >> flags >> name) {
          const auto parsed = parse_ipv6(address);
          const auto value = parse_hex<unsigned>(flags);
          if (parsed && value) {
            // IFA_F_TEMPORARY, IFA_F_DADFAILED, IFA_F_DEPRECATED and IFA_F_TENTATIVE
            stable[parsed->to_bytes()] = !(*value & (0x01 | 0x08 | 0x20 | 0x40));
          }
        }
      }

      bool operator()(const ifaddrs &, const ip::address_v6 &address) const {
        const auto it = stable.find(address.to_bytes());
        return it != stable.end() && it->second;
      }

    private:
      std::map<ip::address_v6::bytes_type, bool> stable;
    };
  #endif

    unsigned prefix_length(const sockaddr *netmask, bool ipv6) {
      // Not from_sockaddr(): macOS may leave the family of a netmask empty.
      const auto *bytes = !netmask ? nullptr :
                          ipv6     ? reinterpret_cast<const std::uint8_t *>(&reinterpret_cast<const sockaddr_in6 *>(netmask)->sin6_addr) :
                                     reinterpret_cast<const std::uint8_t *>(&reinterpret_cast<const sockaddr_in *>(netmask)->sin_addr);
      const std::size_t size = ipv6 ? 16 : 4;
      if (!bytes) {
        return size * 8;
      }
      unsigned bits = 0;
      for (std::size_t i = 0; i < size; ++i) {
        bits += std::popcount(bytes[i]);
      }
      return bits;
    }
  }  // namespace

  std::vector<address_t> addresses() {
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) != 0) {
      return {};
    }
    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> guard {list, &freeifaddrs};
    const stability_t is_stable;

    std::vector<address_t> found;
    for (const auto *entry = list; entry; entry = entry->ifa_next) {
      const auto address = from_sockaddr(entry->ifa_addr);
      if (address && entry->ifa_flags & IFF_UP) {
        found.push_back({*address, prefix_length(entry->ifa_netmask, address->is_v6()), if_nametoindex(entry->ifa_name), address->is_v4() || is_stable(*entry, address->to_v6())});
      }
    }
    return found;
  }

  #ifdef __APPLE__
  std::optional<ip::address> default_gateway(bool ipv6) {
    int query[] {CTL_NET, PF_ROUTE, 0, ipv6 ? AF_INET6 : AF_INET, NET_RT_FLAGS, RTF_GATEWAY};
    std::size_t size = 0;
    if (sysctl(query, std::size(query), nullptr, &size, nullptr, 0) != 0) {
      return std::nullopt;
    }
    std::vector<char> table(size);
    if (sysctl(query, std::size(query), table.data(), &size, nullptr, 0) != 0) {
      return std::nullopt;
    }

    for (std::size_t offset = 0; offset + sizeof(rt_msghdr) <= size;) {
      rt_msghdr header;
      std::memcpy(&header, table.data() + offset, sizeof(header));
      if (header.rtm_msglen < sizeof(header) || offset + header.rtm_msglen > size) {
        break;
      }

      std::optional<ip::address> destination;
      std::optional<ip::address> gateway;
      bool has_mask = false;
      const std::size_t end = offset + header.rtm_msglen;
      std::size_t position = offset + sizeof(header);
      for (int i = 0; i <= RTAX_NETMASK && position < end; ++i) {
        if (!(header.rtm_addrs & (1 << i))) {
          continue;
        }
        const std::size_t length = static_cast<std::uint8_t>(table[position]);
        sockaddr_storage storage {};
        std::memcpy(&storage, table.data() + position, std::min({length, sizeof(storage), end - position}));
        if (i == RTAX_NETMASK) {
          const auto *bytes = reinterpret_cast<const char *>(&storage);
          has_mask = std::any_of(bytes + offsetof(sockaddr_in, sin_addr), bytes + sizeof(sockaddr_in6), [](char byte) {
            return byte != 0;
          });
        } else {
          (i == RTAX_DST ? destination : gateway) = from_sockaddr(reinterpret_cast<const sockaddr *>(&storage));
        }
        position += length ? (length + 3) & ~std::size_t {3} : 4;
      }
      offset = end;

      // Routes bound to one interface are the secondary ones. A VPN may add 0/1, which only differs in the mask.
      const bool whole_internet = !has_mask && !(header.rtm_flags & (RTF_IFSCOPE | RTF_HOST)) && destination && destination->is_unspecified();
      if (!whole_internet || !gateway) {
        continue;
      }
      if (gateway->is_v6() && gateway->to_v6().is_link_local()) {
        auto bytes = gateway->to_v6().to_bytes();
        bytes[2] = bytes[3] = 0;  // the kernel stores the interface here
        return ip::address_v6 {bytes, header.rtm_index};
      }
      return gateway;
    }
    return std::nullopt;
  }
  #else
  std::optional<ip::address> default_gateway(bool ipv6) {
    std::ifstream file {ipv6 ? "/proc/net/ipv6_route" : "/proc/net/route"};
    std::optional<ip::address> best;
    unsigned best_metric = 0;
    std::string line;
    while (std::getline(file, line)) {
      std::istringstream fields {line};
      const std::vector<std::string> field {std::istream_iterator<std::string> {fields}, {}};
      if (field.size() < (ipv6 ? 10 : 8)) {
        continue;
      }

      const auto flags = parse_hex<unsigned>(field[ipv6 ? 8 : 3]);
      constexpr unsigned UP_GATEWAY = 0x3;  // RTF_UP | RTF_GATEWAY
      const bool whole_internet = ipv6 ? field[0] == std::string(32, '0') && field[1] == "00" : field[1] == "00000000" && field[7] == "00000000";
      if (!whole_internet || !flags || (*flags & UP_GATEWAY) != UP_GATEWAY) {
        continue;
      }

      std::optional<ip::address> gateway;
      std::optional<unsigned> metric;
      if (ipv6) {
        gateway = parse_ipv6(field[4], if_nametoindex(field[9].c_str()));
        metric = parse_hex<unsigned>(field[5]);
      } else {
        // The gateway is printed as the integer in memory, the metric in decimal.
        if (const auto raw = parse_hex<std::uint32_t>(field[2])) {
          gateway = ip::address_v4 {ntohl(*raw)};
        }
        metric = static_cast<unsigned>(std::strtoul(field[6].c_str(), nullptr, 10));
      }
      if (gateway && metric && (!best || *metric < best_metric)) {
        best = gateway;
        best_metric = *metric;
      }
    }
    return best;
  }
  #endif
#endif
}  // namespace remote_ultra::interfaces
