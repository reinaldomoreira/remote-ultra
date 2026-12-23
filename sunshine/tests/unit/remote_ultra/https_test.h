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
#include <map>
#include <memory>
#include <optional>
#include <string>

// lib includes
#include <Simple-Web-Server/client_https.hpp>

// local includes
#include <src/crypto.h>
#include <src/nvhttp.h>
#include <src/remote_ultra/access.h>
#include <src/uuid.h>

/**
 * @brief Server and clients on one event loop, so that every step is under the test's control. Clients "a" and "b" are paired.
 */
struct HttpsTest: BaseTest {
  using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;  ///< Server of the features.

  /**
   * @brief Mount the feature under test.
   * @param server Server to mount it on.
   * @return Its guard.
   */
  virtual std::shared_ptr<void> mount_on(server_t &server) = 0;

  /**
   * @brief Get the certificate of a client.
   * @param name "a" or "b".
   * @return PEM certificate.
   */
  static const std::string &cert_of(const std::string &name) {
    return credentials_of(name).x509;
  }

  /**
   * @brief Get the client that sends a request.
   * @param token Token of the request.
   * @return The sender chosen by the test, or the client that owns the stream, or "a" when no stream has the token.
   */
  SimpleWeb::Client<SimpleWeb::HTTPS> &client_for(const std::string &token) {
    const auto owner = owners.find(token);
    return *clients.at(sender.value_or(owner == owners.end() ? "a" : owner->second));
  }

  void SetUp() override {
    BaseTest::SetUp();
    remote_ultra::access::sync({{cert_of("a"), "", "", true, {}}, {cert_of("b"), "", "", true, {}}});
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
    for (const auto *const name : {"a", "b"}) {
      std::ofstream {certificate_file} << cert_of(name);
      std::ofstream {private_key_file} << credentials_of(name).pkey;
      auto &client = clients[name];
      client = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>(std::format("127.0.0.1:{}", port), false, certificate_file.string(), private_key_file.string());
      client->io_service = io;
    }
  }

  void TearDown() override {
    // The server's TLS shutdown waits for its peer, so the clients go first.
    clients.clear();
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
  std::map<std::string, std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>>> clients;  ///< Clients by name, each with its certificate.
  std::map<std::string, std::string> owners;  ///< Name of the client of each stream, by token.
  std::optional<std::string> sender;  ///< Client that sends every request, whoever owns the stream.
  std::shared_ptr<void> mounted;  ///< Guard returned by mount_on().
  std::filesystem::path certificate_file;  ///< Generated server certificate.
  std::filesystem::path private_key_file;  ///< Generated server private key.

private:
  static const crypto::creds_t &credentials_of(const std::string &name) {
    static const std::map<std::string, crypto::creds_t> credentials {{"a", crypto::gen_creds("Client a", 2048)}, {"b", crypto::gen_creds("Client b", 2048)}};
    return credentials.at(name);
  }
};
