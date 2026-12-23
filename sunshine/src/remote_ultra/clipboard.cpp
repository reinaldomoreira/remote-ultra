/**
 * @file src/remote_ultra/clipboard.cpp
 * @brief Clipboard shared between the host and the clients that are streaming from it.
 */
// standard includes
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

// local includes
#include "clipboard.h"
#include "src/config.h"
#include "stream_access.h"

using namespace std::literals;

namespace remote_ultra::clipboard {
  namespace {
    using response_t = std::shared_ptr<server_t::Response>;
    using request_t = std::shared_ptr<server_t::Request>;
    using status_e = SimpleWeb::StatusCode;
    using stream_access::stream_t;

    /**
     * @brief What the clipboard keeps for a stream.
     */
    struct session_t {
      std::uint64_t first_seq;  ///< Latest item when the stream began; it never receives that one or older.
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
     * @brief Everything the clipboard keeps, protected by the mutex of the streams.
     */
    struct state_t {
      std::map<const stream_t *, session_t> sessions;  ///< What each stream has.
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
        return status_e::success_no_content;  // Every reader replaces invalid UTF-8.
      }
      if (content.type == png_type) {
        return is_png(content.body) ? status_e::success_no_content : status_e::client_error_bad_request;
      }
      return status_e::client_error_unsupported_media_type;
    }

    /**
     * @brief Check whether a stream may use the clipboard. The state must be locked.
     *
     * @param stream Stream to check.
     * @return True while it may use the features beside it, on a host that lets clients type: reading and pasting are no less than that.
     */
    bool has_access(const stream_t &stream) {
      return config::input.keyboard && stream_access::may_use(stream);
    }

    /**
     * @brief Make an item the latest one and send it to the clients waiting for it. The state must be locked.
     *
     * @param content Validated item.
     * @param origin Certificate that posted it; empty for the host.
     */
    void publish(content_t content, std::optional<std::string> origin) {
      auto &latest = state().latest;
      // A client's item reported back by the desktop, should the marker have been lost.
      if (!origin && latest && latest->origin && latest->content.type == content.type && latest->content.body == content.body) {
        return;
      }
      latest = {std::move(content), std::move(origin)};
      ++state().seq;
      for (auto &[stream, session] : state().sessions) {
        if (session.waiter && stream->cert != latest->origin) {
          const auto waiter = std::exchange(session.waiter, nullptr);
          if (has_access(*stream)) {
            reply(waiter, status_e::success_ok, &latest->content);
          } else {
            reply(waiter, status_e::client_error_forbidden);
          }
        }
      }
    }

    /**
     * @brief Check whether any stream has access. The state must be locked.
     *
     * @return True while the clipboard is in use.
     */
    bool any_access() {
      return std::ranges::any_of(stream_access::streams(), has_access);
    }

    /**
     * @brief Keep a session for every stream, and the latest item no longer than the last one.
     */
    void follow_streams() {
      stream_access::observe({
        [](const stream_t &stream) {
          state().sessions.emplace(&stream, session_t {state().seq, nullptr});
        },
        [](const stream_t &stream) {
          if (const auto &waiter = state().sessions.at(&stream).waiter) {
            reply(waiter, status_e::client_error_forbidden);
          }
          state().sessions.erase(&stream);
          if (state().sessions.empty()) {
            state().latest.reset();
          }
        },
      });
    }

    /**
     * @brief Answer a probe, or a poll once there is something newer from another origin.
     *
     * @param response Response to fill or hold.
     * @param request Authorized request.
     * @param stream Stream the request belongs to.
     */
    void get(const response_t &response, const request_t &request, const stream_t &stream) {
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

      auto &session = state().sessions.at(&stream);
      if (const auto waiter = std::exchange(session.waiter, nullptr)) {
        reply(waiter, status_e::success_no_content);
      }
      if (const auto &latest = state().latest; latest && state().seq > std::max(seq, session.first_seq) && latest->origin != stream.cert) {
        return reply(response, status_e::success_ok, &latest->content);
      }
      session.waiter = response;
    }

    /**
     * @brief Accept an item from a client.
     *
     * @param response Response to fill.
     * @param request Authorized request.
     * @param stream Stream the request belongs to.
     * @param write Writes the item to the desktop clipboard.
     */
    void post(const response_t &response, const request_t &request, const stream_t &stream, const std::function<void(content_t)> &write) {
      const auto type = request->header.find("Content-Type");
      content_t content {type == request->header.end() ? ""s : type->second, request->content.string()};
      const auto status = validate(content);
      if (status == status_e::success_no_content) {
        publish(content, stream.cert);
        write(std::move(content));
      }
      reply(response, status);
    }
  }  // namespace

  std::shared_ptr<void> mount(server_t &server, desktop_t desktop) {
    [[maybe_unused]] static const auto following = (follow_streams(), true);

    server.config.max_request_streambuf_size = max_body_size;

    auto &resource = server.resource["^/remote-ultra/clipboard$"];
    resource["GET"] = resource["POST"] = [desktop = std::move(desktop)](const response_t &response, const request_t &request) {
      const auto authorize = [&request]() {
        return config::input.keyboard ? stream_access::authorize(request->header, nvhttp::client_cert(*request)) : nullptr;
      };
      bool is_wanted;
      {
        const std::scoped_lock lock {stream_access::mutex()};
        is_wanted = authorize() != nullptr;
      }
      // Not under the lock: the desktop thread needs it to answer.
      // Every time: the tray creates the Qt application after this server starts, and GNOME shares only while it is used.
      const bool is_started = is_wanted && desktop.start(
        [](content_t content) {
          const std::scoped_lock lock {stream_access::mutex()};
          if (any_access() && validate(content) == status_e::success_no_content) {
            publish(std::move(content), std::nullopt);
          }
        },
        []() {
          const std::scoped_lock lock {stream_access::mutex()};
          return any_access();
        }
      );

      const std::scoped_lock lock {stream_access::mutex()};
      const auto *const stream = authorize();
      if (!stream) {
        reply(response, status_e::client_error_forbidden);
      } else if (!is_started) {
        reply(response, status_e::server_error_not_implemented);
      } else if (request->method == "GET") {
        get(response, request, *stream);
      } else {
        post(response, request, *stream, desktop.write);
      }
    };

    return {nullptr, [](std::nullptr_t) {
              const std::scoped_lock lock {stream_access::mutex()};
              for (auto &session : state().sessions | std::views::values) {
                session.waiter.reset();
              }
            }};
  }
}  // namespace remote_ultra::clipboard
