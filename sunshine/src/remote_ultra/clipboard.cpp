/**
 * @file src/remote_ultra/clipboard.cpp
 * @brief Clipboard shared between the host and the clients that are streaming from it.
 */
// standard includes
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <format>
#include <list>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

// lib includes
#include <openssl/crypto.h>

// local includes
#include "clipboard.h"

using namespace std::literals;

namespace remote_ultra::clipboard {
  namespace {
    using response_t = std::shared_ptr<server_t::Response>;
    using request_t = std::shared_ptr<server_t::Request>;
    using status_e = SimpleWeb::StatusCode;

    /**
     * @brief Stream with access to the clipboard.
     */
    struct session_t {
      std::function<bool()> is_running;  ///< Whether the stream is running.
      std::string token;  ///< Token its requests carry.
      std::string cert;  ///< Certificate of its client.
      response_t waiter;  ///< Held poll, if any.
    };

    /**
     * @brief Latest clipboard item.
     */
    struct item_t {
      content_t content;  ///< The item itself.
      std::optional<std::string> origin;  ///< Certificate that posted it; empty for the host.
    };

    /**
     * @brief Everything the clipboard keeps, protected by its mutex.
     */
    struct state_t {
      std::mutex mutex;  ///< Protects the other members.
      std::list<session_t> sessions;  ///< Streams with access.
      std::optional<item_t> latest;  ///< Latest item, kept only while a stream exists.
      std::uint64_t seq = 0;  ///< Number of the latest item.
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

    /**
     * @brief Answer a request.
     *
     * @param response Response to fill.
     * @param status HTTP status.
     * @param content Item to send, if any.
     */
    void reply(const response_t &response, status_e status, const content_t *content = nullptr) {
      SimpleWeb::CaseInsensitiveMultimap headers {{"X-Remote-Ultra-Clipboard", std::to_string(state().seq)}};
      if (content) {
        headers.emplace("Content-Type", content->type);
      }
      response->write(status, content ? std::string_view {content->body} : ""sv, headers);
    }

    /**
     * @brief Check that text is well-formed UTF-8.
     *
     * @param text Bytes to check.
     * @return True without truncated, overlong, surrogate or out-of-range sequences.
     */
    bool is_utf8(std::string_view text) {
      for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<std::uint8_t>(text[i++]);
        if (lead < 0x80) {
          continue;
        }
        // The second byte's range is what excludes overlong forms, surrogates and values over U+10FFFF.
        std::size_t trail = 1;
        std::uint8_t low = 0x80;
        std::uint8_t high = 0xBF;
        if (lead < 0xC2 || lead > 0xF4) {
          return false;
        }
        if (lead >= 0xF0) {
          trail = 3;
          low = lead == 0xF0 ? 0x90 : low;
          high = lead == 0xF4 ? 0x8F : high;
        } else if (lead >= 0xE0) {
          trail = 2;
          low = lead == 0xE0 ? 0xA0 : low;
          high = lead == 0xED ? 0x9F : high;
        }
        if (text.size() - i < trail) {
          return false;
        }
        for (std::size_t n = 0; n < trail; ++n) {
          const auto byte = static_cast<std::uint8_t>(text[i++]);
          if (byte < low || byte > high) {
            return false;
          }
          low = 0x80;
          high = 0xBF;
        }
      }
      return true;
    }

    /**
     * @brief Check the header of a PNG without decoding it.
     *
     * @param png Bytes to check.
     * @return True when the dimensions are present and within the limit.
     */
    bool is_png(std::string_view png) {
      constexpr auto prefix = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR"sv;
      if (png.size() < prefix.size() + 8 || !png.starts_with(prefix)) {
        return false;
      }
      const auto dimension = [&png](std::size_t offset) {
        std::uint64_t value = 0;
        for (const char byte : png.substr(offset, 4)) {
          value = value << 8 | static_cast<std::uint8_t>(byte);
        }
        return value;
      };
      const auto pixels = dimension(prefix.size()) * dimension(prefix.size() + 4);
      return pixels > 0 && pixels <= max_pixels;
    }

    /**
     * @brief Check an item before anything stores or decodes it.
     *
     * @param content Item to check.
     * @return `success_no_content`, or the error to answer.
     */
    status_e validate(const content_t &content) {
      if (content.body.size() > max_body_size) {
        return status_e::client_error_payload_too_large;
      }
      if (content.type == text_type) {
        return is_utf8(content.body) ? status_e::success_no_content : status_e::client_error_bad_request;
      }
      if (content.type == png_type) {
        return is_png(content.body) ? status_e::success_no_content : status_e::client_error_bad_request;
      }
      return status_e::client_error_unsupported_media_type;
    }

    /**
     * @brief Find the running stream a request belongs to. The state must be locked.
     *
     * @param request Request to authorize.
     * @return The stream, or null when the request has no access.
     */
    session_t *authorize(const request_t &request) {
      const auto header = request->header.find("X-Remote-Ultra-Session");
      if (header == request->header.end()) {
        return nullptr;
      }
      const auto session = std::ranges::find_if(state().sessions, [&token = header->second](const session_t &candidate) {
        return candidate.token.size() == token.size() && CRYPTO_memcmp(candidate.token.data(), token.data(), token.size()) == 0 && candidate.is_running();
      });
      return session == state().sessions.end() ? nullptr : &*session;
    }

    /**
     * @brief Make an item the latest one and send it to the clients waiting for it. The state must be locked.
     *
     * @param content Validated item.
     * @param origin Certificate that posted it; empty for the host.
     * @return False when it repeats the latest item.
     */
    bool publish(content_t content, std::optional<std::string> origin) {
      auto &latest = state().latest;
      if (latest && latest->content.type == content.type && latest->content.body == content.body) {
        return false;
      }
      latest = {std::move(content), std::move(origin)};
      ++state().seq;
      for (auto &session : state().sessions) {
        if (session.waiter && session.cert != latest->origin) {
          const auto waiter = std::exchange(session.waiter, nullptr);
          if (session.is_running()) {
            reply(waiter, status_e::success_ok, &latest->content);
          } else {
            reply(waiter, status_e::client_error_forbidden);
          }
        }
      }
      return true;
    }

    /**
     * @brief Check whether any stream is running. The state must be locked.
     *
     * @return True while the clipboard is in use.
     */
    bool any_running() {
      return std::ranges::any_of(state().sessions, [](const session_t &session) {
        return session.is_running();
      });
    }

    /**
     * @brief Answer a probe, or a poll once there is something newer from another origin.
     *
     * @param response Response to fill or hold.
     * @param request Authorized request.
     * @param session Stream the request belongs to.
     */
    void get(const response_t &response, const request_t &request, session_t &session) {
      const auto query = request->parse_query_string();
      const auto after = query.find("after");
      if (after == query.end()) {
        return reply(response, status_e::success_no_content);
      }

      std::uint64_t seq;
      const auto *const end = after->second.data() + after->second.size();
      if (const auto [parsed, error] = std::from_chars(after->second.data(), end, seq); error != std::errc {} || parsed != end) {
        return reply(response, status_e::client_error_bad_request);
      }

      if (const auto waiter = std::exchange(session.waiter, nullptr)) {
        reply(waiter, status_e::success_no_content);
      }
      if (const auto &latest = state().latest; latest && state().seq > seq && latest->origin != session.cert) {
        return reply(response, status_e::success_ok, &latest->content);
      }
      session.waiter = response;
    }

    /**
     * @brief Accept an item from a client.
     *
     * @param response Response to fill.
     * @param request Authorized request.
     * @param session Stream the request belongs to.
     * @param write Writes the item to the desktop clipboard.
     */
    void post(const response_t &response, const request_t &request, const session_t &session, const std::function<void(content_t)> &write) {
      const auto type = request->header.find("Content-Type");
      content_t content {type == request->header.end() ? ""s : type->second, request->content.string()};
      const auto status = validate(content);
      if (status == status_e::success_no_content && publish(content, session.cert)) {
        write(std::move(content));
      }
      reply(response, status);
    }
  }  // namespace

  std::string session_token(const crypto::aes_t &key) {
    std::string input {"remote-ultra-clipboard-v1"};
    input.append(key.begin(), key.end());
    std::string token;
    for (const auto byte : crypto::hash(input)) {
      token += std::format("{:02x}", byte);
    }
    return token;
  }

  std::shared_ptr<void> track(std::function<bool()> is_running, const crypto::aes_t &key, std::string cert) {
    const std::scoped_lock lock {state().mutex};
    const auto session = state().sessions.insert(state().sessions.end(), {std::move(is_running), session_token(key), std::move(cert), nullptr});
    return {nullptr, [session](std::nullptr_t) {
              const std::scoped_lock lock {state().mutex};
              if (session->waiter) {
                reply(session->waiter, status_e::client_error_forbidden);
              }
              state().sessions.erase(session);
              if (state().sessions.empty()) {
                state().latest.reset();
              }
            }};
  }

  std::shared_ptr<void> mount(server_t &server, desktop_t desktop) {
    server.config.max_request_streambuf_size = max_body_size;

    auto &resource = server.resource["^/remote-ultra/clipboard$"];
    resource["GET"] = resource["POST"] = [desktop = std::move(desktop), started = std::make_shared<bool>(false)](const response_t &response, const request_t &request) {
      // The tray creates the Qt application after this server starts, so ask again until it is there.
      // Not under the lock: the desktop thread needs it to answer.
      if (!*started) {
        *started = desktop.start(
          [](content_t content) {
            const std::scoped_lock lock {state().mutex};
            if (any_running() && validate(content) == status_e::success_no_content) {
              publish(std::move(content), std::nullopt);
            }
          },
          []() {
            const std::scoped_lock lock {state().mutex};
            return any_running();
          }
        );
      }

      const std::scoped_lock lock {state().mutex};
      auto *const session = authorize(request);
      if (!session) {
        reply(response, status_e::client_error_forbidden);
      } else if (!*started) {
        reply(response, status_e::server_error_not_implemented);
      } else if (request->method == "GET") {
        get(response, request, *session);
      } else {
        post(response, request, *session, desktop.write);
      }
    };

    return {nullptr, [](std::nullptr_t) {
              const std::scoped_lock lock {state().mutex};
              for (auto &session : state().sessions) {
                session.waiter.reset();
              }
            }};
  }
}  // namespace remote_ultra::clipboard
