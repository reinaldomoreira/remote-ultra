/**
 * @file tests/unit/remote_ultra/test_mailbox_client.cpp
 * @brief Test src/remote_ultra/mailbox_client.cpp against a mailbox on this computer that misbehaves.
 */
// platform includes, before OpenSSL, which takes back the names it shares with them
#ifdef _WIN32
  #include <WinSock2.h>
  #include <Windows.h>
  // after Windows.h
  #include <wincrypt.h>
#endif

// test includes
#include "../../tests_common.h"

// standard includes
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>

// lib includes
#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

// local includes
#include <src/crypto.h>
#include <src/remote_ultra/account_format.h>
#include <src/remote_ultra/mailbox_client.h>
#include <src/utility.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::mailbox_client;
  namespace asio = boost::asio;
  namespace beast = boost::beast;
  namespace http = beast::http;
  namespace websocket = beast::websocket;
  namespace format = remote_ultra::account_format;
  using socket_t = asio::ip::tcp::socket;
  using listener_t = websocket::stream<socket_t>;

  const std::string secret(32, 's');  ///< Address secret.
  const std::string tag = "0123456789abcdef";  ///< Tag of a request.

  /**
   * @brief The mailbox's end, one step at a time.
   */
  struct MailboxClientTest: BaseTest {
    /**
     * @brief Run one operation of the server with a deadline.
     *
     * @param start Starts it with a handler.
     * @return How it ended.
     */
    template<class start_t>
    boost::system::error_code run(start_t start) {
      std::optional<boost::system::error_code> result;
      start([&result](const boost::system::error_code &error, auto &&...) {
        result = error;
      });
      io.restart();
      io.run_for(20s);
      EXPECT_TRUE(result) << "nothing happened";
      return result.value_or(asio::error::timed_out);
    }

    [[nodiscard]] origin_t origin(bool tls = false) const {
      return {tls, "127.0.0.1", std::to_string(acceptor.local_endpoint().port())};
    }

    socket_t accept() {
      socket_t socket {io};
      EXPECT_FALSE(run([&](auto handler) {
        acceptor.async_accept(socket, handler);
      }));
      return socket;
    }

    /**
     * @brief Accept somebody who listens.
     */
    std::unique_ptr<listener_t> accept_listener() {
      auto listener = std::make_unique<listener_t>(accept());
      beast::flat_buffer buffer;
      request = {};
      EXPECT_FALSE(run([&](auto handler) {
        http::async_read(listener->next_layer(), buffer, request, handler);
      }));
      EXPECT_FALSE(run([&](auto handler) {
        listener->async_accept(request, handler);
      }));
      listener->binary(true);
      return listener;
    }

    void send(listener_t &listener, const std::string &frame) {
      EXPECT_FALSE(run([&](auto handler) {
        listener.async_write(asio::buffer(frame), handler);
      }));
    }

    /**
     * @brief Read a frame.
     *
     * @return The frame, or nothing when the connection ended.
     */
    std::optional<std::string> read(listener_t &listener) {
      beast::flat_buffer buffer;
      if (run([&](auto handler) {
            listener.async_read(buffer, handler);
          })) {
        return std::nullopt;
      }
      EXPECT_TRUE(listener.got_binary());
      return beast::buffers_to_string(buffer.data());
    }

    /**
     * @brief Send one message and let the server respond.
     *
     * @param respond Gets the connection after the request was read.
     * @return What the client made of it.
     */
    response_t post(const std::function<void(socket_t &)> &respond) {
      client_t client {origin()};
      auto result = exchange_once(client);
      auto socket = accept();
      beast::flat_buffer buffer;
      request = {};
      EXPECT_FALSE(run([&](auto handler) {
        http::async_read(socket, buffer, request, handler);
      }));
      respond(socket);
      return wait(result);
    }

    static std::future<response_t> exchange_once(client_t &client) {
      auto promise = std::make_shared<std::promise<response_t>>();
      auto result = promise->get_future();
      client.exchange("topic", [promise](const response_t *response) -> std::optional<message_t> {
        if (!response) {
          return message_t {"envelope", {}};
        }
        promise->set_value(*response);
        return std::nullopt;
      });
      return result;
    }

    static response_t wait(std::future<response_t> &result) {
      if (result.wait_for(20s) != std::future_status::ready) {
        ADD_FAILURE() << "no response";
        return {};
      }
      return result.get();
    }

    void write(socket_t &socket, const std::string &text) {
      EXPECT_FALSE(run([&](auto handler) {
        asio::async_write(socket, asio::buffer(text), handler);
      }));
    }

    static client_t::handler_t echo() {
      return [](std::string_view envelope) {
        return std::optional {"answer to " + std::string {envelope}};
      };
    }

    asio::io_context io;  ///< Runs the server, in the thread of the test.
    asio::ip::tcp::acceptor acceptor {io, {asio::ip::make_address("127.0.0.1"), 0}};  ///< Where the mailbox is.
    http::request<http::string_body> request;  ///< Last request.
  };

  TEST_F(MailboxClientTest, OnlyHttpsAndTestsOnThisComputerAreMailboxes) {
    EXPECT_FALSE(read_origin("", nullptr));
    EXPECT_FALSE(read_origin("http://mailbox.example", nullptr));
    EXPECT_FALSE(read_origin("https://mailbox.example/path", nullptr));
    const auto brand = read_origin("https://mailbox.example", nullptr);
    ASSERT_TRUE(brand);
    EXPECT_TRUE(brand->tls);
    EXPECT_EQ(brand->host, "mailbox.example");
    EXPECT_EQ(brand->port, "443");
    const auto test = read_origin("https://mailbox.example", "http://[::1]:8080");
    ASSERT_TRUE(test);
    EXPECT_FALSE(test->tls);
    EXPECT_EQ(test->host, "::1");
    EXPECT_EQ(test->port, "8080");
    for (const auto *const elsewhere : {"https://elsewhere.example", "http://127.0.0.1", "http://127.0.0.1:80/x", "http://127.0.0.1:80@elsewhere.example", "http://127.0.0.10:80", "http://localhost:80"}) {
      EXPECT_FALSE(read_origin("", elsewhere)) << elsewhere;
      EXPECT_EQ(read_origin("https://mailbox.example", elsewhere)->host, "mailbox.example") << elsewhere;
    }
  }

  TEST_F(MailboxClientTest, ListenerProvesItsSecretAndAnswersWithTheTag) {
    client_t client {origin()};
    const auto connected = client.listen(secret, echo());
    const auto listener = accept_listener();
    EXPECT_EQ(request.target(), "/v1/" + format::topic(secret));
    EXPECT_EQ(request[http::field::authorization], "Bearer " + format::to_hex(secret));
    send(*listener, tag + "hello");
    EXPECT_EQ(read(*listener), tag + "answer to hello");
    EXPECT_TRUE(*connected);
  }

  TEST_F(MailboxClientTest, FramesWithoutATagAndTextAreDropped) {
    client_t client {origin()};
    const auto connected = client.listen(secret, echo());
    const auto listener = accept_listener();
    send(*listener, "short");
    listener->text(true);
    send(*listener, tag + "text");
    listener->binary(true);
    send(*listener, tag);
    EXPECT_EQ(read(*listener), tag + "answer to ");
  }

  TEST_F(MailboxClientTest, TheLargestEnvelopeArrivesInOneFrameAndALargerOneEndsTheConnection) {
    client_t client {origin(), {.first = 1ms}};
    const auto connected = client.listen(secret, [](std::string_view envelope) {
      return std::optional {std::string {envelope}};
    });
    auto listener = accept_listener();
    listener->read_message_max(0);
    const auto frame = tag + std::string(format::max_envelope, 'x');
    send(*listener, frame);
    EXPECT_EQ(read(*listener), frame);
    // The connection can end while the frame is on its way.
    const auto too_large = frame + "x";
    run([&](auto handler) {
      listener->async_write(asio::buffer(too_large), handler);
    });
    EXPECT_FALSE(read(*listener));
    listener = accept_listener();
    send(*listener, tag + "again");
    EXPECT_EQ(read(*listener), tag + "again");
  }

  TEST_F(MailboxClientTest, MessageWithoutAnAnswerGetsNone) {
    client_t client {origin()};
    const auto connected = client.listen(secret, [](std::string_view envelope) {
      return envelope == "bad" ? std::nullopt : std::optional {"good"s};
    });
    const auto listener = accept_listener();
    send(*listener, tag + "bad");
    send(*listener, tag + "other");
    EXPECT_EQ(read(*listener), tag + "good");
  }

  TEST_F(MailboxClientTest, ListenerConnectsAgain) {
    client_t client {origin(), {.first = 1ms}};
    const auto connected = client.listen(secret, echo());
    for (int i = 0; i < 3; ++i) {
      const auto listener = accept_listener();
      send(*listener, tag + "hello");
      EXPECT_EQ(read(*listener), tag + "answer to hello");
    }
    accept();  // closed before the handshake
    accept_listener();
  }

  TEST_F(MailboxClientTest, ReplacedListenerWaitsForTheLongestTime) {
    client_t client {origin(), {.first = 1h, .longest = 1ms}};
    const auto connected = client.listen(secret, echo());
    const auto listener = accept_listener();
    EXPECT_FALSE(run([&](auto handler) {
      listener->async_close({static_cast<websocket::close_code>(4000), "replaced"}, handler);
    }));
    accept_listener();
  }

  TEST_F(MailboxClientTest, StoppedListenerDisconnects) {
    client_t client {origin()};
    auto connected = client.listen(secret, echo());
    const auto listener = accept_listener();
    send(*listener, tag + "hello");
    EXPECT_TRUE(read(*listener));
    connected.reset();
    EXPECT_FALSE(read(*listener));
  }

  TEST_F(MailboxClientTest, ListenerStoppedByAMessageStillAnswersIt) {
    client_t client {origin()};
    std::shared_ptr<const std::atomic<bool>> connected;
    std::promise<void> ready;
    connected = client.listen(secret, [&connected, stored = ready.get_future().share()](std::string_view) {
      stored.wait();
      connected.reset();
      return std::optional {"goodbye"s};
    });
    ready.set_value();
    const auto listener = accept_listener();
    send(*listener, tag + "leave");
    EXPECT_EQ(read(*listener), tag + "goodbye");
    EXPECT_FALSE(read(*listener));
    EXPECT_EQ(listener->reason().code, websocket::close_code::normal);
  }

  TEST_F(MailboxClientTest, ClientEndsWhileItWaits) {
    std::shared_ptr<const std::atomic<bool>> connected;
    {
      client_t client {origin(), {.first = 1h}};
      connected = client.listen(secret, echo());
      client.exchange("topic", [](const response_t *) {
        return message_t {"never sent", 1h};
      });
      accept_listener();
    }
    connected.reset();  // without the client
  }

  TEST_F(MailboxClientTest, MessageBringsTheAnswer) {
    const auto response = post([this](socket_t &socket) {
      write(socket, "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nanswer");
    });
    EXPECT_EQ(request.method(), http::verb::post);
    EXPECT_EQ(request.target(), "/v1/topic");
    EXPECT_EQ(request.body(), "envelope");
    EXPECT_EQ(request.count(http::field::origin), 0);
    EXPECT_EQ(response.status, 200);
    EXPECT_EQ(response.body, "answer");
  }

  TEST_F(MailboxClientTest, TheMailboxCannotMakeTheClientWaitForLong) {
    for (const auto &[header, seconds] : {std::pair {"7", 7s}, std::pair {"99999", 60s}, std::pair {"-5", 0s}, std::pair {"soon", 0s}}) {
      const auto response = post([this, header](socket_t &socket) {
        write(socket, "HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nRetry-After: "s + header + "\r\n\r\n");
      });
      EXPECT_EQ(response.status, 429);
      EXPECT_EQ(response.retry_after, seconds);
    }
  }

  TEST_F(MailboxClientTest, UselessResponsesCountAsNone) {
    for (const auto &text : {""s, "garbage\r\n\r\n"s, "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\ncut"s, "HTTP/1.1 200 OK\r\nContent-Length: 196609\r\n\r\n"s}) {
      const auto response = post([this, &text](socket_t &socket) {
        if (!text.empty()) {
          write(socket, text);
        }
        socket.close();
      });
      EXPECT_EQ(response.status, 0) << text;
    }
  }

  TEST_F(MailboxClientTest, CertificateThatNoAuthoritySignedIsRefused) {
    const auto credentials = crypto::gen_creds("127.0.0.1", 2048);
    asio::ssl::context tls {asio::ssl::context::tls_server};
    tls.use_certificate(asio::buffer(credentials.x509), asio::ssl::context::pem);
    tls.use_private_key(asio::buffer(credentials.pkey), asio::ssl::context::pem);
    client_t client {origin(true)};
    auto result = exchange_once(client);
    asio::ssl::stream<socket_t> stream {accept(), tls};
    // With TLS 1.3 the server is done before the client looks at the certificate, so it is the read that fails.
    if (!run([&](auto handler) {
          stream.async_handshake(asio::ssl::stream_base::server, handler);
        })) {
      std::string text(1, '\0');
      EXPECT_TRUE(run([&](auto handler) {
        stream.async_read_some(asio::buffer(text), handler);
      }));
    }
    EXPECT_EQ(wait(result).status, 0);
  }

#ifdef _WIN32
  TEST_F(MailboxClientTest, TemporaryWhatWindowsSays) {
    if (!std::getenv("RU_PROBE")) {
      GTEST_SKIP();
    }
    for (const auto *const host : {"www.cloudflare.com", "letsencrypt.org", "www.ssl.com", "untrusted-root.badssl.com"}) {
      asio::io_context context;
      asio::ssl::context tls {asio::ssl::context::tls_client};
      asio::ssl::stream<socket_t> stream {context, tls};
      asio::connect(stream.next_layer(), asio::ip::tcp::resolver {context}.resolve(host, "443"));
      SSL_set_tlsext_host_name(stream.native_handle(), host);
      stream.handshake(asio::ssl::stream_base::client);
      auto *const chain = SSL_get_peer_cert_chain(stream.native_handle());
      for (int i = 0; i < sk_X509_num(chain); ++i) {
        const auto der = format::to_der(sk_X509_value(chain, i));
        const auto *const certificate = CertCreateCertificateContext(X509_ASN_ENCODING, reinterpret_cast<const BYTE *>(der.data()), static_cast<DWORD>(der.size()));
        char subject[256] {};
        char issuer[256] {};
        CertGetNameStringA(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, subject, sizeof(subject));
        CertGetNameStringA(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG, nullptr, issuer, sizeof(issuer));
        for (const DWORD flags : {0x2000UL, 0UL}) {
          for (const bool usage : {true, false}) {
            char server[] = szOID_PKIX_KP_SERVER_AUTH;
            char *usages[] {server};
            CERT_CHAIN_PARA wanted {};
            wanted.cbSize = sizeof(wanted);
            if (usage) {
              wanted.RequestedUsage.Usage = {1, usages};
            }
            PCCERT_CHAIN_CONTEXT found = nullptr;
            const auto begin = std::chrono::steady_clock::now();
            const bool ok = CertGetCertificateChain(nullptr, certificate, nullptr, nullptr, &wanted, flags, nullptr, &found);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count();
            std::cout << "WINDOWS " << host << " " << i << " [" << subject << "] by [" << issuer << "] flags " << std::hex << flags << " usage " << usage << " ok " << ok << " error " << (found ? found->TrustStatus.dwErrorStatus : 0) << std::dec << " elements " << (found ? found->rgpChain[0]->cElement : 0) << " ms " << ms << std::endl;
          }
        }
      }
    }
  }
#endif

  TEST_F(MailboxClientTest, TemporaryPublicServers) {
    if (!std::getenv("RU_PROBE")) {
      GTEST_SKIP();
    }
    const auto ask = [](const std::string &host) {
      client_t client {{true, host, "443"}};
      auto result = exchange_once(client);
      return wait(result).status;
    };
    // Cloudflare itself, the authorities it uses (Google, Let's Encrypt, SSL.com, Sectigo), and what must be refused
    for (const auto *const host : {"workers.cloudflare.com", "www.cloudflare.com", "good.gtsr1.demosite.pki.goog", "good.gtsr4.demosite.pki.goog", "letsencrypt.org", "community.letsencrypt.org", "www.ssl.com", "sectigo.com"}) {
      unsigned status = 0;
      int tries = 0;
      while (!status && tries < 3) {
        ++tries;
        status = ask(host);
      }
      std::cout << "PROBE " << host << " status " << status << " tries " << tries << std::endl;
      EXPECT_NE(status, 0U) << host;
    }
    for (const auto *const host : {"untrusted-root.badssl.com", "self-signed.badssl.com", "wrong.host.badssl.com", "expired.badssl.com"}) {
      const auto status = ask(host);
      std::cout << "PROBE " << host << " status " << status << std::endl;
      EXPECT_EQ(status, 0U) << host;
    }
  }

#ifdef _WIN32
  TEST_F(MailboxClientTest, OnlyAuthoritiesOfWindowsAreTrusted) {
    asio::ssl::context tls {asio::ssl::context::tls_client};
    trust_system(tls);
    const auto trusted = [&tls](const crypto::x509_t &certificate) {
      const std::unique_ptr<X509_STORE_CTX, decltype(&X509_STORE_CTX_free)> check {X509_STORE_CTX_new(), X509_STORE_CTX_free};
      return certificate && X509_STORE_CTX_init(check.get(), SSL_CTX_get_cert_store(tls.native_handle()), certificate.get(), nullptr) == 1 && X509_verify_cert(check.get()) == 1;
    };
    std::vector<crypto::x509_t> authorities;
    auto *const store = CertOpenSystemStoreW(0, L"ROOT");
    for (const auto *entry = CertEnumCertificatesInStore(store, nullptr); entry; entry = CertEnumCertificatesInStore(store, entry)) {
      const unsigned char *bytes = entry->pbCertEncoded;
      authorities.emplace_back(d2i_X509(nullptr, &bytes, static_cast<long>(entry->cbCertEncoded)));
    }
    CertCloseStore(store, 0);
    // Not every one: some are expired, or not for servers.
    EXPECT_TRUE(std::ranges::any_of(authorities, trusted));
    EXPECT_FALSE(trusted(crypto::x509(crypto::gen_creds("Nobody's authority", 2048).x509)));
  }
#endif

#ifdef __linux__
  TEST_F(MailboxClientTest, TrustedCertificateCountsOnlyForItsName) {
    const auto credentials = crypto::gen_creds("localhost", 2048);
    const auto file = std::filesystem::path {SUNSHINE_TEST_BIN_DIR} / "mailbox-authority.pem";
    std::ofstream {file} << credentials.x509;
    setenv("SSL_CERT_FILE", file.c_str(), 1);
    const auto restore = util::fail_guard([&file]() {
      unsetenv("SSL_CERT_FILE");
      std::filesystem::remove(file);
    });
    asio::ssl::context tls {asio::ssl::context::tls_server};
    tls.use_certificate(asio::buffer(credentials.x509), asio::ssl::context::pem);
    tls.use_private_key(asio::buffer(credentials.pkey), asio::ssl::context::pem);
    for (const auto &[host, status] : {std::pair {"localhost", 200U}, std::pair {"127.0.0.1", 0U}}) {
      auto where = origin(true);
      where.host = host;
      client_t client {where};
      auto result = exchange_once(client);
      asio::ssl::stream<socket_t> stream {accept(), tls};
      beast::flat_buffer buffer;
      const std::string response = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
      request = {};
      // Each step fails for the wrong name.
      if (!run([&](auto handler) {
            stream.async_handshake(asio::ssl::stream_base::server, handler);
          }) &&
          !run([&](auto handler) {
            http::async_read(stream, buffer, request, handler);
          })) {
        run([&](auto handler) {
          asio::async_write(stream, asio::buffer(response), handler);
        });
      }
      EXPECT_EQ(wait(result).status, status) << host;
    }
  }
#endif
}  // namespace
