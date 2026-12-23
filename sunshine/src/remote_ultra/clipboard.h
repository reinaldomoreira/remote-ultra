/**
 * @file src/remote_ultra/clipboard.h
 * @brief Clipboard shared between the host and the clients that are streaming from it.
 */
#pragma once

// standard includes
#include <functional>
#include <memory>
#include <string>

// local includes
#include "clipboard_desktop.h"
#include "src/crypto.h"
#include "src/nvhttp.h"

namespace remote_ultra::clipboard {
  /**
   * @brief HTTPS server the clipboard is mounted on.
   */
  using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;

  /**
   * @brief Access to the desktop clipboard, replaceable so that tests never reach the real one.
   */
  struct desktop_t {
    std::function<bool(std::function<void(content_t)>, std::function<bool()>)> start = desktop_start;  ///< See desktop_start().
    std::function<void(content_t)> write = desktop_write;  ///< See desktop_write().
  };

  /**
   * @brief Derive the token that ties a clipboard request to one live stream.
   *
   * @param key Raw `rikey` bytes of the stream.
   * @return Lowercase hexadecimal SHA-256.
   */
  std::string session_token(const crypto::aes_t &key);

  /**
   * @brief Give a stream access to the clipboard.
   *
   * @param is_running Whether the stream is running. Called with the clipboard locked, until the returned guard is destroyed.
   * @param key Raw `rikey` bytes of the stream.
   * @param cert Certificate of the client that owns the stream.
   * @return Guard that ends the access when destroyed.
   */
  [[nodiscard]] std::shared_ptr<void> track(std::function<bool()> is_running, const crypto::aes_t &key, std::string cert);

  /**
   * @brief Serve the clipboard. Call before the server starts.
   *
   * @param server Server that receives the clipboard resource and its request size limit.
   * @param desktop Desktop clipboard to share.
   * @return Guard that releases the held responses; destroy it before the server.
   */
  [[nodiscard]] std::shared_ptr<void> mount(server_t &server, desktop_t desktop = {});
}  // namespace remote_ultra::clipboard
