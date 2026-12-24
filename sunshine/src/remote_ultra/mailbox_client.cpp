/**
 * @file src/remote_ultra/mailbox_client.cpp
 * @brief Connection to the mailbox, the server that passes sealed messages between the devices of an account.
 */
// platform includes, before OpenSSL, which takes back the names it shares with them
#ifdef _WIN32
  #include <WinSock2.h>
  #include <Windows.h>
  // after Windows.h
  #include <wincrypt.h>
#elif defined(__APPLE__)
  #include <Security/Security.h>
#endif

// standard includes
#include <algorithm>
#include <cstdlib>
#include <random>
#include <stdexcept>
#include <type_traits>
#include <utility>

// lib includes
#include <boost/asio/as_tuple.hpp>
#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/error.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

// local includes
#include "account_format.h"
#include "mailbox_client.h"
#include "src/crypto.h"
#include "src/logging.h"
#include "src/platform/common.h"

using namespace std::literals;

namespace remote_ultra::mailbox_client {
  namespace {
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    namespace websocket = beast::websocket;
    using asio::use_awaitable;
    using plain_t = beast::tcp_stream;
    using secure_t = asio::ssl::stream<beast::tcp_stream>;

    constexpr std::size_t tag_size = 16;  ///< Bytes before the envelope in a frame, which name the request.
    constexpr std::uint16_t replaced = 4000;  ///< Close code when too many listen and this one was the oldest.

#ifdef _WIN32
    /**
     * @brief Ask Windows who issued a certificate, for OpenSSL, which then checks the whole chain itself.
     * @details The certificates in the store of Windows are not enough: it downloads an authority that it trusts only when a
     * program first asks for a chain that needs it.
     * shortcut: that download stops the thread of the mailbox, and the end of the host waits for it; move it to a thread of its
     * own if hosts are seen to hang there.
     *
     * @param issuer Receives the issuer, if Windows trusts it for servers.
     * @param x509 The certificate.
     * @return 1 if there is an issuer, otherwise 0.
     */
    int get_issuer(X509 **issuer, X509_STORE_CTX *, const X509 *x509) {
      *issuer = nullptr;
      const auto der = account_format::to_der(x509);
      const auto *const certificate = CertCreateCertificateContext(X509_ASN_ENCODING, reinterpret_cast<const BYTE *>(der.data()), static_cast<DWORD>(der.size()));
      if (!certificate) {
        return 0;
      }
      char server[] = szOID_PKIX_KP_SERVER_AUTH;
      char *usages[] {server};
      CERT_CHAIN_PARA wanted {};
      wanted.cbSize = sizeof(wanted);
      wanted.RequestedUsage.Usage = {1, usages};
      // The mailbox sends the issuer of its own certificate, so there is nothing to download for that one
      const DWORD flags = CERT_CHAIN_DISABLE_AIA | (X509_check_ca(x509) ? 0 : CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE);
      if (PCCERT_CHAIN_CONTEXT found = nullptr; CertGetCertificateChain(nullptr, certificate, nullptr, nullptr, &wanted, flags, nullptr, &found)) {
        if (found->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR) {
          const auto &chain = *found->rgpChain[0];
          const auto *const next = chain.rgpElement[chain.cElement > 1 ? 1 : 0]->pCertContext;  // an authority issued itself
          const unsigned char *bytes = next->pbCertEncoded;
          crypto::x509_t candidate {d2i_X509(nullptr, &bytes, static_cast<long>(next->cbCertEncoded))};
          if (candidate && X509_check_issued(candidate.get(), x509) == X509_V_OK) {
            *issuer = candidate.release();
          }
        }
        CertFreeCertificateChain(found);
      }
      CertFreeCertificateContext(certificate);
      return *issuer ? 1 : 0;
    }
#endif

    void log_failure(const std::exception &e) {
      const auto *const failure = dynamic_cast<const boost::system::system_error *>(&e);
      if (failure && failure->code().category() == asio::error::get_ssl_category()) {
        BOOST_LOG(warning) << "No secure connection to the mailbox: "sv << e.what();
      } else {
        BOOST_LOG(debug) << "Mailbox: "sv << e.what();
      }
    }

    std::chrono::milliseconds with_random_part(std::chrono::milliseconds wait) {
      thread_local std::mt19937 engine {std::random_device {}()};
      return wait + std::chrono::milliseconds {std::uniform_int_distribution<std::int64_t> {0, wait.count() / 2}(engine)};
    }

    asio::awaitable<void> sleep(std::chrono::milliseconds time) {
      asio::steady_timer timer {co_await asio::this_coro::executor, time};
      co_await timer.async_wait(use_awaitable);
    }

    /**
     * @brief Somebody who listens. Used on the thread of the client, except for `connected`.
     */
    struct listener_t {
      std::string secret;  ///< Address secret.
      client_t::handler_t handler;  ///< Answers the messages.
      std::atomic<bool> connected = false;  ///< Whether the mailbox accepted it.
      bool answering = false;  ///< Whether a message has no complete answer yet.
      bool stopped = false;  ///< Whether nobody wants it any more.
      asio::cancellation_signal cancel;  ///< Ends whatever it waits for.
    };
  }  // namespace

  void trust_system(asio::ssl::context &tls) {
#ifdef _WIN32
    X509_STORE_set_get_issuer(SSL_CTX_get_cert_store(tls.native_handle()), get_issuer);
#elif defined(__APPLE__)
    // The authorities are not where OpenSSL looks
    if (CFArrayRef anchors = nullptr; SecTrustCopyAnchorCertificates(&anchors) == errSecSuccess) {
      for (CFIndex i = 0; i < CFArrayGetCount(anchors); ++i) {
        if (const auto der = SecCertificateCopyData(static_cast<SecCertificateRef>(const_cast<void *>(CFArrayGetValueAtIndex(anchors, i))))) {
          const unsigned char *bytes = CFDataGetBytePtr(der);
          if (crypto::x509_t x509 {d2i_X509(nullptr, &bytes, CFDataGetLength(der))}) {
            X509_STORE_add_cert(SSL_CTX_get_cert_store(tls.native_handle()), x509.get());
          }
          CFRelease(der);
        }
      }
      CFRelease(anchors);
    }
#else
    tls.set_default_verify_paths();
#endif
  }

  struct client_t::connection_t {
    connection_t(origin_t origin, waits_t waits):
        origin {std::move(origin)},
        waits {waits} {
      if (this->origin.tls) {
        tls.set_options(asio::ssl::context::no_tlsv1 | asio::ssl::context::no_tlsv1_1);
        tls.set_verify_mode(asio::ssl::verify_peer);
        tls.set_verify_callback(asio::ssl::host_name_verification {this->origin.host});
        trust_system(tls);
      }
    }

    /**
     * @brief Get what the `Host` header holds.
     */
    [[nodiscard]] std::string host() const {
      const auto name = origin.host.contains(':') ? "[" + origin.host + "]" : origin.host;
      return origin.tls && origin.port == "443" ? name : name + ":" + origin.port;
    }

    /**
     * @brief Connect to the mailbox. The time limit of the last step stays set.
     */
    template<class stream_t>
    asio::awaitable<void> connect(stream_t &stream) {
      auto &socket = beast::get_lowest_layer(stream);
      asio::ip::tcp::resolver resolver {context};
      const auto addresses = co_await resolver.async_resolve(origin.host, origin.port, use_awaitable);
      socket.expires_after(waits.step);
      co_await socket.async_connect(addresses, use_awaitable);
      if constexpr (std::is_same_v<stream_t, secure_t>) {
        if (SSL_set_tlsext_host_name(stream.native_handle(), origin.host.c_str()) != 1) {
          throw std::runtime_error {"no server name"};
        }
        socket.expires_after(waits.step);
        co_await stream.async_handshake(asio::ssl::stream_base::client, use_awaitable);
      }
    }

    /**
     * @brief Listen until the connection ends.
     *
     * @param listener Who listens.
     * @param stream Unconnected stream.
     * @param accepted Receives when the mailbox accepted it.
     * @param reason Receives the close code.
     */
    template<class stream_t>
    asio::awaitable<void> serve(listener_t &listener, stream_t stream, std::optional<std::chrono::steady_clock::time_point> &accepted, std::uint16_t &reason) {
      co_await connect(stream);
      beast::get_lowest_layer(stream).expires_never();  // the next layer has its own limits
      websocket::stream<stream_t> socket {std::move(stream)};
      socket.set_option(websocket::stream_base::timeout {waits.step, waits.silence, true});
      socket.set_option(websocket::stream_base::decorator([&listener](websocket::request_type &request) {
        request.set(http::field::authorization, "Bearer " + account_format::to_hex(listener.secret));
      }));
      socket.read_message_max(tag_size + account_format::max_envelope);
      socket.binary(true);
      socket.auto_fragment(false);
      co_await socket.async_handshake(host(), "/v1/" + account_format::topic(listener.secret), use_awaitable);
      listener.connected = true;
      accepted = std::chrono::steady_clock::now();

      while (!listener.stopped) {
        beast::flat_buffer buffer;
        if (const auto [error, _] = co_await socket.async_read(buffer, asio::as_tuple(use_awaitable)); error) {
          reason = socket.reason().code;
          co_return;
        }
        const auto frame = beast::buffers_to_string(buffer.data());
        if (!socket.got_binary() || frame.size() < tag_size) {
          continue;
        }
        listener.answering = true;
        if (const auto answer = listener.handler(std::string_view {frame}.substr(tag_size))) {
          const auto reply = frame.substr(0, tag_size) + *answer;
          co_await socket.async_write(asio::buffer(reply), use_awaitable);
        }
        listener.answering = false;
      }
      co_await socket.async_close(websocket::close_code::normal, use_awaitable);  // so that the last answer arrives
    }

    /**
     * @brief Listen, and connect again whenever the connection ends.
     */
    asio::awaitable<void> run(std::shared_ptr<listener_t> listener) {
      auto wait = waits.first;
      while (!listener->stopped) {
        std::uint16_t reason = 0;
        std::optional<std::chrono::steady_clock::time_point> since;
        try {
          if (origin.tls) {
            co_await serve(*listener, secure_t {context, tls}, since, reason);
          } else {
            co_await serve(*listener, plain_t {context}, since, reason);
          }
        } catch (const std::exception &e) {
          log_failure(e);
        }
        listener->connected = false;
        listener->answering = false;
        if (listener->stopped) {
          co_return;
        }
        if (since && std::chrono::steady_clock::now() - *since >= waits.steady) {
          wait = waits.first;
        }
        co_await sleep(reason == replaced ? waits.longest : with_random_part(wait));
        wait = std::min<std::chrono::milliseconds>(wait * 2, waits.longest);
      }
    }

    /**
     * @brief Send one message.
     */
    template<class stream_t>
    asio::awaitable<response_t> post(stream_t stream, const std::string &topic, const std::string &envelope) {
      co_await connect(stream);
      http::request<http::string_body> request {http::verb::post, "/v1/" + topic, 11, envelope};
      request.set(http::field::host, host());
      request.set(http::field::content_type, "application/octet-stream");
      request.prepare_payload();
      beast::get_lowest_layer(stream).expires_after(waits.step);
      co_await http::async_write(stream, request, use_awaitable);

      beast::flat_buffer buffer;
      http::response_parser<http::string_body> parser;
      parser.body_limit(account_format::max_envelope);
      beast::get_lowest_layer(stream).expires_after(waits.step);
      co_await http::async_read(stream, buffer, parser, use_awaitable);
      const auto &answer = parser.get();
      const auto seconds = std::atoi(std::string {answer[http::field::retry_after]}.c_str());
      co_return response_t {answer.result_int(), answer.body(), std::chrono::seconds {std::clamp(seconds, 0, 60)}};
    }

    asio::awaitable<void> exchange(std::string topic, next_t next) {
      auto message = next(nullptr);
      while (message) {
        co_await sleep(message->delay);
        response_t response;
        try {
          if (origin.tls) {
            response = co_await post(secure_t {context, tls}, topic, message->envelope);
          } else {
            response = co_await post(plain_t {context}, topic, message->envelope);
          }
        } catch (const std::exception &e) {
          log_failure(e);
        }
        message = next(&response);
      }
    }

    const origin_t origin;  ///< Where the mailbox is.
    const waits_t waits;  ///< How long to wait.
    asio::ssl::context tls {asio::ssl::context::tls_client};  ///< Who is trusted. There is no option to trust everybody.
    asio::io_context context {1};  ///< Runs everything. Last, as what waits in it uses the others.
  };

  std::optional<origin_t> read_origin(std::string_view brand, const char *test) {
    const auto is_port = [](std::string_view port) {
      return !port.empty() && port.size() <= 5 && port.find_first_not_of("0123456789") == std::string_view::npos;
    };
    for (const auto &[prefix, host] : {std::pair {"http://127.0.0.1:"sv, "127.0.0.1"}, std::pair {"http://[::1]:"sv, "::1"}}) {
      if (const std::string_view address {test ? test : ""}; address.starts_with(prefix) && is_port(address.substr(prefix.size()))) {
        return origin_t {false, host, std::string {address.substr(prefix.size())}};
      }
    }
    if (!brand.starts_with("https://")) {
      return std::nullopt;
    }
    brand.remove_prefix("https://"sv.size());
    const auto colon = brand.find(':');
    const auto host = brand.substr(0, colon);
    const auto port = colon == std::string_view::npos ? "443"sv : brand.substr(colon + 1);
    if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string_view::npos || !is_port(port)) {
      return std::nullopt;
    }
    return origin_t {true, std::string {host}, std::string {port}};
  }

  std::optional<origin_t> origin() {
    return read_origin(REMOTE_ULTRA_MAILBOX, std::getenv("REMOTE_ULTRA_MAILBOX"));
  }

  client_t::client_t(origin_t origin, waits_t waits):
      connection {std::make_shared<connection_t>(std::move(origin), waits)},
      thread {[connection = connection.get()]() {
        platf::set_thread_name("mailbox");
        const auto work = asio::make_work_guard(connection->context);
        connection->context.run();
      }} {
  }

  client_t::~client_t() {
    connection->context.stop();
    thread.join();
    // The last reference waits for a running name lookup, which nothing can interrupt.
    std::thread {[last = std::move(connection)]() {}}.detach();
  }

  std::shared_ptr<const std::atomic<bool>> client_t::listen(std::string secret, handler_t handler) {
    auto listener = std::make_shared<listener_t>();
    listener->secret = std::move(secret);
    listener->handler = std::move(handler);
    asio::post(connection->context, [connection = connection.get(), listener]() {
      asio::co_spawn(connection->context, connection->run(listener), asio::bind_cancellation_slot(listener->cancel.slot(), asio::detached));
    });
    return {&listener->connected, [weak = std::weak_ptr {connection}, listener](const std::atomic<bool> *) {
              if (const auto connection = weak.lock()) {
                asio::post(connection->context, [listener]() {
                  listener->stopped = true;
                  if (!listener->answering) {
                    listener->cancel.emit(asio::cancellation_type::terminal);
                  }
                });
              }
            }};
  }

  void client_t::exchange(std::string topic, next_t next) {
    asio::post(connection->context, [connection = connection.get(), topic = std::move(topic), next = std::move(next)]() {
      asio::co_spawn(connection->context, connection->exchange(topic, next), asio::detached);
    });
  }
}  // namespace remote_ultra::mailbox_client
