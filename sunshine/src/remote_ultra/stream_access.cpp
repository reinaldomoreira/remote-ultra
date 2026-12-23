/**
 * @file src/remote_ultra/stream_access.cpp
 * @brief Ties HTTPS requests to the live stream of the client that sends them.
 */
// standard includes
#include <algorithm>
#include <format>
#include <utility>
#include <vector>

// lib includes
#include <openssl/crypto.h>

// local includes
#include "src/config.h"
#include "stream_access.h"

namespace remote_ultra::stream_access {
  namespace {
    /**
     * @brief The streams and who follows them, protected by the mutex.
     */
    struct state_t {
      std::mutex mutex;  ///< Protects the other members and the state of the observers.
      std::list<stream_t> streams;  ///< Streams with access.
      std::vector<observer_t> observers;  ///< Features that follow them.
    };

    /**
     * @brief Access the process-wide state.
     *
     * @return State that is never destroyed: streams and the desktop thread may outlive static objects.
     */
    state_t &state() {
      static auto *instance = new state_t;  // NOSONAR(cpp:S5025): intentionally leaked
      return *instance;
    }
  }  // namespace

  std::mutex &mutex() {
    return state().mutex;
  }

  const std::list<stream_t> &streams() {
    return state().streams;
  }

  std::string sha256(std::string_view text) {
    std::string result;
    for (const auto byte : crypto::hash(text)) {
      result += std::format("{:02x}", byte);
    }
    return result;
  }

  std::string session_token(const crypto::aes_t &key) {
    // The clipboard came first; clients in use derive the token from its name.
    std::string input {"remote-ultra-clipboard-v1"};
    input.append(key.begin(), key.end());
    return sha256(input);
  }

  bool may_use(const stream_t &stream) {
    return config::input.keyboard && stream.permission->level() == access::level_e::full && stream.is_running();
  }

  std::shared_ptr<void> track(std::function<bool()> is_running, const crypto::aes_t &key, std::string cert) {
    auto permission = access::handle(cert);
    const std::scoped_lock lock {state().mutex};
    const auto stream = state().streams.insert(state().streams.end(), {std::move(is_running), session_token(key), std::move(cert), std::move(permission), key});
    for (const auto &observer : state().observers) {
      observer.on_start(*stream);
    }
    return {nullptr, [stream](std::nullptr_t) {
              const std::scoped_lock lock {state().mutex};
              for (const auto &observer : state().observers) {
                observer.on_end(*stream);
              }
              state().streams.erase(stream);
            }};
  }

  const stream_t *find(const SimpleWeb::CaseInsensitiveMultimap &headers, std::string_view cert) {
    const auto header = headers.find("X-Remote-Ultra-Session");
    if (header == headers.end()) {
      return nullptr;
    }
    const auto stream = std::ranges::find_if(state().streams, [&token = header->second, cert](const stream_t &candidate) {
      return candidate.token.size() == token.size() && CRYPTO_memcmp(candidate.token.data(), token.data(), token.size()) == 0 && candidate.cert == cert && candidate.is_running();
    });
    return stream == state().streams.end() ? nullptr : &*stream;
  }

  const stream_t *authorize(const SimpleWeb::CaseInsensitiveMultimap &headers, std::string_view cert) {
    const auto *const stream = find(headers, cert);
    return stream && may_use(*stream) ? stream : nullptr;
  }

  void observe(observer_t observer) {
    const std::scoped_lock lock {state().mutex};
    std::ranges::for_each(state().streams, observer.on_start);
    state().observers.push_back(std::move(observer));
  }
}  // namespace remote_ultra::stream_access
