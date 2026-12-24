/**
 * @file src/remote_ultra/stream_access.h
 * @brief Ties HTTPS requests to the live stream of the client that sends them.
 */
#pragma once

// standard includes
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

// lib includes
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "access.h"
#include "src/crypto.h"

namespace remote_ultra::stream_access {
  /**
   * @brief Stream whose client may use the features beside it.
   */
  struct stream_t {
    std::function<bool()> is_running;  ///< Whether the stream is running.
    std::string token;  ///< Token its requests carry.
    std::string cert;  ///< Certificate of its client.
    std::shared_ptr<const access::handle_t> permission;  ///< What its client may do now.
    crypto::aes_t key;  ///< Raw `rikey` bytes, to derive the keys of what does not go over HTTPS.
  };

  /**
   * @brief What a feature does when a stream begins or ends. Called with mutex() locked.
   */
  struct observer_t {
    std::function<void(const stream_t &)> on_start;  ///< Called once the stream is in streams().
    std::function<void(const stream_t &)> on_end;  ///< Called while the stream still is in streams().
  };

  /**
   * @brief Access the mutex that protects the streams and what each feature keeps for them.
   *
   * @return Mutex shared by every feature, so that there is no order to lock in. Never hold it while waiting for a disk or a peer.
   */
  std::mutex &mutex();

  /**
   * @brief Access the streams. mutex() must be locked.
   *
   * @return Every stream that has not ended, running or not.
   */
  const std::list<stream_t> &streams();

  /**
   * @brief Hash a text.
   *
   * @param text Text to hash.
   * @return Lowercase hexadecimal SHA-256.
   */
  std::string sha256(std::string_view text);

  /**
   * @brief Derive the token that ties a request to one live stream.
   *
   * @param key Raw `rikey` bytes of the stream.
   * @return Lowercase hexadecimal SHA-256.
   */
  std::string session_token(const crypto::aes_t &key);

  /**
   * @brief Give a stream access.
   *
   * @param is_running Whether the stream is running. Called with mutex() locked, until the returned guard is destroyed.
   * @param key Raw `rikey` bytes of the stream.
   * @param cert Certificate of the client that owns the stream.
   * @return Guard that ends the access when destroyed.
   */
  [[nodiscard]] std::shared_ptr<void> track(std::function<bool()> is_running, const crypto::aes_t &key, std::string cert);

  /**
   * @brief Check whether a stream may use the features beside it. mutex() must be locked.
   *
   * @param stream Stream to check.
   * @return True while it is running and its client has full access, on a host that lets clients type: these features are no less than that.
   */
  bool may_use(const stream_t &stream);

  /**
   * @brief Find the running stream a request belongs to, whatever it may use. mutex() must be locked.
   *
   * @param headers Headers of the request.
   * @param cert Certificate of the client that sent it, see nvhttp::client_cert(): the token alone does not prove whose stream it is.
   * @return The stream, valid while the mutex is locked, or null when there is none.
   */
  const stream_t *find(const SimpleWeb::CaseInsensitiveMultimap &headers, std::string_view cert);

  /**
   * @brief Find the running stream a request belongs to. mutex() must be locked.
   *
   * @param headers Headers of the request.
   * @param cert Certificate of the client that sent it.
   * @return The stream, valid while the mutex is locked, or null when the request has no access.
   */
  const stream_t *authorize(const SimpleWeb::CaseInsensitiveMultimap &headers, std::string_view cert);

  /**
   * @brief Follow the streams, those there already included, until the process ends. mutex() must not be locked.
   *
   * @param observer What to call.
   */
  void observe(observer_t observer);
}  // namespace remote_ultra::stream_access
