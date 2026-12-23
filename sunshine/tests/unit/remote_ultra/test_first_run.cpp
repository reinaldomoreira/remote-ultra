/**
 * @file tests/unit/remote_ultra/test_first_run.cpp
 * @brief Test src/remote_ultra/first_run.cpp
 */
// test includes
#include "../../tests_common.h"

// local includes
#include <src/remote_ultra/first_run.h>

using boost::asio::ip::make_address;
using remote_ultra::first_run::is_from_host;

TEST(FirstRunAddressTest, LoopbackIsTheHost) {
  EXPECT_TRUE(is_from_host(make_address("127.0.0.1"), make_address("127.0.0.1"), {}));
  EXPECT_TRUE(is_from_host(make_address("::1"), make_address("::1"), {}));
}

TEST(FirstRunAddressTest, OwnNetworkAddressIsTheHost) {
  EXPECT_TRUE(is_from_host(make_address("192.168.1.10"), make_address("192.168.1.10"), {}));
}

TEST(FirstRunAddressTest, MappedIpv4AddressEqualsItsPlainForm) {
  EXPECT_TRUE(is_from_host(make_address("::ffff:192.168.1.10"), make_address("192.168.1.10"), {}));
}

TEST(FirstRunAddressTest, OtherComputerIsRefused) {
  EXPECT_FALSE(is_from_host(make_address("192.168.1.11"), make_address("192.168.1.10"), {}));
  EXPECT_FALSE(is_from_host(make_address("::ffff:192.168.1.11"), make_address("::ffff:192.168.1.10"), {}));
  EXPECT_FALSE(is_from_host(make_address("fe80::2"), make_address("fe80::1"), {}));
}

TEST(FirstRunAddressTest, DisconnectedPeerIsRefused) {
  EXPECT_FALSE(is_from_host(make_address("0.0.0.0"), make_address("0.0.0.0"), {}));
  EXPECT_FALSE(is_from_host(make_address("::"), make_address("::"), {}));
  EXPECT_FALSE(is_from_host(make_address("::ffff:0.0.0.0"), make_address("::ffff:0.0.0.0"), {}));
}

TEST(FirstRunAddressTest, ProxyOnTheHostIsRefused) {
  const auto loopback = make_address("127.0.0.1");
  for (const auto *name : {"forwarded", "Via", "X-Forwarded-For", "X-Forwarded-Host", "X-Forwarded-Proto", "X-Real-IP"}) {
    EXPECT_FALSE(is_from_host(loopback, loopback, {{name, "x"}})) << name;
  }
}
