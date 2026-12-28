/**
 * @file tests/unit/remote_ultra/test_tunnel.cpp
 * @brief Test the tunnel library with its own cases and the vectors that host and client share.
 */
#include "../../../../tunnel/tests/cases.h"

#include "../../tests_common.h"

// standard includes
#include <fstream>

// lib includes
#include <nlohmann/json.hpp>

namespace {
  using nlohmann::json;

  json vectors() {
    std::ifstream file {std::string {SUNSHINE_SOURCE_DIR} + "/../tooling/account-vectors/tunnel.json"};
    return json::parse(file);
  }

  tunnel_cases::Bytes unhex(const std::string &text) {
    tunnel_cases::Bytes bytes;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
      bytes.push_back(static_cast<std::uint8_t>(std::stoi(text.substr(i, 2), nullptr, 16)));
    }
    return bytes;
  }

  class TunnelTest: public testing::TestWithParam<std::string> {};

  TEST_P(TunnelTest, Passes) {
    EXPECT_EQ(tunnel_cases::all().at(GetParam())(), "");
  }

  std::vector<std::string> names() {
    std::vector<std::string> all;
    for (const auto &[name, run] : tunnel_cases::all()) {
      all.push_back(name);
    }
    return all;
  }

  INSTANTIATE_TEST_SUITE_P(Cases, TunnelTest, testing::ValuesIn(names()), [](const auto &info) {
    return info.param;
  });

  TEST(TunnelVectorsTest, PacketsAreTheSharedOnes) {
    const auto file = vectors();
    tunnel::Key key;
    std::ranges::copy(unhex(file["keys"]["from_client"]), key.begin());
    tunnel::Opener opener {key};
    ASSERT_FALSE(file["packets"].empty());
    for (const auto &row : file["packets"]) {
      const auto payload = unhex(row["payload"]);
      const std::string text {payload.begin(), payload.end()};
      tunnel::Sealer sealer {key, row["counter"]};
      const auto packet = tunnel_cases::sealed(sealer, text, row["lane"], row["flow"]);
      EXPECT_EQ(packet, unhex(row["packet"])) << row["name"];
      EXPECT_EQ(tunnel_cases::opened(opener, packet), text) << row["name"];
    }
    ASSERT_FALSE(file["bad"].empty());
    for (const auto &row : file["bad"]) {
      EXPECT_EQ(tunnel_cases::opened(opener, unhex(row["packet"])), "refused") << row["name"];
    }
  }

  TEST(TunnelVectorsTest, OnlyPublicAddressesAreCandidates) {
    const auto file = vectors();
    ASSERT_FALSE(file["addresses"].empty());
    for (const auto &row : file["addresses"]) {
      EXPECT_EQ(tunnel::usable({row["ip"], row["port"]}, false), row["usable"].get<bool>()) << row;
    }
  }

  TEST(TunnelVectorsTest, OnlyLoopbackIsACandidateOfATest) {
    EXPECT_TRUE(tunnel::usable({"127.0.0.1", 50000}, true));
    EXPECT_TRUE(tunnel::usable({"127.0.0.2", 50000}, true));
    EXPECT_TRUE(tunnel::usable({"::1", 50000}, true));
    EXPECT_FALSE(tunnel::usable({"127.0.0.1", 1023}, true));
    EXPECT_FALSE(tunnel::usable({"203.0.113.7", 50000}, true));
    EXPECT_FALSE(tunnel::usable({"2001:db8::7", 50000}, true));
  }
}  // namespace
