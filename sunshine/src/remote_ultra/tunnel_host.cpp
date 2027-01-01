/**
 * @file src/remote_ultra/tunnel_host.cpp
 * @brief The host's end of the tunnels that devices of the account ask for.
 */
// standard includes
#include <algorithm>
#include <array>
#include <condition_variable>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <openssl/crypto.h>

// local includes
#include "../tunnel/tunnel.h"
#include "access.h"
#include "account_format.h"
#include "pairing_source.h"
#include "src/config.h"
#include "src/crypto.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "src/utility.h"
#include "tunnel_host.h"

using namespace std::literals;

namespace remote_ultra::tunnel_host {
  namespace {
    namespace format = account_format;
    namespace ip = boost::asio::ip;
    using clock = std::chrono::steady_clock;
    using nlohmann::json;

    constexpr auto check_interval = 2s;  ///< Between two looks at the access of the devices.
    constexpr auto resolve_time = 1s;  ///< Longest wait for the address of the STUN server.
    constexpr auto device_first = 2s;  ///< Enough for a device to get the answer and send first.

    /// Port offsets in the order of tunnel::Service. The web UI is not among them.
    constexpr std::array<int, tunnel::SERVICES> service_offsets {
      nvhttp::PORT_HTTP,
      nvhttp::PORT_HTTPS,
      rtsp_stream::RTSP_SETUP_PORT,
      stream::VIDEO_STREAM_PORT,
      stream::CONTROL_PORT,
      stream::AUDIO_STREAM_PORT,
    };

    /**
     * @brief What a device sends to ask for a tunnel.
     */
    struct request_t {
      std::string key;  ///< Its key for this tunnel.
      std::vector<tunnel::Address> candidates;  ///< Its public addresses.
      tunnel::Ports ports {};  ///< Its local ports.
    };

    /**
     * @brief An open tunnel.
     */
    struct entry_t {
      std::string certificate;  ///< Certificate of the device.
      std::shared_ptr<const access::handle_t> access;  ///< Its access.
      tunnel::Ports ports;  ///< Its local ports.
      std::chrono::milliseconds wait;  ///< How long the device had for the first packet.
      std::unique_ptr<tunnel::Tunnel> tunnel;  ///< This end.
    };

    /**
     * @brief The tunnels of this host, and the thread that closes them.
     */
    class tunnels_t {
    public:
      ~tunnels_t() {
        close();
      }

      bool any() {
        const std::scoped_lock lock {mutex};
        return !entries.empty() || (closed_at && clock::now() - *closed_at < closing_time);
      }

      bool has_room(const std::string &certificate) {
        const std::scoped_lock lock {mutex};
        return entries.size() < max_tunnels && std::ranges::count(entries, certificate, &entry_t::certificate) < static_cast<std::ptrdiff_t>(max_per_device);
      }

      /**
       * @brief Get how long this end leaves the first packet to a device.
       *
       * Some routers let nothing through between two addresses if the other side sent first. Which side has one is not known,
       * so after an attempt without a path the order changes, and it stays while it works.
       */
      std::chrono::milliseconds wait_for(const std::string &certificate) {
        const std::scoped_lock lock {mutex};
        return devices_first.contains(certificate) ? device_first : 0s;
      }

      /**
       * @brief Keep a tunnel and start it, in this order: any() must be true before it carries anything.
       */
      void start(entry_t entry, const format::tunnel_keys_t &keys, std::vector<tunnel::Address> peer) {
        // First, so that nothing is open without it if the system gives no thread.
        if (!watcher.joinable()) {
          watcher = std::thread {[this]() {
            watch();
          }};
        }
        {
          const std::scoped_lock lock {mutex};
          entries.push_back(std::move(entry));
          try {
#ifdef SUNSHINE_TESTS
            if (fail_to_start) {
              throw std::system_error {std::make_error_code(std::errc::resource_unavailable_try_again)};
            }
#endif
            entries.back().tunnel->start(keys.host, keys.client, std::move(peer));
          } catch (...) {
            entries.pop_back();
            throw;
          }
        }
        wake.notify_all();
      }

      /**
       * @brief Call a function with the tunnel that made a connection, if there is one.
       */
      template<class F>
      bool with(const ip::tcp::endpoint &peer, F &&use) {
        const std::scoped_lock lock {mutex};
        const auto entry = std::ranges::find_if(entries, [&peer](const entry_t &open) {
          return open.tunnel->owns(peer.port());
        });
        // Another computer can use the same port number.
        if (entry == entries.end() || !pairing::is_this_computer(peer.address())) {
          return false;
        }
        use(*entry);
        return true;
      }

      std::string address_of_device(const std::string &certificate) {
        const std::scoped_lock lock {mutex};
        const auto entry = std::ranges::find_if(entries, [&certificate](const entry_t &open) {
          return open.certificate == certificate && open.tunnel->state() == tunnel::State::open;
        });
        return entry == entries.end() ? std::string {} : entry->tunnel->peer().ip;
      }

      void check() {
        end_if([](const entry_t &entry) {
          return entry.tunnel->state() == tunnel::State::ended || entry.access->level() == access::level_e::none;
        });
      }

      void close() {
        if (watcher.joinable()) {
          {
            const std::scoped_lock lock {mutex};
            stopping = true;
          }
          wake.notify_all();
          watcher.join();
          stopping = false;
        }
        end_if([](const entry_t &) {
          return true;
        });
      }

#ifdef SUNSHINE_TESTS
      void forget_closed() {
        const std::scoped_lock lock {mutex};
        closed_at.reset();
        devices_first.clear();
      }
#endif

    private:
      void end_if(bool (*is_over)(const entry_t &)) {
        std::vector<entry_t> ended;
        {
          const std::scoped_lock lock {mutex};
          ended.reserve(entries.size());  // so that nothing can fail halfway
          const auto [first, last] = std::ranges::stable_partition(entries, [is_over](const entry_t &entry) {
            return !is_over(entry);
          });
          std::move(first, last, std::back_inserter(ended));
          entries.erase(first, last);
          if (ended.empty()) {
            return;
          }
          closed_at = clock::now();  // before what can fail
          for (const auto &entry : ended) {
            if (entry.tunnel->end() != tunnel::End::no_path) {
              continue;
            }
            // From what this one did: a device can have several that fail together
            if (entry.wait == 0s) {
              devices_first.insert(entry.certificate);
            } else {
              devices_first.erase(entry.certificate);
            }
          }
        }
        ended.clear();  // without the lock, as it waits for the threads of the tunnels
        const std::scoped_lock lock {mutex};
        closed_at = clock::now();
      }

      void watch() {
        std::unique_lock lock {mutex};
        while (!stopping) {
          if (entries.empty()) {
            wake.wait(lock);
          } else if (wake.wait_for(lock, check_interval) == std::cv_status::timeout) {
            lock.unlock();
            try {
              check();
            } catch (const std::exception &) {
              // Again at the next look.
            }
            lock.lock();
          }
        }
      }

      std::mutex mutex;  ///< Protects the other members, except `watcher`.
      std::condition_variable wake;  ///< Wakes `watcher`.
      std::vector<entry_t> entries;  ///< The tunnels.
      std::set<std::string> devices_first;  ///< Certificates of the devices that send first.
      std::optional<clock::time_point> closed_at;  ///< When the last one closed.
      bool stopping = false;  ///< Whether `watcher` must end.
      std::thread watcher;  ///< Calls check().
    };

    tunnels_t &tunnels() {
      static tunnels_t instance;
      return instance;
    }

    std::optional<std::uint16_t> read_port(const json &object, const char *name) {
      const auto field = object.find(name);
      if (field == object.end() || !field->is_number_unsigned()) {
        return std::nullopt;
      }
      const auto port = field->get<std::uint64_t>();
      return port > 0 && port <= std::numeric_limits<std::uint16_t>::max() ? std::optional {static_cast<std::uint16_t>(port)} : std::nullopt;
    }

    /**
     * @brief Read what a device asks for.
     *
     * @param request The field `tunnel` of its `ring`.
     * @param test Whether candidates are on this computer.
     * @return The request, or nothing when a field is wrong or no candidate can be used.
     */
    std::optional<request_t> read_request(const json &request, bool test) {
      if (!request.is_object()) {
        return std::nullopt;
      }
      const auto key = request.find("key");
      const auto candidates = request.find("candidates");
      const auto ports = request.find("ports");
      if (key == request.end() || !key->is_string() || candidates == request.end() || !candidates->is_array() || candidates->empty() || candidates->size() > tunnel::max_candidates || ports == request.end() || !ports->is_object()) {
        return std::nullopt;
      }
      auto bytes = format::from_hex(key->get_ref<const std::string &>(), std::tuple_size_v<tunnel::Key>);
      if (!bytes) {
        return std::nullopt;
      }
      request_t result {.key = std::move(*bytes), .candidates = {}};
      for (const auto &candidate : *candidates) {
        if (!candidate.is_object()) {
          return std::nullopt;
        }
        const auto address = candidate.find("ip");
        const auto port = read_port(candidate, "port");
        if (address == candidate.end() || !address->is_string() || !port) {
          return std::nullopt;
        }
        if (tunnel::Address usable {address->get<std::string>(), *port}; tunnel::usable(usable, test)) {
          result.candidates.push_back(std::move(usable));
        }
      }
      constexpr std::array<const char *, tunnel::SERVICES> names {"http", "https", "rtsp", "video", "control", "audio"};
      for (std::size_t i = 0; i < names.size(); ++i) {
        const auto port = read_port(*ports, names[i]);
        if (!port) {
          return std::nullopt;
        }
        result.ports[i] = *port;
      }
      return result.candidates.empty() ? std::nullopt : std::optional {std::move(result)};
    }

    /**
     * @brief Get the address where the services of this host listen.
     */
    std::string service_address() {
      boost::system::error_code ec;
      const auto address = ip::make_address(config::sunshine.bind_address, ec);
      return ec || address.is_unspecified() ? "127.0.0.1" : address.to_string();
    }
  }  // namespace

  bool allowed(const std::optional<mailbox_client::origin_t> &origin, bool from_internet, std::string_view stun) {
    return origin && (!origin->tls || (from_internet && !stun.empty()));
  }

  std::vector<tunnel::Address> resolve_stun(std::string_view server) {
    const auto colon = server.find(':');
    std::promise<std::vector<tunnel::Address>> promise;
    auto result = promise.get_future();
    // On its own, as nothing can interrupt the system's resolver.
    std::thread {[promise = std::move(promise), name = std::string {server.substr(0, colon)}, port = std::string {server.substr(colon + 1)}]() mutable {
      std::vector<tunnel::Address> found;
      try {
        boost::asio::io_context context;
        boost::system::error_code ec;
        for (const auto &entry : ip::udp::resolver {context}.resolve(name, port, ec)) {
          const auto endpoint = entry.endpoint();
          tunnel::Address address {endpoint.address().to_string(), endpoint.port()};
          if (tunnel::usable(address, false) && std::ranges::none_of(found, [&endpoint](const tunnel::Address &other) {
                return other.ip.contains(':') == endpoint.address().is_v6();
              })) {
            found.push_back(std::move(address));
          }
        }
      } catch (const std::exception &) {
        found.clear();
      }
      promise.set_value(std::move(found));
    }}.detach();
    return result.wait_for(resolve_time) == std::future_status::ready ? result.get() : std::vector<tunnel::Address> {};
  }

  json offer(std::string_view own_private, std::string_view sender, const std::string &certificate_pem, const json &request) {
    const auto origin = mailbox_client::origin();
    if (!allowed(origin, config::sunshine.flags[config::flag::UPNP], REMOTE_ULTRA_STUN)) {
      return nullptr;
    }
    const bool test = !origin->tls;
    auto wanted = read_request(request, test);
    check();  // those that ended take no place
    if (!wanted || !tunnels().has_room(certificate_pem)) {
      return nullptr;
    }
    try {
      auto own_key = crypto::rand(std::tuple_size_v<tunnel::Key>);
      format::tunnel_keys_t keys {};
      const auto erase = util::fail_guard([&own_key, &keys]() {
        OPENSSL_cleanse(own_key.data(), own_key.size());
        OPENSSL_cleanse(&keys, sizeof(keys));
      });
      const auto public_key = format::public_key(own_key);
      keys = format::tunnel_keys(own_key, wanted->key, wanted->key, public_key, sender, format::public_key(own_private));

      const auto wait = tunnels().wait_for(certificate_pem);
      tunnel::Ports services {};
      std::ranges::transform(service_offsets, services.begin(), net::map_port);
      auto made = tunnel::Tunnel::create({
        .host = true,
        .service_address = service_address(),
        .services = services,
        .stun = test ? std::vector<tunnel::Address> {} : resolve_stun(REMOTE_ULTRA_STUN),
        .test = test,
        .wait = wait,
        .changed = [](tunnel::State state, tunnel::End end) {
          if (state == tunnel::State::open) {
            BOOST_LOG(info) << "A device of the account connected without open ports"sv;
          } else if (state == tunnel::State::ended) {
            BOOST_LOG(info) << "A connection without open ports ended: "sv << static_cast<int>(end);
          }
        },
      });
      if (!made) {
        return nullptr;
      }
      auto candidates = json::array();
      for (const auto &address : made->candidates()) {
        candidates.push_back({{"ip", address.ip}, {"port", address.port}});
      }
      if (candidates.empty()) {
        return nullptr;
      }
      tunnels().start({certificate_pem, access::handle(certificate_pem), wanted->ports, wait, std::move(made)}, keys, std::move(wanted->candidates));
      return {{"key", format::to_hex(public_key)}, {"candidates", std::move(candidates)}};
    } catch (const std::exception &) {
      BOOST_LOG(debug) << "Account: no tunnel"sv;
      return nullptr;
    }
  }

  bool any() {
    return tunnels().any();
  }

  std::uint16_t port_for(const ip::tcp::endpoint &peer, int service) {
    auto port = net::map_port(service);
    tunnels().with(peer, [&port, service](const entry_t &entry) {
      if (const auto offset = std::ranges::find(service_offsets, service); offset != service_offsets.end()) {
        port = entry.ports[offset - service_offsets.begin()];
      }
    });
    return port;
  }

  std::uint16_t port_for(const ip::tcp::socket &socket, int service) {
    boost::system::error_code ec;
    return port_for(socket.remote_endpoint(ec), service);
  }

  bool is_peer(const ip::tcp::endpoint &peer) {
    return tunnels().with(peer, [](const entry_t &) {
    });
  }

  int encryption_mode(const ip::tcp::endpoint &peer, const ip::address &local) {
    // Only our own clients come through a tunnel, and all of them can encrypt.
    return is_peer(peer) ? static_cast<int>(config::ENCRYPTION_MODE_MANDATORY) : net::encryption_mode_for_address(peer.address(), local);
  }

  std::string address_of(const ip::tcp::endpoint &peer) {
    auto address = net::addr_to_normalized_string(peer.address());
    tunnels().with(peer, [&address](const entry_t &entry) {
      address = entry.tunnel->peer().ip;
    });
    return address;
  }

  std::string shown_address(const std::string &certificate_pem, const std::string &address) {
    boost::system::error_code ec;
    const auto parsed = ip::make_address(address, ec);
    if (ec || !pairing::is_this_computer(parsed)) {
      return address;
    }
    const auto device = tunnels().address_of_device(certificate_pem);
    return device.empty() ? address : device;
  }

  void check() {
    tunnels().check();
  }

  void close_all() {
    tunnels().close();
  }

#ifdef SUNSHINE_TESTS
  void forget_closed() {
    tunnels().forget_closed();
  }
#endif
}  // namespace remote_ultra::tunnel_host
