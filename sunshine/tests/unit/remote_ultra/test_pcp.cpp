/**
 * @file tests/unit/remote_ultra/test_pcp.cpp
 * @brief Test src/remote_ultra/pcp.*. A fake router answers, so nothing reaches the network.
 */
#include "../../tests_common.h"

// local includes
#include <src/remote_ultra/pcp.h>

namespace ip = boost::asio::ip;
using namespace remote_ultra::pcp;

namespace {
  constexpr nonce_t NONCE {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  constexpr port_t HTTP {47989, false};
  constexpr port_t VIDEO {47998, true};

  /**
   * @brief Records requests and answers each with the datagrams a handler returns.
   */
  struct router_t {
    std::function<std::vector<bytes_t>(const bytes_t &)> answer;
    std::vector<bytes_t> requests;

    client_t client(const std::string &address = "192.168.1.10") {
      return client_t {
        [this](const bytes_t &request, const accept_t &accept) {
          requests.push_back(request);
          return std::ranges::any_of(answer(request), accept);
        },
        NONCE,
        ip::make_address(address)
      };
    }
  };

  /**
   * @brief Turn a PCP request into the answer of a router at 203.0.113.7.
   */
  bytes_t pcp_answer(bytes_t message, std::uint8_t result = 0, int port_offset = 0) {
    message[1] |= 0x80;
    message[3] = result;
    message[43] += port_offset;
    const bytes_t address {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 203, 0, 113, 7};
    std::ranges::copy(address, message.begin() + 44);
    return message;
  }

  /**
   * @brief Answer like a router that only speaks NAT-PMP.
   */
  std::vector<bytes_t> nat_pmp_answer(const bytes_t &request, int port_offset = 0) {
    if (request[0] == 2) {
      return {{0, 0x81, 0, 1, 0, 0, 0, 0}};
    }
    if (request[1] == 0) {
      return {{0, 0x80, 0, 0, 0, 0, 0, 1, 203, 0, 113, 7}};
    }
    return {{0, static_cast<std::uint8_t>(0x80 | request[1]), 0, 0, 0, 0, 0, 1, request[4], request[5], request[6], static_cast<std::uint8_t>(request[7] + port_offset), request[8], request[9], request[10], request[11]}};
  }
}  // namespace

TEST(RemoteUltraPcp, EncodesTheMapRequest) {
  router_t router {[](const bytes_t &request) {
    return std::vector<bytes_t> {pcp_answer(request)};
  }};
  router.client().map(VIDEO);

  const bytes_t expected {
    2, 1, 0, 0, 0, 0, 0x02, 0x58,  // version, MAP, 600 seconds
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 1, 10,  // client
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12,  // nonce
    17, 0, 0, 0, 0xBB, 0x7E, 0xBB, 0x7E,  // UDP, internal and external port
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0,  // any external IPv4
  };
  ASSERT_EQ(router.requests.size(), 1);
  EXPECT_EQ(router.requests[0], expected);
}

TEST(RemoteUltraPcp, ReportsTheExternalAddress) {
  router_t router {[](const bytes_t &request) {
    return std::vector<bytes_t> {pcp_answer(request)};
  }};
  const auto reply = router.client().map(HTTP);
  EXPECT_EQ(reply.outcome, outcome_e::mapped);
  EXPECT_EQ(reply.external_ip, ip::make_address("203.0.113.7"));
}

TEST(RemoteUltraPcp, ClosesAPortOfferedUnderAnotherNumber) {
  router_t router {[](const bytes_t &request) {
    return std::vector<bytes_t> {pcp_answer(request, 0, 1)};
  }};
  EXPECT_EQ(router.client().map(HTTP).outcome, outcome_e::conflict);

  ASSERT_EQ(router.requests.size(), 2);
  EXPECT_EQ(bytes_t(router.requests[1].begin() + 4, router.requests[1].begin() + 8), bytes_t(4, 0));  // lifetime
  EXPECT_EQ(bytes_t(router.requests[1].begin() + 42, router.requests[1].begin() + 44), bytes_t(2, 0));  // external port
}

TEST(RemoteUltraPcp, ReportsARefusal) {
  router_t router {[](const bytes_t &request) {
    return std::vector<bytes_t> {pcp_answer(request, 2)};
  }};
  EXPECT_EQ(router.client().map(HTTP).outcome, outcome_e::refused);
  EXPECT_EQ(router.requests.size(), 1);
}

TEST(RemoteUltraPcp, IgnoresAnswersToOtherRequests) {
  router_t router {[](const bytes_t &request) {
    auto other_nonce = pcp_answer(request);
    other_nonce[24] ^= 1;
    auto other_port = pcp_answer(request);
    other_port[41] ^= 1;
    auto other_transport = pcp_answer(request);
    other_transport[36] = 17;
    auto truncated = pcp_answer(request);
    truncated.resize(59);
    return std::vector<bytes_t> {{}, {2}, request, other_nonce, other_port, other_transport, truncated};
  }};
  EXPECT_EQ(router.client("2001:db8::10").map(HTTP).outcome, outcome_e::no_server);
}

TEST(RemoteUltraPcp, FallsBackToNatPmp) {
  router_t router {[](const bytes_t &request) {
    return nat_pmp_answer(request);
  }};
  auto client = router.client();
  const auto reply = client.map(VIDEO);
  EXPECT_EQ(reply.outcome, outcome_e::mapped);
  EXPECT_EQ(reply.external_ip, ip::make_address("203.0.113.7"));
  EXPECT_EQ(router.requests.back(), (bytes_t {0, 1, 0, 0, 0xBB, 0x7E, 0xBB, 0x7E, 0, 0, 0x02, 0x58}));

  client.map(HTTP);
  EXPECT_EQ(router.requests.size(), 4);  // PCP and the address are asked once
}

TEST(RemoteUltraPcp, ClosesANatPmpPortOfferedUnderAnotherNumber) {
  router_t router {[](const bytes_t &request) {
    return nat_pmp_answer(request, 1);
  }};
  EXPECT_EQ(router.client().map(HTTP).outcome, outcome_e::conflict);
  EXPECT_EQ(router.requests.back(), (bytes_t {0, 2, 0, 0, 0xBB, 0x75, 0, 0, 0, 0, 0, 0}));
}

TEST(RemoteUltraPcp, DoesNotTryNatPmpOverIpv6) {
  router_t router {[](const bytes_t &) {
    return std::vector<bytes_t> {};
  }};
  EXPECT_EQ(router.client("2001:db8::10").map(HTTP).outcome, outcome_e::no_server);
  EXPECT_EQ(router.requests.size(), 1);
}

TEST(RemoteUltraPcp, ReportsSilenceWhenUnmapping) {
  router_t router {[](const bytes_t &) {
    return std::vector<bytes_t> {};
  }};
  EXPECT_FALSE(router.client().unmap(HTTP));
}
