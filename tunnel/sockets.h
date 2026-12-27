// The sockets of tunnel.cpp, the same on Windows, macOS, Linux and Android. Nothing here blocks.
#pragma once

#include "tunnel.h"

#if defined(_WIN32) && !defined(NOMINMAX)
  #define NOMINMAX
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <enet/enet.h>
#include <utility>

#ifdef _WIN32
  #include <mstcpip.h>
#else
  #include <cerrno>
  #include <fcntl.h>
  #include <netinet/tcp.h>
  #include <poll.h>
  #ifdef __linux__
    #include <netinet/udp.h>
    #ifndef UDP_SEGMENT
      #define UDP_SEGMENT 103
    #endif
    #ifndef UDP_GRO
      #define UDP_GRO 104
    #endif
  #endif
#endif

namespace tunnel {
#ifdef _WIN32
  using PollEntry = WSAPOLLFD;

  // Before the first socket; may be repeated
  inline bool start_sockets() {
    static const bool started = [] {
      WSADATA data;
      return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
  }

  inline int poll_sockets(PollEntry *entries, std::size_t count, int timeout) {
    return WSAPoll(entries, ULONG(count), timeout);
  }

  inline bool would_block() {
    return WSAGetLastError() == WSAEWOULDBLOCK;
  }
#else
  using PollEntry = pollfd;

  inline bool start_sockets() {
    return true;
  }

  inline int poll_sockets(PollEntry *entries, std::size_t count, int timeout) {
    return poll(entries, nfds_t(count), timeout);
  }

  inline bool would_block() {
    return errno == EAGAIN || errno == EWOULDBLOCK;
  }
#endif

  // Milliseconds that the tunnels' clock is ahead. Only tests change it
  inline std::atomic<std::int64_t> clock_ahead {0};

  // Off: datagrams leave one by one, as on kernels that can't join them. Only tests change it
  inline std::atomic<bool> may_join {true};

  // An address as the system takes it. Empty for one that is not literal
  struct Endpoint {
    sockaddr_storage storage {};
    socklen_t size = 0;

    Endpoint() = default;

    explicit Endpoint(const Address &address) {
      if (address.ip.find('%') != std::string::npos) {  // macOS takes a zone here
        return;
      }
      auto *v4 = reinterpret_cast<sockaddr_in *>(&storage);
      auto *v6 = reinterpret_cast<sockaddr_in6 *>(&storage);
      if (inet_pton(AF_INET, address.ip.c_str(), &v4->sin_addr) == 1) {
        v4->sin_family = AF_INET;
        v4->sin_port = htons(address.port);
        size = sizeof(sockaddr_in);
      } else if (inet_pton(AF_INET6, address.ip.c_str(), &v6->sin6_addr) == 1) {
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(address.port);
        size = sizeof(sockaddr_in6);
      }
    }

    sockaddr *get() {
      return reinterpret_cast<sockaddr *>(&storage);
    }

    const sockaddr *get() const {
      return reinterpret_cast<const sockaddr *>(&storage);
    }

    int family() const {
      return storage.ss_family;
    }

    const std::uint8_t *ip() const {
      return family() == AF_INET ? reinterpret_cast<const std::uint8_t *>(&reinterpret_cast<const sockaddr_in *>(&storage)->sin_addr) :
                                   reinterpret_cast<const std::uint8_t *>(&reinterpret_cast<const sockaddr_in6 *>(&storage)->sin6_addr);
    }

    std::uint16_t port() const {
      return ntohs(family() == AF_INET ? reinterpret_cast<const sockaddr_in *>(&storage)->sin_port : reinterpret_cast<const sockaddr_in6 *>(&storage)->sin6_port);
    }

    bool same_ip(const Endpoint &other) const {
      return size != 0 && family() == other.family() && std::memcmp(ip(), other.ip(), family() == AF_INET ? 4 : 16) == 0;
    }

    bool operator==(const Endpoint &other) const {
      return same_ip(other) && port() == other.port();
    }

    Address address() const {
      char text[INET6_ADDRSTRLEN] {};
      if (size != 0) {
        inet_ntop(family(), ip(), text, sizeof(text));
      }
      return {text, size != 0 ? port() : std::uint16_t(0)};
    }
  };

  // Owns a socket, and holds what poll() is asked and said about it
  class Socket {
  public:
    Socket() = default;

    explicit Socket(ENetSocket handle):
        handle(handle) {}

    Socket(Socket &&other) noexcept {
      *this = std::move(other);
    }

    Socket &operator=(Socket &&other) noexcept {
      std::swap(handle, other.handle);
      std::swap(readable, other.readable);
      std::swap(writable, other.writable);
      std::swap(joins, other.joins);
      return *this;
    }

    ~Socket() {
      if (*this) {
        enet_socket_destroy(handle);
      }
    }

    explicit operator bool() const {
      return handle != ENET_SOCKET_NULL;
    }

    ENetSocket get() const {
      return handle;
    }

    ENetSocket release() {
      return std::exchange(handle, ENET_SOCKET_NULL);
    }

    bool readable = false;
    bool writable = false;

    // Never waits, and programs that this one starts don't get it
    bool prepare() {
#ifdef _WIN32
      u_long on = 1;
      SetHandleInformation(reinterpret_cast<HANDLE>(handle), HANDLE_FLAG_INHERIT, 0);
      return ioctlsocket(handle, FIONBIO, &on) == 0;
#else
  #ifdef SO_NOSIGPIPE
      set(SOL_SOCKET, SO_NOSIGPIPE, 1);
  #endif
      return fcntl(handle, F_SETFD, FD_CLOEXEC) == 0 && fcntl(handle, F_SETFL, fcntl(handle, F_GETFL) | O_NONBLOCK) == 0;
#endif
    }

    bool set(int level, int option, int value) {
      return setsockopt(handle, level, option, reinterpret_cast<const char *>(&value), sizeof(value)) == 0;
    }

    Endpoint local() const {
      Endpoint endpoint;
      endpoint.size = sizeof(endpoint.storage);
      if (getsockname(handle, endpoint.get(), &endpoint.size) != 0) {
        endpoint.size = 0;
      }
      return endpoint;
    }

    // False when it can't be connected; a TCP connection may still be on its way
    bool connect(const Endpoint &to) {
      if (::connect(handle, to.get(), to.size) == 0) {
        return true;
      }
#ifdef _WIN32
      return WSAGetLastError() == WSAEWOULDBLOCK;
#else
      return errno == EINPROGRESS;
#endif
    }

    // The two below give what send() and recv() do
    int send(const void *data, std::size_t size, const Endpoint *to = nullptr) {
#ifdef MSG_NOSIGNAL
      constexpr int flags = MSG_NOSIGNAL;
#else
      constexpr int flags = 0;
#endif
      const auto *bytes = static_cast<const char *>(data);
      return int(to ? ::sendto(handle, bytes, buffer_size(size), flags, to->get(), to->size) : ::send(handle, bytes, buffer_size(size), flags));
    }

    int receive(void *data, std::size_t size, Endpoint *from = nullptr) {
      auto *bytes = static_cast<char *>(data);
      if (!from) {
        return int(::recv(handle, bytes, buffer_size(size), 0));
      }
      from->size = sizeof(from->storage);
      return int(::recvfrom(handle, bytes, buffer_size(size), 0, from->get(), &from->size));
    }

    // On Linux the kernel passes datagrams of one sender on together, which costs far less than one by one.
    // segment: the length of each, but for a shorter last one; 0 if there is only one
    int receive_joined(void *data, std::size_t size, Endpoint &from, std::size_t &segment) {
      segment = 0;
#ifdef __linux__
      iovec part {data, size};
      alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
      msghdr message {};
      message.msg_name = from.get();
      message.msg_namelen = sizeof(from.storage);
      message.msg_iov = &part;
      message.msg_iovlen = 1;
      message.msg_control = control;
      message.msg_controllen = sizeof(control);
      const auto length = ::recvmsg(handle, &message, 0);
      from.size = message.msg_namelen;
      for (auto *header = length >= 0 ? CMSG_FIRSTHDR(&message) : nullptr; header; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level == IPPROTO_UDP && header->cmsg_type == UDP_GRO) {
          int each = 0;
          std::memcpy(&each, CMSG_DATA(header), sizeof(each));
          segment = std::size_t(std::max(each, 0));
        }
      }
      return int(length);
#else
      return receive(data, size, &from);
#endif
    }

    // Sends the first datagrams of a queue that isn't empty. How many it is done with, 0 if there is no room now
    std::size_t send_joined(const std::deque<std::vector<std::uint8_t>> &queue, const Endpoint &to) {
#ifdef __linux__
      constexpr std::size_t max_joined = 60;
      constexpr std::size_t max_bytes = 65000;
      const auto segment = queue.front().size();
      std::array<iovec, max_joined> parts;
      std::size_t count = 0;
      for (std::size_t bytes = 0; joins && count < std::min(queue.size(), max_joined); count++) {
        const auto &datagram = queue[count];
        bytes += datagram.size();
        if (datagram.size() > segment || bytes > max_bytes || (count > 0 && queue[count - 1].size() < segment)) {
          break;
        }
        parts[count] = {const_cast<std::uint8_t *>(datagram.data()), datagram.size()};
      }
      if (count > 1) {
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(std::uint16_t))] {};
        msghdr message {};
        message.msg_name = const_cast<sockaddr *>(to.get());
        message.msg_namelen = to.size;
        message.msg_iov = parts.data();
        message.msg_iovlen = count;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        auto *header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = IPPROTO_UDP;
        header->cmsg_type = UDP_SEGMENT;
        header->cmsg_len = CMSG_LEN(sizeof(std::uint16_t));
        const auto length = std::uint16_t(segment);
        std::memcpy(CMSG_DATA(header), &length, sizeof(length));
        if (::sendmsg(handle, &message, MSG_NOSIGNAL) >= 0) {
          return count;
        }
        if (would_block()) {
          return 0;
        }
        joins = false;  // not on this network card
      }
#endif
      return send(queue.front().data(), queue.front().size(), &to) < 0 && would_block() ? 0 : 1;
    }

    // Asked once: older kernels ignore the request in a message, and would send one large datagram
    void allow_joining() {
#ifdef __linux__
      joins = may_join && set(IPPROTO_UDP, UDP_SEGMENT, 0);
#endif
    }

  private:
#ifdef _WIN32
    static int buffer_size(std::size_t size) {
      return int(size);
    }
#else
    static std::size_t buffer_size(std::size_t size) {
      return size;
    }
#endif

    ENetSocket handle = ENET_SOCKET_NULL;
    bool joins = false;
  };

  // ENet's intercept: it knows its peer by number only, so nobody but our own socket may speak to it.
  // The first peer's data is that socket's port, as in the packet
  inline int ENET_CALLBACK only_relay(ENetHost *host, ENetEvent *) {
    const auto *from = reinterpret_cast<const sockaddr_in *>(&host->receivedPeerAddress.address);
    return from->sin_family == AF_INET && from->sin_addr.s_addr == htonl(INADDR_LOOPBACK) && from->sin_port == *static_cast<const std::uint16_t *>(host->peers[0].data) ? 0 : 1;
  }

  // Datagrams for one address. They stay here while the system has no room for them
  class Outbox {
  public:
    void push(const std::uint8_t *data, std::size_t size) {
      if (bytes + size <= max_bytes) {
        queue.emplace_back(data, data + size);
        bytes += size;
      }
    }

    void flush(Socket &socket, const Endpoint &to) {
      while (!queue.empty()) {
        auto done = socket.send_joined(queue, to);
        if (done == 0) {
          return;
        }
        for (; done > 0; done--) {
          bytes -= queue.front().size();
          queue.pop_front();
        }
      }
    }

    bool empty() const {
      return queue.empty();
    }

  private:
    static constexpr std::size_t max_bytes = 4 * 1024 * 1024;
    std::deque<std::vector<std::uint8_t>> queue;
    std::size_t bytes = 0;
  };

  // A bound socket, or an empty one. type: SOCK_DGRAM or SOCK_STREAM.
  // joined: many datagrams come at once, and only receive_joined() reads them
  inline Socket make_socket(int type, const Endpoint &local, [[maybe_unused]] bool joined = false) {
    Socket made {::socket(local.family(), type, 0)};
    if (!made || !made.prepare()) {
      return {};
    }
    if (local.family() == AF_INET6) {
      made.set(IPPROTO_IPV6, IPV6_V6ONLY, 1);
    }
#ifdef _WIN32
    made.set(SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);  // no other program may take the port over
#endif
    if (type == SOCK_STREAM) {
      made.set(IPPROTO_TCP, TCP_NODELAY, 1);
    } else {
      // A large frame comes at once. Linux gives at most net.core.rmem_max
      made.set(SOL_SOCKET, SO_RCVBUF, 2 * 1024 * 1024);
      made.set(SOL_SOCKET, SO_SNDBUF, 2 * 1024 * 1024);
      made.allow_joining();
#ifdef __linux__
      if (joined && may_join) {
        made.set(IPPROTO_UDP, UDP_GRO, 1);
      }
#endif
#ifdef _WIN32
      // Else a datagram that somebody refused makes the next read fail
      BOOL report = FALSE;
      DWORD unused = 0;
      WSAIoctl(made.get(), _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &report, sizeof(report), nullptr, 0, &unused, nullptr, nullptr);
#endif
    }
    if (::bind(made.get(), local.get(), local.size) != 0) {
      return {};
    }
    return made;
  }
}  // namespace tunnel
