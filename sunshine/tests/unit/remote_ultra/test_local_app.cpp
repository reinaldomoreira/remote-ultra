/**
 * @file tests/unit/remote_ultra/test_local_app.cpp
 * @brief Test src/remote_ultra/local_app.cpp. Its routes are tested in tests/unit/test_confighttp.cpp.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <filesystem>
#include <fstream>
#include <string>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/config.h>
#include <src/remote_ultra/local_app.h>

using boost::asio::ip::make_address;

namespace {
  constexpr auto HASH = "60e05bd1b195af2f94112fa7197a5c88289058840ce7c6df9693756bc6250f55";  ///< Of 64 times "0"; the tests of the app have the same pair.

  class LocalAppTest: public testing::Test {
  protected:
    void SetUp() override {
      std::filesystem::create_directories(dir_ / "credentials");
      remote_ultra::local_app::data_dir_for_testing = dir_;
    }

    void TearDown() override {
      remote_ultra::local_app::data_dir_for_testing.clear();
      config::nvhttp.cert = certificate_;
      config::sunshine.bind_address = bind_address_;
      std::filesystem::remove_all(dir_);
    }

    void write_hash(const std::string &hash) const {
      std::ofstream {dir_ / "credentials" / "app_key"} << hash;
    }

    static bool is_allowed(const std::string &authorization, const std::string &remote = "127.0.0.1") {
      return remote_ultra::local_app::is_allowed(make_address(remote), make_address("127.0.0.1"), {{"Authorization", authorization}});
    }

    std::filesystem::path dir_ = std::filesystem::path {SUNSHINE_TEST_BIN_DIR} / "local_app_test";
    std::string key_ = "Bearer " + std::string(64, '0');

  private:
    std::string certificate_ = config::nvhttp.cert;
    std::string bind_address_ = config::sunshine.bind_address;
  };
}  // namespace

TEST_F(LocalAppTest, RightKeyIsAllowed) {
  write_hash(HASH);
  EXPECT_TRUE(is_allowed(key_));
}

TEST_F(LocalAppTest, NewlineAfterTheHashIsIgnored) {
  write_hash(std::string {HASH} + "\r\n");
  EXPECT_TRUE(is_allowed(key_));
}

TEST_F(LocalAppTest, WrongKeyIsRefused) {
  write_hash(HASH);
  EXPECT_FALSE(is_allowed("Bearer " + std::string(64, '1')));
  EXPECT_FALSE(is_allowed("Bearer "));
  EXPECT_FALSE(is_allowed("Bearer " + std::string {HASH}));
  EXPECT_FALSE(is_allowed("Basic " + std::string(64, '0')));
}

TEST_F(LocalAppTest, RequestWithoutAKeyIsRefused) {
  write_hash(HASH);
  EXPECT_FALSE(remote_ultra::local_app::is_allowed(make_address("127.0.0.1"), make_address("127.0.0.1"), {}));
}

TEST_F(LocalAppTest, NoKeyWorksWithoutAWholeHash) {
  EXPECT_FALSE(is_allowed(key_));
  for (const auto &hash : {std::string {}, std::string {HASH}.substr(1), std::string {HASH} + "0"}) {
    write_hash(hash);
    EXPECT_FALSE(is_allowed(key_)) << hash;
  }
}

TEST_F(LocalAppTest, OtherComputerIsRefused) {
  write_hash(HASH);
  EXPECT_FALSE(is_allowed(key_, "192.168.1.11"));
}

TEST_F(LocalAppTest, ForwardedRequestIsRefused) {
  write_hash(HASH);
  EXPECT_FALSE(remote_ultra::local_app::is_allowed(make_address("127.0.0.1"), make_address("127.0.0.1"), {{"Authorization", key_}, {"Via", "x"}}));
}

TEST_F(LocalAppTest, LinkHasTheAddressAndTheCertificate) {
  const std::string certificate = "-----BEGIN CERTIFICATE-----\nAA+/\n-----END CERTIFICATE-----\n";
  config::nvhttp.cert = (dir_ / "cert.pem").string();
  std::ofstream {config::nvhttp.cert, std::ios::binary} << certificate;
  config::sunshine.bind_address.clear();

  remote_ultra::local_app::write_link(50001);
  remote_ultra::local_app::write_link(50002);

  std::ifstream link {dir_ / "app_link.json"};
  EXPECT_EQ(nlohmann::json::parse(link), (nlohmann::json {{"url", "https://127.0.0.1:50002"}, {"certificate", certificate}}));
}
