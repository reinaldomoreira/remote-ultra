/**
 * @file tests/unit/remote_ultra/https_test.h
 * @brief Fixture for the features that the HTTPS server offers beside a stream.
 */
#pragma once

// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

// lib includes
#include <Simple-Web-Server/client_https.hpp>

// local includes
#include <src/crypto.h>
#include <src/nvhttp.h>
#include <src/remote_ultra/access.h>
#include <src/uuid.h>

/**
 * @brief Server and client on one event loop, so that every step is under the test's control. Clients "a" and "b" are paired.
 */
struct HttpsTest: BaseTest {
  using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;  ///< Server of the features.

  /**
   * @brief Mount the feature under test.
   * @param server Server to mount it on.
   * @return Its guard.
   */
  virtual std::shared_ptr<void> mount_on(server_t &server) = 0;

  void SetUp() override {
    BaseTest::SetUp();
    remote_ultra::access::sync({{"a", "", "", true, {}}, {"b", "", "", true, {}}});
    const auto credentials = crypto::gen_creds("HTTPS test", 2048);
    const auto prefix = "https-" + uuid_util::uuid_t::generate().string();
    certificate_file = std::filesystem::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-cert.pem");
    private_key_file = std::filesystem::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-key.pem");
    std::ofstream {certificate_file} << credentials.x509;
    std::ofstream {private_key_file} << credentials.pkey;

    server = nvhttp::test_support::make_https_server(certificate_file.string(), private_key_file.string(), handler_scope);
    mounted = mount_on(*server);
    server->io_service = io;
    server->config.address = "127.0.0.1";
    server->config.port = 0;
    unsigned short port = 0;
    server->start([&port](unsigned short assigned) {
      port = assigned;
    });
    io->poll();
    ASSERT_NE(port, 0);
    client = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>(std::format("127.0.0.1:{}", port), false);
    client->io_service = io;
  }

  void TearDown() override {
    // The server's TLS shutdown waits for its peer, so the client goes first.
    client.reset();
    mounted.reset();
    if (server) {
      server->stop();
      io->restart();
      io->poll();
      server.reset();
    }
    std::error_code ec;
    std::filesystem::remove(certificate_file, ec);
    std::filesystem::remove(private_key_file, ec);
    remote_ultra::access::sync({});
    BaseTest::TearDown();
  }

  /**
   * @brief Run the event loop until something happens.
   * @param done Condition to wait for.
   */
  void run_until(const std::function<bool()> &done) {
    while (!done()) {
      ASSERT_GT(io->run_one_for(std::chrono::seconds {10}), 0) << "Nothing left to happen";
    }
  }

  std::shared_ptr<boost::asio::io_context> io = std::make_shared<boost::asio::io_context>();  ///< Loop shared by both ends.
  std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;  ///< Unused guard of the server.
  std::unique_ptr<server_t> server;  ///< Server under test.
  std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> client;  ///< Client of every stream.
  std::shared_ptr<void> mounted;  ///< Guard returned by mount_on().
  std::filesystem::path certificate_file;  ///< Generated server certificate.
  std::filesystem::path private_key_file;  ///< Generated server private key.
};
