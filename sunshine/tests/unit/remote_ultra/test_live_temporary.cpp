/**
 * @file tests/unit/remote_ultra/test_live_temporary.cpp
 * @brief TEMPORARY: the client against the real mailbox program.
 */
#include "../../tests_common.h"
#include <cstdlib>
#include <future>
#include <src/remote_ultra/account_format.h>
#include <src/remote_ultra/mailbox_client.h>
#include <thread>

TEST(LiveMailbox, Works) {
  using namespace remote_ultra::mailbox_client;
  using namespace std::literals;
  if (!std::getenv("REMOTE_ULTRA_MAILBOX")) {
    GTEST_SKIP();
  }
  const auto where = origin();
  ASSERT_TRUE(where);
  client_t client {*where};
  const std::string secret(32, 'k');
  const auto topic = remote_ultra::account_format::topic(secret);
  const auto ask = [&](const std::string &text) {
    std::promise<response_t> promise;
    client.exchange(topic, [&](const response_t *response) -> std::optional<message_t> {
      if (!response) {
        return message_t {text, {}};
      }
      promise.set_value(*response);
      return std::nullopt;
    });
    return promise.get_future().get();
  };
  EXPECT_EQ(ask("nobody").status, 404);
  auto listening = client.listen(secret, [](std::string_view envelope) -> std::optional<std::string> {
    return envelope == "silent" ? std::nullopt : std::optional {std::string {envelope}};
  });
  for (int i = 0; i < 100 && !*listening; ++i) {
    std::this_thread::sleep_for(50ms);
  }
  ASSERT_TRUE(*listening);
  const std::string largest(196608, 'x');
  const auto answer = ask(largest);
  EXPECT_EQ(answer.status, 200);
  EXPECT_EQ(answer.body, largest);
  EXPECT_EQ(ask(largest + "x").status, 413);
  EXPECT_EQ(ask("silent").status, 504);
  listening.reset();
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(ask("gone").status, 404);
}
