/**
 * @file tests/unit/remote_ultra/test_stream_access.cpp
 * @brief Test src/remote_ultra/stream_access.cpp.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// local includes
#include <src/config.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/stream_access.h>
#include <src/utility.h>

namespace {
  using namespace remote_ultra::stream_access;

  const crypto::aes_t key(16, 7);  ///< Key of the stream under test.

  /**
   * @brief Pair the clients of the tests.
   */
  struct StreamAccessTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      remote_ultra::access::sync({{"cert", "", "", true, {}}, {"other", "", "", true, {}}});
    }

    void TearDown() override {
      remote_ultra::access::sync({});
      BaseTest::TearDown();
    }
  };

  /**
   * @brief Authorize a request that carries a token.
   * @param token Token to send.
   * @param cert Certificate of the sender.
   * @return Certificate of the stream found, or "none".
   */
  std::string owner_of(const std::string &token, std::string_view cert = "cert") {
    const std::scoped_lock lock {mutex()};
    const auto *const stream = authorize({{"x-remote-ultra-session", token}}, cert);
    return stream ? stream->cert : "none";
  }

  /**
   * @brief Tell that a stream runs.
   * @return True.
   */
  bool running() {
    return true;
  }
}  // namespace

TEST_F(StreamAccessTest, TokenMatchesTheContractVector) {
  crypto::aes_t counting;
  for (std::uint8_t byte = 0; byte < 16; ++byte) {
    counting.push_back(byte);
  }
  EXPECT_EQ(session_token(counting), "afb541976b50dcdeef3dc361fc06629d485322f3f4fd417fbf63481a0725ad9f");
}

TEST_F(StreamAccessTest, TokenFindsItsOwnStream) {
  const auto other = track(running, crypto::aes_t(16, 8), "other");
  const auto stream = track(running, key, "cert");
  EXPECT_EQ(owner_of(session_token(key)), "cert");
}

TEST_F(StreamAccessTest, WrongTokensAreRefused) {
  const auto stream = track(running, key, "cert");
  const auto token = session_token(key);
  for (const auto &wrong : {std::string {}, token.substr(1), token + "0", session_token(crypto::aes_t(16, 8))}) {
    EXPECT_EQ(owner_of(wrong), "none") << wrong;
  }
}

TEST_F(StreamAccessTest, TokenOfAnotherClientIsRefused) {
  const auto stream = track(running, key, "cert");
  EXPECT_EQ(owner_of(session_token(key), "other"), "none");
  EXPECT_EQ(owner_of(session_token(key), ""), "none");
}

TEST_F(StreamAccessTest, RequestWithoutATokenIsRefused) {
  const auto stream = track(running, key, "cert");
  const std::scoped_lock lock {mutex()};
  EXPECT_EQ(authorize({}, "cert"), nullptr);
}

TEST_F(StreamAccessTest, StreamThatIsNotRunningIsRefused) {
  const auto stream = track([]() {
    return false;
  },
                            key,
                            "cert");
  EXPECT_EQ(owner_of(session_token(key)), "none");
}

// Every feature beside the stream (clipboard, microphone, files) relies on this. Keep it when merging one.
TEST_F(StreamAccessTest, ViewAndGamepadGuestsAreRefusedByEveryFeatureBesideTheStream) {
  using remote_ultra::access::level_e;
  const auto stream = track(running, key, "cert");
  for (const auto &[level, owner] : {std::pair {level_e::view, "none"}, std::pair {level_e::gamepad, "none"}, std::pair {level_e::full, "cert"}}) {
    remote_ultra::access::sync({{"cert", "", "", true, {level}}});
    EXPECT_EQ(owner_of(session_token(key)), owner) << remote_ultra::access::to_string(level);
  }
}

TEST_F(StreamAccessTest, HostThatRefusesTypingRefusesEveryFeatureBesideTheStream) {
  const auto stream = track(running, key, "cert");
  const auto restore = util::fail_guard([keyboard = config::input.keyboard]() {
    config::input.keyboard = keyboard;
  });
  config::input.keyboard = false;
  EXPECT_EQ(owner_of(session_token(key)), "none");
}

TEST_F(StreamAccessTest, UnpairedClientIsRefused) {
  const auto stream = track(running, key, "unknown");
  EXPECT_EQ(owner_of(session_token(key), "unknown"), "none");
}

TEST_F(StreamAccessTest, EndedStreamIsRefused) {
  track(running, key, "cert").reset();
  EXPECT_EQ(owner_of(session_token(key)), "none");
}

TEST_F(StreamAccessTest, ObserverFollowsEveryStream) {
  // Observers stay until the process ends, so what this one writes to must too.
  static std::vector<std::string> events;
  auto before = track(running, key, "before");
  observe({
    [](const stream_t &stream) {
      events.push_back("+" + stream.cert);
    },
    [](const stream_t &stream) {
      events.push_back("-" + stream.cert);
    },
  });
  auto after = track(running, key, "after");
  before.reset();
  after.reset();
  EXPECT_EQ(events, (std::vector<std::string> {"+before", "+after", "-before", "-after"}));
}
