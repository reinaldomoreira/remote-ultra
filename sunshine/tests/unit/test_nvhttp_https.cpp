/**
 * @file tests/unit/test_nvhttp_https.cpp
 * @brief Exercise the GameStream HTTPS server and its application asset endpoint.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/process/v1.hpp>
#ifdef _WIN32
  #include <boost/process/v1/windows.hpp>
#endif
#include <Simple-Web-Server/client_http.hpp>
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/server_http.hpp>

#ifdef _WIN32
  // lib includes
  #include <Windows.h>
#endif

// local includes
#include <src/config.h>
#include <src/crypto.h>
#include <src/globals.h>
#include <src/input.h>
#include <src/nvhttp.h>
#include <src/platform/virtualhid_input.h>
#include <src/process.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/clipboard.h>
#include <src/remote_ultra/stream_access.h>
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/utility.h>
#include <src/uuid.h>
#include <src/video.h>

namespace rtsp_stream {
  void test_insert_session(const std::shared_ptr<stream::session_t> &session);
}  // namespace rtsp_stream

namespace stream {
  std::shared_ptr<session_t> test_monitor_session(const std::string &cert);
  void test_describe_session(session_t &session, int appid, bool is_monitor);
}  // namespace stream

namespace {
  using namespace std::chrono_literals;
  using boost::asio::ip::tcp;
  namespace fs = std::filesystem;

  /**
   * @brief Run real HTTPS callbacks against an isolated loopback listener.
   */
  struct NvhttpHttpsTest: BaseTest {
    /**
     * @brief Create credentials and start the production HTTPS accept handler.
     */
    void SetUp() override {
      BaseTest::SetUp();
      const auto credentials = crypto::gen_creds("Sunshine HTTPS test", 2048);
      const auto prefix = "https-" + uuid_util::uuid_t::generate().string();
      certificate_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-cert.pem");
      private_key_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-key.pem");
      std::ofstream {certificate_file} << credentials.x509;
      std::ofstream {private_key_file} << credentials.pkey;

      server = nvhttp::test_support::make_https_server(certificate_file.string(), private_key_file.string(), handler_scope, paired_clients_only);
      server->io_service = std::make_shared<boost::asio::io_context>();
      server->config.address = "127.0.0.1";
      server->config.port = 0;
      add_routes();
      server->start([this](unsigned short assigned_port) {
        port = assigned_port;
      });
      server->io_service->poll();
      ASSERT_NE(port, 0);
    }

    /**
     * @brief Drain canceled callbacks and remove the generated credentials.
     */
    void TearDown() override {
      if (server) {
        server->stop();
        server->io_service->restart();
        server->io_service->poll();
        server.reset();
      }
      std::error_code cleanup_error;
      std::filesystem::remove(certificate_file, cleanup_error);
      std::filesystem::remove(private_key_file, cleanup_error);
      BaseTest::TearDown();
    }

    /**
     * @brief Add routes before the server starts.
     */
    virtual void add_routes() {
    }

    std::unique_ptr<SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>> server;  ///< Server running production accept and handshake callbacks.
    std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;  ///< Guard used by the server destructor.
    unsigned short port = 0;  ///< Assigned loopback port.
    bool paired_clients_only = false;  ///< Whether the server verifies client certificates. Set before SetUp().
    std::filesystem::path certificate_file;  ///< Generated server certificate.
    std::filesystem::path private_key_file;  ///< Generated server private key.
  };

  /**
   * @brief Check that HTTPS callbacks retain the server's lifetime guard.
   */
  struct HttpsHandlerLifetimeTest: NvhttpHttpsTest {
    /**
     * @brief Stop the server and join the thread waiting for its callback guard.
     */
    void TearDown() override {
      NvhttpHttpsTest::TearDown();
      if (stop_thread.joinable()) {
        stop_thread.join();
      }
    }

    /**
     * @brief Check that stopping the scope runner waits until the error callback exits.
     *
     * @param callback_error Error delivered by the real accept or TLS handshake operation.
     */
    void check_handler_guard(const boost::system::error_code &callback_error) {
      EXPECT_TRUE(callback_error);
      ++error_callbacks;
      std::promise<void> stopping;
      auto stopping_future = stopping.get_future();
      std::promise<void> stopped;
      stopped_future = stopped.get_future();
      stop_thread = std::jthread([this, stopping = std::move(stopping), stopped = std::move(stopped)]() mutable {
        stopping.set_value();
        handler_scope->stop();
        stopped.set_value();
      });
      stopping_future.wait();
      EXPECT_EQ(stopped_future.wait_for(50ms), std::future_status::timeout);
    }

    std::jthread stop_thread;  ///< Concurrent attempt to stop the handler scope.
    std::future<void> stopped_future;  ///< Signals that all callback guards have been released.
    int error_callbacks = 0;  ///< Number of errors delivered while testing a handler.
  };

  /**
   * @brief Canceling a pending accept holds the server guard through its error callback.
   */
  TEST_F(HttpsHandlerLifetimeTest, AcceptErrorRetainsGuardUntilCallbackReturns) {
    server->on_error = [this](auto, const auto &callback_error) {
      check_handler_guard(callback_error);
    };
    server->stop();
    server->io_service->run_for(2s);
    ASSERT_EQ(error_callbacks, 1);
    ASSERT_TRUE(stopped_future.valid());
    EXPECT_EQ(stopped_future.wait_for(2s), std::future_status::ready);
  }

  /**
   * @brief A failed TLS handshake holds the server guard through its error callback.
   */
  TEST_F(HttpsHandlerLifetimeTest, HandshakeErrorRetainsGuardUntilCallbackReturns) {
    server->on_error = [this](auto, const auto &callback_error) {
      check_handler_guard(callback_error);
    };
    boost::asio::io_context client_io;
    tcp::socket client {client_io};
    client.connect({boost::asio::ip::address_v4::loopback(), port});
    client.close();
    server->io_service->run_for(2s);
    ASSERT_EQ(error_callbacks, 1);
    ASSERT_TRUE(stopped_future.valid());
    EXPECT_EQ(stopped_future.wait_for(2s), std::future_status::ready);
  }

  /**
   * @brief A stopped server scope prevents a canceled accept from dispatching an error.
   */
  TEST_F(HttpsHandlerLifetimeTest, StoppedScopeSkipsAcceptCallback) {
    server->on_error = [this](auto, const auto &) {
      ++error_callbacks;
    };
    handler_scope->stop();
    server->stop();
    server->io_service->run_for(2s);
    EXPECT_EQ(error_callbacks, 0);
  }

  /**
   * @brief A stopped server scope prevents an outstanding handshake from dispatching an error.
   */
  TEST_F(HttpsHandlerLifetimeTest, StoppedScopeSkipsHandshakeCallback) {
    server->on_error = [this](auto, const auto &) {
      ++error_callbacks;
    };
    boost::asio::io_context client_io;
    tcp::socket client {client_io};
    client.connect({boost::asio::ip::address_v4::loopback(), port});
    server->io_service->poll();
    handler_scope->stop();
    client.close();
    server->io_service->run_for(2s);
    EXPECT_EQ(error_callbacks, 0);
  }

  /**
   * @brief Serve test images through the production HTTPS handler, preserving any existing fallback image.
   */
  struct AppAssetTest: NvhttpHttpsTest {
    /**
     * @brief Start the server and isolate the app registry and fallback image.
     */
    void SetUp() override {
      ASSERT_NO_FATAL_FAILURE(NvhttpHttpsTest::SetUp());
      original_apps.swap(proc::proc.get_apps());
      apps_saved = true;

      const auto fixture_dir = fs::path {SUNSHINE_TEST_BIN_DIR} / ("appasset-" + uuid_util::uuid_t::generate().string());
      ASSERT_TRUE(fs::create_directory(fixture_dir));
      scratch = fixture_dir;
      fs::create_directories(fallback.parent_path());
      if (fs::exists(fs::symlink_status(fallback))) {
        fs::rename(fallback, scratch / "original.png");
        fallback_saved = true;
      }
      fallback_isolated = true;
    }

    /**
     * @brief Restore the original fallback and app registry and remove test files.
     */
    void TearDown() override {
      if (apps_saved) {
        original_apps.swap(proc::proc.get_apps());
      }
      std::error_code ec;
      if (fallback_isolated) {
        fs::remove(fallback, ec);
        EXPECT_FALSE(ec) << ec.message();
      }
      if (fallback_saved) {
        fs::rename(scratch / "original.png", fallback, ec);
        EXPECT_FALSE(ec) << ec.message();
      }
      if (!scratch.empty() && !ec) {
        fs::remove_all(scratch, ec);
        EXPECT_FALSE(ec) << ec.message();
      }
      NvhttpHttpsTest::TearDown();
    }

    /**
     * @brief Configure an application with the given cover image.
     * @param path Path to the configured PNG.
     */
    void configure_image(const fs::path &path) {
      proc::ctx_t app;
      app.id = "1";
      app.image_path = path.string();
      proc::proc.get_apps().push_back(std::move(app));
    }

    /**
     * @brief Check the response status, framing and payload over HTTPS.
     * @param status Expected HTTP status line after the version.
     * @param body Expected response bytes.
     */
    void expect_asset(std::string_view status, std::string_view body = {}) {
      std::shared_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>::Response> response;
      SimpleWeb::error_code request_error;
      SimpleWeb::Client<SimpleWeb::HTTPS> client {std::format("127.0.0.1:{}", port), false};
      client.io_service = std::make_shared<boost::asio::io_context>();
      client.config.timeout_connect = 5;
      client.config.timeout = 5;
      std::jthread server_thread {[this]() {
        server->io_service->run();
      }};
      auto stop_io = util::fail_guard([&]() {
        // The server waits for its peer during TLS shutdown. Close the client before joining.
        client.stop();
        server->io_service->stop();
      });
      client.request("GET", "/appasset?appid=1", {}, [&](auto result, const auto &ec) {
        response = std::move(result);
        request_error = ec;
        client.io_service->stop();
      });
      client.io_service->run_for(6s);

      ASSERT_TRUE(response) << "Timed out waiting for an app asset response";
      ASSERT_FALSE(request_error) << request_error.message();
      EXPECT_EQ(response->status_code, status);
      const auto length = response->header.find("Content-Length");
      ASSERT_NE(length, response->header.end());
      EXPECT_EQ(length->second, std::to_string(body.size()));
      EXPECT_EQ(response->content.string(), body);
      if (!body.empty()) {
        const auto type = response->header.find("Content-Type");
        ASSERT_NE(type, response->header.end());
        EXPECT_EQ(type->second, "image/png");
      }
    }

    static constexpr std::string_view png {"\x{89}PNG\r\n\x{1a}\n\x{00}image", 14};  ///< PNG signature followed by binary fixture bytes.
    const fs::path fallback {DEFAULT_APP_IMAGE_PATH};  ///< Default image in the test asset directory.
    fs::path scratch;  ///< Private fixture directory.
    std::vector<proc::ctx_t> original_apps;  ///< App registry before setup.
    bool apps_saved = false;  ///< Whether setup swapped out the app registry.
    bool fallback_saved = false;  ///< Whether setup moved an existing fallback into the fixture directory.
    bool fallback_isolated = false;  ///< Whether setup is free to use the fallback path.
  };

  /**
   * @brief Return a framed 404 when the configured and fallback images are missing.
   */
  TEST_F(AppAssetTest, MissingFallbackReturnsNotFound) {
    configure_image(scratch / "missing.png");
    expect_asset("404 Not Found");
  }

  /**
   * @brief Preserve a valid custom cover's content type, length and bytes.
   */
  TEST_F(AppAssetTest, ServesReadableCustomImage) {
    const auto image = scratch / "cover.png";
    ASSERT_TRUE((std::ofstream {image, std::ios::binary} << png));
    configure_image(image);
    expect_asset("200 OK", png);
  }

  /**
   * @brief Return a framed 500 when the fallback path names a directory.
   */
  TEST_F(AppAssetTest, RejectsNonRegularFallback) {
    ASSERT_TRUE(fs::create_directory(fallback));
    expect_asset("500 Internal Server Error");
  }

  /**
   * @brief Return a framed 500 when the fallback exists but cannot be opened.
   */
  TEST_F(AppAssetTest, RejectsUnreadableFallback) {
    ASSERT_TRUE((std::ofstream {fallback, std::ios::binary} << png));
#ifdef _WIN32
    const auto lock = CreateFileW(fallback.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(lock, INVALID_HANDLE_VALUE);
    auto release_lock = util::fail_guard([lock]() {
      CloseHandle(lock);
    });
#else
    fs::permissions(fallback, fs::perms::none);
    if (std::ifstream {fallback, std::ios::binary}) {
      GTEST_SKIP() << "The test process can read files with no permissions";
    }
#endif
    expect_asset("500 Internal Server Error");
  }

#ifndef _WIN32
  /**
   * @brief Use the default cover when the configured path cannot be resolved.
   */
  TEST_F(AppAssetTest, UsesFallbackWhenCustomLookupFails) {
    const auto image = scratch / "loop.png";
    fs::create_symlink(image.filename(), image);
    ASSERT_TRUE((std::ofstream {fallback, std::ios::binary} << png));
    configure_image(image);
    expect_asset("200 OK", png);
  }

  /**
   * @brief Return 500 when looking up the fallback fails with a filesystem error.
   */
  TEST_F(AppAssetTest, ReportsFallbackLookupError) {
    fs::create_symlink(fallback.filename(), fallback);
    expect_asset("500 Internal Server Error");
  }
#endif

  /**
   * @brief Send requests from several paired clients over connections that stay open.
   */
  struct ClientIdentityTest: NvhttpHttpsTest {
    /**
     * @brief TLS connection of one client.
     */
    class connection_t {
    public:
      /**
       * @brief Connect and finish the TLS handshake.
       * @param port Server port on loopback.
       * @param credentials Certificate and key to present.
       */
      connection_t(unsigned short port, const crypto::creds_t &credentials) {
        context.use_certificate(boost::asio::buffer(credentials.x509), boost::asio::ssl::context::pem);
        context.use_private_key(boost::asio::buffer(credentials.pkey), boost::asio::ssl::context::pem);
        stream.emplace(io, context);
        stream->lowest_layer().connect({boost::asio::ip::address_v4::loopback(), port});
        stream->handshake(boost::asio::ssl::stream_base::client);
      }

      /**
       * @brief Send a request on this connection and wait for its response.
       * @param path Path to request.
       * @param headers Extra header lines, each with its line break.
       * @return Response body.
       */
      std::string get(std::string_view path, std::string_view headers = {}) {
        boost::asio::write(*stream, boost::asio::buffer(std::format("GET {} HTTP/1.1\r\nHost: localhost\r\n{}\r\n", path, headers)));
        std::string data;
        const auto header_size = boost::asio::read_until(*stream, boost::asio::dynamic_buffer(data), "\r\n\r\n");
        constexpr std::string_view length_name {"Content-Length: "};
        const auto body_size = std::stoul(data.substr(data.find(length_name) + length_name.size()));
        if (const auto expected = header_size + body_size; data.size() < expected) {
          boost::asio::read(*stream, boost::asio::dynamic_buffer(data), boost::asio::transfer_exactly(expected - data.size()));
        }
        return data.substr(header_size, body_size);
      }

    private:
      boost::asio::io_context io;  ///< Context of the blocking socket.
      boost::asio::ssl::context context {boost::asio::ssl::context::tls_client};  ///< Client credentials.
      std::optional<boost::asio::ssl::stream<tcp::socket>> stream;  ///< Connection to the server.
    };

    /**
     * @brief Pair two clients and start the server.
     */
    void SetUp() override {
      original_state_file = config::nvhttp.file_state;
      state_file = fs::path {SUNSHINE_TEST_BIN_DIR} / ("identity-" + uuid_util::uuid_t::generate().string() + ".json");
      config::nvhttp.file_state = state_file.string();
      nvhttp::test_support::reset_client_state();

      paired_clients_only = true;
      ASSERT_NO_FATAL_FAILURE(NvhttpHttpsTest::SetUp());
      owner_uuid = nvhttp::test_support::add_client("owner", owner.x509, true);
      guest_uuid = nvhttp::test_support::add_client("guest", guest.x509, true);
      ASSERT_FALSE(owner_uuid.empty());
      ASSERT_FALSE(guest_uuid.empty());
      server_thread = std::jthread {[this]() {
        server->io_service->run();
      }};
    }

    /**
     * @brief Add a route that answers with its caller's certificate, as another module would add its own.
     */
    void add_routes() override {
      server->resource["^/whoami$"]["GET"] = [](auto response, auto) {
        response->write(nvhttp::test_support::request_client_cert());
      };
      clipboard = remote_ultra::clipboard::mount(*server, {
                                                            [this](auto change, auto) {
                                                              copy_on_host = std::move(change);
                                                              return true;
                                                            },
                                                            [](auto) {
                                                            },
                                                          });
      server->default_resource["GET"] = [](auto response, auto) {
        response->write("missing");
      };
    }

    /**
     * @brief Stop the server and restore the paired clients' state file.
     */
    void TearDown() override {
      if (server_thread.joinable()) {
        server->io_service->stop();
        server_thread.join();
      }
      clipboard.reset();
      NvhttpHttpsTest::TearDown();
      nvhttp::test_support::reset_client_state();
      config::nvhttp.file_state = original_state_file;
      std::error_code ec;
      fs::remove(state_file, ec);
    }

    const crypto::creds_t owner = crypto::gen_creds("Owner", 2048);  ///< Credentials of the first client.
    const crypto::creds_t guest = crypto::gen_creds("Guest", 2048);  ///< Credentials of the second client.
    std::string owner_uuid;  ///< Paired record of the first client.
    std::string guest_uuid;  ///< Paired record of the second client.
    std::function<void(remote_ultra::clipboard::content_t)> copy_on_host;  ///< Reports an item copied on the fake desktop.

  private:
    fs::path state_file;  ///< Private paired-client state.
    std::string original_state_file;  ///< State-file setting restored after each test.
    std::shared_ptr<void> clipboard;  ///< Clipboard guard, destroyed before the server.
    std::jthread server_thread;  ///< Thread running the server.
  };

  /**
   * @brief A request belongs to its connection's client, even after another client's handshake.
   */
  TEST_F(ClientIdentityTest, RequestIsServedAsItsOwnConnectionsClient) {
    connection_t guest_connection {port, guest};
    // The first response proves that the server finished this handshake before the next one starts.
    ASSERT_EQ(guest_connection.get("/whoami"), guest.x509);
    connection_t owner_connection {port, owner};
    ASSERT_EQ(owner_connection.get("/whoami"), owner.x509);

    EXPECT_EQ(guest_connection.get("/whoami"), guest.x509);
  }

  /**
   * @brief A refused client that keeps its connection open does not hold up the others.
   */
  TEST_F(ClientIdentityTest, RefusedClientThatNeverClosesDoesNotBlockOthers) {
    std::optional<connection_t> stranger {std::in_place, port, crypto::gen_creds("Stranger", 2048)};
    ASSERT_TRUE(stranger->get("/whoami").contains("status_code=\"401\""));

    auto answer = std::async(std::launch::async, [this]() {
      return connection_t {port, owner}.get("/whoami");
    });
    EXPECT_EQ(answer.wait_for(5s), std::future_status::ready);
    stranger.reset();  // Frees a blocked server, so that a failure does not hang.
    EXPECT_EQ(answer.get(), owner.x509);
  }

  /**
   * @brief A refused client gets the same answer for a path that does not exist.
   */
  TEST_F(ClientIdentityTest, RefusedClientLearnsNoPaths) {
    connection_t stranger {port, crypto::gen_creds("Stranger", 2048)};
    EXPECT_TRUE(stranger.get("/missing").contains("status_code=\"401\""));
  }

  /**
   * @brief An open connection stops being served once its client is unpaired.
   */
  TEST_F(ClientIdentityTest, UnpairedClientIsRefusedOnItsOpenConnection) {
    connection_t guest_connection {port, guest};
    ASSERT_EQ(guest_connection.get("/whoami"), guest.x509);
    ASSERT_TRUE(nvhttp::unpair_client(guest_uuid));

    EXPECT_TRUE(guest_connection.get("/whoami").contains("status_code=\"401\""));
  }

  /**
   * @brief An open connection stops being served once its client is disabled.
   */
  TEST_F(ClientIdentityTest, DisabledClientIsRefusedOnItsOpenConnection) {
    connection_t guest_connection {port, guest};
    ASSERT_EQ(guest_connection.get("/whoami"), guest.x509);
    ASSERT_TRUE(nvhttp::set_client_enabled(guest_uuid, false));

    EXPECT_TRUE(guest_connection.get("/whoami").contains("status_code=\"401\""));
  }

  /**
   * @brief A guest whose access ended is told so, unlike a stranger.
   */
  TEST_F(ClientIdentityTest, ExpiredGuestIsToldWhy) {
    remote_ultra::access::sync({{guest.x509, guest_uuid, "guest", true, {remote_ultra::access::level_e::view, 1, 2}}});
    const auto answer = connection_t {port, guest}.get("/whoami");
    EXPECT_TRUE(answer.contains("status_code=\"401\"")) << answer;
    EXPECT_TRUE(answer.contains("Your access to this computer has ended")) << answer;
  }

  /**
   * @brief A client with limited access learns its current level, and one with full access gets no such field.
   */
  TEST_F(ClientIdentityTest, ServerInfoNamesLimitedAccess) {
    using enum remote_ultra::access::level_e;
    for (const auto &[level, field] : {std::pair {view, "<RemoteUltraAccess>view</RemoteUltraAccess>"}, std::pair {gamepad, "<RemoteUltraAccess>gamepad</RemoteUltraAccess>"}}) {
      ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, level, std::nullopt));
      const auto answer = connection_t {port, guest}.get("/serverinfo?uniqueid=1");
      EXPECT_TRUE(answer.contains(field)) << answer;
    }
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, full, std::nullopt));
    const auto answer = connection_t {port, guest}.get("/serverinfo?uniqueid=1");
    EXPECT_TRUE(answer.contains("status_code=\"200\"")) << answer;
    EXPECT_FALSE(answer.contains("RemoteUltraAccess")) << answer;
  }

  /**
   * @brief Clients refuse a host without any codec, and only a launch probes again, with a virtual monitor if there is no other.
   */
  TEST_F(ClientIdentityTest, ServerInfoOffersH264WhileNoEncoderWasFound) {
    const auto restore = util::fail_guard([modes = video::probed_codec_modes(), hevc = video::active_hevc_mode, av1 = video::active_av1_mode]() {
      video::probed_codec_modes() = modes;
      video::active_hevc_mode = hevc;
      video::active_av1_mode = av1;
    });
    video::probed_codec_modes() = {};
    video::active_hevc_mode = 0;
    video::active_av1_mode = 0;
    const auto answer = connection_t {port, guest}.get("/serverinfo?uniqueid=1");
    EXPECT_TRUE(answer.contains("<ServerCodecModeSupport>1</ServerCodecModeSupport>")) << answer;
  }

  /**
   * @brief Plain HTTP, which knows no client, tells no level, even right after a limited guest asked over HTTPS.
   */
  TEST_F(ClientIdentityTest, PlainHttpServerInfoNamesNoAccess) {
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, remote_ultra::access::level_e::view, std::nullopt));
    ASSERT_TRUE((connection_t {port, guest}.get("/serverinfo?uniqueid=1").contains("RemoteUltraAccess")));

    SimpleWeb::Server<SimpleWeb::HTTP> plain;
    plain.io_service = std::make_shared<boost::asio::io_context>();
    plain.config.address = "127.0.0.1";
    plain.config.port = 0;
    plain.resource["^/serverinfo$"]["GET"] = nvhttp::test_support::serverinfo_http;
    unsigned short plain_port = 0;
    plain.start([&plain_port](unsigned short assigned) {
      plain_port = assigned;
    });
    plain.io_service->poll();
    ASSERT_NE(plain_port, 0);
    std::string answer;
    SimpleWeb::Client<SimpleWeb::HTTP> client {std::format("127.0.0.1:{}", plain_port)};
    client.io_service = plain.io_service;
    client.request("GET", "/serverinfo?uniqueid=1", {}, [&](auto response, const auto &) {
      answer = response->content.string();
      plain.io_service->stop();
    });
    plain.io_service->run_for(5s);

    EXPECT_TRUE(answer.contains("status_code=\"200\"")) << answer;
    EXPECT_FALSE(answer.contains("RemoteUltraAccess")) << answer;
  }

  /**
   * @brief A guest with limited access neither sees nor starts an app that runs a command.
   */
  TEST_F(ClientIdentityTest, LimitedGuestCannotStartAGame) {
    proc::ctx_t desktop;
    desktop.name = "Plain Desktop";
    desktop.id = "11";
    proc::ctx_t game;
    game.name = "Some Game";
    game.id = "12";
    game.cmd = "game";
    std::vector apps {desktop, game};
    apps.swap(proc::proc.get_apps());
    const auto restore = util::fail_guard([&apps]() {
      apps.swap(proc::proc.get_apps());
    });
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, remote_ultra::access::level_e::gamepad, std::nullopt));

    const auto list = connection_t {port, guest}.get("/applist");
    EXPECT_TRUE(list.contains("Plain Desktop")) << list;
    EXPECT_FALSE(list.contains("Some Game")) << list;
    const auto answer = connection_t {port, guest}.get("/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=12");
    EXPECT_TRUE(answer.contains("status_code=\"403\"")) << answer;
    EXPECT_TRUE(answer.contains("limited access")) << answer;
  }

  /**
   * @brief A guest with limited access gets no picture of an app that the list hides.
   */
  TEST_F(ClientIdentityTest, LimitedGuestGetsNoPictureOfAHiddenApp) {
    const auto image = fs::path {SUNSHINE_TEST_BIN_DIR} / ("cover-" + uuid_util::uuid_t::generate().string() + ".png");
    std::ofstream {image, std::ios::binary} << "\x{89}PNG\r\n\x{1a}\nimage";
    proc::ctx_t desktop;
    desktop.id = "11";
    desktop.image_path = image.string();
    auto game = desktop;
    game.id = "12";
    game.cmd = "game";
    std::vector apps {desktop, game};
    apps.swap(proc::proc.get_apps());
    const auto restore = util::fail_guard([&apps, &image]() {
      apps.swap(proc::proc.get_apps());
      std::error_code ec;
      fs::remove(image, ec);
    });
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, remote_ultra::access::level_e::view, std::nullopt));

    EXPECT_FALSE((connection_t {port, owner}.get("/appasset?appid=12").empty()));
    EXPECT_FALSE((connection_t {port, guest}.get("/appasset?appid=11").empty()));
    EXPECT_TRUE((connection_t {port, guest}.get("/appasset?appid=12").empty()));
  }

  /**
   * @brief Requests while an app runs and sessions, without a real stream, show it or a monitor.
   */
  struct RunningAppTest: ClientIdentityTest {
    static constexpr int APP = 42;  ///< Id of the running app.
    static constexpr int MONITOR = 7;  ///< Id of a monitor's entry.

    /**
     * @brief Start the server, the app and a fake input backend.
     */
    void SetUp() override {
      ClientIdentityTest::SetUp();
      // Windows refuses to let a test launch an app as execute() does, so adopt a process that outlives the test.
#ifdef _WIN32
      boost::process::v1::child child {"ping -n 60 127.0.0.1", boost::process::v1::std_out > boost::process::v1::null, boost::process::v1::windows::create_no_window};
#else
      boost::process::v1::child child {"/bin/sleep 60"};
#endif
      proc::proc.adopt_for_testing(APP, std::move(child));
      original_input = config::input;
      config::input.controller = false;
      auto platform_input = platf::input();
      ASSERT_TRUE(platform_input);
      platf::virtualhid::get_input_context(platform_input) = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
      input::testing::set_platform_input(std::move(platform_input));
    }

    /**
     * @brief End the sessions and the app, then restore the input backend.
     */
    void TearDown() override {
      rtsp_stream::terminate_sessions();
      while (auto task = task_pool.pop()) {
        (*task)->run();
      }
      input::testing::set_platform_input({});
      config::input = std::move(original_input);
      proc::proc.terminate();
      ClientIdentityTest::TearDown();
    }

    /**
     * @brief Add a running session.
     *
     * @param client Its client.
     * @param appid What it shows: APP or a monitor.
     */
    static void stream(const crypto::creds_t &client, int appid) {
      const auto session = stream::test_monitor_session(client.x509);
      stream::test_describe_session(*session, appid, appid != APP);
      rtsp_stream::test_insert_session(session);
    }

  private:
    config::input_t original_input;  ///< Input settings restored after each test.
  };

  /**
   * @brief A guest with limited access who quits does not close the app of the owner.
   */
  TEST_F(RunningAppTest, LimitedGuestCannotCloseTheApp) {
    ASSERT_EQ(proc::proc.running(), 42);
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, remote_ultra::access::level_e::gamepad, std::nullopt));
    EXPECT_TRUE((connection_t {port, guest}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(proc::proc.running(), 42);

    // Unless it is one they could have opened themselves
    proc::ctx_t desktop;
    desktop.id = "42";
    std::vector apps {desktop};
    apps.swap(proc::proc.get_apps());
    const auto restore = util::fail_guard([&apps]() {
      apps.swap(proc::proc.get_apps());
    });
    stream(owner, APP);
    EXPECT_TRUE((connection_t {port, guest}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(proc::proc.running(), 42) << "closed what the owner is watching";
    rtsp_stream::terminate_sessions_by_cert(owner.x509);

    stream(owner, MONITOR);
    rtsp_stream::launch_session_raise(std::make_shared<rtsp_stream::launch_session_t>());
    EXPECT_TRUE((connection_t {port, guest}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(proc::proc.running(), 42) << "closed what the owner is opening";
    rtsp_stream::launch_session_clear(0);
    EXPECT_TRUE((connection_t {port, guest}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(proc::proc.running(), 0);
  }

  /**
   * @brief Quitting the app ends the sessions that show it, and no monitor of anybody.
   */
  TEST_F(RunningAppTest, QuittingKeepsTheMonitorSessions) {
    stream(owner, APP);
    stream(owner, MONITOR);
    stream(guest, APP);
    stream(guest, MONITOR);
    EXPECT_TRUE((connection_t {port, owner}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(proc::proc.running(), 0);
    EXPECT_EQ(rtsp_stream::app_session_count(), 0);
    EXPECT_EQ(rtsp_stream::session_count(), 2);

    // Without an app, a client that quits means its own monitors
    EXPECT_TRUE((connection_t {port, owner}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(rtsp_stream::session_count(), 1);
  }

  /**
   * @brief A guest with limited access who quits only ends their own session of the app.
   */
  TEST_F(RunningAppTest, LimitedGuestQuitsOnlyTheirAppSession) {
    ASSERT_TRUE(nvhttp::set_client_access(guest_uuid, remote_ultra::access::level_e::gamepad, std::nullopt));
    stream(owner, APP);
    stream(guest, APP);
    stream(guest, MONITOR);
    EXPECT_TRUE((connection_t {port, guest}.get("/cancel").contains("status_code=\"200\"")));
    EXPECT_EQ(rtsp_stream::app_session_count(), 1);
    EXPECT_EQ(rtsp_stream::session_count(), 2);
  }

  /**
   * @brief A monitor that a client opens again replaces only that client's session of the same monitor.
   */
  TEST_F(RunningAppTest, ReopeningAMonitorEndsItsOldSession) {
    stream(owner, APP);
    stream(owner, MONITOR);
    stream(owner, MONITOR + 1);
    stream(guest, MONITOR);
    EXPECT_FALSE(rtsp_stream::terminate_monitor_session(owner.x509, APP));
    EXPECT_TRUE(rtsp_stream::terminate_monitor_session(owner.x509, MONITOR));
    EXPECT_FALSE(rtsp_stream::terminate_monitor_session(owner.x509, MONITOR));
    EXPECT_EQ(rtsp_stream::session_count(), 3);
  }

  /**
   * @brief A client that connects while another one does is told so, instead of getting a stream that fails.
   */
  TEST_F(ClientIdentityTest, SecondClientIsToldThatAnotherOneIsConnecting) {
    auto pending = std::make_shared<rtsp_stream::launch_session_t>();
    pending->client_cert = owner.x509;
    rtsp_stream::launch_session_raise(std::move(pending));
    const auto drop = util::fail_guard([]() {
      rtsp_stream::launch_session_clear(0);
    });
    const auto answer = connection_t {port, guest}.get("/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=12");
    EXPECT_TRUE(answer.contains("status_code=\"503\"")) << answer;
    EXPECT_TRUE(answer.contains("Another device is connecting")) << answer;
  }

  /**
   * @brief A client that connects while another one starts an app gets the answer that it tries again after, not a refusal.
   */
  TEST_F(RunningAppTest, SecondClientIsToldToTryAgainWhileAnotherStartsTheApp) {
    auto pending = std::make_shared<rtsp_stream::launch_session_t>();
    pending->client_cert = owner.x509;
    rtsp_stream::launch_session_raise(std::move(pending));
    const auto drop = util::fail_guard([]() {
      rtsp_stream::launch_session_clear(0);
    });
    const auto answer = connection_t {port, guest}.get("/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=42");
    EXPECT_TRUE(answer.contains("status_code=\"503\"")) << answer;
  }

  /**
   * @brief Removing a client closes the clipboard to its open connection, even with its stream still running.
   */
  TEST_F(ClientIdentityTest, UnpairedClientLosesTheClipboardOnItsOpenConnection) {
    const crypto::aes_t key(16, 1);
    const auto stream = remote_ultra::stream_access::track([]() {
      return true;
    },
                                                           key,
                                                           guest.x509);
    const auto headers = std::format("X-Remote-Ultra-Session: {}\r\n", remote_ultra::stream_access::session_token(key));
    connection_t guest_connection {port, guest};
    guest_connection.get("/remote-ultra/clipboard", headers);
    copy_on_host({remote_ultra::clipboard::text_type, "first"});
    ASSERT_EQ(guest_connection.get("/remote-ultra/clipboard?after=0", headers), "first");
    connection_t owner_connection {port, owner};
    ASSERT_EQ(owner_connection.get("/whoami"), owner.x509);

    ASSERT_TRUE(nvhttp::unpair_client(guest_uuid));
    EXPECT_TRUE(guest_connection.get("/remote-ultra/clipboard?after=0", headers).contains("status_code=\"401\""));
  }

  TEST(LaunchKeyTest, AlwaysHasTheSizeOfTheCipher) {
    for (const auto *const rikey : {"", "00", "00000000000000000000000000000000", "0000000000000000000000000000000000"}) {
      EXPECT_EQ(nvhttp::test_support::request_key_size(rikey), 16U) << rikey;
    }
  }
}  // namespace
